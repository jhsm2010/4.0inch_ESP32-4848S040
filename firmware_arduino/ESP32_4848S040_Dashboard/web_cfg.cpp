// 网页配置 + 页面设计 + 网页 OTA（全量移植 T5_Dashboard 网页框架）
#include "web_cfg.h"
#include "app_state.h"
#include "config.h"
#include "secrets.h"
#include "ha_ws.h"
#include "ui.h"
#include "remote_view.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <lvgl.h>
#include <Preferences.h>
#include <SPIFFS.h>
#include <Update.h>
#include <ArduinoJson.h>
#include <esp_system.h>
#include <esp_heap_caps.h>

AppState app;

static WebServer  s_srv(80);
static char       s_sess[33] = "";
static uint32_t   s_rebootAt = 0;
static bool       s_needWifiRestart = false;

// ---------------------------------------------------------------------------
// 默认前端设计
// ---------------------------------------------------------------------------
// 动态分配页面数组（无固定上限）；calloc 零初始化（role 空、槽位清零）
static void uiPagesAlloc(uint16_t n) {
    UiCfg &u = app.ui;
    if (u.page) { free(u.page); u.page = nullptr; }
    u.pageCap = n;
    u.page = n ? (PageCfg *)calloc(n, sizeof(PageCfg)) : nullptr;
}

void uiCfgDefault() {
    UiCfg &u = app.ui;
    u.colBg = COL_BG; u.colCard = COL_CARD; u.colLine = COL_LINE;
    u.colTxt = COL_TXT; u.colSub = COL_SUB; u.colAcc = COL_ACC;
    uiPagesAlloc(5);
    u.pageCount = 5;
    PageCfg &p0 = u.page[0];
    p0.kind = 0; p0.visible = true; p0.order = 0; strcpy(p0.name, "主页");
    PageCfg &p1 = u.page[1];
    p1.kind = 1; p1.visible = true; p1.order = 1; strcpy(p1.name, "环境");
    const char *envE[5] = {
        HA_ENTITY_LIST[HA_IDX_TEMP].entity, HA_ENTITY_LIST[HA_IDX_HUMI].entity,
        HA_ENTITY_LIST[HA_IDX_PM25].entity, HA_ENTITY_LIST[HA_IDX_ILLUM].entity,
        HA_ENTITY_LIST[HA_IDX_UPS].entity };
    const char *envL[5] = { "客厅温度", "客厅湿度", "PM2.5", "网关光照", "UPS 电量" };
    for (int j = 0; j < 5; j++) { p1.slot[j].type = 1; strcpy(p1.slot[j].entity, envE[j]); strcpy(p1.slot[j].label, envL[j]); p1.slot[j].target = -1; }
    PageCfg &p2 = u.page[2];
    p2.kind = 1; p2.visible = true; p2.order = 2; strcpy(p2.name, "控制");
    p2.slot[0] = SlotCfg{ 2, "客厅顶灯", "switch.example_living_light", -1, 0 };
    p2.slot[1] = SlotCfg{ 2, "主卧顶灯", "switch.example_bedroom_light", -1, 0 };
    p2.slot[2] = SlotCfg{ 4, "继电器 1", "", -1, 0 };
    p2.slot[3] = SlotCfg{ 4, "继电器 2", "", -1, 1 };
    p2.slot[4] = SlotCfg{ 4, "继电器 3", "", -1, 2 };
    p2.slot[5] = SlotCfg{ 5, "全部关闭", "", -1, 0 };
    PageCfg &p3 = u.page[3];
    p3.kind = 1; p3.visible = true; p3.order = 3; strcpy(p3.name, "能源");
    p3.slot[0] = SlotCfg{ 1, "打印机功率", "sensor.example_plug_power", -1, 0 };
    p3.slot[1] = SlotCfg{ 1, "今日用电", "sensor.example_plug_energy_today", -1, 0 };
    p3.slot[2] = SlotCfg{ 1, "UPS 电量", "sensor.ups_battery_charge", -1, 0 };
    PageCfg &p4 = u.page[4];
    p4.kind = 2; p4.visible = true; p4.order = 4; strcpy(p4.name, "设置");
}

void uiCfgSave() {
    JsonDocument d;
    JsonArray ps = d["pages"].to<JsonArray>();
    for (int i = 0; i < app.ui.pageCount; i++) {
        const PageCfg &p = app.ui.page[i];
        JsonObject o = ps.add<JsonObject>();
        o["kind"] = p.kind; o["vis"] = p.visible ? 1 : 0; o["ord"] = p.order; o["name"] = p.name; o["role"] = p.role;
        o["grid"] = p.grid;
        JsonArray ss = o["slots"].to<JsonArray>();
        for (int j = 0; j < UI_MAX_SLOTS; j++) {
            const SlotCfg &s = p.slot[j];
            JsonObject so = ss.add<JsonObject>();
            so["t"] = s.type; so["l"] = s.label; so["e"] = s.entity; so["g"] = s.target; so["r"] = s.relay;
            so["ic"] = s.icon; so["gn"] = s.gmin; so["gx"] = s.gmax;
        }
    }
    char hex[8];
    JsonObject c = d["col"].to<JsonObject>();
    snprintf(hex, sizeof(hex), "%06X", (unsigned)app.ui.colBg);   c["bg"] = hex;
    snprintf(hex, sizeof(hex), "%06X", (unsigned)app.ui.colCard); c["card"] = hex;
    snprintf(hex, sizeof(hex), "%06X", (unsigned)app.ui.colLine); c["line"] = hex;
    snprintf(hex, sizeof(hex), "%06X", (unsigned)app.ui.colTxt);  c["txt"] = hex;
    snprintf(hex, sizeof(hex), "%06X", (unsigned)app.ui.colSub);  c["sub"] = hex;
    snprintf(hex, sizeof(hex), "%06X", (unsigned)app.ui.colAcc);  c["acc"] = hex;
    bool mok = SPIFFS.begin(true);
    if (!mok) { Serial.println("[UIFS] save: SPIFFS begin 失败"); return; }
    File f = SPIFFS.open("/design.json", "w");
    if (!f) { Serial.println("[UIFS] save: 打开文件失败"); return; }
    size_t wr = serializeJson(d, f);
    f.close();
    Serial.printf("[UIFS] save: 写入 %u 字节, %u 页\n", (unsigned)wr, app.ui.pageCount);
}

static void uiParsePages(JsonArray ps) {
    UiCfg &u = app.ui;
    uint16_t n = ps.size();
    uiPagesAlloc(n);
    u.pageCount = n;
    uint16_t i = 0;
    for (JsonObject o : ps) {
        PageCfg &pg = u.page[i++];
        pg.kind = o["kind"] | 1;
        pg.visible = (o["vis"] | 1) != 0;
        pg.order = o["ord"] | 0;
        pg.grid = o["grid"] | 6;
        if (pg.grid != 1 && pg.grid != 2 && pg.grid != 4 && pg.grid != 6 && pg.grid != 9) pg.grid = 6;
        strncpy(pg.name, o["name"] | "页面", sizeof(pg.name) - 1);
        strncpy(pg.role, o["role"] | "", sizeof(pg.role) - 1);
        JsonArray ss = o["slots"];
        int j = 0;
        for (JsonObject so : ss) {
            if (j >= UI_MAX_SLOTS) break;
            SlotCfg &s = pg.slot[j++];
            s.type = so["t"] | 0;
            strncpy(s.label, so["l"] | "", sizeof(s.label) - 1);
            JsonVariant ev = so["e"];
            if (ev.is<int>()) {   // 旧版存的是下标 → 迁移为 entity_id
                int idx = ev.as<int>();
                strncpy(s.entity, (idx >= 0 && idx < HA_ENTITY_COUNT) ? HA_ENTITY_LIST[idx].entity : "", sizeof(s.entity) - 1);
            } else {
                strncpy(s.entity, ev | "", sizeof(s.entity) - 1);
            }
            s.target = so["g"] | -1;
            s.relay = so["r"] | 0;
            s.icon = so["ic"] | 0;
            s.gmin = so["gn"] | 0;
            s.gmax = so["gx"] | 100;
        }
    }
}
static void uiParseColors(JsonObject c) {
    if (c.isNull()) return;
    UiCfg &u = app.ui;
    auto hx = [&](const char *k, uint32_t def) -> uint32_t {
        const char *s = c[k] | "";
        return s[0] ? strtoul(s, nullptr, 16) : def;
    };
    u.colBg = hx("bg", COL_BG); u.colCard = hx("card", COL_CARD); u.colLine = hx("line", COL_LINE);
    u.colTxt = hx("txt", COL_TXT); u.colSub = hx("sub", COL_SUB); u.colAcc = hx("acc", COL_ACC);
}

void uiCfgLoad() {
    uiCfgDefault();
    bool mok = SPIFFS.begin(true);
    Serial.printf("[UIFS] load: begin=%d exists=%d\n", mok, SPIFFS.exists("/design.json"));
    if (!mok) return;
    String js;
    bool fromNvs = false;
    if (SPIFFS.exists("/design.json")) {
        File f = SPIFFS.open("/design.json", "r");
        js = f.readString(); f.close();
    } else {
        Preferences p; p.begin("dash40", true); js = p.getString("design", ""); p.end();
        fromNvs = true;
    }
    Serial.printf("[UIFS] load: js=%u 字节 fromNvs=%d\n", (unsigned)js.length(), fromNvs);
    if (!js.length()) return;
    JsonDocument d;
    if (deserializeJson(d, js)) { Serial.println("[UIFS] load: JSON 解析失败"); return; }
    JsonArray ps = d["pages"];
    if (ps.isNull()) return;
    uiParsePages(ps);
    uiParseColors(d["col"]);
    Serial.printf("[UIFS] load: 载入 %u 页\n", app.ui.pageCount);
    if (fromNvs) uiCfgSave();   // 旧 NVS 设计一次性迁移到 SPIFFS
}

// ---------------------------------------------------------------------------
// NVS 运行配置
// ---------------------------------------------------------------------------
void cfgLoad() {
    RuntimeCfg &c = app.cfg;
    memset(&c, 0, sizeof(c));
    strncpy(c.ssid, SECRET_WIFI_SSID, sizeof(c.ssid) - 1);
    strncpy(c.pass, SECRET_WIFI_PASS, sizeof(c.pass) - 1);
    strncpy(c.haHost, SECRET_HA_HOST, sizeof(c.haHost) - 1);
    c.haPort = SECRET_HA_PORT;
    c.haTls = SECRET_HA_TLS;
    strncpy(c.haToken, SECRET_HA_TOKEN, sizeof(c.haToken) - 1);
    c.haPort2 = 8123;
    strcpy(c.ip, "192.168.1.50");
    strcpy(c.mask, "255.255.255.0");
    strcpy(c.gw, "192.168.1.1");
    strcpy(c.dns, "192.168.1.1");
    strcpy(c.webPass, WEB_CFG_PASS_DEFAULT);
    strcpy(c.wxCity, WEATHER_CITY);
    strcpy(c.wxLat, WEATHER_LAT);
    strcpy(c.wxLon, WEATHER_LON);
    c.rvEnable = RV_ENABLE_DEFAULT;
    strncpy(c.rvHost, RV_HOST_DEFAULT, sizeof(c.rvHost) - 1);
    c.rvPort = RV_PORT_DEFAULT;

    Preferences p;
    p.begin("dash40", true);
    String v;
    v = p.getString("ssid", c.ssid);        strncpy(c.ssid, v.c_str(), sizeof(c.ssid) - 1);
    v = p.getString("pass", c.pass);        strncpy(c.pass, v.c_str(), sizeof(c.pass) - 1);
    v = p.getString("hahost", c.haHost);    strncpy(c.haHost, v.c_str(), sizeof(c.haHost) - 1);
    c.haPort = p.getUShort("haport", c.haPort);
    c.haTls = p.getUChar("hatls", c.haTls);
    v = p.getString("hatoken", c.haToken);  strncpy(c.haToken, v.c_str(), sizeof(c.haToken) - 1);
    v = p.getString("hahost2", c.haHost2);  strncpy(c.haHost2, v.c_str(), sizeof(c.haHost2) - 1);
    c.haPort2 = p.getUShort("haport2", c.haPort2);
    c.haTls2 = p.getUChar("hatls2", c.haTls2);
    c.useStatic = p.getBool("static", false);
    v = p.getString("ip", c.ip);    strncpy(c.ip, v.c_str(), sizeof(c.ip) - 1);
    v = p.getString("mask", c.mask);strncpy(c.mask, v.c_str(), sizeof(c.mask) - 1);
    v = p.getString("gw", c.gw);    strncpy(c.gw, v.c_str(), sizeof(c.gw) - 1);
    v = p.getString("dns", c.dns);  strncpy(c.dns, v.c_str(), sizeof(c.dns) - 1);
    v = p.getString("webpass", c.webPass); strncpy(c.webPass, v.c_str(), sizeof(c.webPass) - 1);
    v = p.getString("wxcity", c.wxCity); strncpy(c.wxCity, v.c_str(), sizeof(c.wxCity) - 1);
    v = p.getString("wxlat", c.wxLat); strncpy(c.wxLat, v.c_str(), sizeof(c.wxLat) - 1);
    v = p.getString("wxlon", c.wxLon); strncpy(c.wxLon, v.c_str(), sizeof(c.wxLon) - 1);
    c.rvEnable = p.getUChar("rven", c.rvEnable);
    v = p.getString("rvhost", c.rvHost); strncpy(c.rvHost, v.c_str(), sizeof(c.rvHost) - 1);
    c.rvPort = p.getUShort("rvport", c.rvPort);
    v = p.getString("devrole", c.deviceRole); strncpy(c.deviceRole, v.c_str(), sizeof(c.deviceRole) - 1);
    v = p.getString("rvrole", c.rvRole); strncpy(c.rvRole, v.c_str(), sizeof(c.rvRole) - 1);
    p.end();
    uiCfgLoad();
}

void cfgSave() {
    RuntimeCfg &c = app.cfg;
    Preferences p;
    p.begin("dash40", false);
    p.putString("ssid", c.ssid);
    p.putString("pass", c.pass);
    p.putString("hahost", c.haHost);
    p.putUShort("haport", c.haPort);
    p.putUChar("hatls", c.haTls);
    p.putString("hatoken", c.haToken);
    p.putString("hahost2", c.haHost2);
    p.putUShort("haport2", c.haPort2);
    p.putUChar("hatls2", c.haTls2);
    p.putBool("static", c.useStatic);
    p.putString("ip", c.ip);
    p.putString("mask", c.mask);
    p.putString("gw", c.gw);
    p.putString("dns", c.dns);
    p.putString("webpass", c.webPass);
    p.putString("wxcity", c.wxCity);
    p.putString("wxlat", c.wxLat);
    p.putString("wxlon", c.wxLon);
    p.putUChar("rven", c.rvEnable);
    p.putString("rvhost", c.rvHost);
    p.putUShort("rvport", c.rvPort);
    p.putString("devrole", c.deviceRole);
    p.putString("rvrole", c.rvRole);
    p.end();
}

bool webCfgRebootPending() { return s_rebootAt && millis() >= s_rebootAt; }
bool webCfgWifiRestart() {
    bool r = s_needWifiRestart;
    s_needWifiRestart = false;
    return r;
}

// ---------------- 会话 ----------------
static void newSession() {
    const char *hex = "0123456789abcdef";
    for (int i = 0; i < 32; i++) s_sess[i] = hex[random(16)];
    s_sess[32] = 0;
}
static bool authed() {
    if (!s_srv.hasHeader("Cookie")) return false;
    String ck = s_srv.header("Cookie");
    return ck.indexOf(String("d40web=") + s_sess) >= 0;
}
static void sendRedirect(const char *to) {
    s_srv.sendHeader("Location", to);
    s_srv.send(303);
}
static bool guard() {
    if (authed()) return true;
    sendRedirect("/login");
    return false;
}
static String esc(const String &s) {
    String o = s;
    o.replace("&", "&amp;"); o.replace("<", "&lt;"); o.replace(">", "&gt;");
    o.replace("\"", "&quot;"); o.replace("'", "&#39;");
    return o;
}

// ---------------- 页面骨架 ----------------
static const char *CSS =
    "<style>body{background:#0b0f17;color:#eef2f7;font-family:system-ui,'Microsoft YaHei',sans-serif;margin:0;padding:20px}"
    ".wrap{max-width:760px;margin:0 auto}.top h1{font-size:22px;margin:0;color:#7dd3fc}.top small{color:#8fa3bf}"
    ".card{background:#121a29;border:1px solid #22304a;border-radius:14px;padding:18px;margin:14px 0}"
    ".card h2{font-size:16px;margin:0 0 12px;color:#7dd3fc}.card h2 span{color:#8fa3bf;font-size:12px;font-weight:400}"
    "label{display:block;color:#8fa3bf;margin:8px 0 4px;font-size:13px}"
    "input,select{width:100%;box-sizing:border-box;background:#0b1120;border:1px solid #22304a;color:#eef2f7;"
    "border-radius:8px;padding:8px;font-size:14px}input[type=color]{padding:2px;height:38px}"
    "input:disabled{opacity:.45}.grid{display:grid;gap:10px}.g2{grid-template-columns:1fr 1fr}.g3{grid-template-columns:1fr 1fr 1fr}"
    "button,.btn{display:inline-block;background:#38bdf8;color:#07121f;border:0;border-radius:9px;padding:9px 20px;"
    "font-size:14px;font-weight:600;cursor:pointer;text-decoration:none;margin:10px 6px 0 0}"
    ".ghost{background:transparent;border:1px solid #22304a;color:#8fa3bf}.sm{padding:5px 12px;font-size:12px}"
    ".bad{background:#fb7185}.bar{display:flex;align-items:center;gap:10px}"
    "small{color:#8fa3bf}.err{color:#fb7185}.tabs{display:flex;flex-wrap:wrap;gap:6px;margin:10px 0}"
    ".tabs button,.tabs a{margin:0;background:#0b1120;border:1px solid #22304a;color:#8fa3bf;border-radius:8px;padding:6px 14px;font-size:13px;text-decoration:none;display:inline-block}"
    ".tabs button.on,.tabs a.on{background:#13203a;color:#7dd3fc;border-color:#38bdf8}"
    ".ex{background:#0b1120;border:1px dashed #22304a;border-radius:8px;padding:8px 10px;margin:8px 0;font-size:12px;color:#8fa3bf;word-break:break-all}"
    ".ex code{color:#7dd3fc}"
    ".slot{border:1px dashed #22304a;border-radius:10px;padding:10px;margin:8px 0}"
    ".msel{position:relative;margin:8px 0}"
    ".msel-btn{width:100%;box-sizing:border-box;display:flex;justify-content:space-between;align-items:center;"
    "background:#0b1120;border:1px solid #22304a;color:#eef2f7;border-radius:8px;padding:8px;font-size:14px;"
    "margin:0;font-weight:400;text-align:left}.msel-btn .car{color:#8fa3bf}"
    ".msel-panel{display:none;position:absolute;left:0;right:0;top:calc(100% + 4px);z-index:60;background:#0b1120;"
    "border:1px solid #38bdf8;border-radius:8px;max-height:220px;overflow:auto;padding:6px;box-shadow:0 8px 24px rgba(0,0,0,.5)}"
    ".msel.open .msel-panel{display:block}"
    ".msel-item{display:flex;align-items:center;gap:8px;margin:0;padding:7px 8px;border-radius:6px;color:#eef2f7;font-size:14px;cursor:pointer}"
    ".msel-item:hover{background:#13203a}.msel-item input{width:auto;margin:0}"
    ".msel-foot{padding:6px 8px;border-top:1px solid #22304a;margin-top:4px}"
    "@media(max-width:600px){.g3{grid-template-columns:1fr 1fr}}</style>";

static String pageWrap(const String &title, const String &body) {
    return "<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
           "<title>" + title + "</title>" + CSS + "</head><body><div class='wrap'>" + body + "</div></body></html>";
}
static String navBar(const char *cur = "") {
    auto item = [&](const char *key, const char *href, const char *label) {
        return String("<a href='") + href + "'" + (String(cur) == key ? " class='on'" : "") + ">" + label + "</a>";
    };
    return "<div class='top'><h1>ESP32-4848S040 中控</h1><small>设备 " + String(app.ip) + " · v" FW_VERSION + "</small></div>"
           "<div class='tabs'>" + item("status", "/", "状态总览") + item("net", "/cfg?tab=net", "网络与HA") +
           item("design", "/design", "页面设计") + item("perm", "/cfg?tab=perm", "权限") +
           item("sys", "/cfg?tab=sys", "系统") + item("ota", "/update", "OTA升级") +
           "<a href='/reboot'>重启</a></div>";
}

static void handleLogin() {
    if (s_srv.method() == HTTP_POST) {
        if (s_srv.arg("pass") == app.cfg.webPass) {
            s_srv.sendHeader("Set-Cookie", String("d40web=") + s_sess + "; Path=/; HttpOnly");
            sendRedirect("/");
            return;
        }
        s_srv.send(200, "text/html; charset=utf-8", pageWrap("登录",
            "<div class='card'><h2>管理密码</h2><form method='post'><input type='password' name='pass' autofocus>"
            "<p class='err'>密码错误</p><button>登录</button></form></div>"));
        return;
    }
    s_srv.send(200, "text/html; charset=utf-8", pageWrap("登录",
        "<div class='card'><h2>管理密码</h2><form method='post'><input type='password' name='pass' autofocus>"
        "<button>登录</button></form><p><small>状态、配置、页面设计、OTA 均需密码。</small></p></div>"));
}

static void handleRoot() {
    if (!guard()) return;
    char buf[160];
    snprintf(buf, sizeof(buf), "<div class='card'><h2>运行状态</h2><small>运行 %lus · 空闲堆 %u · PSRAM %u</small>",
             millis() / 1000, ESP.getFreeHeap(), ESP.getFreePsram());
    String rows = "<table style='margin-top:10px'>";
    rows += String("<tr><td><small>WiFi</small></td><td>") + (app.wifiUp ? esc(app.cfg.ssid) : (app.apMode ? "配网热点" : "未连接")) + "</td></tr>";
    rows += String("<tr><td><small>IP</small></td><td>") + app.ip + "</td></tr>";
    rows += String("<tr><td><small>HA 实时</small></td><td>") + (haWsLive() ? "WebSocket 推送中" : "未连接") + "</td></tr>";
    rows += String("<tr><td><small>HA 调试</small></td><td><small>") + haWsDebug() + "</small></td></tr>";
    for (int i = 0; i < haRegCount(); i++)
        rows += String("<tr><td><small>") + esc(app.ha[i].entity) + "</small></td><td>" +
                (app.ha[i].ok ? esc(app.ha[i].state) : "--") + " " + esc(app.ha[i].unit) + "</td></tr>";
    rows += "</table></div>";
    s_srv.send(200, "text/html; charset=utf-8", pageWrap("状态", navBar("status") + rows));
}

// ---------------- 网络 / HA 配置（T5 全量） ----------------
static void handleCfg() {
    if (!guard()) return;
    RuntimeCfg &c = app.cfg;
    String showMask = (c.useStatic && c.mask[0]) ? String(c.mask) : (app.wifiUp ? WiFi.subnetMask().toString() : "");
    String showGw = (c.useStatic && c.gw[0]) ? String(c.gw) : (app.wifiUp ? WiFi.gatewayIP().toString() : "");
    String showDns = (c.useStatic && c.dns[0]) ? String(c.dns) : (app.wifiUp ? WiFi.dnsIP(0).toString() : "");
    if (showMask == "0.0.0.0") showMask = "";
    if (showGw == "0.0.0.0") showGw = "";
    if (showDns == "0.0.0.0") showDns = "";

    String tab = s_srv.hasArg("tab") ? s_srv.arg("tab") : "net";
    if (tab != "perm" && tab != "sys") tab = "net";
    String h = navBar(tab.c_str()) + "<form method='post' action='/save'>";
    if (tab == "net") {
    h += "<div class='card'><h2>网络 WiFi</h2><div class='grid g2'>"
         "<div><label>附近 WiFi（下拉选择，或手动填写）</label>"
         "<select id='ssidSel' onchange='pickSsid()'><option value=''>（保持当前）</option></select>"
         "<input name='ssid' id='ssidf' value='" + esc(c.ssid) + "'></div>"
         "<div><label>密码（留空表示不修改）</label><input name='wpass' type='password' placeholder='保持原密码'></div>"
         "</div><div class='bar'><button type='button' class='ghost sm' onclick='scanWifi()'>扫描附近 WiFi</button>"
         "<small id='wmsg'></small></div></div>";
    h += "<div class='card'><h2>IP 地址</h2><div class='grid g3'>"
         "<div><label>获取方式</label><select name='ipmode' id='ipmode' onchange='ipMode()'>"
         "<option value='auto'" + String(c.useStatic ? "" : " selected") + ">自动获取 (DHCP)</option>"
         "<option value='static'" + String(c.useStatic ? " selected" : "") + ">手动指定</option></select></div>"
         "<div><label>静态 IP</label><input name='ip' id='ipf' value='" + esc(c.ip) + "'></div>"
         "<div><label>子网掩码</label><input name='mask' id='maskf' value='" + esc(showMask) + "'></div>"
         "<div><label>默认网关</label><input name='gw' id='gwf' value='" + esc(showGw) + "'></div>"
         "<div><label>DNS</label><input name='dns' id='dnsf' value='" + esc(showDns) + "'></div>"
         "</div><p><small>DHCP 时四项灰显仅供查看；选「手动指定」才使用填写值。</small></p></div>";
    h += "<div class='card'><h2>Home Assistant</h2><div class='grid g3'>"
         "<div><label>协议</label><select name='hscheme'>"
         "<option value='http'" + String(c.haTls ? "" : " selected") + ">http（局域网）</option>"
         "<option value='https'" + String(c.haTls ? " selected" : "") + ">https（反代/证书）</option></select></div>"
         "<div><label>地址（不带 http://）</label><input name='hhost' value='" + esc(c.haHost) + "'></div>"
         "<div><label>端口</label><input name='hport' value='" + String(c.haPort) + "'></div></div>"
         "<label>长期访问令牌（留空表示不修改）</label><input name='htok' type='password' placeholder='保持原令牌'>"
         "<p><small>当前令牌末尾 " +
         (strlen(c.haToken) > 6 ? esc(String(c.haToken).substring(strlen(c.haToken) - 6)) : String("未配置")) + "</small></p>"
         "<label>备用地址（可选，主地址失败自动切换）</label><div class='grid g3'>"
         "<div><label>协议</label><select name='hscheme2'>"
         "<option value=''" + String(c.haHost2[0] ? "" : " selected") + ">不使用</option>"
         "<option value='http'" + String((c.haHost2[0] && !c.haTls2) ? " selected" : "") + ">http</option>"
         "<option value='https'" + String(c.haTls2 ? " selected" : "") + ">https</option></select></div>"
         "<div><label>地址</label><input name='hhost2' value='" + esc(c.haHost2) + "'></div>"
         "<div><label>端口</label><input name='hport2' value='" + String(c.haPort2 ? c.haPort2 : 8123) + "'></div>"
         "</div></div>";
    h += "<div class='card'><h2>HA 远程面板（远程 WebView）</h2><div class='grid g3'>"
         "<div><label>开机直连</label><select name='rven'>"
         "<option value='1'" + String(c.rvEnable ? " selected" : "") + ">启用（开机全屏 HA）</option>"
         "<option value='0'" + String(c.rvEnable ? "" : " selected") + ">停用（仅原生界面）</option></select></div>"
         "<div><label>渲染服务地址</label><input name='rvhost' value='" + esc(c.rvHost) + "'></div>"
         "<div><label>端口</label><input name='rvport' value='" + String(c.rvPort) + "'></div></div>"
         "<p><small>渲染服务 = HA 主机上的 ESP32 Remote WebView 加载项（无头浏览器打开 HA 推流）。"
         "断流自动回退原生界面；远程画面左上角长按 2.5 秒退回原生界面，设置页可重新进入。"
         "当前状态：" + rvStateStr() + "</small></p></div>";
    h += "<div class='bar'><button type='button' class='ghost sm' onclick='haTest()'>测试 HA 连通</button><span id='hamsg'></span></div>";
    } else if (tab == "perm") {
    h += "<input type='hidden' name='hasperm' value='1'>";
    h += "<div class='card'><h2>本机角色（权限分页·可多选）</h2>";
    {
        String roles[24]; int nr = 0;
        auto addRole = [&](const char *r) {
            if (!r || !r[0]) return;
            for (int i = 0; i < nr; i++) if (roles[i] == r) return;
            if (nr < 24) roles[nr++] = r;
        };
        auto inList = [&](const char *role) {
            const char *p = app.cfg.deviceRole; size_t rl = strlen(role);
            while (*p) {
                const char *q = strchr(p, ','); size_t len = q ? (size_t)(q - p) : strlen(p);
                while (len && (*p == ' ')) { p++; len--; }
                while (len && p[len - 1] == ' ') len--;
                if (len == rl && !strncmp(role, p, len)) return true;
                if (!q) break; p = q + 1;
            }
            return false;
        };
        for (int i = 0; i < app.ui.pageCount; i++) addRole(app.ui.page[i].role);
        { const char *p = app.cfg.deviceRole;
          while (*p) { const char *q = strchr(p, ','); String tok = q ? String(p).substring(0, q - p) : String(p); tok.trim(); addRole(tok.c_str()); if (!q) break; p = q + 1; } }
        h += "<div class='msel' id='mselDev'>";
        h += "<button type='button' class='msel-btn' onclick='mselToggle(event)'><span id='mselDevTxt'></span><span class='car'>▾</span></button>";
        h += "<div class='msel-panel'>";
        for (int i = 0; i < nr; i++)
            h += "<label class='msel-item'><input type='checkbox' name='devrole' value='" + esc(roles[i]) + "'" +
                 (inList(roles[i].c_str()) ? " checked" : "") + " onchange='mselSync()'> " + esc(roles[i]) + "</label>";
        if (nr == 0) h += "<div class='msel-item'><small>尚未在「页面设计」设置任何可见角色</small></div>";
        h += "<div class='msel-foot'><button type='button' class='ghost sm' onclick='mselClear()'>清空（管理员）</button></div>";
        h += "</div></div>";
        h += "<p><small>不勾选 = 管理员，可见全部页面。勾选后本面板只显示公共页 + 所选角色页（可多选），其余页在底栏与跳转中均不可见。作用于原生设计页面。</small></p></div>";
    }
    h += "<div class='card'><h2>远程终端角色（独立页面）</h2><div class='grid g3'>"
         "<div><label>终端角色</label><select name='rvrole' id='rvroleSel'><option value='" + esc(c.rvRole) + "'>" +
         (c.rvRole[0] ? esc(c.rvRole) : String("默认会话")) + "</option></select></div></div>"
         "<p><small>渲染服务按此角色推送独立 dashboard（在加载项 sessions 里配置 role→dashboard/令牌）。"
         "不同终端填不同角色即显示不同页面；能操作哪些页面由该角色 HA 令牌对应用户的权限决定。</small></p>"
         "<div class='ex'>示例：终端角色填 <code>master</code>；HA 加载项「ESP32 Remote WebView」的 sessions 配："
         "<code>[{\"role\":\"master\",\"dashboard\":\"/lovelace-panel/master\",\"token\":\"&lt;主卧用户长期令牌&gt;\"}]</code>；"
         "则该面板开机只显示主卧 dashboard，且仅能操作主卧用户有权限的实体。客厅面板填 <code>living</code> 同理；留空 = 默认会话（全局 dashboard）。</div></div>";
    } else {
    h += "<div class='card'><h2>天气与时间</h2><div class='grid g3'>"
         "<div><label>城市名（显示用）</label><input name='wcity' value='" + esc(c.wxCity) + "'></div>"
         "<div><label>纬度</label><input name='wlat' value='" + esc(c.wxLat) + "'></div>"
         "<div><label>经度</label><input name='wxlon' value='" + esc(c.wxLon) + "'></div></div>"
         "<p><small>Open-Meteo 免 Key，15 分钟刷新；时区固定 CST-8。</small></p></div>";
    h += "<div class='card'><h2>管理密码</h2><input name='webpass' type='password' placeholder='留空表示不修改'></div>";
    }
    h += "<button>保存并应用</button></form>";
    h += "<script>function pickSsid(){var s=document.getElementById('ssidSel');var f=document.getElementById('ssidf');if(s&&f&&s.value)f.value=s.value;}"
         "function scanWifi(){var m=document.getElementById('wmsg');if(!m)return;m.textContent='扫描中…';"
         "fetch('/scan').then(r=>r.json()).then(a=>{var s=document.getElementById('ssidSel');if(!s)return;s.innerHTML='<option value=\"\">（保持当前）</option>';"
         "a.forEach(x=>{var o=document.createElement('option');o.value=x.s;o.textContent=x.s+' ('+x.r+'dBm'+(x.e?' 加密':'')+')';s.appendChild(o);});"
         "m.textContent='共 '+a.length+' 个';}).catch(e=>m.textContent='扫描失败');}"
         "function ipMode(){var e=document.getElementById('ipmode');if(!e)return;var st=e.value=='static';"
         "['ipf','maskf','gwf','dnsf'].forEach(function(i){var x=document.getElementById(i);if(x)x.disabled=!st;});}"
         "function haTest(){var m=document.getElementById('hamsg');if(!m)return;m.textContent='测试中…';"
         "fetch('/ha_test').then(r=>r.json()).then(j=>{m.textContent=j.err?('失败：'+j.err):"
         "('HTTP '+j.code+(j.code==200?' 正常':(j.code==403?' 被拒绝：检查地址/协议/令牌或 HA 的 ip_bans.yaml':''))+' '+ (j.body||''));})"
         ".catch(e=>m.textContent='测试失败');}"
         "function mselToggle(e){e.stopPropagation();var w=document.getElementById('mselDev');if(w)w.classList.toggle('open');}"
         "function mselSync(){var w=document.getElementById('mselDev');if(!w)return;var s=[];w.querySelectorAll('input[name=devrole]').forEach(function(b){if(b.checked)s.push(b.value);});"
         "var t=document.getElementById('mselDevTxt');if(t)t.textContent=s.length?('已选：'+s.join('、')):'管理员（可见全部页面）';}"
         "function mselClear(){var w=document.getElementById('mselDev');if(!w)return;w.querySelectorAll('input[name=devrole]').forEach(function(b){b.checked=false;});mselSync();}"
         "document.addEventListener('click',function(e){var w=document.getElementById('mselDev');if(w&&!w.contains(e.target))w.classList.remove('open');});"
         "function loadRvRoles(){var s=document.getElementById('rvroleSel');if(!s)return;var cur=s.value;"
         "fetch('/rv_roles').then(r=>r.json()).then(j=>{if(!j.roles)return;s.innerHTML='';var o0=document.createElement('option');o0.value='';o0.textContent='默认会话';s.appendChild(o0);"
         "j.roles.forEach(function(r){var o=document.createElement('option');o.value=r;o.textContent=r;s.appendChild(o);});s.value=cur;"
         "if(s.value!==cur){s.selectedIndex=0;}}).catch(e=>{});}"
         "mselSync();ipMode();loadRvRoles();</script>";
    s_srv.send(200, "text/html; charset=utf-8", pageWrap(tab == "perm" ? "权限" : (tab == "sys" ? "系统" : "网络与HA"), h));
}

static void handleScan() {
    if (!guard()) return;
    int n = WiFi.scanNetworks();
    String j = "[";
    for (int i = 0; i < n; i++) {
        if (i) j += ",";
        j += "{\"s\":\"" + esc(WiFi.SSID(i)) + "\",\"r\":" + String(WiFi.RSSI(i)) + ",\"e\":" + String(WiFi.encryptionType(i) != WIFI_AUTH_OPEN ? 1 : 0) + "}";
    }
    j += "]";
    WiFi.scanDelete();
    s_srv.send(200, "application/json", j);
}

// ---------------- 页面设计 ----------------
static String slotRow(int i, int j, const SlotCfg &s) {
    String pre = String(i) + "_" + String(j);
    String h = "<div class='slot' id='slot_" + String(i) + "_" + String(j) + "'><div class='grid g3'>"
        "<div><label>槽位 " + String(j + 1) + " 类型</label><select name='st" + pre + "'>";
    const char *TN[10] = { "空（不显示）", "只读数值", "HA 开关/灯", "跳转按钮", "继电器", "全部关闭", "图标", "仪表盘", "统计图表", "空调遥控" };
    for (int t = 0; t < 10; t++)
        h += "<option value='" + String(t) + "'" + String(s.type == t ? " selected" : "") + ">" + TN[t] + "</option>";
    h += "</select></div><div><label>显示名称</label><input name='sl" + pre + "' value='" + esc(s.label) + "' maxlength='19'></div>"
         "<div><label>HA 实体（输入关键字搜索）</label><input name='se" + pre + "' list='haents' value='" + esc(s.entity) +
         "' placeholder='sensor.xxx / switch.xxx / climate.xxx' autocomplete='off'></div>"
         "<div><label>跳转目标页（跳转按钮）</label><select name='sg" + pre + "'>";
    h += "<option value='-1'" + String(s.target < 0 ? " selected" : "") + ">无跳转（空）</option>";
    for (int p = 0; p < app.ui.pageCount; p++)
        h += "<option value='" + String(p) + "'" + String(s.target == p ? " selected" : "") + ">页 " + String(p + 1) +
             " · " + esc(app.ui.page[p].name) + "</option>";
    h += "</select></div><div><label>继电器（继电器槽）</label><select name='sr" + pre + "'>";
    for (int r = 0; r < 3; r++)
        h += "<option value='" + String(r) + "'" + String(s.relay == r ? " selected" : "") + ">继电器 " + String(r + 1) + "</option>";
    h += "</select></div><div><label>图标（图标槽）</label><select name='sic" + pre + "'>";
    h += "<option value='0'" + String(s.icon == 0 ? " selected" : "") + ">自动（按实体）</option>";
    for (int k = 1; k <= uiIconCount(); k++)
        h += "<option value='" + String(k) + "'" + String(s.icon == k ? " selected" : "") + ">" + uiIconLabel(k) + "</option>";
    h += "</select></div><div><label>仪表下限（仪表盘）</label><input type='number' name='sgn" + pre + "' value='" + String(s.gmin) + "'></div>"
         "<div><label>仪表上限（仪表盘）</label><input type='number' name='sgx" + pre + "' value='" + String(s.gmax) + "'></div></div></div>";
    return h;
}

static String pageBlock(int i, const PageCfg &p, bool isTemplate) {
    String h = "<div class='card pblock' data-i='" + String(i) + "'" + (isTemplate ? " id='ptpl' style='display:none'" : "") + ">";
    h += "<div class='bar'><h2 style='margin:0'>第 " + String(i + 1) + " 页</h2>";
    if (p.kind == 1)
        h += "<button type='button' class='ghost sm' onclick='delPage(this)'>删除本页</button>";
    h += "</div><input type='hidden' name='pd" + String(i) + "' value='0'>";
    h += "<div class='grid g3'><div><label>页面名称</label><input name='pn" + String(i) + "' value='" + esc(p.name) + "' maxlength='19' oninput='syncTabs()'></div>"
         "<div><label>显示</label><select name='pv" + String(i) + "'>"
         "<option value='1'" + String(p.visible ? " selected" : "") + ">显示在底栏</option>"
         "<option value='0'" + String(p.visible ? "" : " selected") + ">隐藏（靠跳转进入）</option></select></div>"
         "<div><label>底栏顺序（小→左）</label><input type='number' min='0' max='99' name='po" + String(i) + "' value='" + String(p.order) + "'></div>"
         "<div><label>可见角色（空=所有设备）</label><input name='pr" + String(i) + "' value='" + esc(p.role) + "' maxlength='15' placeholder='如：主卧 / 客厅'></div>"
         "<div><label>宫格布局</label><select name='pg" + String(i) + "' onchange='gridSync(" + String(i) + ")'>";
    {
        int g = p.grid; if (g != 1 && g != 2 && g != 4 && g != 6 && g != 9) g = 6;
        const int GS[5] = { 1, 2, 4, 6, 9 };
        const char *GN[5] = { "单格（1）", "两宫格（2）", "四宫格（4）", "六宫格（6）", "九宫格（9）" };
        for (int k = 0; k < 5; k++)
            h += "<option value='" + String(GS[k]) + "'" + String(g == GS[k] ? " selected" : "") + ">" + GN[k] + "</option>";
    }
    h += "</select></div></div>";
    if (p.kind == 0) h += "<p><small>主页固定为：大时钟 + 天气卡 + 三日预报。</small></p>";
    else if (p.kind == 2) h += "<p><small>设置页固定为：状态 + 亮度 + 重启。</small></p>";
    else for (int j = 0; j < UI_MAX_SLOTS; j++) h += slotRow(i, j, p.slot[j]);
    h += "</div>";
    return h;
}

static String pageBlock(int i, const PageCfg &p, bool isTemplate);
static String tplBlock();

static void handleDesign() {
    if (!guard()) return;
    UiCfg &u = app.ui;
    char hex[8];
    s_srv.setContentLength(CONTENT_LENGTH_UNKNOWN);
    s_srv.send(200, "text/html; charset=utf-8", "");
    String h = String("<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'><title>页面设计</title>") + CSS +
               "</head><body><div class='wrap'>" + navBar("design") + "<form method='post' action='/save' id='df'>";
    h += "<div class='card'><h2>实时预览 <span>480×480 · 随当前页 / 宫格 / 槽位 / 配色即时更新</span></h2>"
         "<style>#pvwrap{display:flex;justify-content:center;overflow:hidden}#pv{width:480px;height:480px;position:relative;flex:none;transform-origin:top center;border-radius:14px;overflow:hidden;font-family:system-ui,'Microsoft YaHei',sans-serif}</style>"
         "<div id='pvwrap'><div id='pv'></div></div></div>";
    h += "<input type='hidden' name='pc' id='pc' value='" + String(u.pageCount) + "'>";
    h += "<div class='card'><h2>主题配色 <span>简洁深色 · 可自定义</span></h2>"
         "<div class='bar'><select id='preset' onchange='applyPreset()'>"
         "<option value=''>选择预设…</option><option value='obsidian'>曜石黑（默认）</option>"
         "<option value='ocean'>深海蓝</option><option value='forest'>墨绿</option>"
         "<option value='light'>暖白浅色</option></select></div>"
         "<div class='grid g3'>";
    struct { const char *k; const char *n; uint32_t v; } CS[6] = {
        { "cbg", "背景", u.colBg }, { "ccard", "卡片", u.colCard }, { "cline", "描边", u.colLine },
        { "ctxt", "主文字", u.colTxt }, { "csub", "次文字", u.colSub }, { "cacc", "强调色", u.colAcc } };
    for (auto &c : CS) {
        snprintf(hex, sizeof(hex), "#%06X", (unsigned)c.v);
        h += String("<div><label>") + c.n + "</label><input type='color' name='" + c.k + "' value='" + hex + "'></div>";
    }
    h += "</div></div>";
    h += "<div class='card'><h2>页面与槽位 <span>标签式管理 · 可增页 · 可隐藏</span></h2>"
         "<p><small>每页最多 6 个槽位：数值 / 开关 / 跳转 / 继电器。隐藏页不占底栏，靠其它页的跳转按钮进入。"
         "底栏按顺序数字排列。保存后设备屏幕即时重建。</small></p>"
         "<div class='bar'><button type='button' class='ghost sm' onclick='loadEnts()'>从 HA 加载实体列表</button>"
         "<span id='entmsg'><small>实体框输入关键字即可搜索（需 HA 连通）</small></span></div>"
         "<datalist id='haents'></datalist>"
         "<div class='tabs' id='tabs'></div><div id='pblocks'>";
    s_srv.sendContent(h); h = String();   // 流式分块输出：避免 ~90KB 单 String 反复 realloc 撑爆内部 DRAM（丢页块/乱码根因）
    for (int i = 0; i < u.pageCount; i++) { String pb = pageBlock(i, u.page[i], false); s_srv.sendContent(pb); }
    s_srv.sendContent("</div>");
    { String tb = tplBlock(); s_srv.sendContent(tb); }   // 隐藏模板（__I__ 占位，JS 克隆用）
    h += "<div class='bar'><button type='button' class='ghost sm' onclick='addPage()'>＋ 添加附加页</button>"
         "<button>保存并应用到屏幕</button></div></div></form>";
    h += "<script>"
         "function loadEnts(){var m=document.getElementById('entmsg');m.textContent='启动加载…';"
         "fetch('/ha_entities?start=1').then(r=>r.json()).then(j=>{if(j.err){m.textContent='失败：'+j.err;return;}pollEnts();}).catch(e=>m.textContent='启动失败');}"
         "function pollEnts(){var m=document.getElementById('entmsg');"
         "fetch('/ha_entities_progress').then(r=>r.json()).then(j=>{"
         "if(j.state==3){m.textContent='失败：'+(j.err||'');return;}"
         "if(j.state==2){fetch('/ha_entities').then(r=>r.json()).then(a=>{var dl=document.getElementById('haents');dl.innerHTML='';a.forEach(x=>{var o=document.createElement('option');"
         "o.value=x.id;o.label=(x.name||x.id)+(x.state?' ['+x.state+(x.unit?' '+x.unit:'')+']':'');dl.appendChild(o);});"
         "m.textContent='共 '+a.length+' 个实体，实体框输入关键字搜索';});return;}"
         "m.textContent='后台加载中… '+j.count+' 个';setTimeout(pollEnts,800);}).catch(e=>m.textContent='进度查询失败');}"
         "var PRE={obsidian:['070B14','101828','1E293B','F8FAFC','8FA3BF','38BDF8'],"
         "ocean:['06121F','0C2036','1B3A5C','EAF4FF','8FB3D9','4CC3FF'],"
         "forest:['07120C','0F2018','1E3A2C','F0FAF4','93B8A4','3DDC97'],"
         "light:['F4F6FA','FFFFFF','D8DEE9','1F2937','6B7280','0284C7']};"
         "function applyPreset(){var p=PRE[document.getElementById('preset').value];if(!p)return;"
         "var ks=['cbg','ccard','cline','ctxt','csub','cacc'];ks.forEach((k,i)=>{document.getElementsByName(k)[0].value='#'+p[i];});}"
         "function blocks(){return Array.from(document.querySelectorAll('.pblock')).filter(b=>b.id!='ptpl'&&b.querySelector('input[name=pd'+b.dataset.i+']').value!='1');}"
         "function syncTabs(){var t=document.getElementById('tabs');t.innerHTML='';blocks().forEach((b,k)=>{"
         "var btn=document.createElement('button');btn.type='button';btn.textContent=(k+1)+' '+(b.querySelector('input[name=pn'+b.dataset.i+']').value||'页');"
         "btn.onclick=()=>show(b.dataset.i);btn.dataset.for=b.dataset.i;t.appendChild(btn);});mark();}"
         "function mark(){var cur=window._cur||blocks()[0].dataset.i;document.querySelectorAll('#tabs button').forEach(b=>b.classList.toggle('on',b.dataset.for==cur));}"
         "function show(i){window._cur=i;document.querySelectorAll('.pblock').forEach(b=>{if(b.id=='ptpl')return;b.style.display=(b.dataset.i==i)?'':'none';});mark();pvSched();}"
         "function addPage(){var tpl=document.getElementById('ptpl');var ni=parseInt(document.getElementById('pc').value);"
         "var html=tpl.outerHTML.replace(/__I__/g,ni).replace(/ptpl/,'pb'+ni);"
         "var wrap=document.createElement('div');wrap.innerHTML=html;var nb=wrap.firstChild;nb.id='';nb.style.display='';"
         "document.getElementById('pblocks').appendChild(nb);document.getElementById('pc').value=ni+1;"
         "document.querySelectorAll('select[name^=sg]').forEach(sel=>{var o=document.createElement('option');o.value=ni;o.textContent='页 '+(ni+1)+' · 新页面';sel.appendChild(o);});"
         "syncTabs();show(String(ni));gridSync(String(ni));pvSched();}"
         "function delPage(btn){var b=btn.closest('.pblock');b.querySelector('input[name=pd'+b.dataset.i+']').value='1';b.style.display='none';syncTabs();show(blocks()[0].dataset.i);pvSched();}"
         "function gridSync(i){var s=document.getElementsByName('pg'+i)[0];if(!s)return;var g=parseInt(s.value)||6;"
         "for(var j=0;j<9;j++){var el=document.getElementById('slot_'+i+'_'+j);if(el)el.style.display=(j<g)?'':'none';}}"
         "syncTabs();show(blocks()[0].dataset.i);blocks().forEach(b=>gridSync(b.dataset.i));"
         // ---- 顶部实时预览：纯前端按表单状态重绘 480x480 屏幕 mock ----
         "function pvVal(n,d){var e=document.getElementsByName(n)[0];return e?e.value:d;}"
         "function pvEsc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');}"
         "function pvEmoji(t,e,ic){var M=['🏠','🔥','☀','🌃','☁','☁','🌧','⛈','❄','⚡','♨','💧','💨','☀','📊','🔌','⚡','➜','🔋','💡'];"
         "if(t==6&&ic>0&&ic<M.length)return M[ic];if(t==3)return '➜';if(t==5)return '⏹';if(t==9)return '❄';if(t==4)return '🔌';"
         "var d=String(e).split('.')[0];if(d=='switch'||d=='light')return '💡';if(d=='climate')return '❄';"
         "if(/humid/.test(e))return '💧';if(/power|energy|plug/.test(e))return '🔌';if(/battery/.test(e))return '🔋';if(/illumin|lux/.test(e))return '☀';return '🌡';}"
         "function pvSlot(s,w,h,acc,sub,txt,line){var l=pvEsc(s.l||'未命名');var em=pvEmoji(s.t,s.e,s.ic);"
         "if(s.t==1)return '<div style=\"font-size:12px;color:'+sub+'\">'+l+'</div><div style=\"position:absolute;right:8px;top:6px;color:'+sub+'\">'+em+'</div><div style=\"position:absolute;left:8px;bottom:4px;font-size:32px;color:'+txt+'\">--</div>';"
         "if(s.t==2||s.t==3||s.t==4)return h>=240?'<div style=\"height:100%;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:6px\"><div style=\"font-size:20px;color:'+sub+'\">'+em+'</div><div style=\"font-size:14px;color:'+txt+'\">'+l+'</div></div>':'<div style=\"position:absolute;left:0;right:0;top:10px;text-align:center;font-size:20px;color:'+sub+'\">'+em+'</div><div style=\"position:absolute;left:0;right:0;bottom:12px;text-align:center;font-size:14px;color:'+txt+'\">'+l+'</div>';"
         "if(s.t==5)return h>=240?'<div style=\"height:100%;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:6px;color:#fb7185\"><div style=\"font-size:20px\">⏹</div><div style=\"font-size:14px\">'+l+'</div></div>':'<div style=\"position:absolute;left:0;right:0;top:10px;text-align:center;font-size:20px;color:#fb7185\">⏹</div><div style=\"position:absolute;left:0;right:0;bottom:12px;text-align:center;font-size:14px;color:#fb7185\">'+l+'</div>';"
         "if(s.t==6)return '<div style=\"font-size:12px;color:'+sub+'\">'+l+'</div><div style=\"position:absolute;left:0;right:0;top:38%;text-align:center;font-size:34px;color:'+acc+'\">'+em+'</div><div style=\"position:absolute;left:0;right:0;bottom:6px;text-align:center;font-size:13px;color:'+txt+'\">--</div>';"
         "if(s.t==7){var as=Math.max(40,Math.min(120,h-44));return '<div style=\"font-size:12px;color:'+sub+'\">'+l+'</div><div style=\"position:absolute;left:8px;bottom:8px;width:'+as+'px;height:'+as+'px;border-radius:50%;background:conic-gradient(from 135deg,'+acc+' 0deg 190deg,'+line+' 190deg 270deg,transparent 270deg 360deg);-webkit-mask:radial-gradient(circle,transparent 54%,#000 55%);mask:radial-gradient(circle,transparent 54%,#000 55%)\"></div><div style=\"position:absolute;right:8px;top:50%;font-size:16px;color:'+txt+'\">--</div>';}"
         "if(s.t==8)return '<div style=\"font-size:12px;color:'+sub+';max-width:'+(w-84)+'px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap\">'+l+'</div><div style=\"position:absolute;right:8px;top:8px;font-size:12px;color:'+txt+'\">--</div><svg style=\"position:absolute;left:8px;bottom:6px\" width=\"'+(w-16)+'\" height=\"'+Math.max(40,h-42)+'\" viewBox=\"0 0 100 40\" preserveAspectRatio=\"none\"><polyline points=\"0,30 15,26 30,28 45,18 60,22 75,12 90,16 100,10\" fill=\"none\" stroke=\"'+acc+'\" stroke-width=\"2\"/></svg>';"
         "if(s.t==9)return '<div style=\"font-size:12px;color:'+sub+'\">'+l+'</div><div style=\"position:absolute;right:8px;top:8px;font-size:12px;color:'+acc+'\">关闭</div><div style=\"position:absolute;left:8px;top:34%;font-size:24px;color:'+txt+'\">26°<span style=\"font-size:12px;color:'+sub+'\">C</span></div><div style=\"position:absolute;left:8px;right:8px;bottom:6px;display:flex;gap:6px\"><span style=\"flex:1;text-align:center;border:1px solid '+line+';border-radius:8px;font-size:12px;color:'+sub+'\">−</span><span style=\"flex:1;text-align:center;border:1px solid '+line+';border-radius:8px;font-size:12px;color:'+sub+'\">+</span><span style=\"flex:1;text-align:center;border:1px solid '+line+';border-radius:8px;font-size:12px;color:'+sub+'\">模式</span></div>';"
         "return '';}"
         "function renderPreview(){var pv=document.getElementById('pv');if(!pv)return;var bs=blocks();var b=null;bs.forEach(function(x){if(x.dataset.i==window._cur)b=x;});if(!b&&bs.length)b=bs[0];if(!b){pv.innerHTML='';return;}"
         "var i=b.dataset.i;window._cur=i;var g=parseInt(pvVal('pg'+i,'6'))||6;var cols={1:1,2:1,4:2,6:3,9:3}[g]||3,rows={1:1,2:2,4:2,6:2,9:3}[g]||2;"
         "var CW=(460-(cols-1)*8)/cols,CH=(360-(rows-1)*8)/rows;"
         "var bg=pvVal('cbg','#070B14'),card=pvVal('ccard','#101828'),line=pvVal('cline','#1E293B'),txt=pvVal('ctxt','#F8FAFC'),sub=pvVal('csub','#8FA3BF'),acc=pvVal('cacc','#38BDF8');"
         "var sl=[];for(var j=0;j<9;j++){if(j>=g)continue;var t=parseInt(pvVal('st'+i+'_'+j,'0'))||0;if(!t)continue;sl.push({t:t,l:pvVal('sl'+i+'_'+j,''),e:pvVal('se'+i+'_'+j,''),ic:parseInt(pvVal('sic'+i+'_'+j,'0'))||0});}"
         "var used=sl.length;var d=new Date();var hh=('0'+d.getHours()).slice(-2)+':'+('0'+d.getMinutes()).slice(-2);var ds=(d.getMonth()+1)+'月'+d.getDate()+'日 周'+'日一二三四五六'[d.getDay()];"
         "var html='<div style=\"height:44px;display:flex;align-items:center;gap:10px;padding:0 12px;color:'+txt+';font-size:20px\">'+hh+'<span style=\"font-size:12px;color:'+sub+'\">'+ds+'</span><span style=\"margin-left:auto;color:'+acc+';font-size:14px\">📶</span></div>';"
         "html+='<div style=\"position:relative;margin:0 10px;height:360px\">';"
         "sl.forEach(function(s,k){var row=Math.floor(k/cols),col=k%cols;var lastOdd=(used%cols==1)&&(row==Math.floor(used/cols));var w=lastOdd?460:CW,h=CH,x=lastOdd?0:col*(CW+8),y=row*(CH+8);"
         "html+='<div style=\"position:absolute;left:'+x+'px;top:'+y+'px;width:'+w+'px;height:'+h+'px;background:'+card+';border:1px solid '+line+';border-radius:12px;box-sizing:border-box;padding:8px;overflow:hidden\">'+pvSlot(s,w,h,acc,sub,txt,line)+'</div>';});"
         "html+='</div><div style=\"position:absolute;left:0;right:0;bottom:0;height:44px;display:flex;background:'+card+';border-top:1px solid '+line+'\">';"
         "bs.slice().sort(function(a,b2){return (parseInt(pvVal('po'+a.dataset.i,'0'))||0)-(parseInt(pvVal('po'+b2.dataset.i,'0'))||0);}).forEach(function(b2){var on=b2.dataset.i==i;"
         "html+='<div style=\"flex:1;display:flex;align-items:center;justify-content:center;font-size:13px;color:'+(on?acc:sub)+';border-bottom:2px solid '+(on?acc:'transparent')+'\">'+pvEsc(pvVal('pn'+b2.dataset.i,'页'))+'</div>';});"
         "html+='</div>';pv.style.background=bg;pv.innerHTML=html;}"
         "function pvFit(){var wrap=document.getElementById('pvwrap');var pv=document.getElementById('pv');if(!wrap||!pv)return;var s=Math.min(1,(wrap.clientWidth-4)/480);pv.style.transform='scale('+s+')';wrap.style.height=Math.ceil(480*s)+'px';}"
         "var pvT=null;function pvSched(){clearTimeout(pvT);pvT=setTimeout(function(){renderPreview();pvFit();},120);}"
         "document.getElementById('df').addEventListener('input',pvSched);document.getElementById('df').addEventListener('change',pvSched);"
         "window.addEventListener('resize',pvFit);setInterval(renderPreview,30000);renderPreview();pvFit();"
         "</script>";
    h += "</div></body></html>";
    s_srv.sendContent(h);
    s_srv.sendContent("");   // 结束 chunked 响应
}

// 模板占位修正：pageBlock 用真实 index 生成 name，模板需 __I__
static String tplBlock() {
    PageCfg blank;
    memset(&blank, 0, sizeof(blank));
    blank.kind = 1; blank.visible = true; blank.order = 9; blank.grid = 6; strcpy(blank.name, "新页面");
    for (int j = 0; j < UI_MAX_SLOTS; j++) blank.slot[j].target = -1;
    String h = pageBlock(0, blank, true);
    h.replace("name='pd0'", "name='pd__I__'");
    h.replace("name='pn0'", "name='pn__I__'");
    h.replace("name='pv0'", "name='pv__I__'");
    h.replace("name='po0'", "name='po__I__'");
    h.replace("name='pr0'", "name='pr__I__'");
    h.replace("name='pg0'", "name='pg__I__'");
    h.replace("onchange='gridSync(0)'", "onchange='gridSync(__I__)'");
    for (int j = 0; j < UI_MAX_SLOTS; j++) {
        String z = "0_" + String(j);
        String t = "__I___" + String(j);
        h.replace("name='st" + z + "'", "name='st" + t + "'");
        h.replace("name='sl" + z + "'", "name='sl" + t + "'");
        h.replace("name='se" + z + "'", "name='se" + t + "'");
        h.replace("name='sg" + z + "'", "name='sg" + t + "'");
        h.replace("name='sr" + z + "'", "name='sr" + t + "'");
        h.replace("name='sic" + z + "'", "name='sic" + t + "'");
        h.replace("name='sgn" + z + "'", "name='sgn" + t + "'");
        h.replace("name='sgx" + z + "'", "name='sgx" + t + "'");
        h.replace("id='slot_" + z + "'", "id='slot_" + t + "'");
    }
    h.replace("data-i='0'", "data-i='__I__'");
    return h;
}

// ---------------- 保存 ----------------
static void saveDesign() {
    int pc = s_srv.arg("pc").toInt();
    if (pc < 1) pc = app.ui.pageCount;
    if (pc > 512) pc = 512;   // 防御性上限（远超实际使用，非功能限制）
    PageCfg *np = (PageCfg *)calloc(pc, sizeof(PageCfg));
    bool *del = (bool *)calloc(pc, sizeof(bool));
    int *map = (int *)malloc(pc * sizeof(int));
    if (!np || !del || !map) { free(np); free(del); free(map); s_srv.send(500, "text/plain", "OOM"); return; }
    for (int i = 0; i < pc; i++) map[i] = -1;
    int oldCount = app.ui.pageCount;
    for (int i = 0; i < pc; i++) {
        PageCfg &p = np[i];
        if (i < oldCount) p = app.ui.page[i];
        else { p.kind = 1; p.visible = true; p.order = 9; p.grid = 6; strcpy(p.name, "新页面"); for (int j = 0; j < UI_MAX_SLOTS; j++) p.slot[j].target = -1; }
        String si = String(i);
        if (s_srv.hasArg("pd" + si) && s_srv.arg("pd" + si) == "1" && p.kind == 1) del[i] = true;
        if (s_srv.hasArg("pn" + si)) { strncpy(p.name, s_srv.arg("pn" + si).c_str(), sizeof(p.name) - 1); p.name[sizeof(p.name) - 1] = 0; }
        if (s_srv.hasArg("pv" + si)) p.visible = s_srv.arg("pv" + si) == "1";
        if (s_srv.hasArg("po" + si)) p.order = s_srv.arg("po" + si).toInt();
        if (s_srv.hasArg("pr" + si)) { strncpy(p.role, s_srv.arg("pr" + si).c_str(), sizeof(p.role) - 1); p.role[sizeof(p.role) - 1] = 0; }
        if (s_srv.hasArg("pg" + si)) {
            int g = s_srv.arg("pg" + si).toInt();
            p.grid = (g == 1 || g == 2 || g == 4 || g == 6 || g == 9) ? g : 6;
        }
        if (p.kind != 1) p.visible = true;
        if (p.kind == 1)
            for (int j = 0; j < UI_MAX_SLOTS; j++) {
                String pre = si + "_" + String(j);
                SlotCfg &s = p.slot[j];
                if (s_srv.hasArg("st" + pre)) s.type = s_srv.arg("st" + pre).toInt();
                if (s_srv.hasArg("sl" + pre)) { strncpy(s.label, s_srv.arg("sl" + pre).c_str(), sizeof(s.label) - 1); s.label[sizeof(s.label) - 1] = 0; }
                if (s_srv.hasArg("se" + pre)) { strncpy(s.entity, s_srv.arg("se" + pre).c_str(), sizeof(s.entity) - 1); s.entity[sizeof(s.entity) - 1] = 0; }
                if (s_srv.hasArg("sg" + pre)) s.target = s_srv.arg("sg" + pre).toInt();
                if (s_srv.hasArg("sr" + pre)) s.relay = s_srv.arg("sr" + pre).toInt();
                if (s_srv.hasArg("sic" + pre)) s.icon = s_srv.arg("sic" + pre).toInt();
                if (s_srv.hasArg("sgn" + pre)) s.gmin = s_srv.arg("sgn" + pre).toInt();
                if (s_srv.hasArg("sgx" + pre)) s.gmax = s_srv.arg("sgx" + pre).toInt();
                if (s.type > 9) s.type = 0;
                if (s.relay > 2) s.relay = 0;
                if (s.icon < 0 || s.icon > uiIconCount()) s.icon = 0;
            }
    }
    // 压缩删除页并重映射跳转目标
    int n = 0;
    for (int i = 0; i < pc; i++) if (!del[i]) map[i] = n++;
    UiCfg nu = app.ui;                 // 浅拷贝配色等；page 指针下面替换为新分配
    nu.page = (PageCfg *)calloc(n ? n : 1, sizeof(PageCfg));
    nu.pageCap = n ? n : 1;
    nu.pageCount = n;
    for (int i = 0; i < pc; i++) {
        if (del[i]) continue;
        PageCfg &p = nu.page[map[i]];
        p = np[i];
        for (int j = 0; j < UI_MAX_SLOTS; j++)
            if (p.slot[j].type == 3) p.slot[j].target = (p.slot[j].target >= 0 && p.slot[j].target < pc) ? map[p.slot[j].target] : -1;
    }
    auto hx = [&](const char *k, uint32_t def) -> uint32_t {
        if (!s_srv.hasArg(k)) return def;
        String v = s_srv.arg(k);
        if (v.startsWith("#")) v = v.substring(1);
        return strtoul(v.c_str(), nullptr, 16);
    };
    nu.colBg = hx("cbg", nu.colBg); nu.colCard = hx("ccard", nu.colCard); nu.colLine = hx("cline", nu.colLine);
    nu.colTxt = hx("ctxt", nu.colTxt); nu.colSub = hx("csub", nu.colSub); nu.colAcc = hx("cacc", nu.colAcc);
    if (app.ui.page) free(app.ui.page);   // 释放旧页数组，避免泄漏
    app.ui = nu;
    free(np); free(del); free(map);
    uiCfgSave();
    haRegRebuild();
    haWsRestart();
    uiRebuild();
    s_srv.send(200, "text/html; charset=utf-8", pageWrap("页面设计",
        navBar("design") + "<div class='card'><h2>已应用</h2><p><small>屏幕已按新设计重建。</small></p><a class='btn' href='/design'>继续设计</a></div>"));
}

static void saveCfg() {
    RuntimeCfg &c = app.cfg;
    bool wifiChanged = false;
    auto take = [&](const char *k, char *dst, size_t n, bool keepBlank) {
        if (!s_srv.hasArg(k)) return false;
        String v = s_srv.arg(k);
        if (keepBlank && !v.length()) return false;
        bool ch = strcmp(dst, v.c_str()) != 0;
        strncpy(dst, v.c_str(), n - 1);
        dst[n - 1] = 0;
        return ch;
    };
    wifiChanged |= take("ssid", c.ssid, sizeof(c.ssid), false);
    wifiChanged |= take("wpass", c.pass, sizeof(c.pass), true);
    if (s_srv.hasArg("ipmode")) {
        bool ns = s_srv.arg("ipmode") == "static";
        wifiChanged |= (ns != c.useStatic);
        c.useStatic = ns;
    }
    wifiChanged |= take("ip", c.ip, sizeof(c.ip), false);
    wifiChanged |= take("mask", c.mask, sizeof(c.mask), false);
    wifiChanged |= take("gw", c.gw, sizeof(c.gw), false);
    wifiChanged |= take("dns", c.dns, sizeof(c.dns), false);
    if (s_srv.hasArg("hscheme")) c.haTls = s_srv.arg("hscheme") == "https" ? 1 : 0;
    take("hhost", c.haHost, sizeof(c.haHost), false);
    if (s_srv.hasArg("hport")) c.haPort = s_srv.arg("hport").toInt();
    take("htok", c.haToken, sizeof(c.haToken), true);
    if (s_srv.hasArg("hscheme2")) {
        String v = s_srv.arg("hscheme2");
        if (!v.length()) { c.haHost2[0] = 0; c.haTls2 = 0; }
        else {
            c.haTls2 = v == "https" ? 1 : 0;
            take("hhost2", c.haHost2, sizeof(c.haHost2), false);
        }
    }
    if (s_srv.hasArg("hport2")) c.haPort2 = s_srv.arg("hport2").toInt();
    take("webpass", c.webPass, sizeof(c.webPass), true);
    take("wcity", c.wxCity, sizeof(c.wxCity), false);
    take("wlat", c.wxLat, sizeof(c.wxLat), false);
    take("wxlon", c.wxLon, sizeof(c.wxLon), false);
    if (s_srv.hasArg("rven")) c.rvEnable = s_srv.arg("rven") == "1" ? 1 : 0;
    take("rvhost", c.rvHost, sizeof(c.rvHost), false);
    if (s_srv.hasArg("rvport")) c.rvPort = s_srv.arg("rvport").toInt();
    bool roleChanged = false;
    if (s_srv.hasArg("hasperm")) {   // 仅「权限」分类页提交时才合并 devrole，避免其它分类页保存误清角色
        String joined;
        int n = s_srv.args();
        for (int i = 0; i < n; i++) {
            if (s_srv.argName(i) != "devrole") continue;
            String v = s_srv.arg(i); v.trim(); if (!v.length()) continue;
            if (joined.length()) joined += ","; joined += v;
        }
        if (joined != String(c.deviceRole)) { strncpy(c.deviceRole, joined.c_str(), sizeof(c.deviceRole) - 1); c.deviceRole[sizeof(c.deviceRole) - 1] = 0; roleChanged = true; }
    }
    take("rvrole", c.rvRole, sizeof(c.rvRole), false);
    cfgSave();
    haWsRestart();
    rvRestart();
    if (roleChanged) uiRebuild();   // 本机角色变更 → 按权限重新过滤可见页
    if (wifiChanged) s_needWifiRestart = true;
    s_srv.send(200, "text/html; charset=utf-8", pageWrap("网络与HA",
        navBar() + "<div class='card'><h2>已保存</h2><p><small>" +
        String(wifiChanged ? "WiFi 正在重连…" : "已即时生效") + "</small></p><a class='btn' href='/cfg'>返回</a></div>"));
}

static void handleSave() {
    if (!guard()) return;
    if (s_srv.hasArg("pc")) saveDesign();
    else saveCfg();
}

// ---------------- OTA ----------------
static void handleUpdatePage() {
    if (!guard()) return;
    String body = navBar("ota") + "<div class='card'><h2>OTA 升级</h2>"
        "<p><small>选择编译产物 <b>ESP32_4848S040_Dashboard.ota.bin</b>（应用镜像）。写入备用分区，失败可回滚。</small></p>"
        "<form method='post' action='/update' enctype='multipart/form-data'>"
        "<input type='file' name='fw' accept='.bin'><button>开始升级</button></form></div>";
    s_srv.send(200, "text/html; charset=utf-8", pageWrap("OTA", body));
}
static void handleUpload() {
    HTTPUpload &up = s_srv.upload();
    if (up.status == UPLOAD_FILE_START) {
        Serial.printf("[OTA] 开始：%s\n", up.filename.c_str());
        if (!Update.begin(UPDATE_SIZE_UNKNOWN)) Update.printError(Serial);
    } else if (up.status == UPLOAD_FILE_WRITE) {
        if (Update.write(up.buf, up.currentSize) != up.currentSize) Update.printError(Serial);
    } else if (up.status == UPLOAD_FILE_END) {
        if (Update.end(true)) {
            Serial.printf("[OTA] 完成 %u 字节，2 秒后重启\n", up.totalSize);
            s_rebootAt = millis() + 2000;
        } else Update.printError(Serial);
    }
}
static void handleUpdateDone() {
    if (!guard()) return;
    bool ok = !Update.hasError();
    s_srv.send(200, "text/html; charset=utf-8", pageWrap("OTA",
        navBar("ota") + "<div class='card'><h2>" + String(ok ? "升级成功" : "升级失败") + "</h2><p><small>" +
        String(ok ? "设备重启中…约 30 秒后刷新。" : "请检查固件文件。") + "</small></p><a class='btn' href='/update'>返回</a></div>"));
}
static void handleReboot() {
    if (!guard()) return;
    s_srv.send(200, "text/html; charset=utf-8", pageWrap("重启", navBar() + "<div class='card'><p><small>设备重启中…</small></p></div>"));
    s_rebootAt = millis() + 1000;
}
static void handleStatus() {
    String j = "{\"wifi\":" + String(app.wifiUp ? "true" : "false") +
               ",\"ip\":\"" + app.ip + "\",\"ha_live\":" + String(haWsLive() ? "true" : "false") +
               ",\"ha_blocked\":" + String(haWsAuthBlocked() ? "true" : "false") +
               ",\"ha_count\":" + String(haRegCount()) +
               ",\"rv\":\"" + rvStateStr() + "\",\"rv_host\":\"" + app.cfg.rvHost + ":" + String(app.cfg.rvPort) +
               "\",\"rv_en\":" + String(app.cfg.rvEnable ? "true" : "false") +
               ",\"rv_dbg\":\"" + rvDebug() + "\"" +
               ",\"heap\":" + String(ESP.getFreeHeap()) + ",\"ver\":\"" FW_VERSION "\"}";
    s_srv.send(200, "application/json", j);
}

// ---------------- HA 实体搜索（设备代理拉取 /api/states，浏览器无 CORS 问题） ----------------
// PSRAM 分配器：HA 实体可达数千个（/api/states 响应 >1MB），解析文档放 PSRAM 避免内部堆 OOM
struct PsramAlloc {
    void *allocate(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
    void deallocate(void *p) { heap_caps_free(p); }
    void *reallocate(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
};

// 异步实体拉取：后台任务下载+解析+构建 PSRAM 缓存（不阻塞主循环，远程触摸/WS 不受影响），
// 前端点击立即返回 → 轮询进度 → 完成后秒取缓存。
static volatile int s_entState = 0;      // 0 idle 1 running 2 done 3 error
static char  s_entErr[72] = "";
static char *s_entJson = nullptr; static size_t s_entLen = 0, s_entCap = 0;
static int   s_entCount = 0;
static TaskHandle_t s_entTask = nullptr;

static bool entAppend(const char *s, size_t n) {
    if (s_entLen + n + 1 > s_entCap) {
        size_t nc = s_entCap ? s_entCap * 2 : 65536;
        while (nc < s_entLen + n + 1) nc *= 2;
        char *np = (char *)heap_caps_realloc(s_entJson, nc, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!np) return false;
        s_entJson = np; s_entCap = nc;
    }
    memcpy(s_entJson + s_entLen, s, n); s_entLen += n; s_entJson[s_entLen] = 0;
    return true;
}
static void entFail(const char *m) { strncpy(s_entErr, m, sizeof(s_entErr) - 1); s_entErr[sizeof(s_entErr) - 1] = 0; s_entState = 3; }

static void haEntTask(void *) {
    WiFiClientSecure sc; WiFiClient tc;
    bool ssl = haWsTls();
    if (ssl) sc.setInsecure();
    HTTPClient http;
    String url = String(ssl ? "https://" : "http://") + haWsHost() + ":" + haWsPort() + "/api/states";
    bool begun = ssl ? http.begin(sc, url) : http.begin(tc, url);
    Serial.printf("[ENT] begin=%d ssl=%d heap=%u\n", begun, ssl, ESP.getFreeHeap());
    if (!begun) { entFail("begin 失败"); goto done; }
    http.setTimeout(20000);
    http.addHeader("Authorization", String("Bearer ") + app.cfg.haToken);
    {
        int rc = http.GET();
        Serial.printf("[ENT] GET rc=%d heap=%u\n", rc, ESP.getFreeHeap());
        if (rc != 200) { http.end(); entFail((String("HA 返回 ") + rc + (rc == 403 ? "（地址/协议错误或 IP 被封）" : "")).c_str()); goto done; }
        JsonDocument filter;
        JsonArray fa = filter.to<JsonArray>();
        JsonObject fo = fa.add<JsonObject>();
        fo["entity_id"] = true; fo["state"] = true;
        JsonObject at = fo["attributes"].to<JsonObject>();
        at["friendly_name"] = true; at["unit_of_measurement"] = true;
        int sz = http.getSize();
        if (sz <= 0 || sz > 1600000) { http.end(); entFail("响应过大或无长度"); goto done; }
        char *raw = (char *)heap_caps_malloc((size_t)sz + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!raw) { http.end(); entFail("内存不足"); goto done; }
        WiFiClient *st = http.getStreamPtr();
        int got = 0; uint32_t t0 = millis();
        while (got < sz && millis() - t0 < 25000) {
            int av = st->available();
            if (av > 0) { int r = st->read((uint8_t *)raw + got, min(av, sz - got)); if (r > 0) { got += r; t0 = millis(); if ((got & 0xFFFF) < 4096) vTaskDelay(1); } }
            else if (!st->connected()) break;
            else delay(1);
        }
        raw[got] = 0; http.end();
        Serial.printf("[ENT] read got=%d/%d heap=%u\n", got, sz, ESP.getFreeHeap());
        BasicJsonDocument<PsramAlloc> doc(65536);
        DeserializationError err = deserializeJson(doc, raw, (size_t)got, DeserializationOption::Filter(filter));
        heap_caps_free(raw);
        Serial.printf("[ENT] parse err=%d n=%u\n", (int)err.code(), (unsigned)doc.as<JsonArray>().size());
        if (err) { entFail("JSON 解析失败"); goto done; }
        if (!entAppend("[", 1)) { entFail("缓存内存不足"); goto done; }
        int n = 0; char buf[768];
        for (JsonObject o : doc.as<JsonArray>()) {
            if (n >= 3000) break;
            const char *id = o["entity_id"] | "";
            if (!id[0]) continue;
            const char *nm = o["attributes"]["friendly_name"] | "";
            const char *stt = o["state"] | "";
            const char *un = o["attributes"]["unit_of_measurement"] | "";
            char *p = buf; char *end = buf + sizeof(buf) - 8;
            auto put = [&](char c) { if (p < end) *p++ = c; };
            auto puts = [&](const char *s) { while (*s && p < end) *p++ = *s++; };
            auto esc = [&](const char *s, int maxcp) {
                int c = 0;
                for (const char *q = s; *q && p < end && (maxcp <= 0 || c < maxcp);) {
                    int len = (*q < 0x80) ? 1 : ((*q & 0xE0) == 0xC0) ? 2 : ((*q & 0xF0) == 0xE0) ? 3 : 4;
                    if (*q == '"' || *q == '\\') { put('\\'); put(*q); q++; }
                    else if ((uint8_t)*q < 0x20) { put(' '); q++; }
                    else { for (int i = 0; i < len && q[i] && p < end; i++) *p++ = q[i]; q += len; }
                    c++;
                }
            };
            puts(n ? ",{\"id\":\"" : "{\"id\":\"");
            esc(id, 0);
            puts("\",\"name\":\""); esc(nm, 30);
            puts("\",\"state\":\""); esc(stt, 20);
            puts("\",\"unit\":\""); esc(un, 12);
            puts("\"}");
            *p = 0;
            if (!entAppend(buf, (size_t)(p - buf))) { entFail("缓存内存不足"); goto done; }
            n++; s_entCount = n;
        }
        if (!entAppend("]", 1)) { entFail("缓存内存不足"); goto done; }
        s_entState = 2;
    }
done:
    s_entTask = nullptr;
    vTaskDelete(nullptr);
}

static void handleHaEntities() {
    if (!guard()) return;
    bool start = s_srv.hasArg("start");
    if (s_entState == 2 && !start) {          // 缓存秒取
        s_srv.setContentLength(s_entLen);
        s_srv.send(200, "application/json", "");
        size_t off = 0;
        while (off < s_entLen) { size_t n = min((size_t)4096, s_entLen - off); s_srv.sendContent(s_entJson + off, n); off += n; }
        return;
    }
    if (start) {
        if (s_entState == 1) { s_srv.send(200, "application/json", "{\"state\":1}"); return; }
        if (!app.cfg.haToken[0]) { s_srv.send(200, "application/json", "{\"err\":\"未配置 HA 令牌\"}"); return; }
        if (s_entJson) { heap_caps_free(s_entJson); s_entJson = nullptr; }
        s_entLen = 0; s_entCap = 0; s_entCount = 0; s_entErr[0] = 0;
        s_entState = 1;
        haWsClose();   // 释放原生 WS 的 TLS 缓冲，避免与拉取并发 TLS 耗尽内部堆致握手挂起
        // pin core1：core0 有 LCD/WiFi 高优先级任务会饿死优先级 0 任务；core1 主循环(优先级1) delay 让出时本任务(0)推进
        xTaskCreatePinnedToCore(haEntTask, "haEnt", 8192, nullptr, 0, &s_entTask, 1);
        s_srv.send(200, "application/json", "{\"state\":1}");
        return;
    }
    String j = "{\"state\":" + String(s_entState);
    if (s_entState == 3) j += ",\"err\":\"" + String(s_entErr) + "\"";
    j += "}";
    s_srv.send(200, "application/json", j);
}
static void handleHaEntitiesProgress() {
    if (!guard()) return;
    String j = "{\"state\":" + String(s_entState) + ",\"count\":" + String(s_entCount);
    if (s_entState == 3) j += ",\"err\":\"" + String(s_entErr) + "\"";
    j += "}";
    s_srv.send(200, "application/json", j);
}
bool webCfgEntBusy() { return s_entState == 1; }

// ---------------- HA 连通性诊断 ----------------
static void handleHaTest() {
    if (!guard()) return;
    WiFiClientSecure sc; WiFiClient tc;
    bool ssl = haWsTls();
    if (ssl) sc.setInsecure();
    HTTPClient http;
    String url = String(ssl ? "https://" : "http://") + haWsHost() + ":" + haWsPort() + "/api/";
    String j = "{\"host\":\"" + String(haWsHost()) + "\",\"port\":" + String(haWsPort()) + ",\"tls\":" + String(ssl ? "true" : "false");
    bool begun = ssl ? http.begin(sc, url) : http.begin(tc, url);
    if (!begun) { j += ",\"err\":\"begin 失败\"}"; s_srv.send(200, "application/json", j); return; }
    http.setTimeout(6000);
    http.addHeader("Authorization", String("Bearer ") + app.cfg.haToken);
    int rc = http.GET();
    String body = rc > 0 ? http.getString() : "";
    http.end();
    body = body.substring(0, 120);
    body.replace("\\", "\\\\"); body.replace("\"", "\\\"");   // 转义后再嵌入 JSON，否则前端解析失败误报"测试失败"
    body.replace("\n", " "); body.replace("\r", " ");
    j += ",\"code\":" + String(rc) + ",\"body\":\"" + body + "\"}";
    s_srv.send(200, "application/json", j);
}

// ---------------- 屏幕快照（BMP，用于远程核对显示/乱码） ----------------
static void handleShot() {
    if (!guard()) return;
    const uint16_t *rvfb = rvFrameBuf();   // 远程画面接管时快照远程帧
    const lv_color_t *fb = rvfb ? (const lv_color_t *)rvfb : (const lv_color_t *)uiFrameBuf();
    if (!fb) { s_srv.send(500, "text/plain", "no fb"); return; }
    const int W = SCR_W, H = SCR_H;
    uint32_t rowBytes = W * 3, imgSize = rowBytes * H, fileSize = 54 + imgSize;
    uint8_t hdr[54] = { 0 };
    hdr[0] = 'B'; hdr[1] = 'M';
    memcpy(hdr + 2, &fileSize, 4);
    uint32_t off = 54; memcpy(hdr + 10, &off, 4);
    uint32_t dib = 40; memcpy(hdr + 14, &dib, 4);
    memcpy(hdr + 18, &W, 4); memcpy(hdr + 22, &H, 4);
    hdr[26] = 1; hdr[28] = 24;
    memcpy(hdr + 34, &imgSize, 4);
    s_srv.setContentLength(fileSize);
    s_srv.send(200, "image/bmp", "");
    s_srv.sendContent((const char *)hdr, 54);
    static uint8_t row[SCR_W * 3];
    for (int y = H - 1; y >= 0; y--) {
        for (int x = 0; x < W; x++) {
            uint16_t c = fb[y * W + x].full;
            row[x * 3 + 0] = (c & 0x1F) << 3;
            row[x * 3 + 1] = ((c >> 5) & 0x3F) << 2;
            row[x * 3 + 2] = ((c >> 11) & 0x1F) << 3;
        }
        s_srv.sendContent((const char *)row, rowBytes);
        if ((y & 63) == 0 && !rvActive()) lv_timer_handler();
    }
    s_srv.sendContent("");
}

// ---------------- 远程 WebView 进入/退出 ----------------
static void handleRv() {
    if (!guard()) return;
    String a = s_srv.arg("action");
    if (a == "enter") rvStartManual();
    else if (a == "exit") rvExitToNative(true);
    s_srv.send(200, "application/json", String("{\"rv\":\"") + rvStateStr() + "\"}");
}

// 代理渲染服务 /roles，供终端角色下拉
static void handleRvRoles() {
    if (!guard()) return;
    HTTPClient http;
    String url = String("http://") + app.cfg.rvHost + ":" + String(app.cfg.rvPort) + "/roles";
    http.begin(url);
    http.setTimeout(3000);
    int code = http.GET();
    String body = (code == 200) ? http.getString() : String("{\"roles\":[]}");
    http.end();
    if (code != 200 || body.indexOf("roles") < 0) body = "{\"roles\":[]}";
    s_srv.send(200, "application/json", body);
}

void webCfgBegin() {
    newSession();
    s_srv.on("/login", HTTP_ANY, handleLogin);
    s_srv.on("/", handleRoot);
    s_srv.on("/cfg", handleCfg);
    s_srv.on("/design", handleDesign);
    s_srv.on("/scan", handleScan);
    s_srv.on("/save", HTTP_POST, handleSave);
    s_srv.on("/update", HTTP_GET, handleUpdatePage);
    s_srv.on("/update", HTTP_POST, handleUpdateDone, handleUpload);
    s_srv.on("/reboot", handleReboot);
    s_srv.on("/status", handleStatus);
    s_srv.on("/ha_entities", handleHaEntities);
    s_srv.on("/ha_entities_progress", handleHaEntitiesProgress);
    s_srv.on("/ha_test", handleHaTest);
    s_srv.on("/shot", handleShot);
    s_srv.on("/rv", handleRv);
    s_srv.on("/rv_roles", handleRvRoles);
    const char *hdrs[] = { "Cookie" };
    s_srv.collectHeaders(hdrs, 1);
    s_srv.begin();
    Serial.println("[WEB] 配置服务已启动 :80");
}

void webCfgLoop() { s_srv.handleClient(); }
