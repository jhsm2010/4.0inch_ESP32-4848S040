#pragma once
#include <Arduino.h>
#include "config.h"

struct WeatherDay { char label[16]; int code; float tmin; float tmax; };
struct WeatherInfo {
    bool  valid;
    float temp, feels, humidity, wind;
    int   code;
    WeatherDay days[3];
    char  updated[8];
};

struct HaItem {
    char entity[96];
    char state[40];
    char unit[16];
    bool ok;
};
#define HA_MAX_ENTS 96   // 动态实体注册表上限（由页面设计槽位决定，支持多页）

// 运行时配置（NVS 持久化，默认来自 secrets.h / config.h）
struct RuntimeCfg {
    char     ssid[33];
    char     pass[65];
    char     haHost[64];
    uint16_t haPort;
    uint8_t  haTls;
    char     haToken[360];
    char     haHost2[64];      // 备用地址（主地址失败自动切换）
    uint16_t haPort2;
    uint8_t  haTls2;
    bool     useStatic;
    char     ip[16], mask[16], gw[16], dns[16];
    char     webPass[33];
    char     wxCity[20];
    char     wxLat[12], wxLon[12];
    uint8_t  rvEnable;         // 远程 WebView：开机直连渲染服务
    char     rvHost[64];
    uint16_t rvPort;
    char     rvRole[24];       // 远程终端角色（会话）：决定渲染服务推送哪个独立 dashboard；空=默认会话
    char     deviceRole[64];   // 本机角色（权限分页，可多选逗号分隔）：空=管理员可见全部页
};

// ---------------------------------------------------------------------------
// 前端页面设计（Web 后台可改，NVS JSON 持久化）
// 槽位类型：0 空 / 1 只读数值 / 2 HA 开关 / 3 跳转按钮 / 4 继电器 / 5 全部关闭
//           6 图标 / 7 仪表盘 / 8 统计图表 / 9 空调遥控
// ---------------------------------------------------------------------------
#define UI_MAX_PAGES 8     // 仅作初始默认/兼容参考，实际页数无上限（动态分配）
#define UI_MAX_SLOTS 9     // 单页最多 9 槽（九宫格）；实际生效数由 page.grid 决定
#define UI_NAME_LEN  20
#define UI_LABEL_LEN 20
#define UI_ROLE_LEN  16

struct SlotCfg {
    uint8_t type;
    char    label[UI_LABEL_LEN];
    char    entity[96];   // HA entity_id（Web 端可搜索选择，也可手填）
    int8_t  target;       // 跳转目标页下标（-1=空跳转）
    uint8_t relay;        // 继电器 0..2
    uint8_t icon;         // 图标槽/按钮图标：MDI 子集下标（0=自动按实体）
    int16_t gmin, gmax;   // 仪表盘量程
};
struct PageCfg {
    uint8_t kind;       // 0 主页(时钟+天气) / 1 槽位页 / 2 设置页
    bool    visible;
    uint8_t order;
    uint8_t grid;       // 宫格数：1/2/4/6/9（0 视为 6）；决定本页生效槽位数与布局
    char    name[UI_NAME_LEN];
    char    role[UI_ROLE_LEN];   // 可见角色：空=公共(所有设备可见)，否则仅匹配 deviceRole 的设备可见
    SlotCfg slot[UI_MAX_SLOTS];
};
struct UiCfg {
    uint16_t pageCount;
    uint16_t pageCap;     // page 数组已分配容量
    PageCfg *page;        // 动态分配，无固定上限（SPIFFS 持久化）
    uint32_t colBg, colCard, colLine, colTxt, colSub, colAcc;
};

struct AppState {
    bool     wifiUp;
    bool     apMode;
    int      rssi;
    char     ip[20];
    bool     timeValid;
    HaItem   ha[HA_MAX_ENTS];
    int      haCount;
    bool     relay[3];
    WeatherInfo wx;
    RuntimeCfg  cfg;
    UiCfg       ui;
    uint32_t haPush;
};

extern AppState app;

void uiCfgDefault();
void uiCfgLoad();
void uiCfgSave();

// 动态实体注册表：从页面设计槽位收集去重后的 entity_id，HA 订阅/REST/刷新共用
void        haRegRebuild();
int         haRegCount();
int         haRegFind(const char *entity);   // 未找到返回 -1
const char *haRegEntity(int i);