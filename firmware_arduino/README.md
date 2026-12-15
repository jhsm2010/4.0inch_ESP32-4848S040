# ESP32-4848S040 Dashboard（Arduino 路线）

4.0 寸 480×480 RGB 彩屏（ST7701S）+ GT911 触摸 + 3 继电器的 HA 中控面板。
显示/触摸/LVGL 驱动范式来自厂家验证 Demo；HA 实体表、网页配置与网页 OTA 框架参考 T5_Dashboard。

## 功能

- **远程 WebView（v2.3 起，开机默认形态）**：开机直接全屏显示 Home Assistant 网页——由 HA 主机上的
  渲染服务（无头 Chromium）把 480×480 画面以 JPEG 经 WebSocket 推来，面板触摸坐标回传注入浏览器，
  等同把 HA 网页装进触摸屏。左上角长按 2.5s 退回原生界面；服务断流自动回退原生 LVGL 并后台重试，恢复后自动切回。
  渲染服务见 [`../webview_server/`](../webview_server/README.md)，默认连接 `192.168.1.100:8099`（网页 `/cfg` 可改）。
- 默认五页布局（主页 / 环境 / 控制 / 能源 / 设置），480×480 满屏、无滚动条，底部标签切换（远程画面断流时的备用界面）；**页数无上限**（v2.5 起动态分配 + SPIFFS 持久化，突破原 8 页限制）
- **Web 后台设计前端页面**（`/design`）：顶部 480×480 **实时预览窗**（随当前页 / 宫格 / 槽位 / 配色即时重绘，含状态栏与底栏 mock，无需保存即可看效果）；页名 / 显隐 / 底栏顺序 / **宫格布局（单格1 / 两宫格2 / 四宫格4 / 六宫格6默认 / 九宫格9，下拉切换，超出宫格数的槽位自动隐藏）** / 主题配色预设与自定义，保存即重建屏幕，SPIFFS JSON 持久化；跳转目标含「无跳转（空）」选项；可无限增页。槽位类型 10 种：空、只读数值、HA 开关/灯、跳转按钮、继电器、全部关闭、**图标**（MDI 子集下拉或按实体自动）、**仪表盘**（lv_arc 环形表，可设上下限，环径随宫格自适应）、**统计图表**（lv_chart 折线，滚动 60 点，高度随宫格自适应）、**空调遥控**（设定温 ±、模式循环、开关，走 HA `climate` 服务）
- **按权限分页（v2.5 起，v2.6 改多选下拉）**：每页可设「可见角色」（空=公共，所有面板可见）；每台面板在 `/cfg` 以**可多选下拉**选「本机角色」（选项来自设计页已配置角色；不勾=管理员见全部）。面板只显示公共页 + 所选角色页，其余页在底栏与跳转按钮中均不可见。作用于原生设计页面
- **远程终端角色（v2.6 起，v2.7 改下拉）**：`/cfg`「终端角色」为**下拉**（选项经 `/rv_roles` 代理渲染服务 `/roles` 自动列出），连接渲染服务时以 `?role=` 上报，服务端推送该角色独立 dashboard（多终端各自不同页面，见 webview_server README §3.3 三面板示例）
- **HA 实体搜索（v2.6 异步化）**：`/design` 点「从 HA 加载实体列表」立即返回 → 后台任务拉取解析（不阻塞主循环/远程触摸）→ 前端轮询 `/ha_entities_progress` → 完成后 `/ha_entities` 秒取缓存；支持数千实体（实测 2776 个）；实体框输入关键字即搜
- HA WebSocket `subscribe_entities` 实时增量推送（裸 TCP 自实现客户端，2.0.14-cn 核心验证可靠），掉线自动重连 + REST 轮询兜底；主/备 HA 端点自动切换；403/401 自动退避 60s 防触发 HA ip_ban
- 网页配置（`/cfg`，全量移植 T5）：WiFi 扫描下拉、密码/令牌留空不改、DHCP 实际值回显、静态 IP、备用 HA 端点、天气城市/经纬度、管理密码、HA 连通测试（`/ha_test`）
- 网页 OTA：浏览器上传 `.ota.bin` 写入备用分区，失败可回滚；支持远程升级
- 屏幕快照 `/shot`（BMP）：远程核对显示效果与缺字；串口缺字审计自动报码点
- 配网兜底：WiFi 连不上自动开热点 `ESP32-4848S040` / `12345678`，浏览器打开 `192.168.4.1` 配置
- Open-Meteo 天气（免 Key）+ NTP 时钟 + 亮度滑条 + 继电器/灯开关控制
- 中文字库覆盖《现代汉语常用字表》3500 字 + 界面用字 + 单位符号/中文标点，Web 自定义文案不缺字
- 稳定性：GT911 I2C 读失败防越界（修复运行一段时间死机）、堆健康监控与极低自恢复、I2C 快速超时

## 编译（Arduino IDE 或 arduino-cli）

- 开发板：ESP32S3 Dev Module；Flash 16MB；PSRAM OPI；分区任选（工程内 `partitions.csv` 优先：双 4MB OTA）
- 厂家验证库随仓库携带在 `firmware_arduino/libraries/`（Arduino_GFX、lvgl 8.3、Touch_GT911、lv_conf.h），
  另需全局库 **ArduinoJson 7**。本机已用目录 junction 挂到 `Documents\Arduino\libraries`，Arduino IDE 直接可用；
  换机时把这三个库目录复制（或 junction）到 sketchbook 的 libraries，并把 `libraries/lv_conf.h` 复制到 libraries 根目录
- 首次使用复制 `secrets.example.h` 为 `secrets.h` 填写 WiFi 与 HA 令牌（也可全部留空，靠配网热点+网页配置）

```powershell
# 注意：--jobs 1（多 job 在本机 Drive 同步盘上会死锁）；沿用默认 build-path 以命中 LVGL 缓存
arduino-cli compile --jobs 1 --fqbn "esp32:esp32:esp32s3:FlashMode=qio,FlashSize=16M,PSRAM=opi,PartitionScheme=huge_app" ESP32_4848S040_Dashboard
arduino-cli upload -p COM15 --fqbn "esp32:esp32:esp32s3:FlashMode=qio,FlashSize=16M,PSRAM=opi,PartitionScheme=huge_app" ESP32_4848S040_Dashboard
```

首次串口烧录须**完整烧录**（bootloader 0x0 + partitions 0x8000 + boot_app0 0xe000 + app 0x10000）以统一分区表；
后续一律网页 OTA（浏览器打开设备 IP → 登录 → OTA 升级）。仅改 sketch 时 LVGL 缓存命中约 3–5 分钟；改 `lv_conf.h` 触发全量重编约 30–40 分钟。

## 网页端

| 路径 | 说明 |
|---|---|
| `/login` | 管理密码登录（默认 123456，可改） |
| `/` | 状态总览（WiFi/HA/全部实体实时值） |
| `/cfg` | 分类配置页：`?tab=net` 网络与HA（WiFi/静态IP/HA/远程服务）、`?tab=perm` 权限（本机角色多选下拉/远程终端角色+示例）、`?tab=sys` 系统（天气/管理密码） |
| `/design` | 前端页面设计器（页面/槽位/跳转/配色/实体搜索） |
| `/scan` | WiFi 扫描 JSON |
| `/ha_entities` | HA 实体列表 JSON（`?start=1` 启动异步拉取；无参且就绪时秒取缓存） |
| `/ha_entities_progress` | 异步拉取进度 `{state,count,err}`（0 idle 1 running 2 done 3 error） |
| `/ha_test` | HA 连通性诊断 |
| `/shot` | 当前屏幕 BMP 快照（远程画面接管时返回远程帧） |
| `/rv` | 远程视图控制 `?action=enter\|exit`（手动进入/退出远程画面） |
| `/update` | 网页 OTA 上传固件 |
| `/reboot` | 远程重启 |
| `/status` | JSON 状态（免登录） |

## 字体

`tools/make_fonts.py` 用 FreeType 从 simhei + MDI 离线生成 LVGL8 bpp4 字体（cn16/20/24/48、digit72、mdi24/48），
改界面文字后重跑即可（依赖 freetype-py）。

> **字体打包格式（v2.5 修复中文乱码的关键）**：LVGL8 `fmt_txt` bpp4 位图是**连续位流**——行 stride = `box_w × bpp` 比特，
> 奇数宽字形的下一行从上一行末字节的低 nibble 开始，**不做逐行字节对齐**。生成器须按行主序连续拼 nibble，
> 不能逐行填充到 `(w+1)//2` 字节（否则偶数宽字符清晰、奇数宽字符斜切乱码）。

## 关键硬件参数（厂家 Demo 验证）

- RGB：CS39 SCK48 SDA47 DE18 VSYNC17 HSYNC16 PCLK21；R[11,12,13,14,0] G[8,20,3,46,9,10] B[4,5,6,7,15]
- ST7701 type1 初始化，IPS/BGR，PCLK 11MHz，hsync 10/8/50，vsync 10/8/20，rotation 0
- 背光 GPIO38（LEDC ch0）；触摸 GT911 SDA19 SCL45，X/Y 均 480→0 映射；继电器 GPIO40/2/1