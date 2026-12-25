#include "apps.h"
#include "sound_fx.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MAX_NOTIFS 20
#define NOTIFS_PER_PAGE 3
#define NOTIF_PATH "/mnt/udisk/notifications.txt"

typedef struct {
    char time_str[16];
    char title[48];
    char body[160];
} NotifItem;

static NotifItem g_notifs[MAX_NOTIFS];
static int g_notif_count = 0;
static int g_unread = 0;
static int g_page = 0;

static int notif_total_pages(void) {
    int p = (g_notif_count + NOTIFS_PER_PAGE - 1) / NOTIFS_PER_PAGE;
    return p > 0 ? p : 1;
}

static void save_notifs(void) {
    FILE *f = fopen(NOTIF_PATH, "w");
    if (!f) return;
    for (int i = 0; i < g_notif_count; i++) {
        fprintf(f, "%s|%s|%s\n", g_notifs[i].time_str, g_notifs[i].title, g_notifs[i].body);
    }
    fclose(f);
}

static void load_notifs(void) {
    g_notif_count = 0;
    FILE *f = fopen(NOTIF_PATH, "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f) && g_notif_count < MAX_NOTIFS) {
            char *nl = strpbrk(line, "\r\n");
            if (nl) *nl = '\0';
            char *p1 = strchr(line, '|');
            char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
            if (p1 && p2) {
                *p1 = '\0'; *p2 = '\0';
                snprintf(g_notifs[g_notif_count].time_str, 16, "%s", line);
                snprintf(g_notifs[g_notif_count].title, 48, "%s", p1 + 1);
                snprintf(g_notifs[g_notif_count].body, 160, "%s", p2 + 1);
                g_notif_count++;
            }
        }
        fclose(f);
    }
    if (g_notif_count == 0) {
        snprintf(g_notifs[0].time_str, 16, "--:--");
        snprintf(g_notifs[0].title, 48, "消息通知中心已就绪");
        snprintf(g_notifs[0].body, 160, "可通过 HTTP POST :9002/notify 推送电脑/服务器消息");
        g_notif_count = 1;
    }
}

static void add_notif(const char *title, const char *body) {
    if (g_notif_count == MAX_NOTIFS) {
        memmove(&g_notifs[1], &g_notifs[0], sizeof(NotifItem) * (MAX_NOTIFS - 1));
    } else {
        memmove(&g_notifs[1], &g_notifs[0], sizeof(NotifItem) * (size_t)g_notif_count);
        g_notif_count++;
    }
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    snprintf(g_notifs[0].time_str, 16, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    snprintf(g_notifs[0].title, 48, "%s", (title && title[0]) ? title : "新消息通知");
    snprintf(g_notifs[0].body, 160, "%s", body ? body : "");
    for (int i = 0; g_notifs[0].title[i]; i++) {
        char c = g_notifs[0].title[i];
        if (c == '|' || c == '\r' || c == '\n') g_notifs[0].title[i] = ' ';
    }
    for (int i = 0; g_notifs[0].body[i]; i++) {
        char c = g_notifs[0].body[i];
        if (c == '|' || c == '\r' || c == '\n') g_notifs[0].body[i] = ' ';
    }
    g_unread++;
    g_page = 0;
    save_notifs();
}

void notify_init(void) {
    load_notifs();
}

void notify_shutdown(void) {
}

int notify_unread_count(void) { return g_unread; }

void notify_add_external(const char *title, const char *body, AppState *st) {
    add_notif(title, body);
    if (st) {
        if (st->is_sleeping) app_wake_from_sleep(st);
        else {
            FILE *bf = fopen("/sys/class/backlight/owl_backlight/bl_power", "w");
            if (bf) { fputs("0\n", bf); fclose(bf); }
        }
        st->need_redraw = 1;
    }
    sound_fx_play(SFX_DING);
}

void notify_bg_tick(AppState *st) {
    (void)st;
}

void notify_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type == TOUCH_SWIPE_UP) {
        if (g_page + 1 < notif_total_pages()) { g_page++; st->need_redraw = 1; }
        return;
    }
    if (ev->type == TOUCH_SWIPE_DOWN) {
        if (g_page > 0) { g_page--; st->need_redraw = 1; }
        return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    int w = gfx_width(), h = gfx_height();
    int by = h - 64;
    int bw = (w - 40 - 36) / 4;
    Rect b_read = {20, by, bw, 52};
    Rect b_prev = {20 + (bw + 12), by, bw, 52};
    Rect b_next = {20 + 2 * (bw + 12), by, bw, 52};
    Rect b_clr  = {20 + 3 * (bw + 12), by, bw, 52};
    if (rect_contains(b_read, ev->x, ev->y)) {
        g_unread = 0;
        st->need_redraw = 1;
    } else if (rect_contains(b_prev, ev->x, ev->y)) {
        g_page = (g_page - 1 + notif_total_pages()) % notif_total_pages();
        st->need_redraw = 1;
    } else if (rect_contains(b_next, ev->x, ev->y)) {
        g_page = (g_page + 1) % notif_total_pages();
        st->need_redraw = 1;
    } else if (rect_contains(b_clr, ev->x, ev->y)) {
        g_notif_count = 0;
        g_unread = 0;
        g_page = 0;
        save_notifs();
        st->need_redraw = 1;
    }
}

void notify_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "消息", 1);

    int w = gfx_width(), h = gfx_height();
    int tp = notif_total_pages();
    if (g_page >= tp) g_page = tp - 1;

    char hint[128];
    snprintf(hint, sizeof(hint), "推送: %s:9002/notify   |   未读 %d · 第 %d/%d 页",
             st->ip_addr[0] ? st->ip_addr : "设备IP", g_unread, g_page + 1, tp);
    gfx_set_clip(20, TOPBAR_H + 4, w - 40, 24);
    gfx_draw_text(22, TOPBAR_H + 7, hint, 13, UI->muted);
    gfx_reset_clip();

    int y = TOPBAR_H + 34;
    int start = g_page * NOTIFS_PER_PAGE;
    for (int r = 0; r < NOTIFS_PER_PAGE && start + r < g_notif_count; r++) {
        int idx = start + r;
        Rect card = {20, y + r * 98, w - 40, 90};
        ui_card(card, 0);
        gfx_fill_round_rect(card.x + 16, card.y + 18, 4, 54, 2,
                            idx < g_unread ? UI->accent : UI->hairline);

        int tw = gfx_measure_text(g_notifs[idx].time_str, 12);
        gfx_draw_text(card.x + card.w - tw - 18, card.y + 14, g_notifs[idx].time_str, 12, UI->muted);

        int title_w = card.w - 32 - tw - 28;
        if (title_w > 40) {
            gfx_set_clip(card.x + 32, card.y + 10, title_w, 28);
            gfx_draw_text(card.x + 32, card.y + 12, g_notifs[idx].title, 18, UI->ink);
            gfx_reset_clip();
        }

        Rect body_r = {card.x + 32, card.y + 42, card.w - 48, 42};
        gfx_set_clip(body_r.x, body_r.y, body_r.w, body_r.h);
        gfx_draw_text_page(body_r, g_notifs[idx].body, (int)strlen(g_notifs[idx].body),
                           0, 14, 2, UI->ink_soft);
        gfx_reset_clip();
    }

    if (g_notif_count == 0) {
        gfx_draw_text_centered((Rect){20, y + 90, w - 40, 40}, "暂无消息", 24, UI->ink);
        gfx_draw_text_centered((Rect){20, y + 134, w - 40, 30},
                               "手机或电脑推送到 9002 端口后会出现在这里", 14, UI->muted);
    }

    int by = h - 64;
    int bw = (w - 40 - 36) / 4;
    Rect b_read = {20, by, bw, 52};
    Rect b_prev = {20 + (bw + 12), by, bw, 52};
    Rect b_next = {20 + 2 * (bw + 12), by, bw, 52};
    Rect b_clr  = {20 + 3 * (bw + 12), by, bw, 52};
    ui_btn(b_read, "全部已读", UI_BTN_GHOST, 0, 16);
    ui_btn(b_prev, "上一页", UI_BTN_QUIET, 0, 16);
    ui_btn(b_next, "下一页", UI_BTN_QUIET, 0, 16);
    ui_btn(b_clr, "清空通知", UI_BTN_DANGER, 0, 16);
}
