// 远程 WebView 客户端：渲染服务 JPEG 推流 + 触摸回传
// WS 客户端沿用 ha_ws.cpp 的裸 TCP 范式（2.0.14-cn 核心验证可靠）；
// JPEG 解码用 JPEGDEC（PSRAM 帧缓冲），整帧直写 RGB 屏，绕过 LVGL。
#include "remote_view.h"
#include "app_state.h"
#include "config.h"
#include <WiFi.h>
#include <ArduinoJson.h>
#include <Arduino_GFX_Library.h>
#include <Touch_GT911.h>
#include <JPEGDEC.h>
#include <lvgl.h>
#include <esp_heap_caps.h>

extern Arduino_GFX *gfx;
extern Touch_GT911 ts;

enum { RV_OFF = 0, RV_HEADER, RV_LIVE };

#define RV_RX_SIZE (256 * 1024)   // WS 接收缓冲（PSRAM），须大于单帧 JPEG 上限

static WiFiClient s_tcp;
static Client    *s_c = nullptr;
static uint8_t    s_state = RV_OFF;
static bool       s_started = false;
static bool       s_manualExit = false;   // 手动退出后不再自动重连（重启或手动进入恢复）
static bool       s_shown = false;        // 首帧已上屏 → 接管显示
static uint32_t   s_stateSince = 0, s_lastAttempt = 0, s_backoff = 3000;
static uint32_t   s_lastTraffic = 0, s_lastPing = 0, s_lastMove = 0;
static uint32_t   s_frames = 0, s_failCount = 0;
static uint8_t   *s_rx = nullptr;         // PSRAM WS 缓冲
static size_t     s_rxLen = 0;
static uint16_t  *s_dec = nullptr;        // PSRAM RGB565 解码帧
static JPEGDEC    s_jpg;
static bool       s_prevTouch = false;
static int        s_prevX = 0, s_prevY = 0;
static uint32_t   s_cornerSince = 0;      // 左上角长按退出计时
static char       s_dbg[128] = "";

// ---------------- JPEG 解码 ----------------
static int jpegDrawCb(JPEGDRAW *d) {
    int x0 = d->x, y0 = d->y, w = d->iWidth, h = d->iHeight;
    if (x0 >= SCR_W || y0 >= SCR_H) return 1;
    if (x0 + w > SCR_W) w = SCR_W - x0;
    if (y0 + h > SCR_H) h = SCR_H - y0;
    for (int y = 0; y < h; y++)
        memcpy(s_dec + (y0 + y) * SCR_W + x0, d->pPixels + y * d->iWidth, (size_t)w * 2);
    return 1;
}

static void drawJpeg(const uint8_t *p, size_t len) {
    if (len < 4 || p[0] != 0xFF || p[1] != 0xD8) return;
    if (!s_jpg.openRAM((uint8_t *)p, (int)len, jpegDrawCb)) return;
    s_jpg.setPixelType(RGB565_LITTLE_ENDIAN);
    int w = s_jpg.getWidth(), h = s_jpg.getHeight();
    if (w > SCR_W) w = SCR_W;
    if (h > SCR_H) h = SCR_H;
    if (s_jpg.decode(0, 0, 0)) {
        // 远程帧若不足满屏（渲染视口高度 < 480），用末行边缘色补齐解码缓冲底部，
        // 既抹掉 gfx 帧缓冲里原生工具条残留，也让 /shot 快照与实屏一致
        if (h < SCR_H && h > 0) {
            uint16_t edge = s_dec[(size_t)(h - 1) * SCR_W];
            for (int y = h; y < SCR_H; y++) {
                uint16_t *row = s_dec + (size_t)y * SCR_W;
                for (int x = 0; x < SCR_W; x++) row[x] = edge;
            }
            h = SCR_H;
        }
        if (!s_shown) gfx->fillScreen(0x0000);   // 首帧先清屏，抹掉原生底栏/顶栏残留
        gfx->draw16bitRGBBitmap(0, 0, s_dec, w, h);
        s_frames++;
        if (!s_shown) {
            s_shown = true;
            // 隐藏全部 LVGL 层：防止原生底栏/顶层在远程画面上重绘遮挡
            lv_obj_add_flag(lv_scr_act(), LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(lv_layer_sys(), LV_OBJ_FLAG_HIDDEN);
            Serial.println("[RV] 远程画面接管显示");
        }
    }
    s_jpg.close();
}

// ---------------- WS 发送（客户端帧必须掩码） ----------------
static void sendFrame(uint8_t opcode, const uint8_t *data, size_t len) {
    if (!s_c || !s_c->connected()) return;
    uint8_t hdr[14]; size_t hl = 0;
    hdr[hl++] = 0x80 | opcode;
    uint8_t mk[4];
    for (int i = 0; i < 4; i++) mk[i] = (uint8_t)random(256);
    if (len < 126) {
        hdr[hl++] = 0x80 | (uint8_t)len;
    } else if (len < 65536) {
        hdr[hl++] = 0x80 | 126; hdr[hl++] = (uint8_t)(len >> 8); hdr[hl++] = (uint8_t)(len & 0xFF);
    } else {
        hdr[hl++] = 0x80 | 127;
        for (int i = 7; i >= 0; i--) hdr[hl++] = (uint8_t)((len >> (8 * i)) & 0xFF);
    }
    memcpy(hdr + hl, mk, 4); hl += 4;
    s_c->write(hdr, hl);
    uint8_t buf[256];
    for (size_t i = 0; i < len; i += sizeof(buf)) {
        size_t n = min(sizeof(buf), len - i);
        for (size_t j = 0; j < n; j++) buf[j] = data[i + j] ^ mk[(i + j) & 3];
        s_c->write(buf, n);
    }
}
static void sendTouch(char a, int x, int y) {
    char m[56];
    snprintf(m, sizeof(m), "{\"t\":\"%c\",\"x\":%d,\"y\":%d}", a, x, y);
    sendFrame(1, (const uint8_t *)m, strlen(m));
}

// ---------------- 接收组帧 ----------------
static void dropConnection() {
    if (s_c) s_c->stop();
    s_c = nullptr;
    s_state = RV_OFF;
    s_rxLen = 0;
    if (s_shown) {
        s_shown = false;
        lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lv_layer_sys(), LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(lv_scr_act());   // 回退原生界面：强制整屏重绘
    }
    s_prevTouch = false;
    s_cornerSince = 0;
}
static void rvFail(const char *why) {
    Serial.println(why);
    dropConnection();
    s_failCount++;
    s_lastAttempt = millis();
    if (s_backoff < 30000) s_backoff *= 2;
}

static void pumpRx() {
    if (!s_c) return;
    while (s_c->available() > 0 && s_rxLen < RV_RX_SIZE) {
        int space = (int)(RV_RX_SIZE - s_rxLen);
        int n = s_c->read(s_rx + s_rxLen, space > 4096 ? 4096 : space);
        if (n <= 0) break;
        s_rxLen += (size_t)n;
    }
}
static void consume(size_t n) {
    if (n >= s_rxLen) { s_rxLen = 0; return; }
    memmove(s_rx, s_rx + n, s_rxLen - n);
    s_rxLen -= n;
}
static void processHeader() {
    for (size_t i = 0; i + 3 < s_rxLen; i++) {
        if (s_rx[i]=='\r' && s_rx[i+1]=='\n' && s_rx[i+2]=='\r' && s_rx[i+3]=='\n') {
            bool ok = (s_rxLen >= 12 && !memcmp(s_rx, "HTTP/1.", 7) &&
                       s_rx[9]=='1' && s_rx[10]=='0' && s_rx[11]=='1');
            consume(i + 4);
            if (ok) {
                s_state = RV_LIVE;
                s_stateSince = millis();
                s_lastTraffic = millis();
                s_lastPing = millis();
                s_backoff = 3000;
                s_failCount = 0;
                Serial.println("[RV] 握手 101，等待画面");
            } else rvFail("[RV] 非 101，断开");
            return;
        }
    }
}
static void processFrames() {
    uint8_t budget = 1;   // 每轮主循环只绘 1 帧（整帧 SPI ~90ms），让 web/触摸及时调度，避免饿死
    while (s_rxLen >= 2 && budget--) {
        uint8_t opcode = s_rx[0] & 0x0F;
        bool masked = s_rx[1] & 0x80;
        uint64_t len = s_rx[1] & 0x7F;
        size_t hdr = 2;
        if (len == 126) {
            if (s_rxLen < 4) return;
            len = ((uint64_t)s_rx[2] << 8) | s_rx[3]; hdr = 4;
        } else if (len == 127) {
            if (s_rxLen < 10) return;
            len = 0;
            for (int i = 0; i < 8; i++) len = (len << 8) | s_rx[2 + i];
            hdr = 10;
        }
        if (masked) hdr += 4;
        if (len > RV_RX_SIZE - 16) { rvFail("[RV] 帧过大，断开"); return; }
        if (s_rxLen < hdr + len) return;
        const uint8_t *payload = s_rx + hdr;
        s_lastTraffic = millis();
        if (opcode == 2) drawJpeg(payload, (size_t)len);
        else if (opcode == 1) {
            JsonDocument doc;
            if (!deserializeJson(doc, payload, (size_t)len)) {
                const char *t = doc["type"] | "";
                if (!strcmp(t, "hello")) Serial.printf("[RV] 服务就绪 %dx%d ready=%d\n",
                        doc["w"] | 0, doc["h"] | 0, doc["ready"] | false ? 1 : 0);
            }
        }
        else if (opcode == 9) sendFrame(10, payload, (size_t)len);
        else if (opcode == 8) { rvFail("[RV] 服务端关闭"); return; }
        consume(hdr + (size_t)len);
        if (s_state == RV_OFF) return;
    }
}

// ---------------- 连接管理 ----------------
static bool ensureBuffers() {
    if (!s_rx) s_rx = (uint8_t *)heap_caps_malloc(RV_RX_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_dec) s_dec = (uint16_t *)heap_caps_malloc(SCR_W * SCR_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_rx && s_dec;
}
static String urlEnc(const char *s) {
    String o;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.') o += (char)*p;
        else { char b[4]; snprintf(b, sizeof(b), "%%%02X", *p); o += b; }
    }
    return o;
}
static void startConnect() {
    s_lastAttempt = millis();
    if (!ensureBuffers()) { Serial.println("[RV] PSRAM 分配失败"); s_backoff = 30000; return; }
    s_rxLen = 0;
    s_tcp.setTimeout(2000);   // 短超时：服务不可达时快速失败，避免阻塞主循环拖死网页
    s_c = &s_tcp;
    Serial.printf("[RV] 连接 %s:%u\n", app.cfg.rvHost, app.cfg.rvPort);
    if (!s_c->connect(app.cfg.rvHost, app.cfg.rvPort)) {
        Serial.println("[RV] TCP 连接失败");
        s_c = nullptr; s_state = RV_OFF; s_failCount++;
        if (s_backoff < 30000) s_backoff *= 2;
        return;
    }
    String req = String("GET /?role=") + urlEnc(app.cfg.rvRole) + " HTTP/1.1\r\nHost: " + app.cfg.rvHost + ":" + String(app.cfg.rvPort) +
                 "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    s_c->print(req);
    s_state = RV_HEADER;
    s_stateSince = millis();
}

// ---------------- 触摸回传 + 左上角长按退出 ----------------
static void touchService() {
    ts.read();
    bool touched = ts.isTouched;
    int x = 0, y = 0;
    if (touched) {
        x = map(ts.points[0].x, 480, 0, 0, SCR_W - 1);
        y = map(ts.points[0].y, 480, 0, 0, SCR_H - 1);
    }
    if (touched && !s_prevTouch) {
        sendTouch('d', x, y);
        s_cornerSince = (x < 70 && y < 70) ? millis() : 0;
        s_lastMove = millis();
    } else if (touched && s_prevTouch) {
        if (s_cornerSince && (x >= 70 || y >= 70)) s_cornerSince = 0;
        if (s_cornerSince && millis() - s_cornerSince > 2500) {
            sendTouch('u', x, y);
            Serial.println("[RV] 左上角长按 → 退回原生界面");
            rvExitToNative(true);
            return;
        }
        if (millis() - s_lastMove > 33 && (x != s_prevX || y != s_prevY)) {
            sendTouch('m', x, y);
            s_lastMove = millis();
        }
    } else if (!touched && s_prevTouch) {
        sendTouch('u', s_prevX, s_prevY);
    }
    s_prevTouch = touched;
    s_prevX = x; s_prevY = y;
}

// ---------------- 对外接口 ----------------
void rvBoot() {
    s_started = true;
    s_lastAttempt = 0;
    s_backoff = 3000;
}
bool rvActive() { return s_state == RV_LIVE && s_shown; }

void rvStartManual() {
    if (!app.cfg.rvHost[0] || !app.cfg.rvPort) {
        Serial.println("[RV] 未配置渲染服务地址");
        return;
    }
    s_manualExit = false;
    s_started = true;
    if (s_state == RV_OFF) { s_backoff = 3000; s_lastAttempt = 0; }
}
void rvExitToNative(bool manual) {
    dropConnection();
    if (manual) s_manualExit = true;
    s_lastAttempt = millis();
}
void rvRestart() {
    dropConnection();
    s_manualExit = false;
    s_backoff = 3000;
    s_lastAttempt = 0;
}
const uint16_t *rvFrameBuf() { return rvActive() ? s_dec : nullptr; }
const char *rvStateStr() {
    return rvActive() ? "live" : (s_state != RV_OFF ? "connect" : "off");
}
const char *rvDebug() {
    snprintf(s_dbg, sizeof(s_dbg),
             "st=%d shown=%d manual=%d fail=%u frames=%u tcp=%d",
             s_state, s_shown ? 1 : 0, s_manualExit ? 1 : 0,
             (unsigned)s_failCount, (unsigned)s_frames,
             (s_c && s_c->connected()) ? 1 : 0);
    return s_dbg;
}

void rvLoop() {
    if (!s_started) return;
    // 配置停用 → 立即退回
    if (!app.cfg.rvEnable && s_state != RV_OFF) { rvExitToNative(false); return; }
    if (s_state == RV_OFF) {
        if (!app.cfg.rvEnable || s_manualExit || !app.wifiUp ||
            WiFi.status() != WL_CONNECTED || !app.cfg.rvHost[0] || !app.cfg.rvPort) return;
        if (s_lastAttempt && millis() - s_lastAttempt < s_backoff) return;
        startConnect();
        return;
    }
    if (s_c && !s_c->connected()) { rvFail("[RV] 连接丢失"); return; }
    pumpRx();
    if (s_state == RV_HEADER) {
        processHeader();
        if (s_state == RV_HEADER && millis() - s_stateSince > 10000) rvFail("[RV] 握手超时");
        return;
    }
    processFrames();
    if (s_state != RV_LIVE) return;
    if (rvActive()) touchService();
    if (s_state != RV_LIVE) return;   // 长按退出可能已断开
    if (millis() - s_lastPing > 20000) { s_lastPing = millis(); sendFrame(9, nullptr, 0); }
    if (millis() - s_lastTraffic > 30000) { rvFail("[RV] 30s 无数据，重连"); return; }
    if (ESP.getFreeHeap() < 20000) { rvFail("[RV] 堆过低，释放重连"); return; }
}