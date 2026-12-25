#include "apps.h"
#include "voice_hud.h"

#include <stdio.h>
#include <string.h>

static int g_role_idx = 0;

static const char *g_role_names[4] = {
    "英语口语外教",
    "编程与科技助手",
    "睡前故事大王",
    "百科问答伙伴"
};
static const char *g_role_tips[4] = {
    "唤醒后可直接用中/英文练习对话纠音",
    "适合询问代码、Linux、硬件与技术原理",
    "适合给孩子讲童话、科幻或历史故事",
    "日常闲聊、百科知识、生活实用建议"
};
static uint16_t g_role_cols[4];   /* 颜色随主题变化，运行时赋值 */

void aihub_init(void) {}
void aihub_shutdown(void) {}

void aihub_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 14;
    int cw = (w - 56) / 2;
    int ch = (h - y - 54) / 2;
    for (int i = 0; i < 4; i++) {
        Rect c = {20 + (i % 2) * (cw + 16), y + (i / 2) * (ch + 14), cw, ch};
        if (rect_contains(c, ev->x, ev->y)) {
            g_role_idx = i;
            fm_pause_if_playing();
            zen_pause_if_playing();
            voice_hud_trigger_wakeup(st->now_ms);
            st->need_redraw = 1;
            return;
        }
    }
}

void aihub_render(AppState *st) {
    g_role_cols[0] = UI->accent;
    g_role_cols[1] = UI->ok;
    g_role_cols[2] = UI->ink_soft;
    g_role_cols[3] = UI->warn;
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "AI 角色", 1);

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 14;
    int cw = (w - 56) / 2;
    int ch = (h - y - 54) / 2;
    for (int i = 0; i < 4; i++) {
        Rect c = {20 + (i % 2) * (cw + 16), y + (i / 2) * (ch + 14), cw, ch};
        ui_card(c, 0);
        if (i == g_role_idx) gfx_stroke_round_rect(c.x, c.y, c.w, c.h, UI_R_CARD, 2, UI->accent);
        gfx_fill_round_rect(c.x + 22, c.y + 26, 4, c.h - 52, 2, g_role_cols[i]);
        gfx_draw_text_bold(c.x + 38, c.y + 26, g_role_names[i], 22, UI->ink);
        Rect tip_r = {c.x + 38, c.y + 60, c.w - 52, c.h - 104};
        gfx_set_clip(tip_r.x, tip_r.y, tip_r.w, tip_r.h);
        gfx_draw_text_page(tip_r, g_role_tips[i], (int)strlen(g_role_tips[i]), 0, 14, 3, UI->muted);
        gfx_reset_clip();
        gfx_draw_text(c.x + 38, c.y + c.h - 40, "点击唤醒小智", 14, g_role_cols[i]);
    }
    gfx_set_clip(20, h - 34, w - 40, 28);
    gfx_draw_text(22, h - 30, "提示：如需查词或口语发音，可在「宝宝工具」中打开「双语翻译」", 15, COL_MUTED);
    gfx_reset_clip();
}
