# 把仓库内置库挂到 Arduino sketchbook（换机/重装后运行一次）
$lib = Join-Path $PSScriptRoot "..\libraries"
$g = Join-Path ([Environment]::GetFolderPath("MyDocuments")) "Arduino\libraries"
New-Item -ItemType Directory -Force -Path $g | Out-Null
foreach ($n in "Arduino_GFX", "lvgl", "Touch_GT911") {
    $dst = Join-Path $g $n
    if (-not (Test-Path -LiteralPath $dst)) {
        New-Item -ItemType Junction -Path $dst -Target (Join-Path $lib $n) | Out-Null
        Write-Host "junction: $dst"
    }
}
Copy-Item -LiteralPath (Join-Path $lib "lv_conf.h") -Destination (Join-Path $g "lv_conf.h") -Force
Write-Host "完成：lv_conf.h 已复制到 $g"