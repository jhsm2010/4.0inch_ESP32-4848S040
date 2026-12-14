#include "ui.h"
#include "app_state.h"
#include "config.h"
#include "weather.h"
#include "fonts_gen.h"
#include "remote_view.h"
#include "ha_ws.h"
#include <lvgl.h>
#include <Arduino_GFX_Library.h>
#include <Touch_GT911.h>
#include <esp_heap_caps.h>

extern Arduino_GFX *gfx;
extern Touch_GT911 ts;

// ---------------- 显示 / 触摸驱动 ----------------
static lv_disp_draw_buf_t s_draw_buf;
static lv_disp_drv_t      s_disp_drv;
static lv_indev_drv_t     s_indev_drv;
static lv_color_t        *s_buf = nullptr;
static uint16_t          *s_shadow = nullptr;   // 全屏 PSRAM 影子缓冲：dispFlush 同步条带，供 /shot 快照
static bool               s_drvReady = false;

static void dispFlush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p) {
    uint32_t w = area->x2 - area->x1 + 1;
    uint32_t h = area->y2 - area->y1 + 1;
    // 直写 RGB 帧缓冲；该帧缓冲同时作为 /shot 影子（s_shadow 指向它），无需二次全屏拷贝 → 提速
    gfx->draw16bitRGBBitmap(area->x1, area->y1, (uint16_t *)color_p, w, h);
    lv_disp_flush_ready(drv);
}

// 厂家 Demo 验证的触摸映射：X/Y 均 480→0
static void indevRead(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    ts.read();
    if (ts.isTouched) {
        data->state = LV_INDEV_STATE_PR;
        data->point.x = map(ts.points[0].x, 480, 0, 0, SCR_W - 1);
        data->point.y = map(ts.points[0].y, 480, 0, 0, SCR_H - 1);
    } else {
        data->state = LV_INDEV_STATE_REL;
    }
}

// ---------------- 样式（颜色来自 Web 设计） ----------------
static lv_style_t st_card, st_tabbar, st_tabbtn, st_tabbtn_chk, st_btn, st_btn_chk, st_btnbad, st_track;

static void stylesInit() {
    const UiCfg &u = app.ui;
    lv_style_reset(&st_card); lv_style_init(&st_card);
    lv_style_set_bg_color(&st_card, lv_color_hex(u.colCard));
    lv_style_set_bg_opa(&st_card, LV_OPA_COVER);
    lv_style_set_radius(&st_card, 18);
    lv_style_set_border_width(&st_card, 1);
    lv_style_set_border_color(&st_card, lv_color_hex(u.colLine));
    lv_style_set_pad_all(&st_card, 12);
    lv_style_set_shadow_width(&st_card, 12);
    lv_style_set_shadow_color(&st_card, lv_color_hex(0x000000));
    lv_style_set_shadow_opa(&st_card, LV_OPA_30);
    lv_style_set_shadow_ofs_y(&st_card, 4);

    lv_style_reset(&st_tabbar); lv_style_init(&st_tabbar);
    lv_style_set_bg_color(&st_tabbar, lv_color_hex(u.colBg));
    lv_style_set_bg_opa(&st_tabbar, LV_OPA_COVER);
    lv_style_set_border_width(&st_tabbar, 1);
    lv_style_set_border_color(&st_tabbar, lv_color_hex(u.colLine));
    lv_style_set_border_side(&st_tabbar, LV_BORDER_SIDE_TOP);
    lv_style_set_pad_all(&st_tabbar, 0);

    lv_style_reset(&st_tabbtn); lv_style_init(&st_tabbtn);
    lv_style_set_bg_color(&st_tabbtn, lv_color_hex(u.colBg));
    lv_style_set_bg_opa(&st_tabbtn, LV_OPA_COVER);
    lv_style_set_radius(&st_tabbtn, 0);
    lv_style_set_border_width(&st_tabbtn, 0);
    lv_style_set_text_font(&st_tabbtn, &cn16);
    lv_style_set_text_color(&st_tabbtn, lv_color_hex(u.colSub));

    lv_style_reset(&st_tabbtn_chk); lv_style_init(&st_tabbtn_chk);
    lv_style_set_bg_color(&st_tabbtn_chk, lv_color_hex(u.colCard));
    lv_style_set_bg_opa(&st_tabbtn_chk, LV_OPA_COVER);
    lv_style_set_text_color(&st_tabbtn_chk, lv_color_hex(u.colAcc));

    lv_style_reset(&st_btn); lv_style_init(&st_btn);
    lv_style_set_bg_color(&st_btn, lv_color_hex(u.colCard));
    lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_radius(&st_btn, 18);
    lv_style_set_border_width(&st_btn, 1);
    lv_style_set_border_color(&st_btn, lv_color_hex(u.colLine));

    lv_style_reset(&st_btn_chk); lv_style_init(&st_btn_chk);
    lv_style_set_bg_color(&st_btn_chk, lv_color_hex(u.colAcc));
    lv_style_set_bg_opa(&st_btn_chk, LV_OPA_20);
    lv_style_set_border_color(&st_btn_chk, lv_color_hex(u.colAcc));

    lv_style_reset(&st_btnbad); lv_style_init(&st_btnbad);
    lv_style_set_bg_color(&st_btnbad, lv_color_hex(COL_BADBG));
    lv_style_set_bg_opa(&st_btnbad, LV_OPA_COVER);
    lv_style_set_radius(&st_btnbad, 18);
    lv_style_set_border_width(&st_btnbad, 1);
    lv_style_set_border_color(&st_btnbad, lv_color_hex(0x4C1D2F));

    lv_style_reset(&st_track); lv_style_init(&st_track);
    lv_style_set_bg_color(&st_track, lv_color_hex(u.colLine));
    lv_style_set_bg_opa(&st_track, LV_OPA_COVER);
    lv_style_set_radius(&st_track, 8);
}

// ---------------- 运行时控件表 ----------------
struct SlotRt {
    lv_obj_t *val;
    lv_obj_t *unit;
    lv_obj_t *btn;
    lv_obj_t *icon;
    uint8_t   type;
    const char *entity;
    uint8_t   relay;
    int8_t    target;
    lv_obj_t *aux;      // 仪表盘 arc / 图表 chart / 空调设定温 label
    void     *ser;      // 图表 series
    int16_t   setp;     // 空调设定温
    int16_t   gmin, gmax;
};
static SlotRt   (*s_rt)[UI_MAX_SLOTS] = nullptr;   // 动态：pageCount 行
static lv_obj_t *s_tv = nullptr;
static int      *s_tabIndex = nullptr;             // 动态：pageCount
static uint16_t  s_rtCap = 0;

// 确保运行时表容量 >= n（页数无上限）
static void uiRtEnsure(uint16_t n) {
    if (s_rt && n <= s_rtCap) return;
    if (s_rt) { free(s_rt); s_rt = nullptr; }
    if (s_tabIndex) { free(s_tabIndex); s_tabIndex = nullptr; }
    s_rtCap = n ? n : 1;
    s_rt = (SlotRt (*)[UI_MAX_SLOTS])calloc(s_rtCap, sizeof(SlotRt) * UI_MAX_SLOTS);
    s_tabIndex = (int *)calloc(s_rtCap, sizeof(int));
}
// 权限分页：公共页(角色空)所有设备可见；管理员(deviceRole空)见全部；否则仅角色匹配
static bool uiRoleMatch(const char *pageRole) {
    if (!pageRole[0]) return true;              // 公共页
    const char *dr = app.cfg.deviceRole;
    if (!dr[0]) return true;                    // 管理员见全部
    // deviceRole 可多选（逗号分隔）：pageRole 命中任一角色即匹配
    const char *p = dr;
    size_t prl = strlen(pageRole);
    while (*p) {
        const char *q = strchr(p, ',');
        size_t len = q ? (size_t)(q - p) : strlen(p);
        while (len && (*p == ' ' || *p == '\t')) { p++; len--; }
        while (len && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
        if (len == prl && !strncmp(pageRole, p, len)) return true;
        if (!q) break;
        p = q + 1;
    }
    return false;
}
static lv_obj_t *top_time, *top_date, *top_wifi, *top_ha;
static lv_obj_t *home_clock, *home_date, *w_icon, *w_temp, *w_cond, *w_detail;
static lv_obj_t *fc_icon[3], *fc_temp[3];
static lv_obj_t *s_ssid, *s_ip, *s_ha, *s_ver, *slider_bl;

static UiHaToggleFn   cbHa = nullptr;
static UiRelayFn      cbRelay = nullptr;
static UiVoidFn       cbAllOff = nullptr, cbReboot = nullptr;
static UiBrightnessFn cbBl = nullptr;

void uiSetCallbacks(UiHaToggleFn ha, UiRelayFn relay, UiVoidFn alloff, UiVoidFn reboot, UiBrightnessFn bl) {
    cbHa = ha; cbRelay = relay; cbAllOff = alloff; cbReboot = reboot; cbBl = bl;
}

// ---------------- 小工具 ----------------
static const char *fontTag(const lv_font_t *f) {
    if (f == &cn16) return "cn16";
    if (f == &cn20) return "cn20";
    if (f == &cn24) return "cn24";
    if (f == &cn48) return "cn48";
    if (f == &digit72) return "digit72";
    if (f == &mdi24) return "mdi24";
    if (f == &mdi48) return "mdi48";
    return "?";
}
// 缺字审计：屏幕上任何字若字库没有会画方框，这里串口报出码点便于补字
static void fontAudit(const char *txt, const lv_font_t *f) {
    static struct { uint32_t cp; const lv_font_t *f; } rep[128];
    static int nrep = 0;
    const uint8_t *p = (const uint8_t *)txt;
    while (*p) {
        uint32_t cp; int len;
        if (*p < 0x80) { cp = *p; len = 1; }
        else if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; len = 2; }
        else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; len = 3; }
        else if ((*p & 0xF8) == 0xF0) { cp = *p & 0x07; len = 4; }
        else { p++; continue; }
        for (int i = 1; i < len; i++) cp = (cp << 6) | (p[i] & 0x3F);
        p += len;
        bool seen = false;
        for (int i = 0; i < nrep; i++) if (rep[i].cp == cp && rep[i].f == f) { seen = true; break; }
        if (seen) continue;
        lv_font_glyph_dsc_t d;
        if (!lv_font_get_glyph_dsc(f, &d, cp, 0)) {
            if (nrep < 128) { rep[nrep].cp = cp; rep[nrep].f = f; nrep++; }
            Serial.printf("[FONT] 缺字 U+%04X in %s\n", (unsigned)cp, fontTag(f));
        }
    }
}
static lv_obj_t *mkLabel(lv_obj_t *par, const lv_font_t *font, uint32_t color, const char *txt) {
    lv_obj_t *l = lv_label_create(par);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, txt);
    fontAudit(txt, font);
    return l;
}
static lv_obj_t *mkCard(lv_obj_t *par, lv_coord_t w, lv_coord_t h, lv_coord_t x, lv_coord_t y) {
    lv_obj_t *c = lv_obj_create(par);
    lv_obj_remove_style_all(c);
    lv_obj_add_style(c, &st_card, 0);
    lv_obj_set_size(c, w, h);
    lv_obj_set_pos(c, x, y);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_OFF);
    return c;
}

static const char *entIcon(const char *e) {
    if (!e || !e[0]) return "\U000F0769";
    if (strstr(e, "temperature")) return "\U000F050F";
    if (strstr(e, "humidity"))    return "\U000F058E";
    if (strstr(e, "pm2_5") || strstr(e, "pm25")) return "\U000F0D43";
    if (strstr(e, "illuminance") || strstr(e, "lux")) return "\U000F05A8";
    if (strstr(e, "battery"))     return "\U000F0079";
    if (strstr(e, "power") || strstr(e, "energy")) return "\U000F0425";
    if (!strncmp(e, "switch.", 7) || !strncmp(e, "light.", 6)) return "\U000F0335";
    return "\U000F0769";
}

// 可选图标子集（与 make_fonts MDI_CPS 顺序一致）：icon=0 自动按实体，1..N 取本表
static const char *ICON_CP[] = {
    "\U000F07D0", "\U000F05A9", "\U000F0599", "\U000F0595", "\U000F0590",
    "\U000F0591", "\U000F0597", "\U000F0596", "\U000F0598", "\U000F067E",
    "\U000F050F", "\U000F058E", "\U000F0D43", "\U000F05A8", "\U000F0769",
    "\U000F0425", "\U000F0450", "\U000F0142", "\U000F0079", "\U000F0335",
};
static const char *ICON_LB[] = {
    "家居", "温度报警", "晴天", "夜晚", "多云", "阴天", "下雨", "暴雨", "下雪", "闪电",
    "温度", "湿度", "空气", "光照", "仪表", "插座/功率", "电源", "跳转", "电池", "灯泡",
};
int uiIconCount() { return (int)(sizeof(ICON_CP) / sizeof(ICON_CP[0])); }
const char *uiIconLabel(int i) { return (i >= 1 && i <= uiIconCount()) ? ICON_LB[i - 1] : "自动"; }
const char *uiIconCp(int i) { return (i >= 1 && i <= uiIconCount()) ? ICON_CP[i - 1] : nullptr; }

// ---------------- 事件 ----------------
static void evHaBtn(lv_event_t *e) {
    const char *entity = (const char *)lv_event_get_user_data(e);
    if (cbHa) cbHa(entity);
}
static void evRelay(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (cbRelay) cbRelay(i);
}
static void evJump(lv_event_t *e) {
    int pg = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_tv && pg >= 0 && pg < app.ui.pageCount && s_tabIndex[pg] >= 0)
        lv_tabview_set_act(s_tv, s_tabIndex[pg], LV_ANIM_ON);
}
static void evAllOff(lv_event_t *) { if (cbAllOff) cbAllOff(); }
// 空调遥控：user_data 低 2 位=动作(0减/1加/2模式/3开关)，其余位=entity 指针
static const char *climateModeCn(const char *m) {
    if (!strcmp(m, "cool")) return "制冷";
    if (!strcmp(m, "heat")) return "制热";
    if (!strcmp(m, "fan_only")) return "送风";
    if (!strcmp(m, "auto")) return "自动";
    if (!strcmp(m, "dry")) return "除湿";
    return "关闭";
}
static SlotRt *findClimateRt(const char *entity) {
    for (int p = 0; p < app.ui.pageCount; p++)
        for (int j = 0; j < UI_MAX_SLOTS; j++)
            if (s_rt[p][j].type == 9 && s_rt[p][j].entity && !strcmp(s_rt[p][j].entity, entity)) return &s_rt[p][j];
    return nullptr;
}
static void evClimate(lv_event_t *e) {
    uintptr_t ud = (uintptr_t)lv_event_get_user_data(e);
    const char *entity = (const char *)(ud & ~(uintptr_t)3);
    int act = (int)(ud & 3);
    SlotRt *rt = findClimateRt(entity);
    if (!rt) return;
    int idx = haRegFind(entity);
    const char *cur = (idx >= 0 && app.ha[idx].ok) ? app.ha[idx].state : "off";
    if (act == 0 || act == 1) {
        rt->setp += (act == 1 ? 1 : -1);
        if (rt->setp < 16) rt->setp = 16;
        if (rt->setp > 30) rt->setp = 30;
        char b[16]; snprintf(b, sizeof(b), "%d°C", rt->setp);
        if (rt->aux) lv_label_set_text(rt->aux, b);
        char dj[48]; snprintf(dj, sizeof(dj), "{\"temperature\":%d}", rt->setp);
        haWsClimate(entity, "set_temperature", dj);
    } else if (act == 2) {
        static const char *MS[] = { "cool", "heat", "fan_only", "auto", "off" };
        int k = 0; for (int i = 0; i < 5; i++) if (!strcmp(cur, MS[i])) k = i;
        const char *nx = MS[(k + 1) % 5];
        char dj[48]; snprintf(dj, sizeof(dj), "{\"hvac_mode\":\"%s\"}", nx);
        haWsClimate(entity, "set_hvac_mode", dj);
        if (rt->val) lv_label_set_text(rt->val, climateModeCn(nx));
    } else {
        const char *nx = !strcmp(cur, "off") ? "cool" : "off";
        char dj[48]; snprintf(dj, sizeof(dj), "{\"hvac_mode\":\"%s\"}", nx);
        haWsClimate(entity, "set_hvac_mode", dj);
        if (rt->val) lv_label_set_text(rt->val, climateModeCn(nx));
    }
}
static void evReboot(lv_event_t *) { if (cbReboot) cbReboot(); }
static void evSlider(lv_event_t *e) {
    lv_obj_t *s = lv_event_get_target(e);
    if (cbBl) cbBl((int)lv_slider_get_value(s));
}

// ---------------- 页面构建 ----------------
static void buildHome(lv_obj_t *pg) {
    const UiCfg &u = app.ui;
    const lv_coord_t CW = 460;
    home_clock = mkLabel(pg, &digit72, u.colTxt, "--:--");
    lv_obj_align(home_clock, LV_ALIGN_TOP_MID, 0, -4);
    home_date = mkLabel(pg, &cn20, u.colSub, "日期待同步");
    lv_obj_align(home_date, LV_ALIGN_TOP_MID, 0, 82);
    lv_obj_t *wc = mkCard(pg, CW, 128, 0, 112);
    w_icon = mkLabel(wc, &mdi48, u.colAcc, "\U000F0590");
    lv_obj_align(w_icon, LV_ALIGN_LEFT_MID, 4, 0);
    w_temp = mkLabel(wc, &cn48, u.colTxt, "--°");
    lv_obj_set_pos(w_temp, 84, 2);
    w_cond = mkLabel(wc, &cn20, u.colAcc, "--");
    lv_obj_set_pos(w_cond, 86, 56);
    w_detail = mkLabel(wc, &cn16, u.colSub, "体感 --  湿度 --  风速 --");
    lv_obj_set_pos(w_detail, 86, 88);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *fc = mkCard(pg, 148, 96, i * 156, 248);
        lv_obj_t *lb = mkLabel(fc, &cn16, u.colSub, i == 0 ? "明天" : (i == 1 ? "后天" : "大后天"));
        lv_obj_align(lb, LV_ALIGN_TOP_MID, 0, -2);
        fc_icon[i] = mkLabel(fc, &mdi24, u.colTxt, "\U000F0590");
        lv_obj_align(fc_icon[i], LV_ALIGN_CENTER, 0, 2);
        fc_temp[i] = mkLabel(fc, &cn16, u.colTxt, "--");
        lv_obj_align(fc_temp[i], LV_ALIGN_BOTTOM_MID, 0, 0);
    }
}

static void buildSettings(lv_obj_t *pg) {
    const UiCfg &u = app.ui;
    const lv_coord_t CW = 460;
    lv_obj_t *sc = mkCard(pg, CW, 140, 0, 0);
    s_ssid = mkLabel(sc, &cn16, u.colSub, "WiFi    --");
    lv_obj_set_pos(s_ssid, 0, 0);
    s_ip = mkLabel(sc, &cn16, u.colSub, "IP      获取中…");
    lv_obj_set_pos(s_ip, 0, 26);
    s_ha = mkLabel(sc, &cn16, u.colSub, "HA      未连接");
    lv_obj_set_pos(s_ha, 0, 52);
    s_ver = mkLabel(sc, &cn16, u.colSub, "固件    v" FW_VERSION);
    lv_obj_set_pos(s_ver, 0, 78);
    lv_obj_t *bc = mkCard(pg, CW, 70, 0, 148);
    lv_obj_t *bic = mkLabel(bc, &mdi24, COL_WARN, "\U000F05A8");
    lv_obj_align(bic, LV_ALIGN_LEFT_MID, 0, 0);
    slider_bl = lv_slider_create(bc);
    lv_obj_add_style(slider_bl, &st_track, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider_bl, lv_color_hex(u.colAcc), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider_bl, lv_color_hex(u.colTxt), LV_PART_KNOB);
    lv_slider_set_range(slider_bl, 5, 100);
    lv_slider_set_value(slider_bl, 80, LV_ANIM_OFF);
    lv_obj_set_size(slider_bl, CW - 90, 10);
    lv_obj_align(slider_bl, LV_ALIGN_LEFT_MID, 44, 0);
    lv_obj_add_event_cb(slider_bl, evSlider, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_t *hint = mkLabel(pg, &cn16, u.colSub, "网页配置 / 页面设计 / OTA：浏览器打开本机 IP");
    lv_obj_set_pos(hint, 0, 226);
    lv_obj_set_width(hint, CW);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *rb = lv_btn_create(pg);
    lv_obj_add_style(rb, &st_btnbad, 0);
    lv_obj_set_size(rb, (CW - 8) / 2, 56);
    lv_obj_set_pos(rb, 0, 254);
    lv_obj_add_event_cb(rb, evReboot, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *ric = mkLabel(rb, &mdi24, COL_BAD, "\U000F0450");
    lv_obj_align(ric, LV_ALIGN_CENTER, -40, 0);
    lv_obj_t *rl = mkLabel(rb, &cn20, COL_BAD, "重启");
    lv_obj_align(rl, LV_ALIGN_CENTER, 14, 0);
    // 远程 WebView 入口（手动退出后从这里重新进入）
    lv_obj_t *rvb = lv_btn_create(pg);
    lv_obj_add_style(rvb, &st_btn, 0);
    lv_obj_set_size(rvb, (CW - 8) / 2, 56);
    lv_obj_set_pos(rvb, (CW + 8) / 2, 254);
    lv_obj_add_event_cb(rvb, [](lv_event_t *) { rvStartManual(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *rvl = mkLabel(rvb, &cn20, COL_ACC, "HA 远程面板");
    lv_obj_align(rvl, LV_ALIGN_CENTER, 0, 0);
}

static void buildSlots(lv_obj_t *pg, int pi) {
    const UiCfg &u = app.ui;
    const PageCfg &pc = app.ui.page[pi];
    // 跳转按钮的目标页若对本机不可见（权限），则该槽位不显示
    auto active = [&](int j) -> bool {
        const SlotCfg &s = pc.slot[j];
        if (!s.type) return false;
        if (s.type == 3) {
            int t = s.target;
            if (t < 0 || t >= u.pageCount) return false;
            if (!uiRoleMatch(u.page[t].role)) return false;
        }
        return true;
    };
    int grid = pc.grid;
    if (grid != 1 && grid != 2 && grid != 4 && grid != 6 && grid != 9) grid = 6;
    int cols = (grid == 1 || grid == 2) ? 1 : (grid == 9 ? 3 : 2);
    int rows = (grid == 1) ? 1 : (grid == 2 ? 2 : (grid == 4 ? 2 : 3));
    const lv_coord_t CW = (460 - (cols - 1) * 8) / cols;
    const lv_coord_t CH = (360 - (rows - 1) * 8) / rows;
    int n = grid < UI_MAX_SLOTS ? grid : UI_MAX_SLOTS;
    int used = 0;
    for (int j = 0; j < n; j++) if (active(j)) used++;
    int row = 0, col = 0;
    for (int j = 0; j < UI_MAX_SLOTS; j++) {
        const SlotCfg &sl = pc.slot[j];
        SlotRt &rt = s_rt[pi][j];
        rt = SlotRt{nullptr, nullptr, nullptr, nullptr, sl.type, sl.entity, sl.relay, sl.target};
        if (j >= n || !active(j)) { rt.type = 0; continue; }
        bool lastOdd = (used % cols == 1) && (row == used / cols);
        lv_coord_t w = lastOdd ? 460 : CW;
        lv_coord_t h = CH;
        lv_coord_t x = lastOdd ? 0 : col * (CW + 8);
        lv_coord_t y = row * (CH + 8);
        if (sl.type == 1) {                       // 只读数值
            lv_obj_t *c = mkCard(pg, w, h, x, y);
            lv_obj_t *t = mkLabel(c, &cn16, u.colSub, sl.label);
            lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
            lv_obj_t *ic = mkLabel(c, &mdi24, u.colSub, entIcon(sl.entity));
            lv_obj_align(ic, LV_ALIGN_TOP_RIGHT, 0, -2);
            rt.val = mkLabel(c, &cn48, u.colTxt, "--");
            lv_obj_align(rt.val, LV_ALIGN_BOTTOM_LEFT, 0, -6);
            rt.unit = mkLabel(c, &cn16, u.colSub, "");
            // 单位紧跟数值右侧且基线对齐（消除"单位位置不对/高度不一"）
            lv_obj_align_to(rt.unit, rt.val, LV_ALIGN_OUT_RIGHT_BOTTOM, 6, -(int)(cn48.base_line - cn16.base_line));
        } else if (sl.type == 5) {                // 全部关闭
            rt.btn = lv_btn_create(pg);
            lv_obj_add_style(rt.btn, &st_btnbad, 0);
            lv_obj_set_size(rt.btn, w, h);
            lv_obj_set_pos(rt.btn, x, y);
            lv_obj_add_event_cb(rt.btn, evAllOff, LV_EVENT_CLICKED, nullptr);
            lv_obj_t *ic = mkLabel(rt.btn, &mdi24, COL_BAD, "\U000F0425");
            lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 10);
            lv_obj_t *lb = mkLabel(rt.btn, &cn20, COL_BAD, sl.label);
            lv_obj_align(lb, LV_ALIGN_BOTTOM_MID, 0, -12);
        } else if (sl.type == 6) {                // 图标
            lv_obj_t *c = mkCard(pg, w, h, x, y);
            lv_obj_t *t = mkLabel(c, &cn16, u.colSub, sl.label);
            lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
            const char *cp = uiIconCp(sl.icon);
            rt.icon = mkLabel(c, &mdi48, u.colAcc, cp ? cp : entIcon(sl.entity));
            lv_obj_align(rt.icon, LV_ALIGN_CENTER, 0, h >= 240 ? -24 : -6);
            rt.val = mkLabel(c, &cn20, u.colTxt, "--");
            lv_obj_align(rt.val, h >= 240 ? LV_ALIGN_CENTER : LV_ALIGN_BOTTOM_MID, 0, h >= 240 ? 34 : -4);
        } else if (sl.type == 7) {                // 仪表盘
            lv_obj_t *c = mkCard(pg, w, h, x, y);
            lv_obj_t *t = mkLabel(c, &cn16, u.colSub, sl.label);
            lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
            rt.gmin = sl.gmin; rt.gmax = sl.gmax > sl.gmin ? sl.gmax : (int16_t)(sl.gmin + 100);
            lv_obj_t *arc = lv_arc_create(c);
            lv_coord_t as = h - 44; if (as > 120) as = 120; if (as < 40) as = 40;
            lv_obj_set_size(arc, as, as);
            lv_obj_align(arc, LV_ALIGN_BOTTOM_LEFT, 2, -2);
            lv_arc_set_range(arc, rt.gmin, rt.gmax);
            lv_arc_set_bg_angles(arc, 135, 405);
            lv_arc_set_value(arc, rt.gmin);
            lv_obj_remove_style(arc, nullptr, LV_PART_KNOB);
            lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_arc_color(arc, lv_color_hex(u.colLine), LV_PART_MAIN);
            lv_obj_set_style_arc_color(arc, lv_color_hex(u.colAcc), LV_PART_INDICATOR);
            rt.aux = arc;
            rt.val = mkLabel(c, &cn24, u.colTxt, "--");
            lv_obj_align(rt.val, LV_ALIGN_RIGHT_MID, -6, 6);
        } else if (sl.type == 8) {                // 统计图表
            lv_obj_t *c = mkCard(pg, w, h, x, y);
            lv_obj_t *t = mkLabel(c, &cn16, u.colSub, sl.label);
            lv_obj_set_width(t, w - 84);           // 窄宫格时标题省略，避免与数值重叠
            lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
            lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
            rt.val = mkLabel(c, &cn16, u.colTxt, "--");
            lv_obj_align(rt.val, LV_ALIGN_TOP_RIGHT, 0, 2);
            lv_obj_t *ch = lv_chart_create(c);
            lv_coord_t chh = h - 42; if (chh < 40) chh = 40;
            lv_obj_set_size(ch, w - 16, chh);
            lv_obj_align(ch, LV_ALIGN_BOTTOM_MID, 0, -4);
            lv_chart_set_type(ch, LV_CHART_TYPE_LINE);
            lv_chart_set_point_count(ch, 60);
            lv_chart_set_div_line_count(ch, 0, 0);
            lv_obj_set_style_bg_opa(ch, LV_OPA_0, 0);
            lv_obj_set_style_border_width(ch, 0, 0);
            lv_chart_series_t *ser = lv_chart_add_series(ch, lv_color_hex(u.colAcc), LV_CHART_AXIS_PRIMARY_Y);
            lv_chart_set_all_value(ch, ser, LV_CHART_POINT_NONE);
            rt.aux = ch; rt.ser = ser;
        } else if (sl.type == 9) {                // 空调遥控
            lv_obj_t *c = mkCard(pg, w, h, x, y);
            lv_obj_t *t = mkLabel(c, &cn16, u.colSub, sl.label);
            lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
            rt.val = mkLabel(c, &cn16, u.colAcc, "关闭");
            lv_obj_align(rt.val, LV_ALIGN_TOP_RIGHT, 0, 0);
            rt.setp = 26;
            rt.aux = mkLabel(c, &cn48, u.colTxt, "26°C");
            lv_obj_align(rt.aux, LV_ALIGN_LEFT_MID, 4, -8);
            const char *BL[4] = { "-", "+", "模式", "开关" };
            const lv_coord_t BX[4] = { 4, 42, 80, 136 }, BW[4] = { 34, 34, 52, 52 };
            for (int k = 0; k < 4; k++) {
                lv_obj_t *b = lv_btn_create(c);
                lv_obj_add_style(b, &st_btn, 0);
                lv_obj_set_size(b, BW[k], 26);
                lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, BX[k], -4);
                lv_obj_add_event_cb(b, evClimate, LV_EVENT_CLICKED, (void *)((uintptr_t)sl.entity | (uintptr_t)k));
                lv_obj_t *bl = mkLabel(b, &cn16, u.colTxt, BL[k]);
                lv_obj_center(bl);
            }
        } else {                                  // 开关 / 继电器 / 跳转
            rt.btn = lv_btn_create(pg);
            lv_obj_add_style(rt.btn, &st_btn, 0);
            if (sl.type == 2 || sl.type == 4) {
                lv_obj_add_style(rt.btn, &st_btn_chk, LV_STATE_CHECKED);
                lv_obj_add_flag(rt.btn, LV_OBJ_FLAG_CHECKABLE);
            }
            lv_obj_set_size(rt.btn, w, h);
            lv_obj_set_pos(rt.btn, x, y);
            if (sl.type == 2)
                lv_obj_add_event_cb(rt.btn, evHaBtn, LV_EVENT_CLICKED, (void *)sl.entity);
            else if (sl.type == 4)
                lv_obj_add_event_cb(rt.btn, evRelay, LV_EVENT_CLICKED, (void *)(intptr_t)sl.relay);
            else
                lv_obj_add_event_cb(rt.btn, evJump, LV_EVENT_CLICKED, (void *)(intptr_t)sl.target);
            rt.icon = mkLabel(rt.btn, &mdi24, u.colSub,
                              sl.type == 3 ? "\U000F0142" : (sl.type == 4 ? "\U000F0425" : entIcon(sl.entity)));
            lv_obj_align(rt.icon, h >= 240 ? LV_ALIGN_CENTER : LV_ALIGN_TOP_MID, 0, h >= 240 ? -30 : 10);
            lv_obj_t *lb = mkLabel(rt.btn, &cn20, u.colTxt, sl.label);
            lv_obj_align(lb, h >= 240 ? LV_ALIGN_CENTER : LV_ALIGN_BOTTOM_MID, 0, h >= 240 ? 26 : -12);
        }
        col++;
        if (col == cols || lastOdd) { col = 0; row++; }
    }
}

static void buildAll() {
    const UiCfg &u = app.ui;
    stylesInit();
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_hex(u.colBg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    // 顶栏
    lv_obj_t *top = lv_obj_create(scr);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, SCR_W, TOP_H);
    lv_obj_align(top, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(top, lv_color_hex(u.colBg), 0);
    lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(top, 1, 0);
    lv_obj_set_style_border_color(top, lv_color_hex(u.colLine), 0);
    lv_obj_set_style_border_side(top, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_pad_left(top, 14, 0);
    lv_obj_set_style_pad_right(top, 14, 0);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    top_time = mkLabel(top, &cn24, u.colTxt, "--:--");
    lv_obj_align(top_time, LV_ALIGN_LEFT_MID, 0, 0);
    top_date = mkLabel(top, &cn16, u.colSub, "日期待同步");
    lv_obj_align(top_date, LV_ALIGN_LEFT_MID, 86, 2);
    top_ha = mkLabel(top, &mdi24, u.colSub, "\U000F07D0");
    lv_obj_align(top_ha, LV_ALIGN_RIGHT_MID, 0, 0);
    top_wifi = mkLabel(top, &mdi24, u.colSub, "\U000F05A9");
    lv_obj_align(top_wifi, LV_ALIGN_RIGHT_MID, -34, 0);

    // 底栏顺序：order 升序，仅可见页 + 权限匹配页（动态，无页数上限）
    uiRtEnsure(u.pageCount);
    int *order = (int *)malloc((u.pageCount ? u.pageCount : 1) * sizeof(int));
    int n = 0;
    for (int i = 0; i < u.pageCount; i++)
        if ((u.page[i].visible || u.page[i].kind != 1) && uiRoleMatch(u.page[i].role)) order[n++] = i;
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n; b++)
            if (u.page[order[b]].order < u.page[order[a]].order) { int t = order[a]; order[a] = order[b]; order[b] = t; }

    s_tv = lv_tabview_create(scr, LV_DIR_BOTTOM, TAB_H);
    lv_obj_set_size(s_tv, SCR_W, SCR_H - TOP_H);
    lv_obj_align(s_tv, LV_ALIGN_TOP_MID, 0, TOP_H);
    lv_obj_set_style_bg_color(s_tv, lv_color_hex(u.colBg), 0);
    lv_obj_set_style_bg_opa(s_tv, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_tv, 0, 0);
    lv_obj_t *tb = lv_tabview_get_tab_btns(s_tv);
    lv_obj_add_style(tb, &st_tabbar, 0);
    lv_obj_add_style(tb, &st_tabbtn, LV_PART_ITEMS);
    lv_obj_add_style(tb, &st_tabbtn_chk, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_t *content = lv_tabview_get_content(s_tv);
    lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_opa(content, LV_OPA_TRANSP, 0);

    for (int i = 0; i < u.pageCount; i++) s_tabIndex[i] = -1;
    memset(s_rt, 0, sizeof(SlotRt) * UI_MAX_SLOTS * u.pageCount);
    for (int k = 0; k < n; k++) {
        int pi = order[k];
        const PageCfg &pc = u.page[pi];
        lv_obj_t *pg = lv_tabview_add_tab(s_tv, pc.name);
        s_tabIndex[pi] = k;
        lv_obj_clear_flag(pg, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(pg, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_style_pad_all(pg, 10, 0);
        lv_obj_set_style_bg_opa(pg, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(pg, 0, 0);
        if (pc.kind == 0) buildHome(pg);
        else if (pc.kind == 2) buildSettings(pg);
        else buildSlots(pg, pi);
    }
    free(order);
    lv_tabview_set_act(s_tv, 0, LV_ANIM_OFF);

    // 初始状态回填
    for (int i = 0; i < haRegCount(); i++) uiRefreshHa(i);
    for (int i = 0; i < 3; i++) uiSetRelay(i, app.relay[i]);
    uiSetWeather();
}

void uiInit() {
    lv_init();
    // ESP32-S3 OPI PSRAM 对分散写入（文字字形）有缓存一致性缺陷，全屏 PSRAM 缓冲会导致中文斜切乱码；
    // 改用内部 RAM 条带缓冲（厂家 Demo 验证范式），整帧顺序拷贝到 RGB 帧缓冲不受影响。
    #define LV_BUF_LINES 80   // 内部 RAM 条带行数：越大 flush 调用越少、切页越流畅（80 行≈76.8KB）
    s_buf = (lv_color_t *)heap_caps_malloc(SCR_W * LV_BUF_LINES * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_buf) s_buf = (lv_color_t *)heap_caps_malloc(SCR_W * 40 * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint32_t bufPx = s_buf ? SCR_W * LV_BUF_LINES : SCR_W * 40;
    if (!s_buf) { s_buf = (lv_color_t *)heap_caps_malloc(SCR_W * SCR_H * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); bufPx = SCR_W * SCR_H; }
    // 影子缓冲直接复用 RGB 帧缓冲（dispFlush 已直写），省一次全屏 PSRAM 拷贝
    if (!s_shadow) s_shadow = ((Arduino_ST7701_RGBPanel *)gfx)->getFramebuffer();
    if (!s_shadow) s_shadow = (uint16_t *)heap_caps_malloc(SCR_W * SCR_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    lv_disp_draw_buf_init(&s_draw_buf, s_buf, nullptr, bufPx);
    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res = SCR_W;
    s_disp_drv.ver_res = SCR_H;
    s_disp_drv.flush_cb = dispFlush;
    s_disp_drv.draw_buf = &s_draw_buf;
    lv_disp_drv_register(&s_disp_drv);
    lv_indev_drv_init(&s_indev_drv);
    s_indev_drv.type = LV_INDEV_TYPE_POINTER;
    s_indev_drv.read_cb = indevRead;
    lv_indev_drv_register(&s_indev_drv);
    s_drvReady = true;
    buildAll();
}

void uiRebuild() {
    if (!s_drvReady) return;
    lv_obj_clean(lv_scr_act());
    buildAll();
}

// ---------------- 刷新接口 ----------------
void uiTickTime(const char *hhmm, const char *date) {
    if (top_time) lv_label_set_text(top_time, hhmm);
    if (home_clock) lv_label_set_text(home_clock, hhmm);
    if (top_date) lv_label_set_text(top_date, date);
    if (home_date) lv_label_set_text(home_date, date);
}

void uiSetWeather() {
    if (!app.wx.valid || !w_temp) return;
    char b[80];
    lv_label_set_text(w_icon, weatherIcon(app.wx.code));
    snprintf(b, sizeof(b), "%.0f°", app.wx.temp);
    lv_label_set_text(w_temp, b);
    snprintf(b, sizeof(b), "%s · %s", app.cfg.wxCity, weatherText(app.wx.code));
    lv_label_set_text(w_cond, b);
    fontAudit(b, &cn20);
    snprintf(b, sizeof(b), "体感 %.0f°  湿度 %.0f%%  风速 %.0f", app.wx.feels, app.wx.humidity, app.wx.wind);
    lv_label_set_text(w_detail, b);
    fontAudit(b, &cn16);
    for (int i = 0; i < 3; i++) {
        lv_label_set_text(fc_icon[i], weatherIcon(app.wx.days[i].code));
        snprintf(b, sizeof(b), "%.0f / %.0f°", app.wx.days[i].tmin, app.wx.days[i].tmax);
        lv_label_set_text(fc_temp[i], b);
    }
}

static void fmtHa(int idx, char *out, size_t n) {
    const HaItem &it = app.ha[idx];
    if (!it.ok) { snprintf(out, n, "--"); return; }
    char *end = nullptr;
    float v = strtof(it.state, &end);
    bool num = (end != it.state) && (*end == 0);
    if (!num) { snprintf(out, n, "%.12s", it.state); return; }
    int dec = 0;
    if (strstr(it.unit, "°")) dec = 1;
    else if (!strcmp(it.unit, "kWh")) dec = 2;
    char tmp[24];
    snprintf(tmp, sizeof(tmp), "%.*f", dec, v);
    // ° 与 % 直接并入大数字，其余单位放右下角小字
    if (strstr(it.unit, "°")) snprintf(out, n, "%s°", tmp);
    else if (!strcmp(it.unit, "%")) snprintf(out, n, "%s%%", tmp);
    else snprintf(out, n, "%s", tmp);
}

void uiRefreshHa(int idx) {
    if (idx < 0 || idx >= haRegCount()) return;
    char b[48];
    fmtHa(idx, b, sizeof(b));
    fontAudit(b, &cn48);
    const HaItem &it = app.ha[idx];
    bool inlineUnit = it.ok && (strstr(it.unit, "°") || !strcmp(it.unit, "%"));
    bool on = it.ok && strcmp(it.state, "on") == 0;
    for (int p = 0; p < app.ui.pageCount; p++)
        for (int j = 0; j < UI_MAX_SLOTS; j++) {
            SlotRt &rt = s_rt[p][j];
            if (!rt.entity || strcmp(rt.entity, it.entity) != 0) continue;
            if (rt.type == 1 && rt.val) lv_label_set_text(rt.val, b);
            if (rt.type == 1 && rt.unit) {
                lv_label_set_text(rt.unit, inlineUnit ? "" : it.unit);
                fontAudit(it.unit, &cn16);
                if (rt.val) lv_obj_align_to(rt.unit, rt.val, LV_ALIGN_OUT_RIGHT_BOTTOM, 6, -(int)(cn48.base_line - cn16.base_line));
            }
            if (rt.type == 2 && rt.btn) {
                if (on) lv_obj_add_state(rt.btn, LV_STATE_CHECKED);
                else lv_obj_clear_state(rt.btn, LV_STATE_CHECKED);
                if (rt.icon) lv_obj_set_style_text_color(rt.icon,
                    lv_color_hex(on ? app.ui.colAcc : app.ui.colSub), 0);
            }
            if (rt.type == 6 && rt.val) lv_label_set_text(rt.val, b);
            if (rt.type == 7 && rt.aux && rt.val) {
                float v = atof(it.state);
                int iv = (int)v; if (iv < rt.gmin) iv = rt.gmin; if (iv > rt.gmax) iv = rt.gmax;
                lv_arc_set_value(rt.aux, iv);
                lv_label_set_text(rt.val, b);
            }
            if (rt.type == 8 && rt.aux && rt.ser) {
                lv_chart_set_next_value(rt.aux, (lv_chart_series_t *)rt.ser, (lv_coord_t)atof(it.state));
                if (rt.val) lv_label_set_text(rt.val, b);
            }
            if (rt.type == 9 && rt.val) lv_label_set_text(rt.val, climateModeCn(it.state));
        }
}

void uiSetRelay(int i, bool on) {
    for (int p = 0; p < app.ui.pageCount; p++)
        for (int j = 0; j < UI_MAX_SLOTS; j++) {
            SlotRt &rt = s_rt[p][j];
            if (rt.type == 4 && rt.relay == i && rt.btn) {
                if (on) lv_obj_add_state(rt.btn, LV_STATE_CHECKED);
                else lv_obj_clear_state(rt.btn, LV_STATE_CHECKED);
            }
        }
}

void uiSetNet(bool wifiUp, int rssi, bool haLive) {
    if (!top_wifi) return;
    lv_obj_set_style_text_color(top_wifi, lv_color_hex(wifiUp ? app.ui.colAcc : app.ui.colSub), 0);
    lv_obj_set_style_text_color(top_ha, lv_color_hex(haLive ? COL_GOOD : app.ui.colSub), 0);
}

void uiSetStatus(const char *ssid, const char *ip, bool haLive) {
    if (!s_ssid) return;
    char b[96];
    snprintf(b, sizeof(b), "WiFi    %s", ssid);
    lv_label_set_text(s_ssid, b);
    snprintf(b, sizeof(b), "IP      %s", ip);
    lv_label_set_text(s_ip, b);
    snprintf(b, sizeof(b), "HA      %s", haLive ? "实时推送中" : "未连接");
    lv_label_set_text(s_ha, b);
    fontAudit(b, &cn16);
}

const uint16_t *uiFrameBuf() { return s_shadow; }   // 全屏影子缓冲（dispFlush 同步），供 /shot 快照