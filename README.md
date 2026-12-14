# 4.0inch ESP32-4848S040 智能中控面板

ESP32-S3 + 4.0 寸 480×480 IPS 触摸屏（ST7701S + GT911）+ 3 路继电器的墙面/桌面中控面板。
当前主力为 **Arduino 路线固件 v2.6.0** + **HA 主机远程 WebView 渲染服务（多终端独立页面）**。

## 目录结构

```
4.0inch_ESP32-4848S040/
├── firmware_arduino/            # ★ 主力固件（Arduino + LVGL）
│   ├── ESP32_4848S040_Dashboard/   # 工程源码（.ino / ui / web_cfg / ha_ws / remote_view / 字体）
│   │   ├── tools/make_fonts.py     # 离线中文字体生成（bpp4 连续位流）
│   │   └── bin/                    # 编译产物（本地，不入版本库）
│   ├── libraries/                  # LVGL8 / Arduino_GFX / GT911 / JPEGDEC 等依赖
│   └── README.md                   # 编译 / 烧录 / 网页配置步骤
├── webview_server/              # ★ 远程 WebView 渲染服务（HAOS Add-on / 独立 Node）
│   ├── server.mjs                  # 多会话渲染 + 触摸注入
│   ├── config.yaml / Dockerfile / run.sh / package.json   # Add-on 打包
│   └── README.md                   # 部署 / 多终端 sessions / 权限配置
├── firmware/                    # 早期 ESPHome 路线（保留参考）+ 字体源 ttf
├── 4.0inch_ESP32-4848S040/      # 厂家规格书/引脚表/Demo/烧录工具（本地，不入版本库）
└── README.md                    # 本文件
```

## 两种显示形态

1. **远程 WebView（默认开机形态）**：HA 主机上的无头 Chromium 打开 HA 前端，JPEG 经
   WebSocket(:8099) 推流到面板全屏显示，触摸坐标回传注入浏览器。**多终端各自独立页面**
   （按终端角色 role 映射不同 dashboard + 不同 HA 令牌），操作权限由该令牌对应用户在 HA 侧决定。
2. **原生 LVGL 界面（断流回退 / 手动退出）**：五页深色界面（主页/环境/控制/能源/设置），
   页数无上限、网页可视化设计、**按权限分页**（每页设可见角色 + 每台面板多选本机角色）。

## 快速开始

1. **渲染服务**：按 [`webview_server/README.md`](webview_server/README.md) 部署 HAOS 本地 Add-on
   （或独立 Node），填 `ha_token`；多终端在 `sessions` 里配置 role→dashboard/令牌。
2. **固件**：按 [`firmware_arduino/README.md`](firmware_arduino/README.md) 编译烧录
   （`arduino-cli --jobs 1` + huge_app 分区），或网页 OTA 上传 `bin/*.ota.bin`。
3. **面板配网**：开机连不上 WiFi 时进入 AP 热点配网；浏览器打开面板 IP → 网页配置
   （WiFi / HA 地址与令牌 / 远程服务地址 / 本机角色 / 终端角色）。
4. **多终端**：每台面板在网页配置填不同「终端角色」（远程独立页面）与「本机角色」（原生权限分页）。

## 版本要点（v2.6.0）

- 远程 WebView 多终端独立会话：每角色独立浏览器进程 + 独立 dashboard/令牌，画面与触摸互不串扰。
- 远程触摸修复（点击/滑动），满屏 480×480 不被原生底栏遮挡；长运行输入退化自动例行重启。
- 原生中文乱码修复（字体连续位流打包）；数值与单位基线对齐；切页流畅度优化（80 行条带 + 直写帧缓冲）。
- 后台 HA 实体搜索异步化：点击立即返回 → 轮询进度 → 缓存秒取（不阻塞主循环/远程触摸）。
- 网页「测试 HA 连通」修复（响应体 JSON 转义）；本机角色改多选下拉；跳转支持空跳转；页数无上限。

> 密钥（`secrets.h` / `secrets.yaml`）、编译产物、厂家资料、个人照片均不入版本库（见 `.gitignore`）。
> 仓库内所有 HA 地址/实体/经纬度均为**示例值**；真实令牌与 WiFi 凭据只存本地 `secrets.*` 与设备 NVS，不入库。

## 版本要点（v2.7.0）

- 原生新组件：图标 / 仪表盘（lv_arc 量程可设）/ 统计图表（lv_chart 滚动 60 点）/ 空调遥控（climate 服务），均可在 `/design` 配置。
- Web 下拉化：终端角色下拉（代理服务端 `/roles`）、槽位类型/图标/仪表量程下拉与数字框。
- 服务端会话 UI：`http://<服务IP>:8099/config` 表格化配置 role→dashboard/令牌，dashboard 下拉自动拉取 HA 仪表盘+视图；`/roles`、`/ha_dashboards` 接口。
- 三面板示例（1号灯 / 2号插座 / 3号全部）见 `webview_server/README.md` §3.3。

## 许可（个人免费 / 商用授权）

本项目采用**个人免费、商用需授权**许可（见 [`LICENSE`](LICENSE)）：

- **个人/非商业**（学习、研究、爱好、家庭自用）免费使用、修改、烧录与个人分发。
- **商业使用**（售卖产品/方案、付费服务、商业交付、营利性集成或再分发）须事先取得版权持有人书面商业授权。
- 第三方库（LVGL/Arduino_GFX/JPEGDEC 等）遵循各自原有许可证。