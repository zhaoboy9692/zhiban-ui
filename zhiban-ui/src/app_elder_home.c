#include "apps.h"
#include "elder_common.h"
#include "voice_hud.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

extern int g_topbar_compact;

typedef struct {
    ScreenId screen;
    const char *title;
    const char *sub;
    int chip_idx;
    int action_type; /* 0=normal switch, 1=fm opera, 2=sos tab */
} ElderTile;

static const ElderTile g_elder_tiles[8] = {
    /* 第 1 页（最高频 4 大功能） */
    {SCREEN_ELDER_MED,    "吃药健康", "按时吃药 · 记血压", 0, 0},
    {SCREEN_FM,           "听戏评书", "京剧豫剧 · 评书老歌", 2, 1},
    {SCREEN_ELDER_FAMILY, "亲情留言", "看家人消息 · 发语音", 3, 0},
    {SCREEN_ELDER_NEWS,   "晨报防诈", "每日新闻 · 防骗查询", 1, 0},
    /* 第 2 页（陪伴与娱乐） */
    {SCREEN_ELDER_MEMOIR, "口述回忆", "录人生故事传家人", 4, 0},
    {SCREEN_ELDER_BRAIN,  "益智健脑", "成语接龙 · 猜老歌", 0, 0},
    {SCREEN_PHOTOS,       "家庭相册", "大屏全屏看照片", 3, 0},
    {SCREEN_EBOOK,        "大字听书", "语音自动朗读文章", 5, 0},
};

static void get_elder_home_rects(Rect *voice_btn, Rect *speak_weather, Rect *checkin_btn,
                                 Rect tiles[4], Rect *b_page, Rect *b_sos, Rect *b_set) {
    int w = gfx_width(), h = gfx_height();
    int rail_x = 20, rail_w = 264, top_y = TOPBAR_H + 12;
    *speak_weather = (Rect){rail_x + 14, top_y + 214, 128, 38};
    *checkin_btn   = (Rect){rail_x + 16, top_y + 256, rail_w - 32, 44};
    *voice_btn     = (Rect){rail_x + 12, h - 94, rail_w - 24, 68};

    int gx = rail_x + rail_w + 16;
    int gw = w - gx - 20;
    int gap = 14;
    int cw = (gw - gap) / 2;
    int ch = 152;
    for (int i = 0; i < 4; i++) {
        tiles[i] = (Rect){gx + (i % 2) * (cw + gap), top_y + (i / 2) * (ch + gap), cw, ch};
    }

    int by = h - 72;
    *b_page = (Rect){gx, by, 174, 56};
    *b_sos  = (Rect){gx + 186, by, 162, 56};
    *b_set  = (Rect){gx + 360, by, gw - 360, 56};
}

static void draw_tile_badge_glyph(int cx, int cy, int idx, uint16_t fg) {
    switch (idx) {
        case 0: /* Cross / pill */
            gfx_fill_round_rect(cx - 10, cy - 3, 20, 6, 2, fg);
            gfx_fill_round_rect(cx - 3, cy - 10, 6, 20, 2, fg);
            break;
        case 1: /* Music/opera note / wave */
            gfx_stroke_circle(cx, cy, 9, 2, fg);
            gfx_fill_circle(cx, cy, 3, fg);
            break;
        case 2: /* Heart/message */
            gfx_fill_round_rect(cx - 10, cy - 7, 20, 14, 4, fg);
            gfx_fill_round_rect(cx - 4, cy + 5, 6, 6, 2, fg);
            break;
        case 3: /* Shield / news */
            gfx_stroke_round_rect(cx - 9, cy - 10, 18, 20, 5, 2, fg);
            gfx_draw_line(cx - 4, cy, cx - 1, cy + 4, 2, fg);
            gfx_draw_line(cx - 1, cy + 4, cx + 6, cy - 4, 2, fg);
            break;
        case 4: /* Book / memoir */
            gfx_stroke_round_rect(cx - 9, cy - 10, 18, 20, 3, 2, fg);
            gfx_draw_line(cx - 4, cy - 4, cx + 5, cy - 4, 2, fg);
            gfx_draw_line(cx - 4, cy + 2, cx + 5, cy + 2, 2, fg);
            break;
        case 5: /* Brain / grid */
            gfx_stroke_circle(cx, cy, 9, 2, fg);
            gfx_draw_line(cx, cy - 9, cx, cy + 9, 2, fg);
            gfx_draw_line(cx - 9, cy, cx + 9, cy, 2, fg);
            break;
        case 6: /* Photo frame */
            gfx_stroke_round_rect(cx - 10, cy - 8, 20, 16, 3, 2, fg);
            gfx_fill_circle(cx - 4, cy - 2, 2, fg);
            break;
        default: /* Speaker / audio book */
            gfx_fill_round_rect(cx - 8, cy - 5, 6, 10, 2, fg);
            gfx_stroke_circle(cx + 2, cy, 7, 2, fg);
            break;
    }
}

void elder_home_render(const AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    g_topbar_compact = 1;
    app_draw_topbar(st, "长辈陪伴桌面", 0);
    g_topbar_compact = 0;

    Rect voice_btn, speak_weather, checkin_btn, tiles[4], b_page, b_sos, b_set;
    get_elder_home_rects(&voice_btn, &speak_weather, &checkin_btn, tiles, &b_page, &b_sos, &b_set);

    int rail_x = 20, rail_w = 264, top_y = TOPBAR_H + 12;
    int h = gfx_height();
    ui_card((Rect){rail_x, top_y, rail_w, h - top_y - 16}, 0);

    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    static const char *wd[7] = {"日", "一", "二", "三", "四", "五", "六"};

    char clk[16], date_s[48], lunar_s[64], term_s[48], wbrief[48];
    snprintf(clk, sizeof(clk), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    snprintf(date_s, sizeof(date_s), "%d年%d月%d日 星期%s",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, wd[tmv.tm_wday]);
    elder_format_lunar(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, lunar_s, sizeof(lunar_s));
    elder_solar_term(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, term_s, sizeof(term_s));
    weather_get_brief(wbrief, sizeof(wbrief));

    gfx_draw_text_bold(rail_x + 18, top_y + 14, clk, 66, UI->ink);
    gfx_draw_text_bold(rail_x + 16, top_y + 94, date_s, 19, UI->ink_soft);
    gfx_draw_text_bold(rail_x + 16, top_y + 122, lunar_s, 17, UI->accent);
    if (term_s[0]) {
        gfx_draw_text(rail_x + 16, top_y + 146, term_s, 14, UI->muted);
    }
    ui_hairline(rail_x + 14, top_y + 170, rail_w - 28);

    const char *wb = wbrief[0] ? strchr(wbrief, ' ') : NULL;
    gfx_draw_text_bold(rail_x + 16, top_y + 182,
                       wb ? wb + 1 : (wbrief[0] ? wbrief : "天气加载中..."),
                       18, UI->ink);

    int tdown = 0, tx = 0, ty = 0;
    touch_get_state(&tdown, &tx, &ty);

    ui_btn(speak_weather, "播报天气", UI_BTN_GHOST,
           tdown && rect_contains(speak_weather, tx, ty), 15);

    char cks[64], ckl[96];
    int ck_ok = elder_family_checked_in_today(cks, sizeof(cks));
    if (!ck_ok) snprintf(ckl, sizeof(ckl), "%s · 点这里", cks);
    else snprintf(ckl, sizeof(ckl), "%s", cks);
    ui_btn(checkin_btn, ckl, ck_ok ? UI_BTN_QUIET : UI_BTN_GHOST,
           tdown && rect_contains(checkin_btn, tx, ty), 15);

    /* Big Wakeup AI Companion Button */
    int v_pressed = tdown && !voice_hud_is_active() && rect_contains(voice_btn, tx, ty);
    gfx_fill_round_rect(voice_btn.x, voice_btn.y, voice_btn.w, voice_btn.h, 18,
                        v_pressed ? UI->ink_soft : UI->accent);
    gfx_draw_text_centered((Rect){voice_btn.x, voice_btn.y + 8, voice_btn.w, 32},
                           "按我说话", 24, UI->on_accent);
    {
        extern const char *wakeup_current_label(void);
        char ehint[64];
        snprintf(ehint, sizeof(ehint), "或直接喊「%s」", wakeup_current_label());
        gfx_draw_text_centered((Rect){voice_btn.x, voice_btn.y + 40, voice_btn.w, 22},
                               ehint, 14, UI->on_accent);
    }

    /* Right 2x2 Big Cards */
    int pg = st->elder_page & 1;
    int base = pg * 4;
    for (int i = 0; i < 4; i++) {
        ElderTile t = g_elder_tiles[base + i];
        Rect r = tiles[i];
        int pressed = tdown && !voice_hud_is_active() && rect_contains(r, tx, ty);
        ui_card(r, pressed);

        Rect chip = {r.x + 16, r.y + 18, 46, 46};
        gfx_fill_round_rect(chip.x, chip.y, chip.w, chip.h, 14, UI->chip[t.chip_idx]);
        draw_tile_badge_glyph(chip.x + 23, chip.y + 23, base + i, UI->on_chip[t.chip_idx]);

        gfx_draw_text_bold(r.x + 16, r.y + 76, t.title, 28, UI->ink);
        gfx_draw_text(r.x + 16, r.y + 114, t.sub, 16, UI->muted);

        if (t.screen == SCREEN_ELDER_MED) {
            int pend = elder_med_pending_count();
            if (pend > 0) {
                char mb[16];
                snprintf(mb, sizeof(mb), "待服 %d", pend);
                ui_pill((Rect){r.x + r.w - 78, r.y + 18, 64, 28}, UI->warn, UI->on_accent, mb, 14);
            }
        } else if (t.screen == SCREEN_ELDER_FAMILY) {
            int un = elder_family_unread_count();
            if (un > 0) {
                char ub[16];
                snprintf(ub, sizeof(ub), "新 %d", un > 9 ? 9 : un);
                ui_pill((Rect){r.x + r.w - 64, r.y + 18, 50, 28}, UI->accent, UI->on_accent, ub, 14);
            }
        } else if (t.screen == SCREEN_FM && fm_is_playing()) {
            ui_pill((Rect){r.x + r.w - 76, r.y + 18, 62, 28}, UI->ok, UI->on_accent, "播放中", 14);
        }
    }

    /* Bottom Bar: Switch Page · SOS · Settings */
    ui_btn(b_page, pg == 0 ? "第 1/2 页 · 翻页" : "第 2/2 页 · 返回",
           UI_BTN_GHOST, tdown && rect_contains(b_page, tx, ty), 17);
    ui_btn(b_sos, "紧急求助 SOS", UI_BTN_DANGER,
           tdown && rect_contains(b_sos, tx, ty), 18);
    ui_btn(b_set, "设置", UI_BTN_GHOST,
           tdown && rect_contains(b_set, tx, ty), 18);
}

void elder_home_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type == TOUCH_SWIPE_LEFT || ev->type == TOUCH_SWIPE_RIGHT) {
        st->elder_page = (st->elder_page + 1) & 1;
        st->need_redraw = 1;
        return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 0)) return;

    Rect voice_btn, speak_weather, checkin_btn, tiles[4], b_page, b_sos, b_set;
    get_elder_home_rects(&voice_btn, &speak_weather, &checkin_btn, tiles, &b_page, &b_sos, &b_set);

    if (rect_contains(voice_btn, ev->x, ev->y)) {
        fm_pause_if_playing();
        zen_pause_if_playing();
        elder_record_activity("点击唤醒对话");
        voice_hud_trigger_wakeup(st->now_ms);
        st->need_redraw = 1;
        return;
    }

    if (rect_contains(speak_weather, ev->x, ev->y)) {
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        char lunar_s[64], wbrief[48], msg[200];
        elder_format_lunar(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, lunar_s, sizeof(lunar_s));
        weather_get_brief(wbrief, sizeof(wbrief));
        snprintf(msg, sizeof(msg), "今天是%d月%d日，农历%s。%s，出门注意保暖安全。",
                 tmv.tm_mon + 1, tmv.tm_mday, lunar_s,
                 wbrief[0] ? wbrief : "天气信息暂时未连接");
        elder_speak_text(msg);
        elder_record_activity("语音听天气");
        return;
    }

    if (rect_contains(checkin_btn, ev->x, ev->y)) {
        elder_family_open_sos_tab();
        st->screen = SCREEN_ELDER_FAMILY;
        st->need_redraw = 1;
        return;
    }

    if (rect_contains(b_page, ev->x, ev->y)) {
        st->elder_page = (st->elder_page + 1) & 1;
        st->need_redraw = 1;
        return;
    }

    if (rect_contains(b_sos, ev->x, ev->y)) {
        elder_family_open_sos_tab();
        st->screen = SCREEN_ELDER_FAMILY;
        st->need_redraw = 1;
        return;
    }

    if (rect_contains(b_set, ev->x, ev->y)) {
        st->screen = SCREEN_SETTINGS;
        st->need_redraw = 1;
        return;
    }

    int base = (st->elder_page & 1) * 4;
    for (int i = 0; i < 4; i++) {
        if (rect_contains(tiles[i], ev->x, ev->y)) {
            ElderTile t = g_elder_tiles[base + i];
            st->screen = t.screen;
            if (t.action_type == 1) {
                fm_reload();
                fm_enter_elder_opera();
            } else {
                switch (t.screen) {
                    case SCREEN_ELDER_MED:    elder_med_reload(); break;
                    case SCREEN_ELDER_FAMILY: elder_family_reload(); break;
                    case SCREEN_ELDER_NEWS:   elder_news_reload(); break;
                    case SCREEN_ELDER_MEMOIR: elder_memoir_reload(); break;
                    case SCREEN_PHOTOS:       photos_reload(); break;
                    case SCREEN_EBOOK:        ebook_reload(); break;
                    default: break;
                }
            }
            elder_record_activity(t.title);
            st->need_redraw = 1;
            return;
        }
    }
}
