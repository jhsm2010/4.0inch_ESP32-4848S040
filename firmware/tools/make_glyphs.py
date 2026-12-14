#!/usr/bin/env python3
"""扫描固件源码中的字符串字面量，生成中文字体子集 glyphs 列表。

用法：python tools/make_glyphs.py
输出：fonts/glyphs_cn.yaml（供主 YAML 的 font.glyphs !include 引用）

规则：
- 只提取双引号/单引号字符串里的字符（注释不进字库，控制体积）
- 始终包含全部可打印 ASCII
- 额外补充天气/日期等动态文案用到的汉字（与 weather_helper.h 保持同步）
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCES = [ROOT / "esp32-4848s040.yaml", ROOT / "weather_helper.h"]
OUT = ROOT / "fonts" / "glyphs_cn.yaml"

# 动态拼接文案里可能出现的字（保险起见显式列出）
EXTRA = "晴基本多云阴雾毛毛雨冻小中大阵雷暴伴冰雹未知米年月日星期一二三四五六体感湿度风速获取中待同步固件重启设备网页配置示例城市客厅顶主卧继电器全部关闭打印机功率今日用电网关照温湿度明天后大"

STR_RE = re.compile(r'"([^"\\\n]*(?:\\.[^"\\\n]*)*)"|\'([^\'\\\n]*(?:\\.[^\'\\\n]*)*)\'', re.S)

def main() -> int:
    chars = set()
    for src in SOURCES:
        text = src.read_text(encoding="utf-8")
        for m in STR_RE.finditer(text):
            s = m.group(1) if m.group(1) is not None else m.group(2)
            # 还原 \U000Fxxxx 转义（图标码点不进中文字库）
            s = re.sub(r"\\U[0-9A-Fa-f]{8}", "", s)
            chars.update(ch for ch in s if ord(ch) > 0x7F)
    chars.update(EXTRA)
    # 去掉控制字符
    chars = {ch for ch in chars if ord(ch) >= 0xA0 or ch in "°µ³·…"}
    ascii_line = "".join(chr(c) for c in range(0x20, 0x7F))
    ascii_yaml = ascii_line.replace("\\", "\\\\").replace('"', '\\"')
    lines = ["# 自动生成，勿手改；改文案后重跑 python tools/make_glyphs.py",
             f'- "{ascii_yaml}"']
    for ch in sorted(chars):
        lines.append(f'- "{ch}"')
    OUT.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"OK: {len(chars)} 个非 ASCII 字符 -> {OUT}")
    return 0

if __name__ == "__main__":
    sys.exit(main())