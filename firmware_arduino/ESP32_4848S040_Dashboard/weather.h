#pragma once
// Open-Meteo 天气：实时 + 未来三天；WMO 码 → 中文 / MDI 图标
void weatherFetch();
const char *weatherText(int code);
const char *weatherIcon(int code);   // 返回 MDI 码点（UTF-8 字符串）