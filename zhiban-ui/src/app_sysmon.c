#include "apps.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int g_mode = 0; /* 0=PC UDP:9001, 1=Local robot hardware */
static int g_udp_fd = -1;

/* PC telemetry */
static char g_pc_host[48] = "等待电脑推送...";
static int  g_pc_cpu = 0;
static int  g_pc_mem = 0;
static int  g_pc_temp = 0;
static char g_pc_net[32] = "--";
static char g_pc_song[80] = "可用 tools/mac_monitor_push.py 推送";
static int  g_pc_packets = 0;

/* Local robot telemetry */
static int  g_loc_cpu = 0;
static int  g_loc_mem = 0;
static int  g_loc_mem_mb = 0;
static int  g_loc_tot_mb = 56;
static uint64_t g_prev_tot = 0, g_prev_idle = 0;
static uint64_t g_last_sample_ms = 0;
static int  g_hist[40] = {0};

static int parse_jint(const char *s, const char *key, int def) {
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return def;
    p = strchr(p + strlen(pat), ':');
    if (!p) return def;
    return atoi(p + 1);
}

static void parse_jstr(const char *s, const char *key, char *out, size_t len) {
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return;
    p = strchr(p + strlen(pat), ':');
    if (!p) return;
    p = strchr(p, '"');
    if (!p) return;
    p++;
    const char *e = strchr(p, '"');
    if (!e) return;
    size_t n = (size_t)(e - p);
    if (n >= len) n = len - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

static void push_hist(int val) {
    if (val < 0) val = 0;
    if (val > 100) val = 100;
    memmove(g_hist, g_hist + 1, sizeof(int) * 39);
    g_hist[39] = val;
}

static void sample_local_hw(void) {
    FILE *f = fopen("/proc/stat", "r");
    if (f) {
        unsigned long long u=0, n=0, s=0, id=0, io=0, irq=0, sirq=0;
        if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &id, &io, &irq, &sirq) >= 4) {
            uint64_t tot = u + n + s + id + io + irq + sirq;
            uint64_t idle = id + io;
            if (g_prev_tot > 0 && tot > g_prev_tot) {
                uint64_t dt = tot - g_prev_tot;
                uint64_t di = idle - g_prev_idle;
                g_loc_cpu = (int)(((dt - di) * 100ULL) / dt);
                if (g_mode == 1) push_hist(g_loc_cpu);
            }
            g_prev_tot = tot;
            g_prev_idle = idle;
        }
        fclose(f);
    }

    f = fopen("/proc/meminfo", "r");
    if (f) {
        long tot = 0, avail = 0, mfree = 0, buf = 0, cache = 0;
        char line[128], k[64];
        long v = 0;
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "%63s %ld", k, &v) != 2) continue;
            if (strcmp(k, "MemTotal:") == 0) tot = v;
            else if (strcmp(k, "MemFree:") == 0) mfree = v;
            else if (strcmp(k, "Buffers:") == 0) buf = v;
            else if (strcmp(k, "Cached:") == 0) cache = v;
            else if (strcmp(k, "MemAvailable:") == 0) avail = v;
        }
        fclose(f);
        if (avail == 0) avail = mfree + buf + cache;
        if (tot > 0) {
            long used = tot - avail;
            g_loc_tot_mb = (int)(tot / 1024);
            g_loc_mem_mb = (int)(used / 1024);
            g_loc_mem = (int)((used * 100) / tot);
        }
    }
}

void sysmon_init(void) {
    if (g_udp_fd >= 0) return;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return;
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9001);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
        g_udp_fd = fd;
    } else {
        close(fd);
    }
}

void sysmon_shutdown(void) {
    if (g_udp_fd >= 0) { close(g_udp_fd); g_udp_fd = -1; }
}

void sysmon_bg_tick(AppState *st) {
    if (g_udp_fd < 0) return;
    char buf[512];
    ssize_t n;
    int budget = 16;
    while (budget-- > 0 && (n = recvfrom(g_udp_fd, buf, sizeof(buf) - 1, 0, NULL, NULL)) > 0) {
        buf[n] = '\0';
        parse_jstr(buf, "host", g_pc_host, sizeof(g_pc_host));
        g_pc_cpu = parse_jint(buf, "cpu", g_pc_cpu);
        g_pc_mem = parse_jint(buf, "mem", g_pc_mem);
        g_pc_temp = parse_jint(buf, "temp", g_pc_temp);
        parse_jstr(buf, "net", g_pc_net, sizeof(g_pc_net));
        parse_jstr(buf, "song", g_pc_song, sizeof(g_pc_song));
        g_pc_packets++;
        if (g_mode == 0) push_hist(g_pc_cpu);
        if (st && st->screen == SCREEN_SYSMON) st->need_redraw = 1;
    }
}

void sysmon_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    int y = TOPBAR_H + 10;
    Rect t0 = {20, y, 200, 46};
    Rect t1 = {220, y, 200, 46};
    if (rect_contains(t0, ev->x, ev->y)) { g_mode = 0; memset(g_hist, 0, sizeof(g_hist)); st->need_redraw = 1; }
    else if (rect_contains(t1, ev->x, ev->y)) { g_mode = 1; memset(g_hist, 0, sizeof(g_hist)); st->need_redraw = 1; }
}

void sysmon_tick(AppState *st) {
    if (st->now_ms - g_last_sample_ms >= 1000) {
        g_last_sample_ms = st->now_ms;
        sample_local_hw();
        st->need_redraw = 1;
    }
}

static void draw_bar_card(Rect r, const char *label, const char *val_str, int pct, uint16_t col) {
    ui_card(r, 0);
    gfx_draw_text(r.x + 16, r.y + 14, label, UI_T_LABEL, UI->muted);
    gfx_draw_text_bold(r.x + 16, r.y + 38, val_str, 30, UI->ink);
    int bx = r.x + 16, by = r.y + r.h - 22, bw = r.w - 32;
    gfx_fill_round_rect(bx, by, bw, 6, 3, UI->surface_alt);
    int fw = (bw * (pct < 0 ? 0 : (pct > 100 ? 100 : pct))) / 100;
    if (fw > 0) gfx_fill_round_rect(bx, by, fw, 6, 3, col);
}

void sysmon_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "系统与副屏", 1);

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 10;
    static const char *sm_tabs[2] = {"电脑副屏", "本机状态"};
    ui_segmented((Rect){20, y, 400, 46}, sm_tabs, 2, g_mode, 17);

    char hdr[96];
    if (g_mode == 0) {
        snprintf(hdr, sizeof(hdr), "主机: %s  (包:%d)", g_pc_host, g_pc_packets);
    } else {
        snprintf(hdr, sizeof(hdr), "智伴 1X · IP: %s", st->ip_addr[0] ? st->ip_addr : "--");
    }
    gfx_set_clip(436, y + 6, w - 456, 36);
    gfx_draw_text(440, y + 15, hdr, 13, UI->muted);
    gfx_reset_clip();

    int cw = (w - 40 - 28) / 3;
    int cy = y + 64;
    char s1[32], s2[32], s3[32];
    if (g_mode == 0) {
        snprintf(s1, sizeof(s1), "%d%%", g_pc_cpu);
        snprintf(s2, sizeof(s2), "%d%%", g_pc_mem);
        snprintf(s3, sizeof(s3), "%d°C", g_pc_temp);
        draw_bar_card((Rect){20, cy, cw, 110}, "CPU 负载", s1, g_pc_cpu, UI->accent);
        draw_bar_card((Rect){20 + cw + 14, cy, cw, 110}, "内存占用", s2, g_pc_mem, UI->ink_soft);
        draw_bar_card((Rect){20 + 2 * (cw + 14), cy, cw, 110}, "芯片温度", s3, g_pc_temp, UI->ink_soft);
    } else {
        snprintf(s1, sizeof(s1), "%d%%", g_loc_cpu);
        snprintf(s2, sizeof(s2), "%d/%d MB", g_loc_mem_mb, g_loc_tot_mb);
        snprintf(s3, sizeof(s3), "%d%%", st->battery_pct);
        draw_bar_card((Rect){20, cy, cw, 110}, "CPU 负载", s1, g_loc_cpu, UI->accent);
        draw_bar_card((Rect){20 + cw + 14, cy, cw, 110}, "内存使用", s2, g_loc_mem, UI->ink_soft);
        draw_bar_card((Rect){20 + 2 * (cw + 14), cy, cw, 110}, "电池电量", s3, st->battery_pct, UI->ink_soft);
    }

    /* Scrolling CPU chart + footer info */
    Rect chart = {20, cy + 128, w - 40, h - (cy + 128) - 52};
    ui_card(chart, 0);
    gfx_draw_text(chart.x + 16, chart.y + 12, "CPU 历史曲线（40 秒）", UI_T_LABEL, UI->muted);
    int gx = chart.x + 18, gy = chart.y + 40, gw = chart.w - 36, gh = chart.h - 54;
    for (int i = 0; i < 39; i++) {
        int x0 = gx + (i * gw) / 39;
        int x1 = gx + ((i + 1) * gw) / 39;
        int y0 = gy + gh - (g_hist[i] * gh) / 100;
        int y1 = gy + gh - (g_hist[i + 1] * gh) / 100;
        gfx_draw_line(x0, y0, x1, y1, 2, UI->accent);
    }

    char foot[128];
    if (g_mode == 0) {
        snprintf(foot, sizeof(foot), "网络: %s  |  动态: %s", g_pc_net, g_pc_song);
    } else {
        snprintf(foot, sizeof(foot), "本机 UDP 副屏端口 :9001 已开启监听");
    }
    gfx_set_clip(24, h - 34, w - 48, 28);
    gfx_draw_text(26, h - 30, foot, 13, UI->muted);
    gfx_reset_clip();
}
