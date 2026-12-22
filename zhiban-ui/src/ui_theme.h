#ifndef UI_THEME_H
#define UI_THEME_H

#include <stdint.h>
#include "fb_gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 设计令牌（Calm Instrument）
 * 目标：800x480 电容屏、手指点按、客厅距离 40~70cm。
 * 规则：一种纸/墨底色、一个强调色、统一圆角、发丝线代替重投影。
 */

typedef struct {
    const char *name;

    /* 底色与表面 */
    uint16_t bg_top, bg_bot;   /* 壁纸渐变 */
    uint16_t surface;          /* 卡片底 */
    uint16_t surface_alt;      /* 次级底 */
    uint16_t hairline;         /* 1px 分隔线 */
    uint16_t line_strong;      /* 需要强调的分隔线 */

    /* 文字 */
    uint16_t ink;              /* 主文字 */
    uint16_t ink_soft;         /* 次文字 */
    uint16_t muted;            /* 说明文字 */

    /* 强调色：整个界面只有一个 */
    uint16_t accent;
    uint16_t accent_soft;      /* 强调色的浅底 */
    uint16_t on_accent;        /* 强调底上的字色 */

    /* 状态色，只用于状态，不做装饰 */
    uint16_t ok;
    uint16_t warn;
    uint16_t danger;

    /* 图标底色（同色系低饱和，一排六个之间可区分） */
    uint16_t chip[6];
    uint16_t on_chip[6];
} UiPalette;

extern const UiPalette *UI;
extern int g_ui_dark;

void ui_theme_init(int theme_id);
void ui_theme_apply_kid(int kid_theme); /* 0=男宝蓝天白卡通, 1=女宝樱花粉白卡通 */
const UiPalette *ui_theme_palette(int theme_id);   /* 0 纸白 / 1 石墨 / 2 陶土 / 3 苔绿 */
int  ui_theme_id(void);
const char *ui_theme_name(void);

/* 间距与圆角token */
#define UI_S1 4
#define UI_S2 8
#define UI_S3 12
#define UI_S4 16
#define UI_S5 20
#define UI_S6 24
#define UI_S7 32

#define UI_R_CARD 18
#define UI_R_CTRL 12
#define UI_R_CHIP 14
#define UI_R_PILL 999

/* 字号 token */
#define UI_T_LABEL 12
#define UI_T_META  13
#define UI_T_BODY  15
#define UI_T_BODY_L 17
#define UI_T_TITLE 22
#define UI_T_H1    34
#define UI_T_CLOCK 26

/* 常用组合件 */
void ui_card(Rect r, int pressed);                 /* 卡片底 + 发丝边 */
void ui_card_alt(Rect r);                          /* 次级卡片 */
void ui_pill(Rect r, uint16_t bg, uint16_t fg, const char *text, int px);
void ui_icon_button(Rect r, int pressed);          /* 圆形幽灵按钮底 */
void ui_hairline(int x, int y, int w);
/* 分段控件：一条轨道 + 一个被选中的滑块 */
void ui_segmented(Rect r, const char **labels, int n, int active, int px);
/* 开关：44×24 胶囊，on 时填充强调色 */
void ui_switch(int x, int y, int on);
/* 主按钮 / 幽灵按钮 / 危险按钮 */
void ui_btn(Rect r, const char *label, int kind, int pressed, int px);
#define UI_BTN_PRIMARY 0
#define UI_BTN_GHOST   1
#define UI_BTN_DANGER  2
#define UI_BTN_QUIET   3             /* 1px 分隔线 */
void ui_section_label(int x, int y, const char *text);
int  ui_text_width(const char *utf8, int px);

#ifdef __cplusplus
}
#endif

#endif
