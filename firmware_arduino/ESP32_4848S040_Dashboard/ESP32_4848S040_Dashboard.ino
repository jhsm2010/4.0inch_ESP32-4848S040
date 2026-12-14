// ESP32_4848S040_Dashboard.ino — 4.0寸 480x480 触摸中控（Arduino 路线）
// 显示/触摸/LVGL 范式：厂家 Demo；HA 实体/网页配置/OTA 框架：T5_Dashboard
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Arduino_GFX_Library.h>
#include <Touch_GT911.h>
#include <lvgl.h>
#include <esp_heap_caps.h>
#include <time.h>

#include "config.h"
#include "secrets.h"
#include "app_state.h"
#include "ui.h"
#include "ha_ws.h"
#include "web_cfg.h"
#include "weather.h"
#include "remote_view.h"

// ---------------- 显示（厂家 Demo 验证参数） ----------------
Arduino_ESP32RGBPanel *bus = new Arduino_ESP32RGBPanel(
    39 /* CS */, 48 /* SCK */, 47 /* SDA */,
    18 /* DE */, 17 /* VSYNC */, 16 /* HSYNC */, 21 /* PCLK */,
    11, 12, 13, 14, 0,            // R0..R4
    8, 20, 3, 46, 9, 10,          // G0..G5
    4, 5, 6, 7, 15);              // B0..B4
Arduino_GFX *gfx = new Arduino_ST7701_RGBPanel(
    bus, GFX_NOT_DEFINED /* RST */, 0 /* rotation */,
    true /* IPS */, 480, 480,
    st7701_type1_init_operations, sizeof(st7701_type1_init_operations), true /* BGR */,
    10, 8, 50,   // hsync front/pulse/back
    10, 8, 20);  // vsync front/pulse/back

Touch_GT911 ts = Touch_GT911(TOUCH_SDA, TOUCH_SCL, -1, -1, SCR_W, SCR_H);

static const uint8_t RELAY_PIN[3] = { PIN_RELAY1, PIN_RELAY2, PIN_RELAY3 };
static uint32_t s_lastWx = 0, s_lastHa = 0, s_lastNet = 0, s_lastWifiTry = 0;
static int      s_lastMin = -1;
static char     s_hhmm[8] = "--:--", s_date[32] = "日期待同步";

// ---------------- HA REST（兜底与控制） ----------------
static bool haRestGet(int idx) {
    if (!app.cfg.haHost[0] || !app.cfg.haToken[0]) return false;
    if (idx < 0 || idx >= haRegCount()) return false;
    WiFiClientSecure sc; WiFiClient tc;
    bool ssl = haWsTls();
    HTTPClient http;
    String url = String(ssl ? "https://" : "http://") + haWsHost() + ":" + haWsPort() +
                 "/api/states/" + haRegEntity(idx);
    bool begun = ssl ? (sc.setInsecure(), http.begin(sc, url)) : http.begin(tc, url);
    if (!begun) return false;
    http.setTimeout(5000);
    http.addHeader("Authorization", String("Bearer ") + app.cfg.haToken);
    int rc = http.GET();
    bool ok = false;
    if (rc == 200) {
        JsonDocument doc;
        if (!deserializeJson(doc, http.getString())) {
            const char *st = doc["state"] | "";
            const char *un = doc["attributes"]["unit_of_measurement"] | "";
            if (strcmp(app.ha[idx].state, st) != 0 || !app.ha[idx].ok) {
                strncpy(app.ha[idx].state, st, sizeof(app.ha[idx].state) - 1);
                strncpy(app.ha[idx].unit, un, sizeof(app.ha[idx].unit) - 1);
                app.ha[idx].ok = true;
                uiRefreshHa(idx);
            }
            ok = true;
        }
    }
    http.end();
    return ok;
}

static void haRestService(const char *service, const char *entity) {
    if (!app.cfg.haHost[0] || !app.cfg.haToken[0]) return;
    WiFiClientSecure sc; WiFiClient tc;
    bool ssl = haWsTls();
    HTTPClient http;
    String url = String(ssl ? "https://" : "http://") + haWsHost() + ":" + haWsPort() +
                 "/api/services/" + String(entity).substring(0, String(entity).indexOf('.')) + "/" + service;
    bool begun = ssl ? (sc.setInsecure(), http.begin(sc, url)) : http.begin(tc, url);
    if (!begun) return;
    http.setTimeout(5000);
    http.addHeader("Authorization", String("Bearer ") + app.cfg.haToken);
    http.addHeader("Content-Type", "application/json");
    http.POST(String("{\"entity_id\":\"") + entity + "\"}");
    http.end();
}

// ---------------- UI 回调 ----------------
static void cbHaToggle(const char *entity) {
    int idx = haRegFind(entity);
    if (idx < 0) return;
    if (haWsLive()) {
        haWsToggle(entity);
    } else {
        if (!haWsAuthBlocked()) haRestService("toggle", entity);
        // 离线兜底：本地先翻转，下一轮 REST 校正
        bool on = strcmp(app.ha[idx].state, "on") == 0;
        strcpy(app.ha[idx].state, on ? "off" : "on");
        app.ha[idx].ok = true;
        uiRefreshHa(idx);
    }
}
static void cbRelay(int i) {
    app.relay[i] = !app.relay[i];
    digitalWrite(RELAY_PIN[i], app.relay[i] ? HIGH : LOW);
    uiSetRelay(i, app.relay[i]);
}
static void cbAllOff() {
    for (int i = 0; i < 3; i++) { app.relay[i] = false; digitalWrite(RELAY_PIN[i], LOW); uiSetRelay(i, false); }
    for (int i = 0; i < haRegCount(); i++) {
        const char *e = haRegEntity(i);
        if (strncmp(e, "switch.", 7) && strncmp(e, "light.", 6)) continue;
        if (strcmp(app.ha[i].state, "on") == 0) {
            if (haWsLive()) haWsToggle(e);
            else if (!haWsAuthBlocked()) haRestService("turn_off", e);
            strcpy(app.ha[i].state, "off");
            uiRefreshHa(i);
        }
    }
}
static void cbReboot() { delay(200); ESP.restart(); }
static void cbBrightness(int pct) { ledcWrite(0, map(pct, 0, 100, 0, 255)); }

// ---------------- WiFi ----------------
static void wifiConnect() {
    WiFi.mode(WIFI_AP_STA);
    WiFi.setSleep(false);
    if (app.cfg.useStatic) {
        IPAddress ip, mask, gw, dns;
        ip.fromString(app.cfg.ip); mask.fromString(app.cfg.mask);
        gw.fromString(app.cfg.gw); dns.fromString(app.cfg.dns);
        WiFi.config(ip, gw, mask, dns);
    } else WiFi.config(INADDR_NONE, INADDR_NONE, INADDR_NONE);
    WiFi.begin(app.cfg.ssid, app.cfg.pass);
    Serial.printf("[WiFi] 连接 %s ...\n", app.cfg.ssid);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 12000) { delay(200); lv_tick_inc(200); if (!rvActive()) lv_timer_handler(); }
    if (WiFi.status() == WL_CONNECTED) {
        app.wifiUp = true;
        strncpy(app.ip, WiFi.localIP().toString().c_str(), sizeof(app.ip) - 1);
        Serial.printf("[WiFi] 已连接 IP=%s\n", app.ip);
        configTzTime(TZ_INFO, NTP_SERVER1, NTP_SERVER2, NTP_SERVER3);
    } else {
        app.wifiUp = false;
        WiFi.softAP(AP_SSID, AP_PASS);
        app.apMode = true;
        strncpy(app.ip, WiFi.softAPIP().toString().c_str(), sizeof(app.ip) - 1);
        Serial.printf("[WiFi] 失败 → 配网热点 %s / %s，网页 http://%s\n", AP_SSID, AP_PASS, app.ip);
    }
    s_lastWifiTry = millis();
    uiSetNet(app.wifiUp, WiFi.RSSI(), haWsLive());
    uiSetStatus(app.wifiUp ? app.cfg.ssid : "配网热点 " AP_SSID, app.ip, haWsLive());
}

// ---------------- setup / loop ----------------
void setup() {
    Serial.begin(115200);
    Serial.printf("\n[BOOT] %s v%s\n", DEVICE_NAME, FW_VERSION);
    randomSeed(esp_random());

    for (int i = 0; i < 3; i++) { pinMode(RELAY_PIN[i], OUTPUT); digitalWrite(RELAY_PIN[i], LOW); }
    ledcSetup(0, 600, 8);
    ledcAttachPin(PIN_BL, 0);
    ledcWrite(0, 204);   // 80%

    gfx->begin(11000000);
    gfx->fillScreen(BLACK);
    ts.begin();
    ts.setRotation(ROTATION_NORMAL);
    Wire.setTimeOut(10);   // I2C 异常时快速失败，避免触摸读阻塞拖死界面

    cfgLoad();
    haRegRebuild();
    uiSetCallbacks(cbHaToggle, cbRelay, cbAllOff, cbReboot, cbBrightness);
    uiInit();
    wifiConnect();
    webCfgBegin();
    haWsRestart();
    rvBoot();   // 远程 WebView：启用时开机直连渲染服务，首帧到达即全屏接管
    Serial.printf("[BOOT] 就绪，空闲堆 %u，PSRAM %u\n", ESP.getFreeHeap(), ESP.getFreePsram());
}

void loop() {
    static uint32_t s_lastTick = 0;
    uint32_t t0 = millis();
    lv_tick_inc(t0 - s_lastTick);
    s_lastTick = t0;
    if (!rvActive() && !webCfgEntBusy()) lv_timer_handler();   // 远程接管/实体拉取时暂停 LVGL（低内部堆时避免新分配 OOM）
    webCfgLoop();
    if (!rvActive() && !webCfgEntBusy()) haWsLoop();   // 远程模式/实体拉取时跳过原生 HA WS（避免并发 TLS 争用）
    if (!webCfgEntBusy()) rvLoop();   // 实体拉取期暂停远程视图解码，把 CPU 让给拉取任务

    uint32_t now = millis();

    // WiFi 掉线重连 / AP 模式下后台重试
    if (WiFi.status() != WL_CONNECTED && now - s_lastWifiTry > 30000) {
        wifiConnect();
    }
    if (webCfgWifiRestart()) wifiConnect();

    // 时钟（分钟级）
    struct tm t;
    if (getLocalTime(&t, 0)) {
        app.timeValid = true;
        if (t.tm_min != s_lastMin) {
            s_lastMin = t.tm_min;
            static const char *WD[7] = { "周日", "周一", "周二", "周三", "周四", "周五", "周六" };
            snprintf(s_hhmm, sizeof(s_hhmm), "%02d:%02d", t.tm_hour, t.tm_min);
            snprintf(s_date, sizeof(s_date), "%d月%d日 %s", t.tm_mon + 1, t.tm_mday, WD[t.tm_wday]);
            uiTickTime(s_hhmm, s_date);
        }
    }

    // 天气：远程画面接管时跳过（原生界面隐藏无需刷新）；失败后 30s 再试，避免频繁 TLS 阻塞主循环
    if (!rvActive() && !webCfgEntBusy() && app.wifiUp && (!app.wx.valid || now - s_lastWx > WEATHER_INTERVAL_MS) &&
        now - s_lastWx > (app.wx.valid ? 5000UL : 30000UL)) {
        s_lastWx = now;
        if (ESP.getFreeHeap() > 25000) weatherFetch();
        else Serial.println("[WX] 堆不足，跳过本轮");
    }

    // HA：WS 掉线时 REST 轮询兜底；在线时低频校正（远程画面接管时跳过 REST）
    uint32_t haIv = haWsLive() ? HA_RESYNC_MS : HA_FALLBACK_MS;
    if (!rvActive() && !webCfgEntBusy() && app.wifiUp && now - s_lastHa > haIv && app.cfg.haToken[0]) {
        s_lastHa = now;
        if (!haWsLive() && !haWsAuthBlocked()) {
            for (int i = 0; i < haRegCount(); i++) { haRestGet(i); if (!rvActive()) lv_timer_handler(); }
        } else if (haWsLive()) {
            for (int i = 0; i < haRegCount(); i++) {
                const char *e = haRegEntity(i);
                if (!strncmp(e, "switch.", 7) || !strncmp(e, "light.", 6)) haRestGet(i);
            }
        }
    }

    // 堆健康：周期打印；极低时主动重启恢复，优于死机
    static uint32_t s_lastHeap = 0;
    if (now - s_lastHeap > 30000) {
        s_lastHeap = now;
        uint32_t fh = ESP.getFreeHeap();
        Serial.printf("[HEAP] free=%u min=%u\n", fh, ESP.getMinFreeHeap());
        if (fh < 12000 && !webCfgEntBusy()) { Serial.println("[HEAP] 过低，主动重启恢复"); delay(50); ESP.restart(); }  // 实体拉取期低堆属正常，不自愈
    }

    // 顶栏网络状态
    if (now - s_lastNet > NET_INTERVAL_MS) {
        s_lastNet = now;
        bool up = WiFi.status() == WL_CONNECTED;
        if (up != app.wifiUp) {
            app.wifiUp = up;
            if (up) {
                strncpy(app.ip, WiFi.localIP().toString().c_str(), sizeof(app.ip) - 1);
                configTzTime(TZ_INFO, NTP_SERVER1, NTP_SERVER2, NTP_SERVER3);
                haWsRestart();
            }
        }
        uiSetNet(up, up ? WiFi.RSSI() : 0, haWsLive());
        uiSetStatus(up ? app.cfg.ssid : "配网热点 " AP_SSID, app.ip, haWsLive());
    }

    if (webCfgRebootPending()) { delay(100); ESP.restart(); }
    delay(2);
}