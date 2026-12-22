#include "ui_theme.h"
#include <string.h>

/* ---------- 纸白：客厅日常 ---------- */
static const UiPalette P_PAPER = {
    "paper",
    rgb565(248, 244, 232), rgb565(237, 233, 221),
    rgb565(255, 255, 255), rgb565(244, 241, 234),
    rgb565(222, 216, 203), rgb565(199, 191, 176),
    rgb565(20, 22, 26), rgb565(69, 71, 77), rgb565(139, 133, 119),
    rgb565(192, 68, 42), rgb565(246, 232, 226), rgb565(255, 255, 255),
    rgb565(47, 125, 90), rgb565(169, 112, 28), rgb565(178, 58, 58),
    {
        rgb565(227, 234, 226), rgb565(238, 230, 214), rgb565(242, 223, 216),
        rgb565(221, 231, 238), rgb565(231, 227, 241), rgb565(232, 230, 225),
    },
    {
        rgb565(47, 74, 58), rgb565(107, 87, 50), rgb565(138, 67, 48),
        rgb565(51, 86, 110), rgb565(78, 68, 104), rgb565(64, 62, 56),
    },
};

/* ---------- 石墨：夜间与低光 ---------- */
static const UiPalette P_GRAPHITE = {
    "graphite",
    rgb565(16, 17, 20), rgb565(25, 26, 31),
    rgb565(28, 30, 35), rgb565(35, 38, 44),
    rgb565(46, 50, 58), rgb565(62, 67, 77),
    rgb565(243, 242, 238), rgb565(185, 182, 174), rgb565(126, 129, 137),
    rgb565(224, 138, 60), rgb565(56, 39, 26), rgb565(23, 19, 14),
    rgb565(85, 185, 138), rgb565(210, 160, 85), rgb565(224, 115, 110),
    {
        rgb565(38, 52, 44), rgb565(56, 47, 33), rgb565(58, 38, 33),
        rgb565(33, 46, 58), rgb565(44, 39, 58), rgb565(42, 41, 38),
    },
    {
        rgb565(150, 210, 178), rgb565(226, 196, 140), rgb565(232, 162, 146),
        rgb565(148, 190, 222), rgb565(184, 174, 224), rgb565(198, 194, 184),
    },
};

/* ---------- 陶土：暖色起居室 ---------- */
static const UiPalette P_CLAY = {
    "clay",
    rgb565(247, 238, 228), rgb565(236, 226, 212),
    rgb565(255, 252, 248), rgb565(244, 236, 226),
    rgb565(226, 214, 200), rgb565(203, 188, 170),
    rgb565(38, 28, 22), rgb565(84, 68, 58), rgb565(146, 128, 114),
    rgb565(176, 74, 40), rgb565(245, 227, 216), rgb565(255, 255, 255),
    rgb565(63, 122, 86), rgb565(166, 108, 32), rgb565(168, 62, 48),
    {
        rgb565(230, 232, 220), rgb565(240, 228, 210), rgb565(244, 220, 208),
        rgb565(220, 228, 232), rgb565(233, 224, 236), rgb565(234, 226, 216),
    },
    {
        rgb565(52, 74, 56), rgb565(110, 84, 44), rgb565(140, 62, 42),
        rgb565(50, 82, 100), rgb565(80, 64, 100), rgb565(70, 62, 52),
    },
};

/* ---------- 苔绿：安静的深色 ---------- */
static const UiPalette P_SAGE = {
    "sage",
    rgb565(18, 22, 20), rgb565(27, 33, 30),
    rgb565(31, 37, 33), rgb565(39, 46, 41),
    rgb565(52, 60, 54), rgb565(70, 80, 72),
    rgb565(240, 243, 238), rgb565(180, 189, 180), rgb565(122, 132, 123),
    rgb565(210, 178, 92), rgb565(52, 47, 30), rgb565(22, 20, 14),
    rgb565(104, 186, 140), rgb565(206, 172, 96), rgb565(214, 120, 104),
    {
        rgb565(40, 54, 45), rgb565(56, 52, 34), rgb565(58, 40, 34),
        rgb565(34, 48, 56), rgb565(44, 44, 58), rgb565(44, 44, 42),
    },
    {
        rgb565(152, 206, 172), rgb565(224, 200, 146), rgb565(230, 166, 150),
        rgb565(150, 190, 214), rgb565(182, 178, 216), rgb565(196, 196, 188),
    },
};

/* ---------- 男宝：清爽蓝天白卡通 ---------- */
static const UiPalette P_KID_BOY = {
    "kid_boy",
    rgb565(237, 248, 253), rgb565(220, 240, 251), /* #EDF8FD -> #DCF0FB */
    rgb565(255, 255, 255), rgb565(229, 244, 253), /* #FFFFFF / #E5F4FD */
    rgb565(144, 202, 249), rgb565(66, 165, 245),  /* #90CAF9 / #42A5F5 */
    rgb565(29, 53, 87),    rgb565(69, 100, 132), rgb565(110, 138, 166), /* #1D3557 / #456484 / #6E8AA6 */
    rgb565(30, 156, 230),  rgb565(223, 243, 254), rgb565(255, 255, 255), /* #1E9CE6 / #DFF3FE / #FFFFFF */
    rgb565(38, 178, 122),  rgb565(236, 152, 42),  rgb565(226, 76, 92),
    {
        rgb565(223, 243, 254), rgb565(226, 248, 240), rgb565(255, 242, 224),
        rgb565(232, 236, 254), rgb565(252, 234, 242), rgb565(232, 244, 248),
    },
    {
        rgb565(22, 124, 198), rgb565(24, 138, 96),  rgb565(196, 114, 26),
        rgb565(74, 88, 186),  rgb565(192, 68, 116), rgb565(42, 108, 146),
    },
};

/* ---------- 女宝：梦幻樱花粉白卡通 ---------- */
static const UiPalette P_KID_GIRL = {
    "kid_girl",
    rgb565(255, 244, 248), rgb565(255, 229, 239), /* #FFF4F8 -> #FFE5EF */
    rgb565(255, 255, 255), rgb565(255, 235, 242), /* #FFFFFF / #FFEBF2 */
    rgb565(244, 143, 177), rgb565(236, 64, 122),  /* #F48FB1 / #EC407A */
    rgb565(74, 28, 51),    rgb565(120, 65, 94),  rgb565(158, 107, 132), /* #4A1C33 / #78415E / #9E6B84 */
    rgb565(240, 82, 139),  rgb565(255, 227, 238), rgb565(255, 255, 255), /* #F0528B / #FFE3EE / #FFFFFF */
    rgb565(232, 92, 142),  rgb565(232, 148, 56),  rgb565(214, 62, 88),
    {
        rgb565(255, 227, 238), rgb565(243, 229, 245), rgb565(255, 238, 224),
        rgb565(227, 242, 253), rgb565(255, 228, 232), rgb565(244, 232, 242),
    },
    {
        rgb565(206, 48, 106), rgb565(132, 68, 152), rgb565(198, 112, 42),
        rgb565(42, 120, 178), rgb565(188, 52, 92),  rgb565(116, 64, 108),
    },
};

static const UiPalette *const P_TABLE[4] = {&P_PAPER, &P_GRAPHITE, &P_CLAY, &P_SAGE};

const UiPalette *UI = &P_PAPER;
int g_ui_dark = 0;
static int s_theme = 0;

const UiPalette *ui_theme_palette(int theme_id) {
    return P_TABLE[theme_id & 3];
}

void ui_theme_init(int theme_id) {
    if (theme_id < 0 || theme_id > 3) theme_id = 0;
    s_theme = theme_id;
    UI = P_TABLE[theme_id];
    /* 石墨 / 苔绿 属于深色系 */
    g_ui_dark = (theme_id == 1 || theme_id == 3);
}

void ui_theme_apply_kid(int kid_theme) {
    s_theme = kid_theme ? 5 : 4;
    UI = kid_theme ? &P_KID_GIRL : &P_KID_BOY;
    g_ui_dark = 0;
}

int ui_theme_id(void) { return s_theme; }
const char *ui_theme_name(void) { return UI->name; }

int ui_text_width(const char *utf8, int px) { return gfx_measure_text(utf8, px); }

void ui_hairline(int x, int y, int w) {
    gfx_fill_rect(x, y, w, 1, UI->hairline);
}

void ui_card(Rect r, int pressed) {
    uint16_t bg = pressed ? UI->surface_alt : UI->surface;
    if (g_ui_dark) {
        gfx_fill_round_rect(r.x, r.y, r.w, r.h, UI_R_CARD, bg);
        gfx_stroke_round_rect(r.x, r.y, r.w, r.h, UI_R_CARD, 1, UI->hairline);
    } else {
        /* 浅色底不投影：靠发丝线和留白分层，避免灰色脏边 */
        gfx_fill_round_rect(r.x, r.y, r.w, r.h, UI_R_CARD, bg);
        gfx_stroke_round_rect(r.x, r.y, r.w, r.h, UI_R_CARD, 1, pressed ? UI->line_strong : UI->hairline);
    }
}

void ui_card_alt(Rect r) {
    gfx_fill_round_rect(r.x, r.y, r.w, r.h, UI_R_CARD, UI->surface_alt);
    gfx_stroke_round_rect(r.x, r.y, r.w, r.h, UI_R_CARD, 1, UI->hairline);
}

void ui_icon_button(Rect r, int pressed) {
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2, rad = (r.w < r.h ? r.w : r.h) / 2;
    gfx_fill_circle(cx, cy, rad, pressed ? UI->surface_alt : UI->surface);
    gfx_stroke_circle(cx, cy, rad, 1, UI->hairline);
}

void ui_pill(Rect r, uint16_t bg, uint16_t fg, const char *text, int px) {
    int rad = r.h / 2;
    gfx_fill_round_rect(r.x, r.y, r.w, r.h, rad, bg);
    gfx_draw_text_centered(r, text, px, fg);
}

void ui_section_label(int x, int y, const char *text) {
    gfx_draw_text(x, y, text, UI_T_LABEL, UI->muted);
}

void ui_segmented(Rect r, const char **labels, int n, int active, int px) {
    if (n <= 0) return;
    gfx_fill_round_rect(r.x, r.y, r.w, r.h, r.h / 2, UI->surface_alt);
    int seg = (r.w - 8) / n;
    for (int i = 0; i < n; i++) {
        Rect s = {r.x + 4 + i * seg, r.y + 4, seg - 4, r.h - 8};
        int on = (i == active);
        if (on) gfx_fill_round_rect(s.x, s.y, s.w, s.h, (r.h - 8) / 2, UI->surface);
        gfx_draw_text_centered(s, labels[i], px, on ? UI->ink : UI->muted);
    }
}

void ui_switch(int x, int y, int on) {
    int w = 44, h = 24;
    gfx_fill_round_rect(x, y, w, h, h / 2, on ? UI->accent : UI->hairline);
    int knob = 18;
    int kx = on ? x + w - knob - 3 : x + 3;
    gfx_fill_circle(kx + knob / 2, y + h / 2, knob / 2, on ? UI->on_accent : UI->surface);
}

void ui_btn(Rect r, const char *label, int kind, int pressed, int px) {
    uint16_t fill = UI->surface, text = UI->ink, line = UI->hairline;
    int stroke = 1;
    if (kind == UI_BTN_PRIMARY) { fill = UI->accent; text = UI->on_accent; stroke = 0; }
    else if (kind == UI_BTN_DANGER) { fill = UI->danger; text = rgb565(255, 255, 255); stroke = 0; }
    else if (kind == UI_BTN_QUIET) { fill = UI->surface_alt; stroke = 0; }
    if (pressed && kind != UI_BTN_PRIMARY && kind != UI_BTN_DANGER) fill = UI->surface_alt;
    gfx_fill_round_rect(r.x, r.y, r.w, r.h, r.h / 2, fill);
    if (stroke) gfx_stroke_round_rect(r.x, r.y, r.w, r.h, r.h / 2, 1, line);
    gfx_draw_text_centered(r, label, px, text);
}
