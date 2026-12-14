# -*- coding: utf-8 -*-
"""离线生成 LVGL8 fmt_txt bpp4 字体（simhei 中文 + MDI 图标子集）。
用法: python tools/make_fonts.py   （依赖 freetype-py，Windows venv 已装）
"""
import os, re, sys
import freetype

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS_DIR = os.path.join(os.path.dirname(ROOT), "..", "firmware", "fonts")
SIMHEI = os.path.normpath(os.path.join(FONTS_DIR, "simhei.ttf"))
MDI = os.path.normpath(os.path.join(FONTS_DIR, "materialdesignicons-webfont.ttf"))

# 收集界面用到的字符（不含网页/库）
SRC_FILES = ["ESP32_4848S040_Dashboard.ino", "ui.cpp", "weather.cpp", "web_cfg.cpp", "config.h", "app_state.h"]
chars = set(chr(c) for c in range(0x20, 0x7F))
for f in SRC_FILES:
    txt = open(os.path.join(ROOT, f), encoding="utf-8").read()
    for ch in txt:
        if ord(ch) > 0x7F and ord(ch) < 0xF0000:
            chars.add(ch)
chars.add("°"); chars.add("·"); chars.add("…")
# 单位符号与中文标点（HA 单位 µg/m³、Web 自定义文案常用标点）
EXTRA = "µ³²℃±–—‰，。、；：？！（）《》【】“”‘’＋－×÷％"
chars.update(EXTRA)
# 常用字表（3500）兜底：Web 后台自定义文案不缺字
cc = os.path.join(ROOT, "tools", "common_chars.txt")
if os.path.exists(cc):
    for ch in open(cc, encoding="utf-8").read():
        if 0x4E00 <= ord(ch) <= 0x9FFF:
            chars.add(ch)
CN_CPS = sorted(ord(c) for c in chars)
SYM_CPS = sorted(set(list(range(0x20, 0x7F)) + [0xB0, 0xB7, 0x2026] + [ord(c) for c in EXTRA]))

MDI_CPS = [0xF07D0, 0xF05A9, 0xF0599, 0xF0595, 0xF0590, 0xF0591, 0xF0597,
           0xF0596, 0xF0598, 0xF067E, 0xF050F, 0xF058E, 0xF0D43, 0xF05A8,
           0xF0769, 0xF0425, 0xF0450, 0xF0142, 0xF0079, 0xF0335]
DIGIT_CPS = [ord(c) for c in "-.0123456789:"]


def render_font(ttf, size, cps):
    cps = sorted(set(cps))   # 必须升序：sparse cmap 的 bsearch 依赖有序 unicode_list
    # FreeType 在 Windows 下打不开非 ASCII 路径：先复制到临时英文路径
    if any(ord(c) > 127 for c in ttf):
        import tempfile, shutil
        tmp = os.path.join(tempfile.gettempdir(), "lvfont_" + os.path.basename(ttf))
        shutil.copyfile(ttf, tmp)
        ttf = tmp
    face = freetype.Face(ttf)
    face.set_pixel_sizes(0, size)
    ascent = face.size.ascender >> 6
    descent = face.size.descender >> 6
    line_h = ascent - descent
    glyphs = []   # (cp, adv16, w, h, ofs_x, ofs_y, bytes)
    bitmap = bytearray()
    # glyph 0: notdef 空框
    glyphs.append((None, size * 8, 0, 0, 0, 0, b""))
    for cp in cps:
        face.load_char(cp, freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_NORMAL)
        g = face.glyph
        bm = g.bitmap
        w, h = bm.width, bm.rows
        adv = (g.advance.x >> 6)
        adv16 = int(round(adv * 16))
        ofs_x = g.bitmap_left
        # LVGL8 绘制公式: glyph_top = line_top + (line_height-base_line) - box_h - ofs_y = line_top + ascent - h - ofs_y
        # 要等于 line_top + (ascent - bitmap_top) → ofs_y = bitmap_top - h（可为负）。
        # 旧写法 ascent-bitmap_top 会把 '.' 等矮字形顶到行首（撇号状），故修正。
        ofs_y = g.bitmap_top - h
        # LVGL8 fmt_txt bpp4 位图为连续位流：行 stride = box_w*bpp 比特，奇数宽字形行不做字节对齐。
        # 必须按行主序把 4bit 像素连续打包（跨行共享字节），否则奇数宽字符斜切乱码。
        data = bytearray()
        hi_nib = None
        for y in range(h):
            for x in range(w):
                px = bm.buffer[y * bm.pitch + x] >> 4
                if hi_nib is None:
                    hi_nib = px
                else:
                    data.append((hi_nib << 4) | px)
                    hi_nib = None
        if hi_nib is not None:
            data.append(hi_nib << 4)
        idx = len(bitmap)
        bitmap += data
        glyphs.append((cp, adv16, w, h, ofs_x, ofs_y, idx))
    return line_h, ascent, glyphs, bytes(bitmap)


def emit_c(name, line_h, ascent, glyphs, bitmap):
    L = []
    L.append('/* 自动生成：tools/make_fonts.py，请勿手改 */')
    L.append('#include <lvgl.h>')
    L.append('')
    L.append('static const uint8_t %s_bitmap[] = {' % name)
    for i in range(0, len(bitmap), 24):
        L.append('    ' + ','.join('0x%02x' % b for b in bitmap[i:i+24]) + ',')
    L.append('};')
    L.append('')
    L.append('static const lv_font_fmt_txt_glyph_dsc_t %s_gdsc[] = {' % name)
    for g in glyphs:
        cp, adv16, w, h, ox, oy, idx = g
        if cp is None:
            L.append('    {0, %d, 0, 0, 0, 0},' % adv16)
        else:
            L.append('    {%d, %d, %d, %d, %d, %d}, /* U+%04X */' % (idx, adv16, w, h, ox, oy, cp))
    L.append('};')
    # cmaps：完整 ASCII 连续段 format0 tiny；其余 sparse（ASCII 不完整时也走 sparse）
    cps = [g[0] for g in glyphs[1:]]
    ascii_cps = [c for c in cps if 0x20 <= c <= 0x7E]
    ascii_full = bool(ascii_cps) and ascii_cps == list(range(0x20, 0x7F))
    other = [c for c in cps if not (ascii_full and 0x20 <= c <= 0x7E)]
    cmaps = []
    if ascii_full:
        start_id = cps.index(0x20) + 1
        cmaps.append(('fmt0', 0x20, 0x7F - 0x20, start_id, None))
    if other:
        base = min(other)
        ulist = [c - base for c in other]
        L.append('')
        L.append('static const uint16_t %s_ulist[] = {%s};' % (name, ','.join(str(u) for u in ulist)))
        cmaps.append(('sparse', base, max(other) - base + 1, 1, '%s_ulist' % name))
        # sparse tiny: glyph_id = glyph_id_start + index；other 的 glyph 顺序须与 ulist 一致
        # glyphs 按 cps 排序生成，other 亦升序，且 glyph_id_start=1 要求 other 从 glyph1 开始
        # 若不满足（存在完整 ASCII 段），改用 sparse full + ofs list
        if ascii_full:
            first_other_id = cps.index(other[0]) + 1
            ofs = [cps.index(c) + 1 for c in other]  # glyph_id = glyph_id_start(0) + ofs
            L.append('static const uint16_t %s_ofs[] = {%s};' % (name, ','.join(str(o) for o in ofs)))
            cmaps[-1] = ('sparsefull', base, max(other) - base + 1, 0, '%s_ulist' % name, '%s_ofs' % name)
    L.append('')
    L.append('static const lv_font_fmt_txt_cmap_t %s_cmaps[] = {' % name)
    for cm in cmaps:
        if cm[0] == 'fmt0':
            _, rs, rl, gid, _ = cm
            L.append('    {%d, %d, %d, NULL, NULL, 0, LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},' % (rs, rl, gid))
        elif cm[0] == 'sparse':
            _, rs, rl, gid, ul = cm
            L.append('    {%d, %d, %d, %s, NULL, %d, LV_FONT_FMT_TXT_CMAP_SPARSE_TINY},' % (rs, rl, gid, ul, len(other)))
        else:
            _, rs, rl, gid, ul, ol = cm
            L.append('    {%d, %d, %d, %s, %s, %d, LV_FONT_FMT_TXT_CMAP_SPARSE_FULL},' % (rs, rl, gid, ul, ol, len(other)))
    L.append('};')
    L.append('')
    L.append('static lv_font_fmt_txt_glyph_cache_t %s_cache;' % name)
    L.append('static const lv_font_fmt_txt_dsc_t %s_dsc = {' % name)
    L.append('    .glyph_bitmap = %s_bitmap,' % name)
    L.append('    .glyph_dsc = %s_gdsc,' % name)
    L.append('    .cmaps = %s_cmaps,' % name)
    L.append('    .kern_dsc = NULL, .kern_scale = 0,')
    L.append('    .cmap_num = %d, .bpp = 4, .kern_classes = 0,' % len(cmaps))
    L.append('    .bitmap_format = 0, .cache = &%s_cache,' % name)
    L.append('};')
    L.append('')
    L.append('const lv_font_t %s = {' % name)
    L.append('    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,')
    L.append('    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,')
    L.append('    .line_height = %d, .base_line = %d,' % (line_h, line_h - ascent))
    L.append('    .subpx = LV_FONT_SUBPX_NONE,')
    L.append('    .underline_position = -1, .underline_thickness = 1,')
    L.append('    .dsc = &%s_dsc,' % name)
    L.append('    .fallback = NULL,')
    L.append('};')
    return '\n'.join(L) + '\n'


def main():
    jobs = [
        ("cn16", SIMHEI, 16, CN_CPS),
        ("cn20", SIMHEI, 20, CN_CPS),
        ("cn24", SIMHEI, 24, SYM_CPS),
        ("cn48", SIMHEI, 48, SYM_CPS),
        ("digit72", SIMHEI, 72, DIGIT_CPS),
        ("mdi24", MDI, 24, MDI_CPS),
        ("mdi48", MDI, 48, MDI_CPS),
    ]
    names = []
    for name, ttf, size, cps in jobs:
        lh, asc, glyphs, bm = render_font(ttf, size, cps)
        src = emit_c(name, lh, asc, glyphs, bm)
        out = os.path.join(ROOT, name + ".c")
        open(out, "w", encoding="utf-8").write(src)
        print("[FONT] %s: %d 字形, 位图 %d 字节, 行高 %d" % (name, len(glyphs), len(bm), lh))
        names.append(name)
    hdr = ['#pragma once', '#include <lvgl.h>', '',
           '#ifdef __cplusplus', 'extern "C" {', '#endif']
    for n in names:
        hdr.append('extern const lv_font_t %s;' % n)
    hdr += ['#ifdef __cplusplus', '}', '#endif', '']
    open(os.path.join(ROOT, "fonts_gen.h"), "w", encoding="utf-8").write('\n'.join(hdr))
    print("[FONT] 完成，共 %d 个字体" % len(names))


if __name__ == "__main__":
    main()