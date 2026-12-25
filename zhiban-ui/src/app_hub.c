#include "apps.h"
#include "assets.h"
#include "kid_theme.h"

#include <stdio.h>

typedef struct {
    ScreenId target;
    const char *title;
    const char *sub;
    const char *icon;
    uint16_t accent;
} HubItem;

static const HubItem g_learn_items[8] = {
    {SCREEN_STUDY_HANZI,     "趣味识字",   "500汉字米字格", "ic_hanzi.png",     rgb565(255, 138, 86)},
    {SCREEN_STUDY_MATH,      "趣味数学",   "点数与凑十法",  "ic_math.png",      rgb565(64, 178, 252)},
    {SCREEN_STUDY_POEM,      "古诗接龙",   "120首跟背闯关", "ic_poem.png",      rgb565(166, 114, 252)},
    {SCREEN_STORYBOOK,       "绘本故事",   "50册双语绘本",  "ic_learn.png",     rgb565(255, 176, 62)},
    {SCREEN_ENGLISH_STUDY,   "英语学堂",   "分级学单词",    "ic_english.png",   rgb565(56, 186, 248)},
    {SCREEN_FLASHCARD,       "英语闪卡",   "看图听发音",    "ic_memory.png",    rgb565(255, 108, 152)},
    {SCREEN_CLASSICAL_STUDY, "文言文学堂", "诵读与赏析",    "ic_classical.png", rgb565(52, 206, 152)},
    {SCREEN_STUDY_REPORT,    "学习报告",   "今日打卡勋章",  "ic_chest.png",     rgb565(255, 194, 52)}
};

static const HubItem g_audio_items[3] = {
    {SCREEN_AUDIO_ZEN, "音乐播放", "儿歌·故事·白噪音", "ic_audio.png", rgb565(255, 112, 158)},
    {SCREEN_FM,        "网络 FM",  "精选在线电台",     "ic_voice.png", rgb565(54, 186, 248)},
    {SCREEN_TRANSLATE, "双语翻译", "中英互译·点读发音", "ic_learn.png", rgb565(68, 206, 142)}
};

static const HubItem g_tool_items[4] = {
    {SCREEN_CLOCK,    "时钟闹钟",   "大时钟·番茄·闹钟",   "ic_sleep.png", rgb565(112, 148, 255)},
    {SCREEN_WEATHER,  "实时天气",   "自动定位今日天气",   "ic_wifi.png",  rgb565(255, 180, 62)},
    {SCREEN_TODO_CAL, "好习惯待办", "每日打卡养成好习惯", "ic_chest.png", rgb565(56, 204, 138)},
    {SCREEN_FILES,    "TF 内存卡",  "读内存卡·放歌看图",  "ic_tool.png",  rgb565(255, 126, 92)}
};

static const HubItem *get_hub_data(ScreenId screen, const char **title_out, int *count_out) {
    if (screen == SCREEN_HUB_LEARN) {
        *title_out = "学习乐园";
        *count_out = 8;
        return g_learn_items;
    } else if (screen == SCREEN_HUB_AUDIO) {
        *title_out = "听读乐园";
        *count_out = 3;
        return g_audio_items;
    }
    *title_out = "宝宝工具";
    *count_out = 4;
    return g_tool_items;
}

static void get_hub_card_rect(int idx, int count, Rect *out) {
    int pad_x = 26, gap_x = 16, gap_y = 16;
    if (count == 8) {
        int cw = (800 - pad_x * 2 - gap_x * 3) / 4;
        int ch = 162;
        int r = idx / 4, c = idx % 4;
        *out = (Rect){pad_x + c * (cw + gap_x), 124 + r * (ch + gap_y), cw, ch};
    } else if (count == 4) {
        int cw = (800 - 34 * 2 - 22) / 2;
        int ch = 164;
        int r = idx / 2, c = idx % 2;
        *out = (Rect){34 + c * (cw + 22), 106 + r * (ch + 20), cw, ch};
    } else {
        int cw = (800 - 34 * 2 - 22 * 2) / 3;
        int ch = 264;
        *out = (Rect){34 + idx * (cw + 22), 124, cw, ch};
    }
}

void hub_render(AppState *st) {
    const char *title = "";
    int count = 0;
    const HubItem *items = get_hub_data(st->screen, &title, &count);

    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_clear(kt->page_bg);
    gfx_fill_rect(0, 240, 800, 240, kt->page_bg_bot);
    gfx_fill_rect(0, 0, 800, 74, rgb565(255, 255, 255));
    gfx_fill_rect(0, 73, 800, 2, kt->topbar_line);

    /* 顶栏 */
    Rect b_back = {18, 14, 108, 46};
    gfx_fill_round_rect(b_back.x, b_back.y, b_back.w, b_back.h, 23, kt->back_btn);
    gfx_draw_text_centered(b_back, "< 返回", 20, rgb565(255, 255, 255));

    gfx_draw_text_centered((Rect){180, 14, 440, 46}, title, 28, kt->title_ink);

    Rect sp = {630, 14, 152, 46};
    gfx_fill_round_rect(sp.x, sp.y, sp.w, sp.h, 23, kt->star_bg);
    char sb[32];
    snprintf(sb, sizeof(sb), "星星: %d", pet_get_stars());
    gfx_draw_text_centered(sp, sb, 19, kt->star_fg);

    /* 学习乐园顶栏下方：今日打卡横条 */
    if (st->screen == SCREEN_HUB_LEARN) {
        int th = 0, tm = 0, tp = 0, te = 0;
        study_log_get(&th, &tm, &tp, &te, NULL, NULL, NULL, NULL);
        Rect bar = {26, 82, 748, 32};
        gfx_fill_round_rect(bar.x, bar.y, bar.w, bar.h, 16, rgb565(255, 255, 255));
        gfx_stroke_round_rect(bar.x, bar.y, bar.w, bar.h, 16, 1, kt->card_border);
        char lb[128];
        snprintf(lb, sizeof(lb), "今日已学: 识字%d · 数学%d · 古诗%d · 英语%d (答对+3星)",
                 th, tm, tp, te);
        gfx_set_clip(bar.x + 8, bar.y, bar.w - 16, bar.h);
        gfx_draw_text_centered(bar, lb, 13, kt->accent);
        gfx_reset_clip();
    }

    for (int i = 0; i < count; i++) {
        Rect r;
        get_hub_card_rect(i, count, &r);
        gfx_fill_round_rect(r.x, r.y + 4, r.w, r.h, 24, kt->card_shadow);
        gfx_fill_round_rect(r.x, r.y, r.w, r.h, 24, rgb565(255, 255, 255));
        gfx_stroke_round_rect(r.x, r.y, r.w, r.h, 24, 2, items[i].accent);

        if (count == 8) {
            if (assets_draw_icon(items[i].icon, r.x + (r.w - 68) / 2, r.y + 18, 68, 68) != 0) {
                gfx_fill_circle(r.x + r.w / 2, r.y + 52, 30, items[i].accent);
            }
            gfx_draw_text_centered((Rect){r.x + 6, r.y + 96, r.w - 12, 32},
                                   items[i].title, 21, kt->title_ink);
            gfx_draw_text_centered((Rect){r.x + 6, r.y + 129, r.w - 12, 22},
                                   items[i].sub, 13, kt->sub_ink);
        } else if (count == 4) {
            if (assets_draw_icon(items[i].icon, r.x + 26, r.y + (r.h - 84) / 2, 84, 84) != 0) {
                gfx_fill_circle(r.x + 68, r.y + r.h / 2, 38, items[i].accent);
            }
            gfx_set_clip(r.x + 124, r.y + 34, r.w - 138, 100);
            gfx_draw_text_bold(r.x + 126, r.y + 44, items[i].title, 24, kt->title_ink);
            gfx_draw_text(r.x + 126, r.y + 92, items[i].sub, 14, kt->sub_ink);
            gfx_reset_clip();
        } else {
            if (assets_draw_icon(items[i].icon, r.x + (r.w - 92) / 2, r.y + 38, 92, 92) != 0) {
                gfx_fill_circle(r.x + r.w / 2, r.y + 84, 42, items[i].accent);
            }
            gfx_draw_text_centered((Rect){r.x + 10, r.y + 150, r.w - 20, 38},
                                   items[i].title, 25, kt->title_ink);
            gfx_set_clip(r.x + 8, r.y + 196, r.w - 16, 34);
            gfx_draw_text_centered((Rect){r.x + 8, r.y + 198, r.w - 16, 30},
                                   items[i].sub, 13, kt->sub_ink);
            gfx_reset_clip();
        }
    }
}

void hub_handle_event(AppState *st, const TouchEvent *ev) {
    if (!ev || ev->type != TOUCH_TAP) return;
    Rect b_back = {18, 14, 108, 46};
    if (rect_contains(b_back, ev->x, ev->y)) {
        st->screen = SCREEN_HOME;
        st->need_redraw = 1;
        return;
    }

    const char *title = "";
    int count = 0;
    const HubItem *items = get_hub_data(st->screen, &title, &count);
    for (int i = 0; i < count; i++) {
        Rect r;
        get_hub_card_rect(i, count, &r);
        if (rect_contains(r, ev->x, ev->y)) {
            ScreenId next = items[i].target;
            st->screen = next;
            switch (next) {
                case SCREEN_STORYBOOK:       storybook_reload(); break;
                case SCREEN_ENGLISH_STUDY:   english_study_reload(); break;
                case SCREEN_FLASHCARD:       flashcard_reload(); break;
                case SCREEN_CLASSICAL_STUDY: classical_study_reload(); break;
                case SCREEN_AUDIO_ZEN:       zen_reload(); break;
                case SCREEN_FM:              fm_reload(); break;
                case SCREEN_TRANSLATE:       translate_reload(); break;
                case SCREEN_TODO_CAL:        todo_reload(); break;
                case SCREEN_FILES:           files_open_tf(st); break;
                default: break;
            }
            st->need_redraw = 1;
            return;
        }
    }
}
