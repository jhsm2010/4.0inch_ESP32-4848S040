#pragma once

// ---------------------------------------------------------------------------
// ESP32-4848S040 4.0 寸 480x480 触摸中控面板（Arduino 路线）
// 硬件引脚来自厂家 Demo（验证 OK）；页面/HA 实体框架参考 T5_Dashboard
// ---------------------------------------------------------------------------

#define FW_VERSION   "2.6.0"
#define DEVICE_NAME  "ESP32-4848S040"

// 远程 WebView 渲染服务（webview_server，HA 主机 Add-on）默认值
#define RV_ENABLE_DEFAULT 1
#define RV_HOST_DEFAULT   "192.168.1.100"
#define RV_PORT_DEFAULT   8099

// 网页配置密码默认值（可在网页改，存 NVS）
#define WEB_CFG_PASS_DEFAULT "123456"

// 配网热点
#define AP_SSID "ESP32-4848S040"
#define AP_PASS "12345678"

// 时区 / NTP
#define TZ_INFO     "CST-8"
#define NTP_SERVER1 "ntp.aliyun.com"
#define NTP_SERVER2 "ntp.tencent.com"
#define NTP_SERVER3 "pool.ntp.org"

// 天气（Open-Meteo 免 Key）示例城市
#define WEATHER_LAT  "39.9000"
#define WEATHER_LON  "116.4000"
#define WEATHER_CITY "示例城市"
#define WEATHER_TZ   "Asia%2FShanghai"

// 刷新间隔
#define WEATHER_INTERVAL_MS (15UL * 60UL * 1000UL)
#define HA_RESYNC_MS        (10UL * 60UL * 1000UL)  // WS 在线时 REST 兜底
#define HA_FALLBACK_MS      (60UL * 1000UL)         // WS 掉线轮转兜底
#define NET_INTERVAL_MS     (10UL * 1000UL)

// 引脚（厂家 Demo 验证）
#define PIN_BL      38
#define PIN_RELAY1  40
#define PIN_RELAY2  2
#define PIN_RELAY3  1
#define TOUCH_SDA   19
#define TOUCH_SCL   45

// 屏幕几何
#define SCR_W 480
#define SCR_H 480
#define TOP_H 52
#define TAB_H 60

// 配色（深色曜石 + 天蓝主色）
#define COL_BG      0x070B14
#define COL_CARD    0x101828
#define COL_LINE    0x1E293B
#define COL_TXT     0xF8FAFC
#define COL_SUB     0x8FA3BF
#define COL_DIM     0x7D8FA9
#define COL_ACC     0x38BDF8
#define COL_ON      0x0369A1
#define COL_GOOD    0x34D399
#define COL_WARN    0xFBBF24
#define COL_BAD     0xFB7185
#define COL_BADBG   0x2A1220

// ---------------------------------------------------------------------------
// HA 实体（与 T5_Dashboard 一致，按显示顺序）
// ---------------------------------------------------------------------------
struct HaEntityDef { const char *entity; const char *label; };
static const HaEntityDef HA_ENTITY_LIST[] = {
    { "sensor.example_living_temperature",                   "客厅温度" },
    { "sensor.example_living_humidity",             "客厅湿度" },
    { "sensor.example_pm25",                           "PM2.5" },
    { "sensor.example_plug_power",       "打印机功率" },
    { "sensor.example_plug_energy_today","今日用电" },
    { "sensor.example_illumination",                             "网关光照" },
    { "sensor.ups_battery_charge",                                                 "UPS 电量" },
    { "switch.example_living_light",                                                  "客厅顶灯" },
    { "switch.example_bedroom_light",                                                   "主卧顶灯" },
};
#define HA_ENTITY_COUNT (int)(sizeof(HA_ENTITY_LIST) / sizeof(HA_ENTITY_LIST[0]))
#define HA_IDX_TEMP   0
#define HA_IDX_HUMI   1
#define HA_IDX_PM25   2
#define HA_IDX_POWER  3
#define HA_IDX_ENERGY 4
#define HA_IDX_ILLUM  5
#define HA_IDX_UPS    6
#define HA_IDX_LIVING 7
#define HA_IDX_BED    8