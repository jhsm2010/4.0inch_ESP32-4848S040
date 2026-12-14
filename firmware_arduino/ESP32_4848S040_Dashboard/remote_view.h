#pragma once
#include <stdint.h>

// 远程 WebView 客户端：连接局域网渲染服务（webview_server，无头 Chromium 打开 HA），
// 接收 JPEG 帧直接刷屏（绕过 LVGL），GT911 触摸坐标回传注入浏览器。
// 断流自动回退原生 LVGL 界面并后台重试；左上角长按 2.5s 手动退回原生界面。
void        rvBoot();            // setup 末尾调用：按配置决定是否开机直连
void        rvLoop();            // 主循环每轮调用
bool        rvActive();          // true = 远程画面接管显示（主循环跳过 lv_timer_handler）
void        rvStartManual();     // 设置页按钮 / 网页 /rv?action=enter
void        rvExitToNative(bool manual);   // 退回原生界面；manual=true 停止自动重连
void        rvRestart();         // 配置变更后重连（清除手动退出标记）
const uint16_t *rvFrameBuf();    // 当前远程帧 RGB565（供 /shot），未激活返回 nullptr
const char *rvStateStr();        // "off" / "connect" / "live"
const char *rvDebug();           // 诊断字符串（/status）