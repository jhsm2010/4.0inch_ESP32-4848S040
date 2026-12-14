#include "weather.h"
#include "app_state.h"
#include "config.h"
#include "ui.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>

const char *weatherText(int c) {
    switch (c) {
        case 0: return "晴";
        case 1: return "基本晴";
        case 2: return "多云";
        case 3: return "阴";
        case 45: case 48: return "雾";
        case 51: case 53: case 55: return "毛毛雨";
        case 56: case 57: return "冻毛毛雨";
        case 61: return "小雨";
        case 63: return "中雨";
        case 65: return "大雨";
        case 66: case 67: return "冻雨";
        case 71: return "小雪";
        case 73: return "中雪";
        case 75: return "大雪";
        case 77: return "米雪";
        case 80: case 81: case 82: return "阵雨";
        case 85: case 86: return "阵雪";
        case 95: return "雷阵雨";
        case 96: case 99: return "雷暴伴冰雹";
        default: return "未知";
    }
}

const char *weatherIcon(int c) {
    switch (c) {
        case 0: case 1: return "\U000F0599";
        case 2: return "\U000F0595";
        case 3: return "\U000F0590";
        case 45: case 48: return "\U000F0591";
        case 51: case 53: case 55: case 56: case 57:
        case 61: case 63: case 66: case 67:
        case 80: case 81: case 82: return "\U000F0597";
        case 65: return "\U000F0596";
        case 71: case 73: case 75: case 77:
        case 85: case 86: return "\U000F0598";
        case 95: case 96: case 99: return "\U000F067E";
        default: return "\U000F0590";
    }
}

void weatherFetch() {
    if (WiFi.status() != WL_CONNECTED) return;
    WiFiClientSecure cli;
    cli.setInsecure();
    HTTPClient http;
    String url = String("https://api.open-meteo.com/v1/forecast?latitude=") + app.cfg.wxLat +
                 "&longitude=" + app.cfg.wxLon +
                 "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m"
                 "&daily=weather_code,temperature_2m_max,temperature_2m_min&timezone=" + WEATHER_TZ +
                 "&forecast_days=4";
    if (!http.begin(cli, url)) return;
    http.setTimeout(8000);
    int rc = http.GET();
    if (rc != 200) { http.end(); Serial.printf("[WX] HTTP %d\n", rc); return; }
    String body = http.getString();
    http.end();
    JsonDocument doc;
    if (deserializeJson(doc, body)) { Serial.println("[WX] JSON 解析失败"); return; }
    JsonObject cur = doc["current"];
    if (cur.isNull()) return;
    app.wx.temp = cur["temperature_2m"] | 0.0f;
    app.wx.humidity = cur["relative_humidity_2m"] | 0.0f;
    app.wx.feels = cur["apparent_temperature"] | 0.0f;
    app.wx.wind = cur["wind_speed_10m"] | 0.0f;
    app.wx.code = cur["weather_code"] | 0;
    JsonArray dc = doc["daily"]["weather_code"];
    JsonArray dmax = doc["daily"]["temperature_2m_max"];
    JsonArray dmin = doc["daily"]["temperature_2m_min"];
    static const char *LBL[3] = { "明天", "后天", "大后天" };
    for (int i = 0; i < 3; i++) {
        strncpy(app.wx.days[i].label, LBL[i], sizeof(app.wx.days[i].label) - 1);
        app.wx.days[i].code = dc[i + 1] | 0;
        app.wx.days[i].tmax = dmax[i + 1] | 0.0f;
        app.wx.days[i].tmin = dmin[i + 1] | 0.0f;
    }
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    snprintf(app.wx.updated, sizeof(app.wx.updated), "%02d:%02d", t.tm_hour, t.tm_min);
    app.wx.valid = true;
    uiSetWeather();
    Serial.println("[WX] 天气已更新");
}