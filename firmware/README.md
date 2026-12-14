# ESP32-4848S040 4.0 寸智能中控面板固件

基于 **ESPHome + LVGL** 的 480×480 触摸中控面板固件，页面框架参考 `T5_Dashboard`
（顶栏 + 底部导航 + 天气/环境/控制/能源/设置五页），HA 实体清单与 T5 保持一致。

- **远程 OTA**：ESPHome 原生 OTA（命令行 / HA ESPHome 集成）+ 网页上传 OTA，双通道
- **Web 配置**：浏览器打开 `http://<设备IP>/` 即可查看状态、控制实体、上传固件升级；
  首次配网走 captive portal 热点
- **加入 ESPHome / Home Assistant**：原生 API（加密），HA 自动发现设备；
  同时把 HA 里的传感器/开关导入面板实时显示与反向控制
- **界面**：LVGL 9 深色主题，中文黑体 + Material Design 图标，触摸翻页

## 硬件与引脚（来自厂家 Demo，已验证）

| 功能 | 引脚 |
| --- | --- |
| 主控 | ESP32-S3-WROOM-1 **N16R8**（16MB Flash + 8MB Octal PSRAM） |
| 屏幕 | ST7701S，16bit RGB：R[11,12,13,14,0] G[8,20,3,46,9,10] B[4,5,6,7,15] |
| RGB 时序 | DE=18, HSYNC=16, VSYNC=17, PCLK=21（12MHz） |
| 屏幕初始化 SPI | CS=39, SCK=48, MOSI=47（MODE3, 2MHz） |
| 背光 PWM | GPIO38（LEDC，可调亮度） |
| 触摸 GT911 | I2C SDA=19, SCL=45（地址 0x5D，INT/RST 未接） |
| 继电器 ×3 | GPIO40 / GPIO2 / GPIO1 |
| 调试串口 | UART0（GPIO43/44，板载 CH340） |

> GPIO19/20 与 S3 原生 USB 复用，本板走 CH340 串口，编译时的相关 WARNING 可忽略。
> 显示模型 `GUITION-4848S040` 已含 180° 镜像，触摸方向默认即可；若你的批次触摸反向，
> 改 `touchscreen.transform` 的 `mirror_x/mirror_y`。若红蓝颠倒，改 `color_order: RGB`。

## 目录结构

```
firmware/
├── esp32-4848s040.yaml     主配置（硬件 + HA 实体 + LVGL 界面 + 天气）
├── weather_helper.h        Open-Meteo 天气码 → 中文/图标
├── secrets.example.yaml    密钥模板（复制为 secrets.yaml 填写）
├── secrets.yaml            本机密钥（已 gitignore，不入库）
├── fonts/                  中文黑体 + MDI 图标字体 + 自动生成的字形子集
├── bin/                    已编译固件（factory=整片首刷，ota=网页/远程升级；不入库）
├── tools/
│   ├── build.ps1           一键构建（自动镜像到英文路径，绕开中文路径问题）
│   └── make_glyphs.py      扫描文案生成中文字形子集（改文案后重跑）
└── README.md
```

## 快速开始

1. **填密钥**：复制 `secrets.example.yaml` 为 `secrets.yaml`，填 WiFi、生成 API 密钥、
   设置 OTA 密码与网页账号（默认 admin / 123456）。
2. **首次烧录（USB）**：设备连电脑，设备管理器确认串口号：

   ```powershell
   pwsh -File tools/build.ps1 run -Port COM11
   ```

   若无法自动进入下载模式：按住 BOOT 再按一下 RST 后松开 BOOT。
   不想本机编译时，可直接用已编译好的整片固件（`bin/firmware.factory.bin`）：

   ```powershell
   & C:\Users\Administrator\esphome-venv\Scripts\python.exe -m esptool --chip esp32s3 -p COM11 -b 460800 write_flash 0x0 bin\firmware.factory.bin
   ```
3. **后续远程 OTA**（三选一）：
   - 命令行：`pwsh -File tools/build.ps1 ota -Device 192.168.1.120`
   - HA：ESPHome 集成里点该设备的「更新」
   - 网页：浏览器打开 `http://<设备IP>/` → OTA 页上传 `bin/firmware.ota.bin`
     （自行编译时为构建目录下 `build/firmware.ota.bin`）
4. **加入 HA**：HA → 设置 → 设备与服务 → 添加集成 → ESPHome，输入设备 IP；
   或等待自动发现。导入的 HA 实体（顶灯等）需要设备已在 HA 注册后才生效。

> **Windows 中文路径注意**：ESPHome 的 FreeType 打不开中文路径下的字体，
> 直接在本目录跑 `esphome compile` 会报字体错误。请一律用 `tools/build.ps1`
> （自动镜像到 `%LOCALAPPDATA%\esphome-build\esp32-4848s040` 再编译）。
> Linux / HA ESPHome 加载项无此限制，可直接用本目录 YAML。

## 网页配置说明

- 地址 `http://<设备IP>/`，账号见 `secrets.yaml`（digest 认证）。
- 页面可看 WiFi/IP/HA 连接状态、控制所有实体（继电器、背光、导入的顶灯）、
  查看日志、**上传固件 OTA**。
- 首次连不上 WiFi 时设备开热点 `ESP32-4848S040`（密码见 secrets），
  手机/电脑连上后自动弹出配网页，填 WiFi 即可。
- WiFi、HA 实体等「配置」在 YAML 的 `substitutions` 与 `secrets.yaml` 中修改后 OTA；
  网页端侧重状态查看 / 控制 / 升级（ESPHome 的配置模型是 YAML 即配置）。

## 界面与页面

| 页面 | 内容 |
| --- | --- |
| 主页 | 大时钟 + 日期星期；示例城市实时天气（Open-Meteo 免 Key）：图标/温度/体感/湿度/风速；未来三天 |
| 环境 | 客厅温度、客厅湿度、PM2.5、网关光照、UPS 电量（进度条） |
| 控制 | 客厅顶灯、主卧顶灯（HA 导入，状态实时回显）+ 板载继电器 1/2/3 + 全部关闭 |
| 能源 | 打印机功率（环形仪表）、今日用电、UPS 电量 |
| 设置 | WiFi/IP/HA 状态/固件版本、背光亮度滑条、重启设备 |

顶栏：时间 + 日期 + WiFi 信号图标（按强度变色）+ HA 连接图标（连接变绿）。
HA 实体状态变化经原生 API **实时推送上屏**，无需轮询。

## 常用修改

- **换 HA 实体**：改 YAML 顶部 `substitutions` 里的 `ha_*`，重新编译 OTA。
- **改界面文案**：改 YAML / `weather_helper.h` 后必须重跑
  `python tools/make_glyphs.py` 再生成字形子集，否则新字显示为方框。
- **换城市天气**：改 `substitutions` 的 `weather_lat/lon/city`。
- **亮度默认值**：设置页滑条；背光状态掉电记忆（RESTORE_DEFAULT_ON）。
- **触摸/颜色方向**：见上文硬件说明。

## 已验证

- `esphome config` 校验通过（ESPHome 2026.11.3，esp-idf 5.5.6 框架）
- 完整编译通过：应用 1.6MB（OTA 应用分区 7.9MB，余量 80%），RAM 占用 34.7%
- `bin/` 内固件即该配置编译产物；ESP-IDF 框架包已预置到本机 ESPHome 缓存
  （`%LOCALAPPDATA%\esphome\Cache\idf\dist\`），本机构建不再依赖 GitHub 直连
- **实机验证（COM15 首刷）**：setup 成功、LVGL 界面渲染、GT911 触摸 I2C 正常、
  WiFi 失败后 1 分钟自动开启配网热点 `ESP32-4848S040`

## 实机排障记录（踩坑必读）

1. **串口无日志 + 9 秒复位循环**：ESPHome 2026.x 在 S3 上默认控制台走
   USB-Serial-JTAG（GPIO19/20），本板调试口是 CH340→UART0，bootloader 日志
   打到没接线的 USB 口导致阻塞复位。已在 YAML 固定 `logger.hardware_uart: UART0`。
2. **setup 阶段 assert(vPortExitCritical) 崩溃**：亮度滑条 on_value 与背光
   on_state 互相触发形成递归（含 transition 分配），栈溢出破坏堆锁。
   已改为滑条单向控制背光、去掉 transition；**不要再加双向同步**。
3. **画面倒置 / 不满屏 / 触摸错位**：ESPHome 模型 `GUITION-4848S040` 自带
   180° 镜像，而厂家 Demo 为 rotation 0。已在 display 覆盖
   `transform: mirror_x/y: false`、PCLK 改 11MHz 与 Demo 一致。
   触摸 gt911 **保持 mirror_x/y: false**（实测加镜像会上下左右全反、
   底部导航点不到）；五页 `scrollbar_mode: "OFF"` + `scroll_dir: NONE`
   消除滚动条，主页布局压缩到内容区内保证满屏不溢出。

## 实时刷新（WebSocket / 事件推送）

- 网页端：`web_server.version: 3`，状态 / 日志 / 控制全部经 **WebSocket**
  即时推送，无轮询。
- 屏幕端：HA 实体经原生 API _subscribe_ 推送，`on_value` 事件直接
  `lvgl.*.update` 重绘；LVGL 全帧缓冲驻留 PSRAM、16ms（60fps）刷新周期。
- 时钟 1s tick；天气 15min 拉取（Open-Meteo 免 Key）；WiFi 信号 30s。