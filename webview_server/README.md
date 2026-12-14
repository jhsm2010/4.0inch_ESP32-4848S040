# ESP32 Remote WebView — HA 前端远程渲染服务（配置与部署指南）

ESP32-S3 无法本地运行浏览器。本服务在局域网主机上用**无头 Chromium** 打开 Home Assistant

前端（长期令牌自动登录），把 480×480 画面以 JPEG 经 WebSocket 推给 ESP32-4848S040 面板；

面板触摸坐标回传后注入浏览器，效果等同把 HA 网页 "装进" 触摸屏。



```
HA (192.168.1.100:8123) ← Chromium（本服务，无头）
        │ CDP 截屏 JPEG / 触摸注入
        ▼
WebSocket :8099 ──二进制帧──▶ ESP32 面板（显示）
        ◀──JSON 触摸 {t:d/m/u,x,y}── ESP32 面板（GT911）
```



* 服务目录：`webview_server/`（`server.mjs` / `config.yaml` / `Dockerfile` / `run.sh` / `package.json`）

* 面板固件：`firmware_arduino/ESP32_4848S040_Dashboard/`（v2.6.0，远程视图模块 `remote_view.cpp`）

* 本文档覆盖：**前置准备 → 部署 → 服务端配置 → 多终端与权限 → 固件侧配置 → 验证 → 升级 → 排错**。



***

## 0. 前置条件



| 项     | 要求                                                                         |
| ----- | -------------------------------------------------------------------------- |
| HA 主机 | Home Assistant OS（HAOS）或可运行 Docker/Node 的局域网主机；本文以 HAOS `192.168.1.100` 为例 |
| 网络    | 面板、HA、渲染服务三者同局域网互通；面板能访问 HA 的 `8123` 与渲染服务 `8099`                          |
| 长期令牌  | 至少 1 个 HA 长期访问令牌（默认会话用）；多终端权限隔离时每个角色再各建 1 个                                |
| 文件共享  | HAOS 启用 Samba 的 `addons` 共享（或 SSH / Studio Code Server 可写 `/addons/`）      |
| 面板固件  | 已烧录 v2.6.0+，能打开设备网页 `http://<面板IP>/`（默认密码 `123456`）                        |

> 长期令牌获取：HA → 左下角用户名 → 个人资料 → 安全 → 长期访问令牌 → 创建令牌 → 复制（仅显示一次）。
> **同一长期令牌可被多台设备 / 服务并发使用，HA 不做并发限制**
>
> ，渲染服务与面板原生 HA 连接可共用一个令牌。



***

## 1. 准备 HA 侧资源（多终端 / 权限才需要，单终端可跳过 1.2/1.3）

### 1.1 默认会话令牌

创建一个管理员或普通用户的长期令牌，作为 `ha_token`（默认会话 / 未配置角色的回落）。

### 1.2 每角色一个受限 HA 用户（操作权限的关键）

为每台要隔离的面板建一个**非管理员** HA 用户，例如 `panel_master`（主卧）、`panel_living`（客厅），

各自创建长期令牌。**权限由 HA 侧强制**：该用户只能看到 / 操作被授权的 dashboard 与实体。

### 1.3 每角色一个 dashboard（独立显示的关键）

HA → 设置 → 仪表盘 → 添加仪表盘，例如：



* `/lovelace-panel/master`（主卧）

* `/lovelace-panel/living`（客厅）

在每个仪表盘的设置里配置**可见性**：仅对对应用户可见（其余用户隐藏）。

这样即使令牌泄露，该终端也只能打开授权页面。

> 记录好：角色名（自定义字符串，如 
>
> `master`
>
> ）、dashboard 路径、该用户长期令牌。三者将填进 
>
> `sessions`
>
> 。



***

## 2. 部署渲染服务

### 形态一：HAOS 本地 Add-on（推荐，本项目实际部署）



1. **复制目录**：把 `webview_server/` 整体复制到 HA 的 Samba 共享 `addons/esp32_remote_webview/`

   （即 `\\192.168.1.100\addons\esp32_remote_webview\`）。目录内须含

   `config.yaml`、`Dockerfile`、`run.sh`、`server.mjs`、`package.json`（`package-lock.json` 可选）。

   也可用 SSH / Studio Code Server 放入 `/addons/esp32_remote_webview/`。

2. **刷新商店**：HA → 设置 → 加载项 → 加载项商店右上角 ⋮ → 检查更新 / 刷新；

   出现 **Local apps → ESP32 Remote WebView**。

3. **安装**：点安装。Supervisor 在本机构建镜像（基于 Playwright 官方镜像，自带 Chromium），首次约几分钟。

4. **配置**：见 [§3](#3-配置-add-on-选项)。

5. **启动**：配置页点启动；勾选 "开机启动"（`boot: auto` 已默认）。

安装后 add-on slug 为 `local_esp32_remote_webview`，监听 `8099`（`config.yaml` 已映射）。

### 形态二：独立 Node（Windows / Linux 联调）



```
cd webview_server
npm install
$env:HA_URL="http://192.168.1.100:8123"
$env:HA_TOKEN="<长期令牌>"
# 可选：$env:DASHBOARD="/lovelace"; $env:SESSIONS='[{"role":"master","dashboard":"/lovelace-panel/master","token":"..."}]'
node server.mjs
```



* Windows 自动找本机 Edge / Chrome；也可用 `CHROME_PATH` 指定浏览器可执行文件。

* Linux 无浏览器时：`npx playwright-core install chromium`，或设 `CHROME_PATH`。

* 环境变量与 Add-on 选项一一对应，见 [§8 参数参考](#8-参数参考add-on-options--环境变量)。



***

## 3. 配置 Add-on 选项

HA → 设置 → 加载项 → ESP32 Remote WebView → 配置。字段如下（YAML 形式）：



```
ha_url: "http://192.168.1.100:8123"   # HA 地址（含协议端口，末尾不带 /）
ha_token: "<默认会话长期令牌>"          # 必填，缺失服务直接退出
dashboard: "/lovelace"                # 默认会话 dashboard 路径
sessions: "[]"                        # 多终端映射，JSON 字符串（见下）
max_sessions: 8                       # 并发会话(浏览器进程)上限 1–16
max_fps: 10                           # 推流帧率上限 1–30
jpeg_quality: 70                      # JPEG 质量 30–95
width: 480                            # 视口宽（与屏幕一致）
height: 480                           # 视口高（与屏幕一致）
```

### 3.1 单终端（最简）

只填 `ha_token`，其余默认即可。面板不填角色 → 走默认会话 `dashboard`。

### 3.2 多终端独立页面 + 权限（`sessions`）

`sessions` 是 **JSON 数组的字符串**。每个元素 `{role, dashboard, token}`：



```
sessions: >-
  [
    {"role":"master","dashboard":"/lovelace-panel/master","token":"<主卧用户长期令牌>"},
    {"role":"living","dashboard":"/lovelace-panel/living","token":"<客厅用户长期令牌>"}
  ]
```

规则（与 `server.mjs` 一致）：



* 面板连接时上报 `?role=<角色>`；命中 `sessions` 中同 `role` 项 → 用该项 `dashboard` + `token`。

* 项内 `dashboard` / `token` 省略时回落到全局 `dashboard` / `ha_token`。

* **未配置的 role / 留空** → 回落默认会话（全局 `dashboard` + `ha_token`）。

* 每个 role 一个**独立 Chromium 进程**（同浏览器多页会节流后台页合成导致不产帧，故不能共享浏览器）。

* 并发达到 `max_sessions` 后，新 role 回落默认会话（不会新建进程）。

* 画面只推给本 role 的终端、触摸只注入本 role 的页面 → 多终端互不串扰。

配置保存后点**重启**使选项生效（仅改选项无需重建镜像）。

### 3.3 三面板实例：1号=灯、2号=插座、3号=全部

目标：1号面板只显示/操作灯，2号只显示/操作插座，3号显示并操作全部。

1. **HA 侧准备三个显示入口 + 权限用户**（权限在 HA 强制，服务端只做映射）：
   * 灯入口：视图 `/lovelace/unknownlight`（只放灯卡片）；插座入口：视图 `/lovelace/chazuo`（只放插座/功率卡片）；全部入口：`/lovelace`（全局）。
   * 若要**操作也受限**：在 HA 建非管理员用户 `panel_light` / `panel_plug`，只给其对应视图/实体的可见权限，各自生成长期令牌；3号用管理员令牌。
2. **服务端 `sessions` 配置**（Add-on 选项或 `/config` 网页，二选一；本项目已按此写入）：

```
sessions: >-
  [
    {"role":"light","dashboard":"/lovelace/unknownlight","token":"<panel_light 令牌，留空=全局令牌>"},
    {"role":"plug","dashboard":"/lovelace/chazuo","token":"<panel_plug 令牌，留空=全局令牌>"},
    {"role":"all","dashboard":"/lovelace","token":"<管理员令牌，留空=全局令牌>"}
  ]
```

3. **每台面板**：网页后台 → 权限 → 「远程终端角色」下拉分别选 `light` / `plug` / `all` → 保存重启。
   开机即各自只显示对应 dashboard；能操作的范围由该角色令牌的 HA 用户权限决定（1号摸不到插座、2号摸不到灯）。
4. 留空角色的面板 = 默认会话（全局 `dashboard` + `ha_token`）。

### 3.4 网页 UI 配置会话（免手写 JSON）

浏览器打开 `http://<渲染服务IP>:8099/config`：表格每行一个角色，**dashboard 为下拉**（自动拉取 HA 已有仪表盘）、令牌为密码框；「＋ 添加角色」「保存并应用」立即重建各角色浏览器生效。
保存结果写入覆盖文件（Add-on 为 `/data/sessions_override.json`），**优先于** Add-on 选项里的 `sessions`；想回退到选项配置，删除该覆盖文件后重启。
配套接口：`GET /roles`（角色列表，供面板下拉）、`GET /ha_dashboards`（HA 仪表盘列表）、`GET /config_data`、`POST /config`。



***

## 4. 固件侧配置（每台面板）

浏览器打开 `http://<面板IP>/` → 登录（默认 `123456`）→ `/cfg`。

### 4.1 「HA 远程面板（远程 WebView）」卡



| 字段     | name     | 说明                               |
| ------ | -------- | -------------------------------- |
| 启用     | `rven`   | `启用（开机全屏 HA）` / `停用（仅原生界面）`；默认启用 |
| 渲染服务地址 | `rvhost` | 渲染服务主机 IP，默认 `192.168.1.100`     |
| 端口     | `rvport` | 默认 `8099`                        |

### 4.2 「远程终端角色（独立页面）」卡



| 字段   | name     | 说明                                                               |
| ---- | -------- | ---------------------------------------------------------------- |
| 终端角色 | `rvrole` | 填该面板的角色（如 `master`），须与 `sessions[].role` 一致；**留空 = 默认会话**；≤23 字符 |

保存后设备重启生效。开机自动连 `rvhost:rvport` 并以 `?role=rvrole` 接入，进入全屏远程 HA。

### 4.3 进入 / 退出远程画面



* 开机默认进入（`rven=1`）。

* 远程画面**左上角长按 2.5s** → 退回原生 LVGL 界面。

* 原生设置页「HA 远程面板」按钮 / 网页 `/rv?action=enter` → 重新进入。

* 网页 `/rv?action=exit` → 退回原生。

* 断流自动回退原生并后台重试，恢复后自动切回远程。

### 4.4 与「本机角色（原生分页）」的区别



* `rvrole`（远程终端角色）：决定**远程 WebView** 显示哪个 HA dashboard（服务端 `sessions` 映射）。

* `devrole`（本机角色，可多选下拉）：决定**原生 LVGL 设计页面**哪些页可见（公共页 + 所选角色页）。

  两者独立，可分别配置；远程权限由 HA 用户 / 令牌强制，原生权限由固件分页过滤。



***

## 5. 验证

### 5.1 服务端



```
# 各会话状态：role/ready/status/clients/dashboard
Invoke-WebRequest http://192.168.1.100:8099/health | Select -Expand Content
# 某角色当前画面 JPEG（省略 role=默认会话）
Invoke-WebRequest "http://192.168.1.100:8099/frame?role=master" -OutFile frame.jpg
```

`/health` 示例：`{"ok":true,"sessions":[{"role":"(default)","ready":true,"status":"ok","clients":1,"dashboard":"/lovelace"}],"size":[480,480]}`。

`ready:true,status:"ok"` 表示该会话已登录 HA 并就绪；`clients` 为已接入面板数。

### 5.2 面板



```
Invoke-WebRequest http://<面板IP>/status | Select -Expand Content
```

关注 `rv:"live"`、`rv_dbg` 中 `shown=1 frames>0 tcp=1` → 远程画面已接管且在产帧。

`/shot` 返回当前屏幕 BMP（远程接管时为远程帧），可转 PNG 核对画面。

### 5.3 触摸 / 多终端隔离



* 在面板点击 HA 标签 / 滑动列表，画面应响应（触摸经服务端注入）。

* 两台不同 role 面板：A 操作只改变 A 画面，B 不变 → 隔离正确。



***

## 6. 升级 / 改代码后的正确流程（HAOS）



| 改动                                                      | 流程                                            |
| ------------------------------------------------------- | --------------------------------------------- |
| 仅改 **options**（令牌 /dashboard/sessions/ 帧率等）             | 配置页保存 → **重启**（无需重建）                          |
| 改 **server.mjs / Dockerfile / run.sh** 且 **version 不变** | 复制文件 → 商店刷新 → **rebuild** → restart           |
| 改代码且 **config.yaml version 提升**                         | 复制文件 → 商店刷新 → **update**（不是 rebuild）→ restart |

> **坑**
>
> ：version 提升后用 rebuild 会报
> `Local and store versions of app ... differ, use Update instead of Rebuild`
>
> 。
> 此时必须走 
>
> **update**
>
> 。Supervisor API 对应 
>
> `/addons/local_esp32_remote_webview/update`
>
> 。
> 改 
>
> `config.yaml`
>
>  的 schema 后若 options 里新字段丢失，先商店刷新再重新保存 options。

仓库内 `addon_deploy.mjs`（agent 工作区）封装了上述 Supervisor 调用：

`reload / install / config / start / rebuild / update / restart / info / logs`，可作自动化参考。



***

## 7. 排错



| 现象                                           | 原因 / 处理                                                                       |
| -------------------------------------------- | ----------------------------------------------------------------------------- |
| 服务启动即退出，日志 `缺少 ha_token`                     | options / `HA_TOKEN` 未填令牌                                                     |
| `/health` 某会话 `status:"auth-or-load-failed"` | 令牌无效或 dashboard 路径错；60s 自动重试；检查令牌与路径                                          |
| `/frame` 返回 404 `no frame`                   | 该会话尚未产帧（未就绪或刚启动）；看 `/health` ready                                            |
| 画面底部黑带 / 被原生标签栏遮挡                            | 视口未强制满屏；本服务已用 `Emulation.setDeviceMetricsOverride` 强制 480×480，设备端不足满屏用末行边缘色补齐 |
| 运行一段时间后触摸失效                                  | 长运行 Chromium 输入管道退化；已加 **6h 例行全量重启** 自愈；手动重启 add-on 立即恢复                      |
| 新终端接入无首帧                                     | 静止页 screencast 不产帧；已加就绪后主动 `captureScreenshot` 兜底                             |
| 多终端画面串扰 / 某 role 不产帧                         | 确认每 role 独立进程（本服务默认）；不要改成共享浏览器多 context                                       |
| 新 role 回落到默认页面                               | 并发达 `max_sessions`；调大或减少角色                                                    |
| rebuild 报 versions differ                    | 改用 **update**（见 §6）                                                           |
| 面板 `rv:"off"/fail`                           | 检查 `rvhost/rvport`、服务是否启动、局域网互通；断流会自动回退原生并重试                                  |



***

## 8. 参数参考（Add-on options / 环境变量）



| 选项            | 环境变量          | 默认                                                     | 范围        | 说明                           |
| ------------- | ------------- | ------------------------------------------------------ | --------- | ---------------------------- |
| ha\_url       | HA\_URL       | [http://192.168.1.100:8123](http://192.168.1.100:8123) | url       | HA 地址                        |
| ha\_token     | HA\_TOKEN     | 必填                                                     | str       | 默认会话长期令牌                     |
| dashboard     | DASHBOARD     | /lovelace                                              | str       | 默认会话 dashboard 路径            |
| sessions      | SESSIONS      | \[]                                                    | str(JSON) | role→{dashboard,token} 多终端映射 |
| max\_sessions | MAX\_SESSIONS | 8                                                      | 1–16      | 并发会话 (浏览器进程) 上限              |
| max\_fps      | MAX\_FPS      | 10                                                     | 1–30      | 推流帧率上限                       |
| jpeg\_quality | JPEG\_QUALITY | 70                                                     | 30–95     | JPEG 质量                      |
| width         | WIDTH         | 480                                                    | 240–1024  | 视口宽                          |
| height        | HEIGHT        | 480                                                    | 240–1024  | 视口高                          |
| —             | PORT          | 8099                                                   | int       | 监听端口                         |
| —             | CHROME\_PATH  | 自动                                                     | path      | 指定浏览器可执行文件                   |

## 9. 接口参考



* `GET /health` — JSON：`{ok, sessions:[{role,ready,status,clients,dashboard}], size:[w,h]}`

* `GET /frame?role=<角色>` — 该会话当前画面 JPEG（省略 role = 默认）；无帧 404

* `WS /?role=<角色>` — 接入对应会话


  * 服务端文本：`{type:"hello",w,h,ready,role}`、`{type:"hb",ready,status}`（10s 心跳）

  * 服务端二进制：JPEG 帧

  * 客户端文本：`{t:"d"/"m"/"u",x,y}` 触摸按下 / 移动 / 抬起；`{t:"back"}` 返回；`{t:"reload"}` 刷新

## 10. 机制与安全



* 登录：`localStorage.hassTokens` 注入长期令牌（expires 置 10 年后，前端不触发刷新登出）。

* 推流：CDP `Page.startScreencast`，页面有变化才产帧，静止零流量；`max_fps` 限流。

* 自愈：页面崩溃 2s / 加载失败 60s / 浏览器错误 15s / 假死巡检 60s 重启该会话；6h 例行全量重启。

* 安全：长期令牌等同账号凭据，勿提交进仓库（`secrets` 已 gitignore）；多终端务必用**受限用户令牌 +**

  **dashboard 可见性**做权限隔离，不要所有终端共用管理员令牌。