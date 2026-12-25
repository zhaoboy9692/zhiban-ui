#include "apps.h"
#include "sound_fx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_tab = 0; /* 0=Clock, 1=Pomodoro, 2=Stopwatch, 3=Alarm */

/* Pomodoro */
static int g_pomo_preset = 25 * 60;
static int g_pomo_remain = 25 * 60;
static int g_pomo_running = 0;
static int g_pomo_done = 0;
static uint64_t g_pomo_last_ms = 0;

/* Stopwatch */
static uint64_t g_sw_accum_ms = 0;
static uint64_t g_sw_start_ms = 0;
static int g_sw_running = 0;
static uint64_t g_last_sec_draw = 0;
static uint64_t g_sync_tip_until = 0;

/* ================== Alarm ================== */
#define ALARM_MAX 5
#define ALARM_CONF "/mnt/udisk/alarm.conf"
#define ALARM_RING_MS 60000ULL

typedef struct {
    int hour, minute;
    int repeat;    /* 0=每天 1=工作日 2=周末 3=仅一次 */
    int enabled;
    int label_idx;
    int last_day;  /* YYYYMMDD of last trigger, prevents repeats */
} Alarm;

static const char *g_alarm_labels[6] = {"起床", "吃药", "运动", "喝水", "开会", "休息"};
static const char *g_repeat_names[4] = {"每天", "工作日", "周末", "仅一次"};

static Alarm g_alarms[ALARM_MAX];
static int g_alarm_count = 0;
static int g_edit = -1;      /* index in edit modal, -1 = closed */
static int g_edit_is_new = 0;/* 1 = drafting a new alarm not yet committed */
static Alarm g_edit_draft;   /* uncommitted draft so cancel rolls back cleanly */
static int g_ring = -1;      /* index currently ringing, -1 = silent */
static uint64_t g_ring_start = 0;
static uint64_t g_ring_next_beep = 0;
static uint64_t g_snooze_at = 0;
static int g_snooze_alarm = -1;
static uint64_t g_alarm_check_ms = 0;
static int g_ring_reports = 0; /* tells main loop to repaint while ringing */

static int alarm_today(void) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    return (tmv.tm_year + 1900) * 10000 + (tmv.tm_mon + 1) * 100 + tmv.tm_mday;
}

static int alarm_weekday(void) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    return tmv.tm_wday;
}

static int alarm_day_matches(const Alarm *a) {
    int wd = alarm_weekday();
    if (a->repeat == 0) return 1;
    if (a->repeat == 1) return wd >= 1 && wd <= 5;
    if (a->repeat == 2) return wd == 0 || wd == 6;
    return 1;
}

static void alarm_save(void) {
    FILE *f = fopen(ALARM_CONF, "w");
    if (!f) return;
    for (int i = 0; i < g_alarm_count; i++) {
        fprintf(f, "%d %d %d %d %d %d\n",
                g_alarms[i].hour, g_alarms[i].minute, g_alarms[i].repeat,
                g_alarms[i].enabled, g_alarms[i].label_idx, g_alarms[i].last_day);
    }
    fclose(f);
}

static void alarm_load(void) {
    g_alarm_count = 0;
    FILE *f = fopen(ALARM_CONF, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f) && g_alarm_count < ALARM_MAX) {
        Alarm a;
        memset(&a, 0, sizeof(a));
        int n = sscanf(line, "%d %d %d %d %d %d", &a.hour, &a.minute, &a.repeat,
                       &a.enabled, &a.label_idx, &a.last_day);
        if (n < 4) continue;
        if (a.hour < 0 || a.hour > 23 || a.minute < 0 || a.minute > 59) continue;
        if (a.repeat < 0 || a.repeat > 3) a.repeat = 0;
        if (a.label_idx < 0 || a.label_idx > 5) a.label_idx = 0;
        a.enabled = a.enabled ? 1 : 0;
        g_alarms[g_alarm_count++] = a;
    }
    fclose(f);
}

static void alarm_begin_add(void) {
    if (g_alarm_count >= ALARM_MAX) return;
    memset(&g_edit_draft, 0, sizeof(g_edit_draft));
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    g_edit_draft.hour = (tmv.tm_hour + 1) % 24;
    g_edit_draft.minute = 0;
    g_edit_draft.repeat = 0;
    g_edit_draft.enabled = 1;
    g_edit_draft.label_idx = 0;
    g_edit_draft.last_day = 0;
    g_edit = g_alarm_count;
    g_edit_is_new = 1;
}

static void alarm_delete(int idx) {
    if (idx < 0 || idx >= g_alarm_count) return;
    for (int i = idx; i + 1 < g_alarm_count; i++) g_alarms[i] = g_alarms[i + 1];
    g_alarm_count--;
    if (g_ring == idx) g_ring = -1;
    else if (g_ring > idx) g_ring--;
    if (g_snooze_alarm == idx) { g_snooze_alarm = -1; g_snooze_at = 0; }
    else if (g_snooze_alarm > idx) g_snooze_alarm--;
    if (g_edit == idx && !g_edit_is_new) { g_edit = -1; }
    else if (g_edit > idx) g_edit--;
    memset(&g_alarms[g_alarm_count], 0, sizeof(Alarm));
}

static void alarm_start_ring(int idx, AppState *st) {
    if (idx < 0 || idx >= g_alarm_count) return;
    g_ring = idx;
    g_ring_start = st->now_ms;
    g_ring_next_beep = st->now_ms;
    g_ring_reports = 3;
    fm_pause_if_playing();
    zen_pause_if_playing();
    video_pause_if_playing();
    ebook_tts_stop();
    english_study_stop_audio();
    classical_study_stop_audio();
    storybook_stop_audio();
    g_alarms[idx].last_day = alarm_today();
    if (g_alarms[idx].repeat == 3) g_alarms[idx].enabled = 0;
    alarm_save();
    st->need_redraw = 1;
}

void clock_alarm_init(void) {
    alarm_load();
}

void clock_alarm_reload(void) {
    alarm_load();
    g_edit = -1;
    g_edit_is_new = 0;
    if (g_ring >= g_alarm_count) g_ring = -1;
    if (g_snooze_alarm >= g_alarm_count) { g_snooze_alarm = -1; g_snooze_at = 0; }
}

int clock_alarm_is_ringing(void) {
    return g_ring >= 0;
}

void clock_alarm_bg_tick(AppState *st) {
    /* 番茄钟后台推进：切离时钟页也能持续倒计时并到点响铃，按真实经过秒数扣减 */
    if (g_pomo_running && st->now_ms >= g_pomo_last_ms + 1000) {
        uint64_t elapsed_sec = (st->now_ms - g_pomo_last_ms) / 1000;
        g_pomo_last_ms += elapsed_sec * 1000;
        if ((uint64_t)g_pomo_remain <= elapsed_sec) {
            g_pomo_remain = 0;
            g_pomo_running = 0;
            g_pomo_done = 1;
            if (!sound_fx_is_busy()) sound_fx_play(SFX_ALARM);
        } else {
            g_pomo_remain -= (int)elapsed_sec;
        }
        if (st->screen == SCREEN_CLOCK && g_tab == 1) st->need_redraw = 1;
    }

    if (g_ring_reports > 0) {
        g_ring_reports--;
        st->need_redraw = 1;
    }
    if (st->now_ms - g_alarm_check_ms < 400) return;
    g_alarm_check_ms = st->now_ms;

    if (g_ring >= 0) {
        if (st->now_ms - g_ring_start >= ALARM_RING_MS) {
            g_ring = -1;
            st->need_redraw = 1;
            return;
        }
        if (st->now_ms >= g_ring_next_beep) {
            g_ring_next_beep = st->now_ms + 900;
            if (!sound_fx_is_busy()) sound_fx_play(SFX_ALARM);
        }
        /* keep the overlay animated */
        st->need_redraw = 1;
        return;
    }

    if (g_snooze_at > 0 && st->now_ms >= g_snooze_at) {
        int idx = g_snooze_alarm;
        g_snooze_at = 0;
        g_snooze_alarm = -1;
        if (idx >= 0 && idx < g_alarm_count) alarm_start_ring(idx, st);
        return;
    }

    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    int today = (tmv.tm_year + 1900) * 10000 + (tmv.tm_mon + 1) * 100 + tmv.tm_mday;
    for (int i = 0; i < g_alarm_count; i++) {
        Alarm *a = &g_alarms[i];
        if (!a->enabled) continue;
        if (a->hour != tmv.tm_hour || a->minute != tmv.tm_min) continue;
        if (a->last_day == today) continue;
        if (!alarm_day_matches(a)) continue;
        alarm_start_ring(i, st);
        return;
    }
}

int clock_alarm_handle_overlay(AppState *st, int x, int y) {
    if (g_ring < 0) return 0;
    int w = gfx_width(), h = gfx_height();
    Rect card = {90, 70, w - 180, 340};
    Rect b_stop = {card.x + 70, card.y + card.h - 92, 220, 70};
    Rect b_snooze = {card.x + card.w - 290, card.y + card.h - 92, 220, 70};

    if (rect_contains(b_snooze, x, y)) {
        g_snooze_alarm = g_ring;
        g_snooze_at = st->now_ms + 5 * 60 * 1000ULL;
        g_ring = -1;
        st->need_redraw = 1;
        return 1;
    }
    (void)b_stop;
    (void)h;
    /* Anywhere else dismisses, so a half-asleep user always has a way out */
    g_ring = -1;
    st->need_redraw = 1;
    return 1;
}

static void alarm_button(Rect r, const char *label, uint16_t color, int px) {
    gfx_fill_round_rect_alpha(r.x, r.y, r.w, r.h, 14, color, 235);
    gfx_draw_text_centered(r, label, px, rgb565(255, 255, 255));
}

void clock_alarm_render_overlay(AppState *st) {
    if (g_ring < 0 || g_ring >= g_alarm_count) return;
    int w = gfx_width(), h = gfx_height();
    const Alarm *a = &g_alarms[g_ring];

    gfx_fill_rect_alpha(0, 0, w, h, rgb565(0, 0, 0), 205);

    Rect card = {90, 70, w - 180, 340};
    gfx_fill_round_rect_alpha(card.x, card.y, card.w, card.h, 26, rgb565(24, 34, 56), 245);
    gfx_stroke_round_rect(card.x, card.y, card.w, card.h, 26, 2, rgb565(96, 165, 250));

    /* Pulsing bell */
    int cx = card.x + card.w / 2;
    int pulse = (int)((st->now_ms / 120) % 2);
    int cy = card.y + 46;
    gfx_fill_circle(cx, cy, 20 + pulse * 3, COL_AMBER);
    gfx_fill_round_rect(cx - 22, cy + 2, 44, 12, 6, COL_AMBER);
    gfx_fill_circle(cx, cy + 18, 6, COL_AMBER);

    char tbuf[16];
    snprintf(tbuf, sizeof(tbuf), "%02d:%02d", a->hour, a->minute);
    gfx_draw_text_centered((Rect){card.x, card.y + 74, card.w, 90}, tbuf, 76, rgb565(255, 255, 255));

    char sub[64];
    snprintf(sub, sizeof(sub), "%s · %s", g_alarm_labels[a->label_idx], g_repeat_names[a->repeat]);
    gfx_draw_text_centered((Rect){card.x, card.y + 168, card.w, 30}, sub, 24, rgb565(255, 255, 255));

    gfx_draw_text_centered((Rect){card.x, card.y + 202, card.w, 26}, "时间到了，起来动一动", 19, rgb565(255, 255, 255));

    Rect b_stop = {card.x + 70, card.y + card.h - 92, 220, 70};
    Rect b_snooze = {card.x + card.w - 290, card.y + card.h - 92, 220, 70};
    alarm_button(b_stop, "停止响铃", rgb565(225, 58, 78), 24);
    alarm_button(b_snooze, "稍后 5 分钟", rgb565(37, 99, 235), 24);
}

/* ================== Layout helpers ================== */
#define TAB_COUNT 4
static void get_tabs(Rect tabs[TAB_COUNT]) {
    int y = TOPBAR_H + 10;
    int x0 = 26, total = 560;
    int seg = total / TAB_COUNT;
    for (int i = 0; i < TAB_COUNT; i++) {
        tabs[i] = (Rect){x0 + i * seg, y, seg, 52};
    }
}

void clock_app_init(void) { clock_alarm_init(); }
void clock_app_shutdown(void) {}

static int hit_tab(const Rect tabs[TAB_COUNT], int x, int y) {
    for (int i = 0; i < TAB_COUNT; i++) {
        if (rect_contains(tabs[i], x, y)) return i;
    }
    return -1;
}

/* ================== Alarm tab rows ================== */
#define ALARM_ROW_H 52
#define ALARM_ROW_STEP 58

static Rect alarm_row_rect(int i) {
    int y0 = TOPBAR_H + 74;
    return (Rect){26, y0 + i * ALARM_ROW_STEP, gfx_width() - 52, ALARM_ROW_H};
}

static Rect alarm_toggle_rect(int i) {
    Rect r = alarm_row_rect(i);
    return (Rect){r.x + r.w - 44 - 64, r.y + 14, 44, 24};
}

static Rect alarm_del_rect(int i) {
    Rect r = alarm_row_rect(i);
    return (Rect){r.x + r.w - 44, r.y + 10, 44, 32};
}

static void render_alarm_tab(AppState *st) {
    int w = gfx_width(), h = gfx_height();

    if (g_alarm_count == 0) {
        gfx_draw_text_centered((Rect){0, 190, w, 34}, "还没有闹钟", 28, UI->ink);
        gfx_draw_text_centered((Rect){0, 232, w, 26}, "右上角新建一个，到点自动响铃", 16, UI->muted);
    }

    for (int i = 0; i < g_alarm_count; i++) {
        Rect r = alarm_row_rect(i);
        const Alarm *a = &g_alarms[i];

        if (i > 0) ui_hairline(r.x, r.y - 4, r.w);

        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", a->hour, a->minute);
        gfx_draw_text_bold(r.x + 8, r.y + 4, tbuf, 32, a->enabled ? UI->ink : UI->muted);

        char desc[64];
        snprintf(desc, sizeof(desc), "%s · %s", g_repeat_names[a->repeat], g_alarm_labels[a->label_idx]);
        gfx_draw_text(r.x + 150, r.y + 6, desc, 17, a->enabled ? UI->ink_soft : UI->muted);
        gfx_draw_text(r.x + 150, r.y + 30, a->enabled ? "到点自动响铃" : "已关闭", UI_T_LABEL, UI->muted);

        Rect tg = alarm_toggle_rect(i);
        ui_switch(tg.x, tg.y, a->enabled);

        Rect dl = alarm_del_rect(i);
        int cx = dl.x + 22, cy = dl.y + 16;
        gfx_draw_line(cx - 6, cy - 6, cx + 6, cy + 6, 2, UI->muted);
        gfx_draw_line(cx + 6, cy - 6, cx - 6, cy + 6, 2, UI->muted);
    }

    if (g_alarm_count > 0) {
        gfx_draw_text_centered((Rect){0, h - 28, w, 22},
                               "点时间可修改，右侧开关控制启用", 13, UI->muted);
    }
    (void)st;
}

static void render_alarm_editor(void) {
    int w = gfx_width(), h = gfx_height();
    gfx_fill_rect_alpha(0, 0, w, h, rgb565(0, 0, 0), 110);

    Rect m = {60, 40, w - 120, 400};
    gfx_fill_round_rect(m.x, m.y, m.w, m.h, 24, UI->surface);
    gfx_stroke_round_rect(m.x, m.y, m.w, m.h, 24, 1, UI->hairline);

    gfx_draw_text_centered((Rect){m.x, m.y + 18, m.w, 24},
                           g_edit_is_new ? "新建闹钟" : "编辑闹钟", UI_T_LABEL, UI->muted);

    Alarm *a = &g_edit_draft;
    char tbuf[16];
    snprintf(tbuf, sizeof(tbuf), "%02d:%02d", a->hour, a->minute);
    gfx_draw_text_centered((Rect){m.x, m.y + 46, m.w, 90}, tbuf, 68, UI->ink);

    int y1 = m.y + 148;
    int bx = m.x + 96;
    ui_btn((Rect){bx, y1, 100, 50}, "时 -", UI_BTN_QUIET, 0, 20);
    ui_btn((Rect){bx + 108, y1, 100, 50}, "时 +", UI_BTN_QUIET, 0, 20);
    ui_btn((Rect){bx + 260, y1, 100, 50}, "分 -", UI_BTN_QUIET, 0, 20);
    ui_btn((Rect){bx + 368, y1, 100, 50}, "分 +", UI_BTN_QUIET, 0, 20);

    int y2 = m.y + 214;
    char rb[48], lb[48];
    snprintf(rb, sizeof(rb), "重复 %s", g_repeat_names[a->repeat]);
    snprintf(lb, sizeof(lb), "标签 %s", g_alarm_labels[a->label_idx]);
    ui_btn((Rect){bx, y2, 216, 50}, rb, UI_BTN_GHOST, 0, 17);
    ui_btn((Rect){bx + 232, y2, 216, 50}, lb, UI_BTN_GHOST, 0, 17);

    int y3 = m.y + 288;
    ui_btn((Rect){bx, y3, 140, 54}, "保存", UI_BTN_PRIMARY, 0, 19);
    ui_btn((Rect){bx + 156, y3, 140, 54}, "取消", UI_BTN_GHOST, 0, 19);
    ui_btn((Rect){bx + 312, y3, 140, 54}, "删除", UI_BTN_DANGER, 0, 19);
}

static void alarm_editor_event(AppState *st, const TouchEvent *ev) {
    if (ev->type != TOUCH_TAP) return;
    int w = gfx_width();
    Rect m = {60, 40, w - 120, 400};
    Alarm *a = &g_edit_draft;
    int bx = m.x + 96;
    int y1 = m.y + 148;
    int y2 = m.y + 214;
    int y3 = m.y + 288;

    if (rect_contains((Rect){bx, y1, 100, 50}, ev->x, ev->y)) {
        a->hour = (a->hour + 23) % 24;
    } else if (rect_contains((Rect){bx + 108, y1, 100, 50}, ev->x, ev->y)) {
        a->hour = (a->hour + 1) % 24;
    } else if (rect_contains((Rect){bx + 260, y1, 100, 50}, ev->x, ev->y)) {
        a->minute = (a->minute + 55) % 60;
    } else if (rect_contains((Rect){bx + 368, y1, 100, 50}, ev->x, ev->y)) {
        a->minute = (a->minute + 5) % 60;
    } else if (rect_contains((Rect){bx, y2, 216, 50}, ev->x, ev->y)) {
        a->repeat = (a->repeat + 1) % 4;
    } else if (rect_contains((Rect){bx + 232, y2, 216, 50}, ev->x, ev->y)) {
        a->label_idx = (a->label_idx + 1) % 6;
    } else if (rect_contains((Rect){bx, y3, 140, 54}, ev->x, ev->y)) {
        a->last_day = 0;
        a->enabled = 1;
        if (g_edit_is_new) {
            if (g_alarm_count < ALARM_MAX) g_alarms[g_alarm_count++] = g_edit_draft;
        } else if (g_edit >= 0 && g_edit < g_alarm_count) {
            g_alarms[g_edit] = g_edit_draft;
        }
        g_edit = -1;
        g_edit_is_new = 0;
        alarm_save();
    } else if (rect_contains((Rect){bx + 156, y3, 140, 54}, ev->x, ev->y)) {
        g_edit = -1;
        g_edit_is_new = 0;
    } else if (rect_contains((Rect){bx + 312, y3, 140, 54}, ev->x, ev->y)) {
        int idx = g_edit;
        int is_new = g_edit_is_new;
        g_edit = -1;
        g_edit_is_new = 0;
        if (!is_new && idx >= 0 && idx < g_alarm_count) {
            alarm_delete(idx);
            alarm_save();
        }
    } else if (!rect_contains(m, ev->x, ev->y)) {
        g_edit = -1;   /* 点遮罩关掉，自动回滚草稿 */
        g_edit_is_new = 0;
    }
    st->need_redraw = 1;
}

void clock_app_handle_event(AppState *st, const TouchEvent *ev) {
    if (g_edit >= 0) {
        alarm_editor_event(st, ev);
        return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    Rect tabs[TAB_COUNT];
    get_tabs(tabs);
    int tab = hit_tab(tabs, ev->x, ev->y);
    if (tab >= 0) { g_tab = tab; st->need_redraw = 1; return; }

    int w = gfx_width(), h = gfx_height();

    if (g_tab == 0) {
        Rect b_sync = {w - 172, TOPBAR_H + 10, 152, 52};
        if (rect_contains(b_sync, ev->x, ev->y)) {
            app_sync_time_async();
            g_sync_tip_until = st->now_ms + 2500;
            st->need_redraw = 1;
        }
        return;
    }
    if (g_tab == 1) {
        int y_pre = TOPBAR_H + 80;
        Rect p25 = {w / 2 - 225, y_pre, 140, 50};
        Rect p15 = {w / 2 - 70,  y_pre, 140, 50};
        Rect p05 = {w / 2 + 85,  y_pre, 140, 50};
        Rect b_go  = {w / 2 - 190, h - 74, 176, 58};
        Rect b_rst = {w / 2 + 14,  h - 74, 176, 58};

        if (rect_contains(p25, ev->x, ev->y)) {
            g_pomo_preset = g_pomo_remain = 25 * 60; g_pomo_running = 0; g_pomo_done = 0;
        } else if (rect_contains(p15, ev->x, ev->y)) {
            g_pomo_preset = g_pomo_remain = 15 * 60; g_pomo_running = 0; g_pomo_done = 0;
        } else if (rect_contains(p05, ev->x, ev->y)) {
            g_pomo_preset = g_pomo_remain = 5 * 60; g_pomo_running = 0; g_pomo_done = 0;
        } else if (rect_contains(b_go, ev->x, ev->y)) {
            if (g_pomo_remain <= 0) g_pomo_remain = g_pomo_preset;
            g_pomo_running = !g_pomo_running;
            g_pomo_done = 0;
            g_pomo_last_ms = st->now_ms;
        } else if (rect_contains(b_rst, ev->x, ev->y)) {
            g_pomo_running = 0;
            g_pomo_done = 0;
            g_pomo_remain = g_pomo_preset;
        }
        st->need_redraw = 1;
    } else if (g_tab == 2) {
        Rect b_go  = {w / 2 - 190, h - 74, 176, 58};
        Rect b_rst = {w / 2 + 14,  h - 74, 176, 58};
        if (rect_contains(b_go, ev->x, ev->y)) {
            if (g_sw_running) {
                g_sw_accum_ms += (st->now_ms - g_sw_start_ms);
                g_sw_running = 0;
            } else {
                g_sw_start_ms = st->now_ms;
                g_sw_running = 1;
            }
        } else if (rect_contains(b_rst, ev->x, ev->y)) {
            g_sw_running = 0;
            g_sw_accum_ms = 0;
        }
        st->need_redraw = 1;
    } else {
        Rect b_add = {w - 172, TOPBAR_H + 10, 152, 52};
        if (rect_contains(b_add, ev->x, ev->y)) {
            if (g_alarm_count < ALARM_MAX) {
                alarm_begin_add();
            }
            st->need_redraw = 1;
            return;
        }
        for (int i = 0; i < g_alarm_count; i++) {
            Rect row = alarm_row_rect(i);
            if (!rect_contains(row, ev->x, ev->y)) continue;
            if (rect_contains_pad(alarm_toggle_rect(i), ev->x, ev->y, 12)) {
                g_alarms[i].enabled = !g_alarms[i].enabled;
                g_alarms[i].last_day = 0;
                alarm_save();
            } else if (rect_contains(alarm_del_rect(i), ev->x, ev->y)) {
                alarm_delete(i);
                alarm_save();
            } else {
                g_edit_draft = g_alarms[i];
                g_edit = i;
                g_edit_is_new = 0;
            }
            st->need_redraw = 1;
            return;
        }
    }
}

void clock_app_tick(AppState *st) {
    /* 番茄钟倒计时已在 clock_alarm_bg_tick 中全局驱动 */
    if (g_tab == 0 && st->now_ms - g_last_sec_draw >= 500) {
        g_last_sec_draw = st->now_ms;
        st->need_redraw = 1;
    } else if (g_tab == 2 && g_sw_running && st->now_ms - g_last_sec_draw >= 90) {
        g_last_sec_draw = st->now_ms;
        st->need_redraw = 1;
    }
}

void clock_app_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    char title[64];
    if (g_tab == 3) snprintf(title, sizeof(title), "闹钟（%d/%d）", g_alarm_count, ALARM_MAX);
    else if (g_tab == 0) snprintf(title, sizeof(title), "时钟");
    else if (g_tab == 1) snprintf(title, sizeof(title), "番茄钟");
    else snprintf(title, sizeof(title), "秒表");
    app_draw_topbar(st, title, 1);

    Rect tabs[TAB_COUNT];
    get_tabs(tabs);
    static const char *tab_names[TAB_COUNT] = {"时钟", "番茄钟", "秒表", "闹钟"};
    ui_segmented((Rect){tabs[0].x, tabs[0].y, tabs[TAB_COUNT - 1].x + tabs[TAB_COUNT - 1].w - tabs[0].x, 52},
                 tab_names, TAB_COUNT, g_tab, 19);

    int w = gfx_width(), h = gfx_height();
    char wbuf[64];
    weather_get_brief(wbuf, sizeof(wbuf));

    if (g_tab == 0) {
        Rect b_sync = {w - 172, TOPBAR_H + 10, 152, 52};
        ui_btn(b_sync, st->now_ms < g_sync_tip_until ? "校准中" : "校准时间", UI_BTN_GHOST, 0, 17);

        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        static const char *wdays[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
        char tbuf[32], dbuf[80];
        const char *period = app_time_period_zh(tmv.tm_hour);
        if (st->time_12h) {
            int hh = tmv.tm_hour % 12;
            if (hh == 0) hh = 12;
            snprintf(tbuf, sizeof(tbuf), "%02d:%02d", hh, tmv.tm_min);
            snprintf(dbuf, sizeof(dbuf), "%s  ·  %d年%d月%d日  %s", period,
                     tmv.tm_year + 1900, tmv.tm_mon + 1,
                     tmv.tm_mday, wdays[tmv.tm_wday % 7]);
        } else {
            snprintf(tbuf, sizeof(tbuf), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
            snprintf(dbuf, sizeof(dbuf), "%s  ·  %d年%d月%d日  %s", period,
                     tmv.tm_year + 1900, tmv.tm_mon + 1,
                     tmv.tm_mday, wdays[tmv.tm_wday % 7]);
        }

        gfx_draw_text_centered((Rect){0, 148, w, 120}, tbuf, 96, UI->ink);
        /* 大号数字再叠一层，模拟半粗 */
        gfx_draw_text_centered((Rect){1, 148, w, 120}, tbuf, 96, UI->ink);
        gfx_draw_text_centered((Rect){0, 286, w, 30}, dbuf, 19, UI->ink_soft);

        ui_hairline(w / 2 - 110, 334, 220);
        if (wbuf[0]) gfx_draw_text_centered((Rect){0, 348, w, 26}, wbuf, 17, UI->ink_soft);

        char nbuf[96];
        clock_alarm_next_summary(nbuf, sizeof(nbuf));
        gfx_draw_text_centered((Rect){0, 382, w, 24},
                               nbuf[0] ? nbuf : "还没有闹钟，点右上「闹钟」新建", 15, UI->muted);
    } else if (g_tab == 1 || g_tab == 2) {
        int is_pomo = (g_tab == 1);
        int y_pre = TOPBAR_H + 80;
        Rect p25 = {w / 2 - 225, y_pre, 140, 50};
        Rect p15 = {w / 2 - 70,  y_pre, 140, 50};
        Rect p05 = {w / 2 + 85,  y_pre, 140, 50};
        if (is_pomo) {
            ui_btn(p25, "25 分钟", g_pomo_preset == 25 * 60 ? UI_BTN_PRIMARY : UI_BTN_GHOST, 0, 17);
            ui_btn(p15, "15 分钟", g_pomo_preset == 15 * 60 ? UI_BTN_PRIMARY : UI_BTN_GHOST, 0, 17);
            ui_btn(p05, "5 分钟",  g_pomo_preset == 5 * 60  ? UI_BTN_PRIMARY : UI_BTN_GHOST, 0, 17);
        }

        char bbuf[32];
        if (is_pomo) {
            snprintf(bbuf, sizeof(bbuf), "%02d:%02d", g_pomo_remain / 60, g_pomo_remain % 60);
        } else {
            uint64_t ms = g_sw_accum_ms + (g_sw_running ? (st->now_ms - g_sw_start_ms) : 0);
            snprintf(bbuf, sizeof(bbuf), "%02d:%02d.%d", (int)(ms / 60000), (int)((ms / 1000) % 60),
                     (int)((ms / 100) % 10));
        }
        gfx_draw_text_centered((Rect){0, is_pomo ? 214 : 200, w, 108}, bbuf, 90,
                               (is_pomo && g_pomo_done) ? UI->accent : UI->ink);

        if (is_pomo) {
            int bar_w = 420, bar_x = w / 2 - bar_w / 2, bar_y = 338;
            gfx_fill_round_rect(bar_x, bar_y, bar_w, 8, 4, UI->surface_alt);
            int fill_w = (g_pomo_preset > 0) ? (bar_w * g_pomo_remain) / g_pomo_preset : 0;
            if (fill_w > 0) gfx_fill_round_rect(bar_x, bar_y, fill_w, 8, 4, UI->accent);
            if (g_pomo_done) {
                gfx_draw_text_centered((Rect){0, 360, w, 30}, "专注完成，休息一下", 18, UI->accent);
            }
        }

        Rect b_go  = {w / 2 - 190, h - 74, 176, 58};
        Rect b_rst = {w / 2 + 14,  h - 74, 176, 58};
        if (is_pomo) {
            ui_btn(b_go, g_pomo_running ? "暂停" : "开始专注", UI_BTN_PRIMARY, 0, 20);
        } else {
            ui_btn(b_go, g_sw_running ? "暂停" : "开始计时", UI_BTN_PRIMARY, 0, 20);
        }
        ui_btn(b_rst, is_pomo ? "重置" : "归零", UI_BTN_GHOST, 0, 20);
    } else {
        Rect b_add = {w - 172, TOPBAR_H + 10, 152, 52};
        ui_btn(b_add, "添加闹钟", UI_BTN_PRIMARY, 0, 17);
        render_alarm_tab(st);
    }

    if (g_edit >= 0) render_alarm_editor();
}

#ifdef ZB_PREVIEW
void zb_preview_alarm_demo(void) {
    g_alarm_count = 3;
    g_alarms[0] = (Alarm){7, 30, 1, 1, 0, 0};
    g_alarms[1] = (Alarm){12, 15, 0, 1, 2, 0};
    g_alarms[2] = (Alarm){22, 0, 3, 0, 4, 0};
}

/* 仅桌面预览使用：伪造一个正在响铃的闹钟，用于检查遮罩画面 */
void zb_preview_alarm_ring(void) {
    if (g_alarm_count == 0) {
        g_alarms[0].hour = 7;
        g_alarms[0].minute = 30;
        g_alarms[0].repeat = 1;
        g_alarms[0].enabled = 1;
        g_alarms[0].label_idx = 0;
        g_alarm_count = 1;
    }
    g_ring = 0;
}
#endif

/* 给桌面左栏用的一句话摘要 */
void clock_alarm_next_summary(char *buf, size_t cap) {
    if (!buf || cap < 8) return;
    buf[0] = 0;
    if (g_alarm_count <= 0) return;
    int next_idx = -1;
    int next_minutes = 8 * 24 * 60 + 1;
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    int now_m = tmv.tm_hour * 60 + tmv.tm_min;
    int today = (tmv.tm_year + 1900) * 10000 + (tmv.tm_mon + 1) * 100 + tmv.tm_mday;
    for (int i = 0; i < g_alarm_count; i++) {
        const Alarm *a = &g_alarms[i];
        if (!a->enabled) continue;
        int al_m = a->hour * 60 + a->minute;
        for (int day_off = 0; day_off <= 7; day_off++) {
            int delta = day_off * 24 * 60 + (al_m - now_m);
            if (day_off == 0 && (delta < 0 || a->last_day == today)) continue;
            int wd = (tmv.tm_wday + day_off) % 7;
            if (a->repeat == 1 && (wd == 0 || wd == 6)) continue;
            if (a->repeat == 2 && (wd >= 1 && wd <= 5)) continue;
            if (delta < next_minutes) { next_minutes = delta; next_idx = i; }
            break;
        }
    }
    if (next_idx < 0) return;
    if (next_minutes < 60)
        snprintf(buf, cap, "闹钟 %02d:%02d · %d 分钟后", g_alarms[next_idx].hour, g_alarms[next_idx].minute, next_minutes);
    else if (next_minutes < 24 * 60)
        snprintf(buf, cap, "闹钟 %02d:%02d · %d 小时 %d 分后", g_alarms[next_idx].hour, g_alarms[next_idx].minute,
                 next_minutes / 60, next_minutes % 60);
    else
        snprintf(buf, cap, "闹钟 %02d:%02d · %d 天后", g_alarms[next_idx].hour, g_alarms[next_idx].minute,
                 next_minutes / (24 * 60));
}
