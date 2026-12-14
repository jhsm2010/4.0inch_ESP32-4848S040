#pragma once
// Open-Meteo WMO weather code -> 中文描述 / MDI 图标
// 码点已用 fontTools 校验存在于 materialdesignicons-webfont.ttf
#include <string>

static const char *weather_text(int c) {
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

static const char *weather_icon(int c) {
  switch (c) {
    case 0: case 1: return "\U000F0599";            // weather-sunny
    case 2: return "\U000F0595";                    // weather-partly-cloudy
    case 3: return "\U000F0590";                    // weather-cloudy
    case 45: case 48: return "\U000F0591";          // weather-fog
    case 51: case 53: case 55: case 56: case 57:
    case 61: case 63: case 66: case 67:
    case 80: case 81: case 82: return "\U000F0597"; // weather-rainy
    case 65: return "\U000F0596";                   // weather-pouring
    case 71: case 73: case 75: case 77:
    case 85: case 86: return "\U000F0598";          // weather-snowy
    case 95: case 96: case 99: return "\U000F067E"; // weather-lightning-rainy
    default: return "\U000F0590";
  }
}