#pragma once
#include <Arduino.h>

// LVGL 界面：顶栏 + 底部五页（主页/环境/控制/能源/设置），全部固定布局不滚动。
void uiInit();
void uiRebuild();
void uiTickTime(const char *hhmm, const char *date);
void uiSetWeather();
void uiRefreshHa(int idx);
void uiSetRelay(int i, bool on);
void uiSetNet(bool wifiUp, int rssi, bool haLive);
void uiSetStatus(const char *ssid, const char *ip, bool haLive);

// 可选图标子集（Web 设计下拉用）：icon=0 自动按实体，1..N 取子集
int         uiIconCount();
const char *uiIconLabel(int i);
const char *uiIconCp(int i);   // 0/越界返回 nullptr（调用方回落 entIcon）

// 事件回调（由主程序注册）
typedef void (*UiHaToggleFn)(const char *entity);
typedef void (*UiRelayFn)(int i);
typedef void (*UiVoidFn)();
typedef void (*UiBrightnessFn)(int pct);
void uiSetCallbacks(UiHaToggleFn ha, UiRelayFn relay, UiVoidFn alloff, UiVoidFn reboot, UiBrightnessFn bl);

// 当前整屏帧缓冲（RGB565，480x480），供网页 /shot 快照核对显示
const uint16_t *uiFrameBuf();