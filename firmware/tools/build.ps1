# ESP32-4848S040 一键构建脚本（Windows / PowerShell 7）
#
# 为什么需要它：ESPHome 依赖的 FreeType 在 Windows 上无法打开含中文的路径，
# 本工程位于中文目录，直接 `esphome compile` 会报 “not a valid font file”。
# 本脚本把工程镜像到纯英文路径再调用 ESPHome，源码仍以本工程目录为准。
#
# 用法：
#   pwsh -File tools/build.ps1                 # 校验配置
#   pwsh -File tools/build.ps1 compile         # 编译固件
#   pwsh -File tools/build.ps1 run -Port COM11 # 编译并串口烧录
#   pwsh -File tools/build.ps1 logs -Port COM11
#   pwsh -File tools/build.ps1 ota -Device 192.168.1.120   # 局域网 OTA

param(
    [ValidateSet('config', 'compile', 'run', 'logs', 'ota')]
    [string]$Action = 'config',
    [string]$Port = '',
    [string]$Device = '',
    [string]$Esphome = 'C:\Users\Administrator\esphome-venv\Scripts\esphome.exe'
)

$ErrorActionPreference = 'Stop'
$src = Split-Path -Parent $PSScriptRoot          # firmware 目录
$dst = Join-Path $env:LOCALAPPDATA 'esphome-build\esp32-4848s040'

if (-not (Test-Path $Esphome)) {
    $cmd = Get-Command esphome -ErrorAction SilentlyContinue
    if ($cmd) { $Esphome = $cmd.Source } else { throw '找不到 esphome，请先 pip install esphome 或指定 -Esphome 路径' }
}

New-Item -ItemType Directory -Force -Path $dst | Out-Null
robocopy $src $dst /MIR /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy 失败 ($LASTEXITCODE)" }
$global:LASTEXITCODE = 0

# 国内网络：GitHub _release_ 直连常被断连，走加速代理；IDF 工具链走乐鑫镜像；
# 只下载 esp32s3 目标工具链，避免拉全平台（数 GB）。
if (-not $env:ESPHOME_IDF_FRAMEWORK_MIRRORS) {
    $env:ESPHOME_IDF_FRAMEWORK_MIRRORS = 'https://gh-proxy.com/https://github.com/esphome-libs/esp-idf/releases/download/v{VERSION}/esp-idf-v{VERSION}.tar.xz'
}
if (-not $env:IDF_GITHUB_ASSETS) { $env:IDF_GITHUB_ASSETS = 'dl.espressif.com/github_assets' }
if (-not $env:ESPHOME_IDF_DEFAULT_TARGETS) { $env:ESPHOME_IDF_DEFAULT_TARGETS = 'esp32s3' }

$yaml = Join-Path $dst 'esp32-4848s040.yaml'
switch ($Action) {
    'config'  { & $Esphome config $yaml }
    'compile' { & $Esphome compile $yaml }
    'run'     { if (-not $Port) { throw 'run 需要 -Port COMx' }; & $Esphome run $yaml --device $Port }
    'logs'    { if (-not $Port) { throw 'logs 需要 -Port COMx' }; & $Esphome logs $yaml --device $Port }
    'ota'     { if (-not $Device) { throw 'ota 需要 -Device <IP或主机名>' }; & $Esphome run $yaml --device $Device --no-logs }
}
exit $LASTEXITCODE