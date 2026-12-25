#include "apps.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TODOS_PATH "/mnt/udisk/todos.txt"
#define MAX_TODOS 12
#define TODOS_PER_PAGE 4

typedef struct {
    int done;
    char text[96];
} TodoItem;

static int g_tab = 0; /* 0=Todos, 1=Calendar */
static TodoItem g_todos[MAX_TODOS];
static int g_todo_count = 0;
static int g_todo_page = 0;
static int g_quick_idx = 0;

static const char *g_quick_presets[6] = {
    "喝一杯温水 (补充水分)",
    "活动肩颈拉伸 5 分钟",
    "阅读电子书 20 分钟",
    "背诵 10 个英语单词",
    "整理今日待办与复盘",
    "按时休息保护眼睛"
};

static void save_todos(void) {
    FILE *f = fopen(TODOS_PATH, "w");
    if (!f) return;
    for (int i = 0; i < g_todo_count; i++) {
        fprintf(f, "%d|%s\n", g_todos[i].done, g_todos[i].text);
    }
    fclose(f);
}

static void load_todos(void) {
    g_todo_count = 0;
    FILE *f = fopen(TODOS_PATH, "r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof(line), f) && g_todo_count < MAX_TODOS) {
            char *nl = strpbrk(line, "\r\n");
            if (nl) *nl = '\0';
            if (strlen(line) >= 3 && line[1] == '|') {
                g_todos[g_todo_count].done = (line[0] == '1') ? 1 : 0;
                snprintf(g_todos[g_todo_count].text, 96, "%s", line + 2);
                g_todo_count++;
            }
        }
        fclose(f);
    }
    if (g_todo_count == 0) {
        g_todos[0] = (TodoItem){0, "体验 ZhibanOS 2.0 双排新桌面"};
        g_todos[1] = (TodoItem){0, "用网络 FM 听一首喜欢的歌"};
        g_todos[2] = (TodoItem){0, "每日喝水 8 杯保持健康"};
        g_todo_count = 3;
        save_todos();
    }
}

static int todo_total_pages(void) {
    int p = (g_todo_count + TODOS_PER_PAGE - 1) / TODOS_PER_PAGE;
    return p > 0 ? p : 1;
}

void todo_init(void) { load_todos(); g_todo_page = 0; }
void todo_reload(void) {
    load_todos();
    if (g_todo_page >= todo_total_pages()) g_todo_page = todo_total_pages() - 1;
}
void todo_shutdown(void) {}

void todo_handle_event(AppState *st, const TouchEvent *ev) {
    if (g_tab == 0 && ev->type == TOUCH_SWIPE_UP) {
        if (g_todo_page + 1 < todo_total_pages()) { g_todo_page++; st->need_redraw = 1; }
        return;
    }
    if (g_tab == 0 && ev->type == TOUCH_SWIPE_DOWN) {
        if (g_todo_page > 0) { g_todo_page--; st->need_redraw = 1; }
        return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 10;
    Rect t0 = {20, y, 180, 46};
    Rect t1 = {200, y, 180, 46};
    if (rect_contains(t0, ev->x, ev->y)) { g_tab = 0; st->need_redraw = 1; return; }
    if (rect_contains(t1, ev->x, ev->y)) { g_tab = 1; st->need_redraw = 1; return; }

    if (g_tab == 0) {
        int tp = todo_total_pages();
        if (g_todo_page >= tp) g_todo_page = tp - 1;
        if (tp > 1) {
            Rect bp = {w - 246, y, 82, 46};
            Rect bn = {w - 102, y, 82, 46};
            if (rect_contains(bp, ev->x, ev->y)) {
                g_todo_page = (g_todo_page - 1 + tp) % tp;
                st->need_redraw = 1;
                return;
            }
            if (rect_contains(bn, ev->x, ev->y)) {
                g_todo_page = (g_todo_page + 1) % tp;
                st->need_redraw = 1;
                return;
            }
        }

        int list_y = y + 60;
        int start = g_todo_page * TODOS_PER_PAGE;
        for (int r = 0; r < TODOS_PER_PAGE && start + r < g_todo_count; r++) {
            int idx = start + r;
            Rect row = {20, list_y + r * 68, w - 40, 58};
            if (rect_contains(row, ev->x, ev->y)) {
                g_todos[idx].done = !g_todos[idx].done;
                save_todos();
                st->need_redraw = 1;
                return;
            }
        }
        Rect b_add = {20, h - 68, 240, 54};
        Rect b_clr = {w - 240, h - 68, 220, 54};
        if (rect_contains(b_add, ev->x, ev->y)) {
            if (g_todo_count < MAX_TODOS) {
                g_todos[g_todo_count].done = 0;
                snprintf(g_todos[g_todo_count].text, 96, "%s", g_quick_presets[g_quick_idx % 6]);
                g_todo_count++;
                g_quick_idx++;
                g_todo_page = (g_todo_count - 1) / TODOS_PER_PAGE;
                save_todos();
            }
            st->need_redraw = 1;
        } else if (rect_contains(b_clr, ev->x, ev->y)) {
            int k = 0;
            for (int i = 0; i < g_todo_count; i++) {
                if (!g_todos[i].done) g_todos[k++] = g_todos[i];
            }
            g_todo_count = k;
            if (g_todo_page >= todo_total_pages()) g_todo_page = todo_total_pages() - 1;
            save_todos();
            st->need_redraw = 1;
        }
    }
}

static int days_in_month(int y, int m) {
    static const int md[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int d = md[m];
    if (m == 1 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) d = 29;
    return d;
}

/* 计算目标阳历日期相对今日的天数差（当天返回 0，过去返回负数） */
static int days_diff_from_today(int target_year, int target_mon, int target_day, const struct tm *today_tm) {
    struct tm t_now = {0}, t_dst = {0};
    t_now.tm_year = today_tm->tm_year;
    t_now.tm_mon  = today_tm->tm_mon;
    t_now.tm_mday = today_tm->tm_mday;
    t_now.tm_hour = 12;
    t_dst.tm_year = target_year - 1900;
    t_dst.tm_mon  = target_mon - 1;
    t_dst.tm_mday = target_day;
    t_dst.tm_hour = 12;
    time_t a = mktime(&t_now);
    time_t b = mktime(&t_dst);
    return (int)llround(difftime(b, a) / 86400.0);
}

static int next_fixed_festival_days(int mon, int day, const struct tm *today_tm) {
    int year = today_tm->tm_year + 1900;
    int d = days_diff_from_today(year, mon, day, today_tm);
    if (d < 0) d = days_diff_from_today(year + 1, mon, day, today_tm);
    return d < 0 ? 0 : d;
}

static int next_spring_festival_days(const struct tm *today_tm) {
    static const int sf_table[][3] = {
        {2025, 1, 29}, {2026, 2, 17}, {2027, 2, 6},  {2028, 1, 26},
        {2029, 2, 13}, {2030, 2, 3},  {2031, 1, 23}, {2032, 2, 11},
        {2033, 1, 31}, {2034, 2, 19}, {2035, 2, 8}
    };
    int n = (int)(sizeof(sf_table) / sizeof(sf_table[0]));
    for (int i = 0; i < n; i++) {
        int d = days_diff_from_today(sf_table[i][0], sf_table[i][1], sf_table[i][2], today_tm);
        if (d >= 0) return d;
    }
    return next_fixed_festival_days(2, 1, today_tm);
}

void todo_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "待办", 1);

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 10;
    static const char *todo_tabs[2] = {"每日待办", "日历倒数"};
    ui_segmented((Rect){20, y, 360, 46}, todo_tabs, 2, g_tab, 17);

    if (g_tab == 0) {
        int tp = todo_total_pages();
        if (g_todo_page >= tp) g_todo_page = tp - 1;
        if (tp > 1) {
            Rect bp = {w - 246, y, 82, 46};
            Rect bn = {w - 102, y, 82, 46};
            ui_btn(bp, "上页", UI_BTN_GHOST, 0, 15);
            char pbuf[16];
            snprintf(pbuf, sizeof(pbuf), "%d/%d", g_todo_page + 1, tp);
            gfx_draw_text_centered((Rect){w - 162, y, 58, 46}, pbuf, 15, UI->muted);
            ui_btn(bn, "下页", UI_BTN_GHOST, 0, 15);
        }

        int list_y = y + 60;
        int start = g_todo_page * TODOS_PER_PAGE;
        for (int r = 0; r < TODOS_PER_PAGE && start + r < g_todo_count; r++) {
            int idx = start + r;
            Rect row = {20, list_y + r * 68, w - 40, 58};
            ui_card(row, 0);
            Rect chk = {row.x + 16, row.y + 15, 28, 28};
            gfx_stroke_round_rect(chk.x, chk.y, chk.w, chk.h, 8, 2, g_todos[idx].done ? UI->accent : UI->hairline);
            if (g_todos[idx].done) {
                gfx_draw_line(chk.x + 8, chk.y + 15, chk.x + 13, chk.y + 20, 2, UI->accent);
                gfx_draw_line(chk.x + 13, chk.y + 20, chk.x + 21, chk.y + 8, 2, UI->accent);
            }
            gfx_set_clip(row.x + 60, row.y, row.w - 76, row.h);
            gfx_draw_text(row.x + 60, row.y + 17, g_todos[idx].text, 19,
                          g_todos[idx].done ? UI->muted : UI->ink);
            gfx_reset_clip();
        }
        if (g_todo_count == 0) {
            gfx_draw_text_centered((Rect){20, list_y + 90, w - 40, 40}, "今天没有待办", 22, UI->ink);
            gfx_draw_text_centered((Rect){20, list_y + 132, w - 40, 30}, "点下方「添加快捷待办」建一条", 14, UI->muted);
        }
        Rect b_add = {20, h - 68, 240, 54};
        Rect b_clr = {w - 240, h - 68, 220, 54};
        ui_btn(b_add, "添加快捷待办", UI_BTN_PRIMARY, 0, 17);
        ui_btn(b_clr, "清理已完成", UI_BTN_GHOST, 0, 17);
    } else {
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        int year = tmv.tm_year + 1900, mon = tmv.tm_mon;
        struct tm first = {0};
        first.tm_year = tmv.tm_year;
        first.tm_mon = mon;
        first.tm_mday = 1;
        mktime(&first);
        int start_wd = first.tm_wday;
        int dim = days_in_month(year, mon);

        Rect cal = {20, y + 62, 440, h - y - 76};
        ui_card(cal, 0);
        char mhdr[32];
        snprintf(mhdr, sizeof(mhdr), "%04d 年 %02d 月", year, mon + 1);
        gfx_draw_text_bold(cal.x + 20, cal.y + 14, mhdr, 20, UI->ink);

        const char *wd[7] = {"日","一","二","三","四","五","六"};
        int cw = (cal.w - 24) / 7;
        for (int c = 0; c < 7; c++) {
            gfx_draw_text_centered((Rect){cal.x + 12 + c * cw, cal.y + 50, cw, 28}, wd[c], 13, UI->muted);
        }
        for (int d = 1; d <= dim; d++) {
            int idx = start_wd + d - 1;
            int r = idx / 7, c = idx % 7;
            Rect cell = {cal.x + 12 + c * cw, cal.y + 82 + r * 40, cw - 4, 34};
            if (d == tmv.tm_mday) {
                gfx_fill_round_rect(cell.x, cell.y, cell.w, cell.h, 10, UI->accent);
            }
            char db[8];
            snprintf(db, sizeof(db), "%d", d);
            gfx_draw_text_centered(cell, db, 16, d == tmv.tm_mday ? UI->on_accent : UI->ink_soft);
        }

        int rx = cal.x + cal.w + 16;
        int rw = w - rx - 20;
        const char *ev_names[3] = {"元旦倒计时", "春节假期", "五一劳动节"};
        int ev_days[3] = {
            next_fixed_festival_days(1, 1, &tmv),
            next_spring_festival_days(&tmv),
            next_fixed_festival_days(5, 1, &tmv)
        };
        const uint16_t ecols[3] = {UI->accent, UI->ink_soft, UI->ink_soft};
        for (int i = 0; i < 3; i++) {
            Rect ec = {rx, cal.y + i * 112, rw, 100};
            ui_card(ec, 0);
            gfx_fill_round_rect(ec.x + 16, ec.y + 18, 4, ec.h - 36, 2, ecols[i]);
            gfx_draw_text(ec.x + 32, ec.y + 18, ev_names[i], 17, UI->ink);
            char db[32];
            if (ev_days[i] == 0) snprintf(db, sizeof(db), "就是今天！");
            else snprintf(db, sizeof(db), "还有 %d 天", ev_days[i]);
            gfx_draw_text_bold(ec.x + 32, ec.y + 48, db, 24, UI->ink);
        }
    }
}
