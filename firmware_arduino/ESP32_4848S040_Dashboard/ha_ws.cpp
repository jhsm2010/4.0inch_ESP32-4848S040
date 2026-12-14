#include "ha_ws.h"
#include "app_state.h"
#include "config.h"
#include "ui.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

enum { WS_IDLE = 0, WS_HEADER, WS_AUTH, WS_SUB, WS_LIVE };

static WiFiClientSecure s_ssl;
static WiFiClient       s_tcp;
static Client          *s_c = nullptr;
static uint8_t          s_state = WS_IDLE;
static uint8_t          s_failCount = 0;
static bool             s_started = false;
static bool             s_authed = false;
static uint32_t         s_stateSince = 0, s_lastAttempt = 0;
static uint32_t         s_events = 0, s_textCount = 0;
static uint32_t         s_lastFrameMs = 0, s_lastPingMs = 0;
static uint32_t         s_backoff = 3000;
static int              s_subOk = 0, s_subTotal = 0;
static int              s_callId = 500;
static bool             s_useBackup = false;
static bool             s_authBlocked = false;   // 403/401/令牌无效：退避 60s，避免触发 HA ip_ban
static char             s_dbg[128] = "";

const char *haWsHost() { return (s_useBackup && app.cfg.haHost2[0]) ? app.cfg.haHost2 : app.cfg.haHost; }
uint16_t    haWsPort() { return (s_useBackup && app.cfg.haHost2[0]) ? app.cfg.haPort2 : app.cfg.haPort; }
bool        haWsTls()  { return (s_useBackup && app.cfg.haHost2[0]) ? app.cfg.haTls2 != 0 : app.cfg.haTls != 0; }

static uint8_t          s_rx[16384];
static size_t           s_rxLen = 0;

static void wsFail(const char *why);

// ---------------- 发送（客户端帧必须掩码） ----------------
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
static void sendText(const String &s) { sendFrame(1, (const uint8_t *)s.c_str(), s.length()); }

// ---------------- 实体应用：变化才刷屏 ----------------
static void applyEntity(const char *id, JsonObject st) {
    if (!id || !id[0] || st.isNull()) return;
    const char *state = st["s"] | "";
    if (!state[0]) return;
    const char *unit = "";
    JsonObject at = st["a"];
    if (!at.isNull()) unit = at["unit_of_measurement"] | "";
    int i = haRegFind(id);
    if (i < 0) return;
    HaItem prev = app.ha[i];
    strncpy(app.ha[i].state, state, sizeof(app.ha[i].state) - 1);
    app.ha[i].state[sizeof(app.ha[i].state) - 1] = 0;
    strncpy(app.ha[i].unit, unit, sizeof(app.ha[i].unit) - 1);
    app.ha[i].unit[sizeof(app.ha[i].unit) - 1] = 0;
    app.ha[i].ok = true;
    if (strcmp(prev.state, app.ha[i].state) != 0 || prev.ok != app.ha[i].ok) {
        s_events++;
        app.haPush++;
        uiRefreshHa(i);
    }
}

static void sendSubscriptions() {
    s_subTotal = haRegCount();
    s_subOk = 0;
    for (int i = 0; i < s_subTotal; i++) {
        String m = "{\"id\":" + String(10 + i) + ",\"type\":\"subscribe_entities\",\"entity_ids\":[\"" +
                   haRegEntity(i) + "\"]}";
        sendText(m);
    }
    Serial.printf("[HAWS] 订阅 %d 个实体\n", s_subTotal);
}

void haWsToggle(const char *entity) {
    if (s_state != WS_LIVE) return;
    String m = "{\"id\":" + String(s_callId++) + ",\"type\":\"call_service\",\"domain\":\"switch\","
               "\"service\":\"toggle\",\"target\":{\"entity_id\":\"" + entity + "\"}}";
    sendText(m);
}

void haWsClimate(const char *entity, const char *service, const char *dataJson) {
    const char *dj = (dataJson && dataJson[0]) ? dataJson : "{}";
    if (s_state == WS_LIVE) {
        String m = "{\"id\":" + String(s_callId++) + ",\"type\":\"call_service\",\"domain\":\"climate\","
                   "\"service\":\"" + service + "\",\"service_data\":" + dj +
                   ",\"target\":{\"entity_id\":\"" + entity + "\"}}";
        sendText(m);
        return;
    }
    // WS 未 live：REST 兜底 POST /api/services/climate/<service>
    WiFiClientSecure sc; WiFiClient tc;
    bool ssl = haWsTls(); if (ssl) sc.setInsecure();
    HTTPClient http;
    String url = String(ssl ? "https://" : "http://") + haWsHost() + ":" + haWsPort() + "/api/services/climate/" + service;
    if (!(ssl ? http.begin(sc, url) : http.begin(tc, url))) return;
    http.setTimeout(8000);
    http.addHeader("Authorization", String("Bearer ") + app.cfg.haToken);
    http.addHeader("Content-Type", "application/json");
    String body = "{\"entity_id\":\"" + String(entity) + "\"";
    if (dj[0] == '{' && dj[1] && dj[1] != '}') body += "," + String(dj + 1); else body += "}";
    http.POST(body);
    http.end();
}

// ---------------- 文本消息处理 ----------------
static void handleText(const uint8_t *p, size_t len) {
    s_textCount++;
    JsonDocument doc;
    if (deserializeJson(doc, p, len)) return;
    const char *type = doc["type"] | "";
    if (!strcmp(type, "auth_required")) {
        sendText(String("{\"type\":\"auth\",\"access_token\":\"") + app.cfg.haToken + "\"}");
    } else if (!strcmp(type, "auth_ok")) {
        s_authed = true;
        s_state = WS_SUB;
        sendSubscriptions();
    } else if (!strcmp(type, "auth_invalid")) {
        s_authBlocked = true;
        s_backoff = 60000;
        wsFail("[HAWS] 令牌无效");
    } else if (!strcmp(type, "result")) {
        if (doc["success"] | false) {
            int id = doc["id"] | 0;
            if (id >= 10 && id < 10 + HA_ENTITY_COUNT) {
                s_subOk++;
                if (s_subTotal > 0 && s_subOk >= s_subTotal) {
                    s_state = WS_LIVE;
                    s_failCount = 0;
                    s_useBackup = false;
                    s_authBlocked = false;
                    s_backoff = 3000;
                    s_lastFrameMs = millis();
                    s_lastPingMs = millis();
                    Serial.println("[HAWS] 实时推送已建立");
                }
            }
        }
    } else if (!strcmp(type, "event")) {
        JsonObject ev = doc["event"];
        if (ev.isNull()) return;
        JsonObject a = ev["a"];
        if (!a.isNull()) for (JsonPair kv : a) applyEntity(kv.key().c_str(), kv.value().as<JsonObject>());
        JsonObject c = ev["c"];
        if (!c.isNull()) for (JsonPair kv : c) {
            JsonObject plus = kv.value()["+"];
            if (!plus.isNull()) applyEntity(kv.key().c_str(), plus);
        }
        JsonArray r = ev["r"];
        if (!r.isNull()) for (JsonVariant v : r) {
            const char *id = v | "";
            for (int i = 0; i < HA_ENTITY_COUNT; i++)
                if (!strcmp(HA_ENTITY_LIST[i].entity, id)) {
                    app.ha[i].ok = false;
                    strcpy(app.ha[i].state, "--");
                    uiRefreshHa(i);
                }
        }
    }
}

// ---------------- 接收缓冲与组帧 ----------------
static void pumpRx() {
    if (!s_c) return;
    while (s_c->available() && s_rxLen < sizeof(s_rx)) s_rx[s_rxLen++] = (uint8_t)s_c->read();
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
            if (!ok) {
                char line[64] = {0};
                size_t n = 0;
                while (n < s_rxLen && n < 63 && s_rx[n] != '\r') { line[n] = (char)s_rx[n]; n++; }
                Serial.printf("[HAWS] 握手响应: %s\n", line);
                if (strstr(line, " 403") || strstr(line, " 401")) {
                    s_authBlocked = true;
                    s_backoff = 60000;
                    Serial.println("[HAWS] 服务器拒绝(403/401)：检查 HA 地址/令牌/ip_ban，60s 后重试");
                }
            }
            consume(i + 4);
            if (ok) { s_state = WS_AUTH; s_stateSince = millis(); Serial.println("[HAWS] 握手 101"); }
            else wsFail("[HAWS] 非 101，断开");
            return;
        }
    }
}
static void processFrames() {
    uint8_t budget = 8;
    while (s_rxLen >= 2 && budget--) {
        uint8_t b0 = s_rx[0], b1 = s_rx[1];
        uint8_t opcode = b0 & 0x0F;
        bool masked = b1 & 0x80;
        uint64_t len = b1 & 0x7F;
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
        if (len > 16000) { wsFail("[HAWS] 帧过大，断开"); s_rxLen = 0; return; }
        if (s_rxLen < hdr + len) return;
        const uint8_t *payload = s_rx + hdr;
        if (opcode == 1) handleText(payload, (size_t)len);
        else if (opcode == 9) sendFrame(10, payload, (size_t)len);
        else if (opcode == 8) { wsFail("[HAWS] 服务端关闭"); s_rxLen = 0; return; }
        consume(hdr + (size_t)len);
        s_lastFrameMs = millis();
        if (s_state == WS_IDLE) return;
    }
}

// ---------------- 连接管理 ----------------
static void startConnect() {
    const char *host = haWsHost();
    uint16_t port = haWsPort();
    bool ssl = haWsTls();
    if (!host[0] || !port) { s_lastAttempt = millis(); return; }
    s_rxLen = 0; s_authed = false; s_subOk = 0; s_subTotal = 0;
    if (ssl) { s_ssl.setInsecure(); s_ssl.setTimeout(4000); s_c = &s_ssl; }
    else     { s_tcp.setTimeout(4000); s_c = &s_tcp; }
    Serial.printf("[HAWS] 连接 %s:%u (%s)\n", host, port, ssl ? "TLS" : "TCP");
    if (!s_c->connect(host, port)) {
        Serial.println("[HAWS] TCP 连接失败");
        s_c = nullptr; s_state = WS_IDLE; s_failCount++; s_lastAttempt = millis();
        return;
    }
    String req = String("GET /api/websocket HTTP/1.1\r\nHost: ") + host + ":" + String(port) +
                 "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    s_c->print(req);
    s_state = WS_HEADER;
    s_stateSince = millis();
    s_lastAttempt = millis();
}

static void dropConnection() {
    if (s_c) s_c->stop();
    s_c = nullptr;
    s_state = WS_IDLE;
    s_authed = false;
    s_rxLen = 0;
}

static void wsFail(const char *why) {
    Serial.println(why);
    dropConnection();
    s_failCount++;
    // 主地址连续失败 → 与备用地址轮换（T5 备用端点策略）
    if (app.cfg.haHost2[0] && (s_failCount % 2 == 0)) {
        s_useBackup = !s_useBackup;
        Serial.printf("[HAWS] 切换端点 → %s:%u\n", haWsHost(), haWsPort());
    }
    s_lastAttempt = millis();
    if (s_backoff < 30000) s_backoff *= 2;
}

void haWsRestart() {
    dropConnection();
    s_failCount = 0;
    s_useBackup = false;
    s_authBlocked = false;
    s_lastAttempt = 0;
    s_backoff = 3000;
    s_started = true;
}
void haWsClose() {   // 主动断开并释放 TLS 缓冲（供实体异步拉取腾出内部堆）；主循环随后自动重连
    dropConnection();
    s_lastAttempt = millis();
}
bool haWsLive() { return s_state == WS_LIVE; }
bool haWsAuthBlocked() { return s_authBlocked; }
uint32_t haWsEvents() { return s_events; }

const char *haWsDebug() {
    snprintf(s_dbg, sizeof(s_dbg), "st=%d au=%d sub=%d/%d fail=%d tcp=%d txt=%u",
             s_state, s_authed ? 1 : 0, s_subOk, s_subTotal, s_failCount,
             (s_c && s_c->connected()) ? 1 : 0, (unsigned)s_textCount);
    return s_dbg;
}

void haWsLoop() {
    if (!s_started || !app.wifiUp || !app.cfg.haToken[0] || WiFi.status() != WL_CONNECTED) return;
    if (s_state == WS_IDLE) {
        if (s_lastAttempt && millis() - s_lastAttempt < s_backoff) return;
        startConnect();
        if (s_state == WS_IDLE && s_backoff < 30000) s_backoff *= 2;
        return;
    }
    if (s_c && !s_c->connected()) { wsFail("[HAWS] 连接丢失"); return; }
    pumpRx();
    if (s_state == WS_HEADER) processHeader();
    if (s_state >= WS_AUTH) processFrames();
    if (s_state != WS_LIVE) {
        if (millis() - s_stateSince > 15000) wsFail("[HAWS] 握手/订阅超时");
        return;
    }
    if (millis() - s_lastPingMs > 30000) { s_lastPingMs = millis(); sendFrame(9, nullptr, 0); }
    if (millis() - s_lastFrameMs > 90000) { wsFail("[HAWS] 90s 无数据，重连"); return; }
    if (ESP.getFreeHeap() < 25000) { wsFail("[HAWS] 堆过低，释放重连"); return; }
}