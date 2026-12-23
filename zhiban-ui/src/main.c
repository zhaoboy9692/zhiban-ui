#include "apps.h"
#include "assets.h"
#include "elder_common.h"
#include "kid_theme.h"
#include "lcd_wash.h"
#include "screensaver.h"
#include "voice_hud.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define CONF_PATH "/mnt/udisk/zhiban_ui.conf"
#define FONT_PATH "/usr/local/resource/gb2312.ttf"
#define BACKLIGHT_BRIGHTNESS "/sys/class/backlight/owl_backlight/brightness"
#define BACKLIGHT_POWER      "/sys/class/backlight/owl_backlight/bl_power"
#define KEY_BACKLIGHT_PATH   "/sys/class/input/input2/bl_onoff"
#define BATTERY_CAP          "/sys/class/power_supply/battery/capacity"
#define BATTERY_STATUS       "/sys/class/power_supply/battery/status"

#define HW_KEY_ESC    1
#define HW_KEY_BACK   30
#define HW_KEY_HOME   102
#define HW_KEY_VOLDN  114
#define HW_KEY_VOLUP  115
#define HW_KEY_BACK2  158
#define HW_KEY_RECORD 167

static int g_vol_osd_val = 0;
static uint64_t g_vol_osd_until_ms = 0;

static inline int is_hw_back_key(int code) {
    return code == HW_KEY_BACK || code == HW_KEY_BACK2 || code == HW_KEY_ESC;
}

static volatile sig_atomic_t g_sig_exit = 0;
static uint64_t g_ui_start_ms = 0;      /* 本进程启动时刻，用于开机触摸保护窗口 */
static uint64_t g_last_activity_ms = 0; /* 最近一次交互时刻，用于自动休眠定时 */

static void on_signal(int sig) {
    (void)sig;
    g_sig_exit = 1;
}

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static int read_int_file(const char *path, int fallback) {
    FILE *f = fopen(path, "r");
    if (!f) return fallback;
    int v = fallback;
    if (fscanf(f, "%d", &v) != 1) v = fallback;
    fclose(f);
    return v;
}

static void write_int_file(const char *path, int val) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%d\n", val);
    fclose(f);
}

static void read_wlan_ip(char *out, size_t len) {
    out[0] = '\0';
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0) return;
    for (struct ifaddrs *ifa = ifap; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (strcmp(ifa->ifa_name, "lo") == 0) continue;
        struct sockaddr_in *sa = (struct sockaddr_in *)ifa->ifa_addr;
        inet_ntop(AF_INET, &sa->sin_addr, out, (socklen_t)len);
        if (strncmp(ifa->ifa_name, "wlan", 4) == 0) break;
    }
    freeifaddrs(ifap);
}

void app_load_config(AppState *st) {
    st->rot = 1;
    st->brightness = read_int_file(BACKLIGHT_BRIGHTNESS, 500);
    st->time_12h = 0;
    st->saver_timeout_sec = 45;
    st->kid_theme = 0;
    st->game_daily_limit = 5;
    st->game_today_date = 0;
    st->game_today_plays = 0;
    st->game_today_reward_mask = 0;
    st->float_pet_on = 1;
    st->wallpaper_theme = 0;
    st->home_page = 0;
    st->elder_mode = 0;
    st->elder_page = 0;
    st->sleep_timeout_min = 5;
    st->is_sleeping = 0;
    FILE *f = fopen(CONF_PATH, "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        int val = 0;
        if (sscanf(line, "rot=%d", &val) == 1) st->rot = val & 3;
        else if (sscanf(line, "brightness=%d", &val) == 1 && val >= 50 && val <= 900) {
            st->brightness = val;
        } else if (sscanf(line, "theme=%d", &val) == 1 && val >= 0 && val <= 3) {
            st->wallpaper_theme = val;
        } else if (sscanf(line, "page=%d", &val) == 1 && val >= 0 && val <= 3) {
            st->home_page = val;
        } else if (sscanf(line, "elder_mode=%d", &val) == 1) {
            st->elder_mode = val ? 1 : 0;
        } else if (sscanf(line, "sleep_min=%d", &val) == 1 && val >= 0 && val <= 60) {
            st->sleep_timeout_min = val;
        } else if (sscanf(line, "time_12h=%d", &val) == 1) {
            st->time_12h = val ? 1 : 0;
        } else if (sscanf(line, "saver_sec=%d", &val) == 1 && val >= 0 && val <= 3600) {
            st->saver_timeout_sec = val;
        } else if (sscanf(line, "kid_theme=%d", &val) == 1) {
            st->kid_theme = val ? 1 : 0;
        }
    }
    fclose(f);
    /* 同时读取 /mnt/udisk/settings.conf 中的儿童主题/防沉迷/悬浮宠物配置 */
    FILE *sf = fopen("/mnt/udisk/settings.conf", "r");
    if (sf) {
        char sline[64];
        while (fgets(sline, sizeof(sline), sf)) {
            int kv = 0;
            if (sscanf(sline, "kid_theme=%d", &kv) == 1) {
                st->kid_theme = kv ? 1 : 0;
            } else if (sscanf(sline, "game_daily_limit=%d", &kv) == 1 && kv >= 0 && kv <= 99) {
                st->game_daily_limit = kv;
            } else if (sscanf(sline, "game_today_date=%d", &kv) == 1) {
                st->game_today_date = kv;
            } else if (sscanf(sline, "game_today_plays=%d", &kv) == 1 && kv >= 0) {
                st->game_today_plays = kv;
            } else if (sscanf(sline, "game_today_reward_mask=%d", &kv) == 1) {
                st->game_today_reward_mask = kv;
            } else if (sscanf(sline, "float_pet=%d", &kv) == 1) {
                st->float_pet_on = kv ? 1 : 0;
            }
        }
        fclose(sf);
    }
    if (st->rot != 1 && st->rot != 3) st->rot = 1;
}

void app_save_config(const AppState *st) {
    FILE *f = fopen(CONF_PATH, "w");
    if (!f) return;
    fprintf(f, "rot=%d\nbrightness=%d\ntheme=%d\npage=%d\nelder_mode=%d\nsleep_min=%d\ntime_12h=%d\nsaver_sec=%d\nkid_theme=%d\n",
            st->rot & 3, st->brightness, st->wallpaper_theme, st->home_page % 4,
            st->elder_mode ? 1 : 0, st->sleep_timeout_min, st->time_12h ? 1 : 0,
            st->saver_timeout_sec, st->kid_theme ? 1 : 0);
    fclose(f);
    FILE *sf = fopen("/mnt/udisk/settings.conf", "w");
    if (sf) {
        fprintf(sf,
                "kid_theme=%d\ngame_daily_limit=%d\ngame_today_date=%d\n"
                "game_today_plays=%d\ngame_today_reward_mask=%d\nfloat_pet=%d\n",
                st->kid_theme ? 1 : 0, st->game_daily_limit, st->game_today_date,
                st->game_today_plays, st->game_today_reward_mask, st->float_pet_on ? 1 : 0);
        fclose(sf);
    }
}

void app_set_brightness(AppState *st, int val) {
    if (val < 50) val = 50;
    if (val > 900) val = 900;
    st->brightness = val;
    write_int_file(BACKLIGHT_POWER, 0);
    write_int_file(BACKLIGHT_BRIGHTNESS, val);
    app_save_config(st);
}

void app_update_sys_status(AppState *st) {
    st->battery_pct = read_int_file(BATTERY_CAP, 100);
    st->battery_charging = 0;
    FILE *f = fopen(BATTERY_STATUS, "r");
    if (f) {
        char buf[32] = {0};
        if (fgets(buf, sizeof(buf), f)) {
            if (strncmp(buf, "Charging", 8) == 0) st->battery_charging = 1;
        }
        fclose(f);
    }
    read_wlan_ip(st->ip_addr, sizeof(st->ip_addr));
}

static int parse_http_date_utc(const char *hdr, time_t *out_utc) {
    const char *p = hdr;
    while (*p) {
        if ((p == hdr || p[-1] == '\n') &&
            (p[0] == 'D' || p[0] == 'd') &&
            (p[1] == 'A' || p[1] == 'a') &&
            (p[2] == 'T' || p[2] == 't') &&
            (p[3] == 'E' || p[3] == 'e') && p[4] == ':') {
            p += 5;
            while (*p == ' ' || *p == '\t') p++;
            int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
            char mstr[8] = {0};
            if (sscanf(p, "%*[^,], %d %3s %d %d:%d:%d", &day, mstr, &year, &hh, &mm, &ss) == 6) {
                static const char *mons[12] = {
                    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
                };
                int mon = 0;
                for (int i = 0; i < 12; i++) {
                    if (strcasecmp(mstr, mons[i]) == 0) { mon = i + 1; break; }
                }
                if (mon > 0 && year >= 2020) {
                    int y = year - (mon <= 2);
                    int era = (y >= 0 ? y : y - 399) / 400;
                    int yoe = y - era * 400;
                    int doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
                    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
                    long long days = (long long)era * 146097LL + (long long)doe - 719468LL;
                    *out_utc = (time_t)(days * 86400LL + hh * 3600LL + mm * 60LL + ss);
                    return 0;
                }
            }
            return -1;
        }
        p++;
    }
    return -1;
}

static int probe_http_date(const char *host, time_t *out_utc) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, "80", &hints, &res) != 0 || !res) return -1;

    int sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock < 0) { freeaddrinfo(res); return -1; }

    struct timeval tv = {4, 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(sock, res->ai_addr, res->ai_addrlen) != 0) {
        freeaddrinfo(res);
        close(sock);
        return -1;
    }
    freeaddrinfo(res);

    char req[160];
    int rl = snprintf(req, sizeof(req), "HEAD / HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", host);
    send(sock, req, (size_t)rl, 0);

    char hdr[1024];
    int n = 0;
    while (n < (int)sizeof(hdr) - 1) {
        ssize_t r = recv(sock, hdr + n, (size_t)(sizeof(hdr) - 1 - n), 0);
        if (r <= 0) break;
        n += (int)r;
        hdr[n] = '\0';
        if (strstr(hdr, "\r\n\r\n")) break;
    }
    close(sock);
    return (n > 0) ? parse_http_date_utc(hdr, out_utc) : -1;
}

static volatile int g_time_syncing = 0;

const char *app_time_period_zh(int hour) {
    int h = ((hour % 24) + 24) % 24;
    if (h <= 4)  return "凌晨";
    if (h <= 7)  return "清晨";
    if (h <= 10) return "上午";
    if (h <= 13) return "中午";
    if (h <= 17) return "下午";
    if (h == 18) return "傍晚";
    if (h <= 22) return "晚上";
    return "深夜";
}

static void *time_sync_worker(void *arg) {
    (void)arg;
    time_t t_utc = 0;
    if (probe_http_date("www.baidu.com", &t_utc) != 0 &&
        probe_http_date("cn.bing.com", &t_utc) != 0 &&
        probe_http_date("www.qq.com", &t_utc) != 0) {
        g_time_syncing = 0;
        return NULL;
    }
    time_t t_bj = t_utc + 28800;
    time_t t_sys = time(NULL);
    long long diff_bj  = (long long)t_sys - (long long)t_bj;
    long long diff_utc = (long long)t_sys - (long long)t_utc;
    if (diff_bj < 0) diff_bj = -diff_bj;
    if (diff_utc < 0) diff_utc = -diff_utc;

    if (diff_bj <= 180) {
        setenv("TZ", "UTC0", 1);
        tzset();
        fprintf(stderr, "TIME_SYNC: kernel=BJ TZ=UTC0 ok (diff=%llds)\n", diff_bj);
    } else if (diff_utc <= 180) {
        setenv("TZ", "CST-8", 1);
        tzset();
        fprintf(stderr, "TIME_SYNC: kernel=UTC TZ=CST-8 ok (diff=%llds)\n", diff_utc);
    } else {
        setenv("TZ", "UTC0", 1);
        tzset();
        struct timespec ts;
        ts.tv_sec = t_bj;
        ts.tv_nsec = 0;
        clock_settime(CLOCK_REALTIME, &ts);
        fprintf(stderr, "TIME_SYNC: clock_settime -> BJ ok (utc=%lld)\n", (long long)t_utc);
    }
    g_time_syncing = 0;
    return NULL;
}

void app_sync_time_async(void) {
    if (g_time_syncing) return;
    g_time_syncing = 1;
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, time_sync_worker, NULL) != 0) {
        g_time_syncing = 0;
    }
    pthread_attr_destroy(&attr);
}

int app_handle_back_to_home(AppState *st) {
    if (st->screen != SCREEN_HOME) {
        st->screen = SCREEN_HOME;
        st->need_redraw = 1;
        return 1;
    }
    return 0;
}

static int g_standby = 0;
static uint64_t g_tap_times[3] = {0, 0, 0};
static int g_tap_count = 0;
static uint64_t g_key_tap_times[3] = {0, 0, 0};
static int g_key_tap_count = 0;
static int g_hold_key_down = 0;
static uint64_t g_hold_key_start = 0;

static void pause_native_launcher(void) {
    const char *env = getenv("ZB_PAUSE_LAUNCHER");
    if (env && strcmp(env, "1") == 0) {
        system("/var/upgrade/mp_cli pause_launcher >/dev/null 2>&1");
    }
}

static void resume_native_launcher(void) {
    const char *env = getenv("ZB_PAUSE_LAUNCHER");
    if (env && strcmp(env, "1") == 0) {
        system("/var/upgrade/mp_cli resume_launcher >/dev/null 2>&1");
    }
}

static void enter_standby(AppState *st);

static void enter_standby(AppState *st) {
    fm_pause_if_playing();
    zen_pause_if_playing();
    video_pause_if_playing();
    english_study_stop_audio();
    classical_study_stop_audio();
    storybook_stop_audio();
    voice_hud_trigger_abort();

    gfx_clear_wallpaper(st->wallpaper_theme);
    int w = gfx_width(), h = gfx_height();
    Rect box = {40, h / 2 - 90, w - 80, 180};
    gfx_fill_round_rect_alpha(box.x, box.y, box.w, box.h, 20, COL_CARD, 220);
    gfx_stroke_round_rect(box.x, box.y, box.w, box.h, 20, 2, COL_CYAN);
    gfx_draw_text_centered((Rect){box.x, box.y + 26, box.w, 46}, "正在切回原厂桌面", 30, COL_TEXT);
    gfx_draw_text_centered((Rect){box.x, box.y + 92, box.w, 46},
                           "连点左上角 3 次 或 长按/连按3次 Home/返回键", 21, COL_EMERALD);
    fb_present();
    usleep(1050000);

    fb_shutdown();
    /* 切回原厂桌面前先释放 /dev/input/event2 独占，确保原厂桌面可接收触摸 */
    touch_set_grab(0);
    /* 若已完全替换原厂 launcher，直接 exec 原厂桌面进程，避免黑屏卡死 */
    if (access("/var/upgrade/launcher", X_OK) == 0 && access("/usr/bin/launcher", X_OK) == 0) {
        assets_shutdown();
    touch_shutdown();
        font_shutdown();
        execl("/usr/bin/launcher", "launcher", (char *)NULL);
    }
    resume_native_launcher();

    g_standby = 1;
    g_tap_count = 0;
    g_key_tap_count = 0;
    g_hold_key_down = 0;
    fprintf(stderr, "Standby: entered\n");
}

/* 供「外观与系统设置」里的「回到原厂桌面」调用 */
void app_enter_standby(AppState *st) {
    enter_standby(st);
}

static void show_power_banner(const AppState *st, const char *title, const char *sub) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    int w = gfx_width(), h = gfx_height();
    Rect box = {70, h / 2 - 86, w - 140, 172};
    ui_card(box, 1);
    gfx_draw_text_centered((Rect){box.x, box.y + 34, box.w, 46}, title, 28, UI->ink);
    gfx_draw_text_centered((Rect){box.x, box.y + 96, box.w, 36}, sub, 18, UI->muted);
    fb_present();
}

void app_enter_sleep(AppState *st) {
    if (st->is_sleeping) return;
    fm_pause_if_playing();
    zen_pause_if_playing();
    video_pause_if_playing();
    ebook_tts_stop();
    voice_hud_trigger_abort();
    st->is_sleeping = 1;
    gfx_clear(rgb565(0, 0, 0));
    fb_present();
#ifndef ZB_PREVIEW
    write_int_file(BACKLIGHT_BRIGHTNESS, 0);
    write_int_file(BACKLIGHT_POWER, 4);
    write_int_file(KEY_BACKLIGHT_PATH, 0);
#endif
    fprintf(stderr, "Power: entered sleep (black frame + screen off)\n");
}

void app_wake_from_sleep(AppState *st) {
    if (!st->is_sleeping) return;
    st->is_sleeping = 0;
    g_last_activity_ms = st->now_ms;
#ifndef ZB_PREVIEW
    write_int_file(BACKLIGHT_POWER, 0);
    write_int_file(BACKLIGHT_BRIGHTNESS, st->brightness);
    write_int_file(KEY_BACKLIGHT_PATH, 1);
#endif
    st->need_redraw = 1;
    fprintf(stderr, "Power: woke from sleep\n");
}

void app_system_reboot(AppState *st) {
    fm_pause_if_playing();
    zen_pause_if_playing();
    video_pause_if_playing();
    ebook_tts_stop();
    voice_hud_trigger_abort();
    app_save_config(st);
    show_power_banner(st, "正在重启设备", "请稍候，片刻后将自动重新启动");
#ifndef ZB_PREVIEW
    sync();
    usleep(600000);
    system("/sbin/reboot >/dev/null 2>&1 || reboot -f >/dev/null 2>&1");
#endif
}

void app_system_poweroff(AppState *st) {
    fm_pause_if_playing();
    zen_pause_if_playing();
    video_pause_if_playing();
    ebook_tts_stop();
    voice_hud_trigger_abort();
    app_save_config(st);
    show_power_banner(st, "正在安全关机", "数据已保存，屏幕熄灭后即可断电");
#ifndef ZB_PREVIEW
    sync();
    usleep(800000);
    write_int_file(BACKLIGHT_BRIGHTNESS, 0);
    write_int_file(BACKLIGHT_POWER, 4);
    write_int_file(KEY_BACKLIGHT_PATH, 0);
    system("/sbin/poweroff >/dev/null 2>&1 || poweroff -f >/dev/null 2>&1 || echo o > /proc/sysrq-trigger");
#endif
}

static void leave_standby(AppState *st) {
    pause_native_launcher();
    if (fb_init(st->rot) != 0) {
        fprintf(stderr, "Error: fb_init failed leaving standby\n");
        st->running = 0;
        return;
    }
    ui_theme_apply_kid(st->kid_theme);
    gfx_build_wallpaper(st->wallpaper_theme);
    write_int_file(BACKLIGHT_POWER, 0);
    write_int_file(BACKLIGHT_BRIGHTNESS, st->brightness);
    {
        const char *gr = getenv("ZB_GRAB");
        if (gr && strcmp(gr, "1") == 0) touch_set_grab(1);
    }
    g_standby = 0;
    g_tap_count = 0;
    g_key_tap_count = 0;
    g_hold_key_down = 0;
    fprintf(stderr, "Standby: left\n");
    st->screen = SCREEN_HOME;
    st->need_redraw = 1;
}

/* ================== 顶栏：纸面 + 发丝线，不再用整块钢板 ================== */
static void get_topbar_buttons(int is_subpage, Rect *b_back, Rect *b_bright) {
    int w = gfx_width();
    *b_back   = is_subpage ? (Rect){10, 9, 50, 48} : (Rect){0, 0, 0, 0};
    /* 「回原厂桌面」不常驻：挪到「外观与系统设置」里，随时可以找回 */
    *b_bright = (Rect){w - 62, 9, 46, 48};
}

static int touch_is_down_in(Rect r) {
    int down = 0, x = 0, y = 0;
    touch_get_state(&down, &x, &y);
    return down && !voice_hud_is_active() && rect_contains(r, x, y);
}

static void draw_sun_glyph(int cx, int cy, int r, uint16_t col) {
    gfx_stroke_circle(cx, cy, r, 2, col);
    for (int i = 0; i < 8; i++) {
        static const int dx[8] = {0, 1, 0, -1, 1, 1, -1, -1};
        static const int dy[8] = {-1, 0, 1, 0, -1, 1, 1, -1};
        int x0 = cx + dx[i] * (r + 3), y0 = cy + dy[i] * (r + 3);
        int x1 = cx + dx[i] * (r + 6), y1 = cy + dy[i] * (r + 6);
        gfx_draw_line(x0, y0, x1, y1, 2, col);
    }
}

int g_topbar_compact = 0;   /* 首页左栏已显示大时钟时，顶栏不再重复时间 */

void app_draw_topbar(const AppState *st, const char *title, int is_subpage) {
    int w = gfx_width();
    gfx_fill_rect_alpha(0, 0, w, TOPBAR_H, UI->surface, g_ui_dark ? 235 : 168);
    ui_hairline(0, TOPBAR_H - 1, w);

    Rect b_back, b_bright;
    get_topbar_buttons(is_subpage, &b_back, &b_bright);

    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);

    if (is_subpage) {
        gfx_fill_circle(b_back.x + 25, b_back.y + 24, 25, UI->surface_alt);
        gfx_stroke_circle(b_back.x + 25, b_back.y + 24, 25, 1, UI->hairline);
        int cx = b_back.x + 26, cy = b_back.y + 24;
        gfx_draw_line(cx + 3, cy - 6, cx - 3, cy, 2, UI->ink);
        gfx_draw_line(cx - 3, cy, cx + 3, cy + 6, 2, UI->ink);
        gfx_draw_text_bold(78, 19, title, UI_T_TITLE, UI->ink);
    } else if (g_topbar_compact) {
        /* 左栏已经有大时钟与天气，顶栏只留右侧状态 */
    } else {
        char clk[32], date_s[48], wbrief[48];
        if (st->time_12h) {
            int hh = tmv.tm_hour % 12;
            if (hh == 0) hh = 12;
            snprintf(clk, sizeof(clk), "%s %02d:%02d", app_time_period_zh(tmv.tm_hour), hh, tmv.tm_min);
        } else {
            snprintf(clk, sizeof(clk), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
        }
        static const char *wd[7] = {"日", "一", "二", "三", "四", "五", "六"};
        snprintf(date_s, sizeof(date_s), "%d月%d日 周%s", tmv.tm_mon + 1, tmv.tm_mday, wd[tmv.tm_wday]);
        weather_get_brief(wbrief, sizeof(wbrief));

        gfx_draw_text_bold(26, 7, clk, st->time_12h ? 24 : 29, UI->ink);
        gfx_draw_text(26, 42, date_s, UI_T_LABEL, UI->muted);

        if (wbrief[0]) {
            int tx = st->time_12h ? 190 : 132;
            int max_x = b_bright.x - 104;
            if (tx + 60 < max_x) {
                gfx_draw_text(tx + 78, 25, wbrief, UI_T_BODY - 1, UI->ink_soft);
            }
        }
    }

    /* 电量：细描边胶囊 + 百分比，颜色只在低电时变化 */
    int bx = b_bright.x - 92;
    int pct = st->battery_pct;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    uint16_t bcol = (pct <= 20) ? UI->danger : UI->ink_soft;
    gfx_stroke_round_rect(bx, 27, 30, 16, 5, 1, UI->muted);
    gfx_fill_rect(bx + 30, 31, 2, 8, UI->muted);
    int fw = (24 * pct) / 100;
    if (fw > 0) gfx_fill_rect(bx + 3, 30, fw, 10, bcol);
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%d%%", pct);
    gfx_draw_text(bx + 38, 25, pstr, UI_T_META, UI->muted);
    if (st->battery_charging) {
        gfx_draw_line(bx + 14, 24, bx + 10, 31, 2, UI->ok);
        gfx_draw_line(bx + 10, 31, bx + 16, 31, 2, UI->ok);
        gfx_draw_line(bx + 16, 31, bx + 12, 38, 2, UI->ok);
    }

    /* 亮度：太阳图标，无底色，按下才出现一圈 */
    if (touch_is_down_in(b_bright)) {
        gfx_fill_circle(b_bright.x + 20, b_bright.y + 20, 20, UI->surface_alt);
    }
    draw_sun_glyph(b_bright.x + 20, b_bright.y + 20, 6, UI->ink_soft);

}

int app_handle_topbar_tap(AppState *st, int x, int y, int is_subpage) {
    if (y >= TOPBAR_H) return 0;
    Rect b_back, b_bright;
    get_topbar_buttons(is_subpage, &b_back, &b_bright);

    if (is_subpage && x < 80 && y < TOPBAR_H) {
        st->screen = SCREEN_HOME;
        st->need_redraw = 1;
        return 1;
    }
    if (is_subpage && rect_contains_pad(b_back, x, y, 10)) {
        st->screen = SCREEN_HOME;
        st->need_redraw = 1;
        return 1;
    }
    if (rect_contains_pad(b_bright, x, y, 6)) {
        int next = (st->brightness < 350) ? 500 : (st->brightness < 700 ? 850 : 200);
        app_set_brightness(st, next);
        st->need_redraw = 1;
        return 1;
    }
    return 1;
}

/* ================== 应用图标：单色线稿，一套笔画 ================== */
static void icon_clock(int cx, int cy, int s, uint16_t c) {
    int r = s * 9 / 24;
    gfx_stroke_circle(cx, cy, r, 2, c);
    gfx_draw_line(cx, cy, cx, cy - r + 3, 2, c);
    gfx_draw_line(cx, cy, cx + r / 2 + 1, cy + 2, 2, c);
}

static void icon_weather(int cx, int cy, int s, uint16_t c) {
    int r = s * 4 / 24;
    gfx_stroke_circle(cx - s / 8, cy - s / 8, r, 2, c);
    for (int i = 0; i < 8; i++) {
        static const int dx[8] = {0, 1, 0, -1, 1, 1, -1, -1};
        static const int dy[8] = {-1, 0, 1, 0, -1, 1, 1, -1};
        int x0 = cx - s / 8 + dx[i] * (r + 2), y0 = cy - s / 8 + dy[i] * (r + 2);
        int x1 = cx - s / 8 + dx[i] * (r + 4), y1 = cy - s / 8 + dy[i] * (r + 4);
        gfx_draw_line(x0, y0, x1, y1, 2, c);
    }
    gfx_fill_round_rect(cx - s / 6, cy + s / 6, s / 3 + 2, s / 8, s / 16, c);
}

static void icon_fm(int cx, int cy, int s, uint16_t c) {
    /* 发射塔：底座 + 三角塔身 + 两侧信号弧 */
    int base_y = cy + s / 3;
    gfx_draw_line(cx - s / 3, base_y, cx + s / 3, base_y, 2, c);
    gfx_draw_line(cx - s / 5, base_y, cx, cy - s / 4, 2, c);
    gfx_draw_line(cx + s / 5, base_y, cx, cy - s / 4, 2, c);
    gfx_draw_line(cx - s / 6, cy + s / 12, cx + s / 6, cy + s / 12, 1, c);
    gfx_fill_circle(cx, cy - s / 4, 2, c);
    gfx_draw_line(cx - s / 4, cy - s / 8, cx - s / 3, cy - s / 4, 1, c);
    gfx_draw_line(cx - s / 4, cy + s / 12, cx - s / 3, cy - s / 12, 1, c);
    gfx_draw_line(cx + s / 4, cy - s / 8, cx + s / 3, cy - s / 4, 1, c);
    gfx_draw_line(cx + s / 4, cy + s / 12, cx + s / 3, cy - s / 12, 1, c);
}

static void icon_music(int cx, int cy, int s, uint16_t c) {
    int r = s / 8;
    gfx_stroke_circle(cx - s / 8, cy + s / 5, r, 2, c);
    gfx_stroke_circle(cx + s / 4, cy + s / 6, r, 2, c);
    gfx_draw_line(cx - s / 8 + r, cy + s / 5, cx - s / 8 + r, cy - s / 4, 2, c);
    gfx_draw_line(cx + s / 4 + r, cy + s / 6, cx + s / 4 + r, cy - s / 3, 2, c);
    gfx_draw_line(cx - s / 8 + r, cy - s / 4, cx + s / 4 + r, cy - s / 3, 2, c);
}

static void icon_book(int cx, int cy, int s, uint16_t c) {
    /* 摊开的书：中缝 + 左右两页 + 两道书页线 */
    gfx_draw_line(cx, cy - s / 4, cx, cy + s / 4, 2, c);
    gfx_draw_line(cx - s / 3, cy - s / 5, cx, cy - s / 4, 2, c);
    gfx_draw_line(cx - s / 3, cy - s / 5, cx - s / 3, cy + s / 4, 2, c);
    gfx_draw_line(cx - s / 3, cy + s / 4, cx, cy + s / 3, 2, c);
    gfx_draw_line(cx + s / 3, cy - s / 5, cx, cy - s / 4, 2, c);
    gfx_draw_line(cx + s / 3, cy - s / 5, cx + s / 3, cy + s / 4, 2, c);
    gfx_draw_line(cx + s / 3, cy + s / 4, cx, cy + s / 3, 2, c);
    gfx_draw_line(cx + s / 8, cy - s / 10, cx + s / 4, cy - s / 8, 1, c);
    gfx_draw_line(cx + s / 8, cy + s / 20, cx + s / 4, cy + s / 30, 1, c);
}

static void icon_folder(int cx, int cy, int s, uint16_t c) {
    gfx_stroke_round_rect(cx - s / 3, cy - s / 4, s / 3, s / 6, 2, 2, c);
    gfx_stroke_round_rect(cx - s / 3, cy - s / 8, s * 2 / 3, s / 2, 3, 2, c);
}

static void icon_translate(int cx, int cy, int s, uint16_t c) {
    int d = s / 4;
    gfx_draw_line(cx - d, cy + d, cx - d + 3, cy - d, 2, c);
    gfx_draw_line(cx - d + 3, cy - d, cx - d + 6, cy + d, 2, c);
    gfx_draw_line(cx - d + 2, cy + 1, cx - d + 4, cy + 1, 2, c);
    gfx_draw_line(cx + 2, cy - d, cx + 2, cy + d, 2, c);
    gfx_draw_line(cx + 2, cy - d, cx + d, cy - 2, 2, c);
    gfx_draw_line(cx + 2, cy + 4, cx + d, cy + d, 2, c);
}

static void icon_sparkle(int cx, int cy, int s, uint16_t c) {
    int r = s / 3;
    gfx_draw_line(cx, cy - r, cx, cy + r, 2, c);
    gfx_draw_line(cx - r, cy, cx + r, cy, 2, c);
    int q = r / 2;
    gfx_draw_line(cx - q, cy - q, cx + q, cy + q, 1, c);
    gfx_draw_line(cx - q, cy + q, cx + q, cy - q, 1, c);
}

static void icon_calendar(int cx, int cy, int s, uint16_t c) {
    gfx_stroke_round_rect(cx - s / 3, cy - s / 4, s * 2 / 3, s / 2 + 2, 3, 2, c);
    gfx_draw_line(cx - s / 3, cy - s / 10, cx + s / 3, cy - s / 10, 2, c);
    gfx_draw_line(cx - s / 6, cy - s / 3, cx - s / 6, cy - s / 5, 2, c);
    gfx_draw_line(cx + s / 6, cy - s / 3, cx + s / 6, cy - s / 5, 2, c);
}

static void icon_home(int cx, int cy, int s, uint16_t c) {
    gfx_draw_line(cx - s / 3, cy, cx, cy - s / 3, 2, c);
    gfx_draw_line(cx, cy - s / 3, cx + s / 3, cy, 2, c);
    gfx_draw_line(cx - s / 4, cy, cx - s / 4, cy + s / 3, 2, c);
    gfx_draw_line(cx + s / 4, cy, cx + s / 4, cy + s / 3, 2, c);
    gfx_draw_line(cx - s / 4, cy + s / 3, cx + s / 4, cy + s / 3, 2, c);
}

static void icon_bell(int cx, int cy, int s, uint16_t c) {
    gfx_stroke_circle(cx, cy - s / 6, s / 4, 2, c);
    gfx_draw_line(cx - s / 3, cy + s / 6, cx + s / 3, cy + s / 6, 2, c);
    gfx_draw_line(cx - s / 4, cy + s / 6, cx - s / 4, cy - s / 6, 2, c);
    gfx_draw_line(cx + s / 4, cy + s / 6, cx + s / 4, cy - s / 6, 2, c);
    gfx_fill_circle(cx, cy + s / 4, 2, c);
}

static void icon_gauge(int cx, int cy, int s, uint16_t c) {
    gfx_stroke_circle(cx, cy + s / 8, s / 3, 2, c);
    gfx_draw_line(cx, cy + s / 8, cx + s / 5, cy - s / 12, 2, c);
    gfx_fill_circle(cx, cy + s / 8, 2, c);
    gfx_draw_line(cx - s / 3, cy + s / 8 + s / 3, cx + s / 3, cy + s / 8 + s / 3, 2, c);
}

static void icon_photos(int cx, int cy, int s, uint16_t c) {
    gfx_stroke_round_rect(cx - s / 3, cy - s / 4, s * 2 / 3, s / 2, 3, 2, c);
    gfx_fill_circle(cx - s / 8, cy - s / 10, 2, c);
    gfx_draw_line(cx - s / 3 + 2, cy + s / 5, cx - s / 12, cy, 2, c);
    gfx_draw_line(cx - s / 12, cy, cx + s / 12, cy + s / 5, 2, c);
    gfx_draw_line(cx + s / 12, cy + s / 5, cx + s / 3 - 2, cy - s / 12, 2, c);
}

static void icon_video(int cx, int cy, int s, uint16_t c) {
    gfx_stroke_round_rect(cx - s / 3, cy - s / 4, s * 2 / 3, s / 2, 3, 2, c);
    gfx_draw_line(cx - s / 12, cy - s / 10, cx + s / 8, cy, 2, c);
    gfx_draw_line(cx + s / 8, cy, cx - s / 12, cy + s / 10, 2, c);
}

static void icon_cards(int cx, int cy, int s, uint16_t c) {
    gfx_stroke_round_rect(cx - s / 3 + 3, cy - s / 3 - 2, s * 2 / 3, s / 2, 3, 2, c);
    gfx_stroke_round_rect(cx - s / 3 - 1, cy - s / 8, s * 2 / 3, s / 2, 3, 2, c);
}

static void icon_pad(int cx, int cy, int s, uint16_t c) {
    gfx_stroke_round_rect(cx - s / 3, cy - s / 5, s * 2 / 3, s * 2 / 5, s / 8, 2, c);
    gfx_draw_line(cx - s / 5, cy, cx - s / 5 + 5, cy, 2, c);
    gfx_draw_line(cx - s / 5 + 2, cy - 2, cx - s / 5 + 2, cy + 2, 2, c);
    gfx_fill_circle(cx + s / 6, cy - 1, 2, c);
    gfx_fill_circle(cx + s / 4, cy + 4, 2, c);
}

static void icon_dice(int cx, int cy, int s, uint16_t c) {
    gfx_stroke_round_rect(cx - s / 3, cy - s / 3, s * 2 / 3, s * 2 / 3, 4, 2, c);
    gfx_fill_circle(cx - s / 8, cy - s / 8, 2, c);
    gfx_fill_circle(cx + s / 8, cy + s / 8, 2, c);
    gfx_fill_circle(cx, cy, 2, c);
}

static void icon_sliders(int cx, int cy, int s, uint16_t c) {
    for (int i = -1; i <= 1; i++) {
        int y = cy + i * s / 5;
        gfx_draw_line(cx - s / 3, y, cx + s / 3, y, 2, c);
        int kx = cx + ((i == 0) ? -s / 8 : (i > 0 ? s / 8 : 0));
        gfx_fill_circle(kx, y, 3, c);
    }
}

static void icon_study(int cx, int cy, int s, uint16_t c) {
    /* 学士帽：菱形帽顶 + 帽檐 + 流苏 */
    int w = s / 3 + 2, h = s / 5;
    gfx_draw_line(cx, cy - h - 2, cx - w, cy - 2, 2, c);
    gfx_draw_line(cx, cy - h - 2, cx + w, cy - 2, 2, c);
    gfx_draw_line(cx - w, cy - 2, cx, cy + h - 2, 2, c);
    gfx_draw_line(cx + w, cy - 2, cx, cy + h - 2, 2, c);
    gfx_draw_line(cx - w * 2 / 3, cy + 2, cx - w * 2 / 3, cy + h + 4, 2, c);
    gfx_draw_line(cx + w * 2 / 3, cy + 2, cx + w * 2 / 3, cy + h + 4, 2, c);
    gfx_draw_line(cx - w * 2 / 3, cy + h + 4, cx + w * 2 / 3, cy + h + 4, 2, c);
    gfx_draw_line(cx + w, cy - 2, cx + w, cy + h + 4, 2, c);
}

static void icon_storybook(int cx, int cy, int s, uint16_t c) {
    /* 弯月与星光：绘本与睡前故事 */
    int r = s / 3;
    gfx_stroke_circle(cx - 2, cy, r, 2, c);
    gfx_draw_line(cx + 2, cy - r + 2, cx - 2, cy, 2, c);
    gfx_draw_line(cx - 2, cy, cx + 2, cy + r - 2, 2, c);
    int sx = cx + r - 1, sy = cy - r + 3;
    gfx_draw_line(sx - 4, sy, sx + 4, sy, 2, c);
    gfx_draw_line(sx, sy - 4, sx, sy + 4, 2, c);
    gfx_fill_circle(cx + r - 2, cy + 5, 2, c);
}

static void icon_scroll(int cx, int cy, int s, uint16_t c) {
    /* 竹简古卷：文言文学堂 */
    int w = s * 2 / 3, h = s * 2 / 3;
    gfx_stroke_round_rect(cx - w / 2, cy - h / 2, w, h, 3, 2, c);
    gfx_draw_line(cx - w / 6, cy - h / 2 + 2, cx - w / 6, cy + h / 2 - 2, 1, c);
    gfx_draw_line(cx + w / 6, cy - h / 2 + 2, cx + w / 6, cy + h / 2 - 2, 1, c);
    gfx_draw_line(cx - w / 2, cy - h / 5, cx + w / 2, cy - h / 5, 2, c);
    gfx_draw_line(cx - w / 2, cy + h / 5, cx + w / 2, cy + h / 5, 2, c);
}

static void icon_wifi(int cx, int cy, int s, uint16_t c) {
    /* 极简三弧 Wi-Fi 图标 */
    int oy = cy + s / 4;
    gfx_fill_circle(cx, oy, 3, c);
    gfx_draw_line(cx - s / 6, oy - s / 5, cx, oy - s / 4, 2, c);
    gfx_draw_line(cx, oy - s / 4, cx + s / 6, oy - s / 5, 2, c);
    gfx_draw_line(cx - s / 4 - 2, oy - s / 3 - 2, cx, oy - s / 2 + 1, 2, c);
    gfx_draw_line(cx, oy - s / 2 + 1, cx + s / 4 + 2, oy - s / 3 - 2, 2, c);
    gfx_draw_line(cx - s / 3 - 2, oy - s / 2 - 1, cx - s / 8, oy - s / 2 - 7, 2, c);
    gfx_draw_line(cx - s / 8, oy - s / 2 - 7, cx + s / 8, oy - s / 2 - 7, 2, c);
    gfx_draw_line(cx + s / 8, oy - s / 2 - 7, cx + s / 3 + 2, oy - s / 2 - 1, 2, c);
}

static void draw_app_icon(int icon_id, int cx, int cy, int s, uint16_t col) {
    switch (icon_id) {
        case 0:  icon_clock(cx, cy, s, col); break;
        case 1:  icon_weather(cx, cy, s, col); break;
        case 2:  icon_fm(cx, cy, s, col); break;
        case 3:  icon_music(cx, cy, s, col); break;
        case 4:  icon_book(cx, cy, s, col); break;
        case 5:  icon_calendar(cx, cy, s, col); break;
        case 6:  icon_home(cx, cy, s, col); break;
        case 7:  icon_sparkle(cx, cy, s, col); break;
        case 8:  icon_photos(cx, cy, s, col); break;
        case 9:  icon_video(cx, cy, s, col); break;
        case 10: icon_gauge(cx, cy, s, col); break;
        case 11: icon_bell(cx, cy, s, col); break;
        case 12: icon_cards(cx, cy, s, col); break;
        case 13: icon_pad(cx, cy, s, col); break;
        case 14: icon_dice(cx, cy, s, col); break;
        case 15: icon_sliders(cx, cy, s, col); break;
        case 16: icon_folder(cx, cy, s, col); break;
        case 17: icon_translate(cx, cy, s, col); break;
        case 18: icon_study(cx, cy, s, col); break;
        case 19: icon_storybook(cx, cy, s, col); break;
        case 20: icon_scroll(cx, cy, s, col); break;
        case 21: icon_wifi(cx, cy, s, col); break;
        default: gfx_fill_circle(cx, cy, s / 6, col); break;
    }
}

/* ================== 桌面：三列两行纸面卡片 ================== */
typedef struct {
    ScreenId screen;
    const char *label;
    const char *meta;
    int icon_id;
} DesktopAppDef;

#define DESKTOP_APP_COUNT 22
#define HOME_PAGES 4

static const DesktopAppDef g_desktop_apps[DESKTOP_APP_COUNT] = {
    /* 第 1 页：日常 */
    {SCREEN_CLOCK, "时钟闹钟", "闹钟 · 番茄 · 秒表", 0},
    {SCREEN_WEATHER, "实时天气", "实时 · 逐时 · 详情", 1},
    {SCREEN_FM, "网络 FM", "79 个电台", 2},
    {SCREEN_AUDIO_ZEN, "音乐播放", "本地音乐 · 歌词", 3},
    {SCREEN_EBOOK, "电子书", "支持自动朗读", 4},
    {SCREEN_FILES, "文件管理", "U 盘 · 局域网", 16},
    /* 第 2 页：效率 */
    {SCREEN_TRANSLATE, "双语翻译", "中英互译 · 朗读", 17},
    {SCREEN_AI_HUB, "AI 角色", "语音对话", 7},
    {SCREEN_TODO_CAL, "待办日历", "今日待办", 5},
    {SCREEN_SMARTHOME, "智能家居", "局域网设备", 6},
    {SCREEN_NOTIFY, "消息通知", "手机推送", 11},
    {SCREEN_SYSMON, "电脑副屏", "Mac 实时状态", 10},
    /* 第 3 页：学习成长与媒体 */
    {SCREEN_ENGLISH_STUDY, "英语学堂", "小初高 · 300词精学", 18},
    {SCREEN_CLASSICAL_STUDY, "文言文学堂", "小初高 · 原文/考点", 20},
    {SCREEN_STORYBOOK, "绘本故事", "1-3年级 · 绘本/睡前", 19},
    {SCREEN_FLASHCARD, "英语闪卡", "单词 · 诗词 · 口算", 12},
    {SCREEN_PHOTOS, "电子相册", "U 盘照片", 8},
    {SCREEN_VIDEO, "视频播放", "本地视频", 9},
    /* 第 4 页：娱乐与设置 */
    {SCREEN_MOTION_GAME, "体感游戏", "陀螺仪手势", 13},
    {SCREEN_GAME, "经典游戏", "触屏小游戏", 14},
    {SCREEN_SETTINGS, "外观设置", "主题 · 亮度", 15},
    {SCREEN_WIFI, "Wi-Fi 网络", "扫描 · 翻页 · 配网", 21}
};

static void get_home_layout(Rect tiles[6], Rect *dock_prev, Rect *dock_mid,
                            Rect *dock_next, Rect *dock_voice) {
    int w = gfx_width(), h = gfx_height();
    /* 面向中老年与儿童：横屏也只用 2 列，单张卡片更宽、字更大、更好点 */
    int cols = 2;
    int rows = 3;
    int pad_x = 26, gap = 16;
    int top_y = TOPBAR_H + 14;
    int dock_h = 54;
    int dock_y = h - dock_h - 20;
    int content_h = dock_y - top_y - 14;
    int tw = (w - pad_x * 2 - gap * (cols - 1)) / cols;
    int th = (content_h - gap * (rows - 1)) / rows;

    for (int i = 0; i < 6; i++) {
        int r = i / cols, c = i % cols;
        tiles[i] = (Rect){pad_x + c * (tw + gap), top_y + r * (th + gap), tw, th};
    }

    int voice_w = 132;
    *dock_voice = (Rect){w - pad_x - voice_w, dock_y, voice_w, dock_h};
    int bar_w = (dock_voice->x - pad_x - 14);
    *dock_prev = (Rect){pad_x + 6, dock_y + 5, 44, 44};
    *dock_next = (Rect){pad_x + bar_w - 50, dock_y + 5, 44, 44};
    *dock_mid  = (Rect){pad_x + 56, dock_y, bar_w - 112, dock_h};
}

static void draw_chevron(int cx, int cy, int dir, uint16_t col) {
    if (dir < 0) {
        gfx_draw_line(cx + 3, cy - 6, cx - 3, cy, 2, col);
        gfx_draw_line(cx - 3, cy, cx + 3, cy + 6, 2, col);
    } else {
        gfx_draw_line(cx - 3, cy - 6, cx + 3, cy, 2, col);
        gfx_draw_line(cx + 3, cy, cx - 3, cy + 6, 2, col);
    }
}

/* 左侧时间栏 + 右侧三列网格：更像一件家电的正面，而不是应用抽屉 */
static void render_home_rail(const AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    g_topbar_compact = 1;
    app_draw_topbar(st, "桌面", 0);
    g_topbar_compact = 0;

    int w = gfx_width(), h = gfx_height();
    int rail_w = 232;
    int rail_x = 26;
    int grid_x = rail_x + rail_w + 22;
    int grid_w = w - grid_x - 26;
    int top_y = TOPBAR_H + 18;
    int gap = 14;
    int cols = 3, rows = 2;
    int cw = (grid_w - gap * (cols - 1)) / cols;
    int ch = (h - top_y - 78 - gap * (rows - 1)) / rows;

    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    static const char *wd[7] = {"日", "一", "二", "三", "四", "五", "六"};

    char clk[32], date_s[48], wbrief[48];
    if (st->time_12h) {
        int hh = tmv.tm_hour % 12;
        if (hh == 0) hh = 12;
        snprintf(clk, sizeof(clk), "%02d:%02d", hh, tmv.tm_min);
        snprintf(date_s, sizeof(date_s), "%s · %d月%d日 周%s",
                 app_time_period_zh(tmv.tm_hour), tmv.tm_mon + 1, tmv.tm_mday, wd[tmv.tm_wday]);
    } else {
        snprintf(clk, sizeof(clk), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
        snprintf(date_s, sizeof(date_s), "%d月%d日 周%s", tmv.tm_mon + 1, tmv.tm_mday, wd[tmv.tm_wday]);
    }
    weather_get_brief(wbrief, sizeof(wbrief));

    gfx_draw_text_bold(rail_x, top_y + 4, clk, 66, UI->ink);
    gfx_draw_text(rail_x + 2, top_y + 82, date_s, UI_T_BODY, UI->muted);
    ui_hairline(rail_x, top_y + 112, rail_w);

    draw_app_icon(1, rail_x + 14, top_y + 146, 26, UI->ink_soft);
    const char *wb = wbrief[0] ? strchr(wbrief, ' ') : NULL;
    gfx_draw_text(rail_x + 34, top_y + 132, wb ? wb + 1 : (wbrief[0] ? wbrief : "等待天气"), 17, UI->ink);

    char next_alarm[64];
    clock_alarm_next_summary(next_alarm, sizeof(next_alarm));
    if (next_alarm[0]) {
        gfx_draw_text(rail_x + 2, top_y + 168, next_alarm, UI_T_META, UI->muted);
    }

    /* 左侧底部：唤醒小智 */
    Rect voice = {rail_x, h - 96, rail_w, 52};
    gfx_fill_round_rect(voice.x, voice.y, voice.w, voice.h, voice.h / 2, UI->accent);
    gfx_draw_text_centered(voice, "唤醒小智", 18, UI->on_accent);

    /* 页面指示：四条短线 */
    int pg = st->home_page % HOME_PAGES;
    for (int i = 0; i < HOME_PAGES; i++) {
        if (i == pg) gfx_fill_round_rect(rail_x + i * 22, h - 28, 16, 5, 3, UI->accent);
        else gfx_fill_round_rect(rail_x + i * 22, h - 28, 16, 5, 3, UI->hairline);
    }

    /* 右侧网格 */
    int base = pg * 6;
    int tdown = 0, tx = 0, ty = 0;
    touch_get_state(&tdown, &tx, &ty);
    for (int i = 0; i < 6 && (base + i) < DESKTOP_APP_COUNT; i++) {
        DesktopAppDef app = g_desktop_apps[base + i];
        Rect r = {grid_x + (i % cols) * (cw + gap), top_y + (i / cols) * (ch + gap), cw, ch};
        int pressed = (tdown && !voice_hud_is_active() && rect_contains(r, tx, ty));
        ui_card(r, pressed);

        int block_y = r.y + (ch - 92) / 2;
        Rect chip = {r.x + 14, block_y, 42, 42};
        gfx_fill_round_rect(chip.x, chip.y, chip.w, chip.h, 12, UI->chip[i % 6]);
        draw_app_icon(app.icon_id, chip.x + 21, chip.y + 21, 26, UI->on_chip[i % 6]);

        gfx_draw_text(r.x + 14, block_y + 50, app.label, 17, UI->ink);
        const char *meta_str = app.meta;
        char wifi_meta[128];
        if (app.screen == SCREEN_WIFI) {
            const char *cur_ssid = wifi_app_current_ssid();
            if (cur_ssid && cur_ssid[0]) {
                snprintf(wifi_meta, sizeof(wifi_meta), "已连: %s", cur_ssid);
                meta_str = wifi_meta;
            }
        }
        if (meta_str && meta_str[0]) gfx_draw_text(r.x + 14, block_y + 74, meta_str, UI_T_LABEL, UI->muted);

        if ((app.screen == SCREEN_FM && fm_is_playing()) ||
            (app.screen == SCREEN_AUDIO_ZEN && zen_is_playing())) {
            gfx_fill_circle(r.x + r.w - 16, r.y + 16, 4, UI->accent);
        }
    }

    /* 翻页与页码：放在网格下方，与左栏的页面指示同一水平线 */
    int ay = h - 44;
    Rect ap = {grid_x + grid_w - 84, ay, 34, 34};
    Rect an = {grid_x + grid_w - 42, ay, 34, 34};
    gfx_fill_circle(ap.x + 17, ap.y + 17, 17, UI->surface);
    gfx_stroke_circle(ap.x + 17, ap.y + 17, 17, 1, UI->hairline);
    gfx_draw_line(ap.x + 20, ap.y + 11, ap.x + 14, ap.y + 17, 2, UI->ink_soft);
    gfx_draw_line(ap.x + 14, ap.y + 17, ap.x + 20, ap.y + 23, 2, UI->ink_soft);
    gfx_fill_circle(an.x + 17, an.y + 17, 17, UI->surface);
    gfx_stroke_circle(an.x + 17, an.y + 17, 17, 1, UI->hairline);
    gfx_draw_line(an.x + 14, an.y + 11, an.x + 20, an.y + 17, 2, UI->ink_soft);
    gfx_draw_line(an.x + 20, an.y + 17, an.x + 14, an.y + 23, 2, UI->ink_soft);
}

static void draw_voice_mic_icon(int cx, int cy, uint16_t col) {
    /* 精致居中白色矢量麦克风 + 两侧微声波 */
    gfx_fill_round_rect(cx - 5, cy - 12, 10, 15, 5, col);
    gfx_draw_line(cx - 9, cy - 4, cx - 9, cy + 2, 2, col);
    gfx_draw_line(cx + 9, cy - 4, cx + 9, cy + 2, 2, col);
    gfx_draw_line(cx - 9, cy + 2, cx - 4, cy + 7, 2, col);
    gfx_draw_line(cx + 9, cy + 2, cx + 4, cy + 7, 2, col);
    gfx_draw_line(cx - 4, cy + 7, cx + 4, cy + 7, 2, col);
    gfx_draw_line(cx, cy + 7, cx, cy + 12, 2, col);
    gfx_draw_line(cx - 6, cy + 12, cx + 6, cy + 12, 2, col);
    /* 两侧微声波 */
    gfx_fill_round_rect(cx - 17, cy - 6, 3, 10, 1, col);
    gfx_fill_round_rect(cx - 23, cy - 4, 3, 6, 1, col);
    gfx_fill_round_rect(cx + 14, cy - 6, 3, 10, 1, col);
    gfx_fill_round_rect(cx + 20, cy - 4, 3, 6, 1, col);
}

typedef struct {
    ScreenId screen;
    const char *label;
    const char *meta;
    const char *icon_file;
    uint16_t fallback_col;
} KidsTileDef;

#define KIDS_TILE_COUNT 6

static const KidsTileDef g_kids_tiles[KIDS_TILE_COUNT] = {
    {SCREEN_PET,         "宠物", "奶糖犬 · 互动",      "ic_pet.png",      rgb565(255, 168, 86)},
    {SCREEN_HUB_LEARN,   "学习", "绘本 · 英语 · 闪卡", "ic_learn.png",    rgb565(72, 178, 252)},
    {SCREEN_GAME_ISLAND, "游戏", "游戏岛 · 赢星星",    "ic_game.png",     rgb565(255, 114, 152)},
    {SCREEN_HUB_AUDIO,   "听读", "儿歌 · 电台 · 翻译", "ic_audio.png",    rgb565(152, 118, 252)},
    {SCREEN_HUB_TOOL,    "工具", "闹钟 · 天气 · 习惯", "ic_tool.png",     rgb565(56, 206, 148)},
    {SCREEN_SETTINGS,    "设置", "网络 · 唤醒 · 屏保", "ic_settings.png", rgb565(108, 148, 255)}
};

static void get_kids_home_rects(Rect tiles[6], Rect *r_weather, Rect *r_wifi, Rect *r_voice) {
    /* 天气胶囊、右上 Wi-Fi、蓝天空隙「找小智」按钮（不挡右侧小猫飞行员） */
    *r_weather = (Rect){26, 146, 232, 42};
    *r_wifi    = (Rect){594, 16, 100, 34};
    *r_voice   = (Rect){278, 144, 174, 46};

    int pad_x = 22, gap_x = 15, gap_y = 14;
    int tw = 242, th = 104;
    int start_y = 236;
    for (int i = 0; i < 6; i++) {
        int r = i / 3, c = i % 3;
        tiles[i] = (Rect){pad_x + c * (tw + gap_x), start_y + r * (th + gap_y), tw, th};
    }
}

static void draw_tiny_wave(int cx, int cy, uint16_t col) {
    gfx_fill_round_rect(cx - 10, cy - 4, 3, 8, 1, col);
    gfx_fill_round_rect(cx - 5,  cy - 8, 3, 16, 1, col);
    gfx_fill_round_rect(cx,      cy - 5, 3, 10, 1, col);
    gfx_fill_round_rect(cx + 5,  cy - 9, 3, 18, 1, col);
    gfx_fill_round_rect(cx + 10, cy - 4, 3, 8, 1, col);
}

static void render_home(const AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);

    /* 1. 全屏主题壁纸（男宝蓝天飞机 / 女宝粉甜小兔热气球） */
    if (assets_draw_bg(kt->home_bg) != 0) {
        gfx_clear(kt->page_bg);
        gfx_fill_rect(0, 310, 800, 170, kt->page_bg_bot);
    }

    Rect tiles[6], r_weather, r_wifi, r_voice;
    get_kids_home_rects(tiles, &r_weather, &r_wifi, &r_voice);

    /* 2. 左上超大时间：男宝纯白配深蓝影；女宝深莓果玫红 #C2185B 配柔白高光描边 */
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    const char *period = app_time_period_zh(tmv.tm_hour);
    int hh = tmv.tm_hour;
    if (st->time_12h) {
        hh = hh % 12;
        if (hh == 0) hh = 12;
    }
    char tbuf[16];
    snprintf(tbuf, sizeof(tbuf), "%02d:%02d", hh, tmv.tm_min);
    uint16_t white = rgb565(255, 255, 255);
    if (st->kid_theme) {
        /* 柔白 1px 四向描边 + 深莓果玫红主字，确保浅粉蓝背景上超高对比度 */
        gfx_draw_text_bold(24, 18, tbuf, 70, white);
        gfx_draw_text_bold(28, 18, tbuf, 70, white);
        gfx_draw_text_bold(26, 16, tbuf, 70, white);
        gfx_draw_text_bold(26, 20, tbuf, 70, white);
    } else {
        gfx_draw_text_bold(29, 21, tbuf, 70, kt->clock_shadow);
    }
    gfx_draw_text_bold(26, 18, tbuf, 70, kt->clock_fg);

    static const char *wdays[7] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
    char dbuf[64];
    snprintf(dbuf, sizeof(dbuf), "%d月%d日  %s  %s",
             tmv.tm_mon + 1, tmv.tm_mday, wdays[tmv.tm_wday % 7], period);
    if (st->kid_theme) {
        gfx_draw_text_bold(27, 106, dbuf, 20, white);
        gfx_draw_text_bold(29, 106, dbuf, 20, white);
        gfx_draw_text_bold(28, 105, dbuf, 20, white);
        gfx_draw_text_bold(28, 107, dbuf, 20, white);
        gfx_draw_text_bold(28, 106, dbuf, 20, rgb565(142, 36, 102));
    } else {
        gfx_draw_text_bold(29, 108, dbuf, 20, kt->clock_shadow);
        gfx_draw_text_bold(28, 106, dbuf, 20, white);
    }

    /* 天气胶囊条（点击直达 SCREEN_WEATHER） */
    char wbrief[64];
    weather_get_brief(wbrief, sizeof(wbrief));
    const char *wtxt = wbrief[0] ? wbrief : "点击查看实时天气";
    int ww = gfx_measure_text(wtxt, 17) + 46;
    if (ww < 180) ww = 180;
    if (ww > 236) ww = 236;
    r_weather.w = ww;
    gfx_fill_round_rect_alpha(r_weather.x, r_weather.y, r_weather.w, r_weather.h, 21, white, 232);
    gfx_stroke_round_rect(r_weather.x, r_weather.y, r_weather.w, r_weather.h, 21, 1, kt->card_border);
    gfx_fill_circle(r_weather.x + 22, r_weather.y + 21, 8, rgb565(255, 196, 56));
    gfx_draw_text_bold(r_weather.x + 38, r_weather.y + 11, wtxt, 17, kt->title_ink);

    /* 3. 右上微状态栏：Wi-Fi + 电量 */
    const char *ssid = wifi_app_current_ssid();
    gfx_fill_round_rect_alpha(r_wifi.x, r_wifi.y, r_wifi.w, r_wifi.h, 17, white, 224);
    gfx_draw_text_centered(r_wifi, (ssid && ssid[0]) ? "Wi-Fi 已连" : "Wi-Fi 未连",
                           13, (ssid && ssid[0]) ? kt->confirm : kt->sub_ink);

    Rect r_bat = {702, 16, 76, 34};
    gfx_fill_round_rect_alpha(r_bat.x, r_bat.y, r_bat.w, r_bat.h, 17, white, 224);
    char bat_s[16];
    int pct = st->battery_pct;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    snprintf(bat_s, sizeof(bat_s), "%d%%", pct);
    gfx_draw_text_centered(r_bat, bat_s, 14, pct <= 20 ? rgb565(222, 62, 62) : kt->title_ink);

    /* 4. 蓝天空隙「找小智」按钮（男宝青蓝 / 女宝草莓粉） */
    gfx_fill_round_rect(r_voice.x, r_voice.y + 3, r_voice.w, r_voice.h, 23, kt->voice_btn_shadow);
    gfx_fill_round_rect(r_voice.x, r_voice.y, r_voice.w, r_voice.h, 23, kt->voice_btn);
    gfx_stroke_round_rect(r_voice.x, r_voice.y, r_voice.w, r_voice.h, 23, 2, white);
    draw_tiny_wave(r_voice.x + 36, r_voice.y + 23, white);
    gfx_draw_text_bold(r_voice.x + 62, r_voice.y + 10, "找小智", 23, white);

    /* 5. 下半区：2×3 共 6 个半透明乳白圆角大卡片 */
    int tdown = 0, tx = 0, ty = 0;
    touch_get_state(&tdown, &tx, &ty);
    for (int i = 0; i < KIDS_TILE_COUNT; i++) {
        Rect r = tiles[i];
        int pressed = (tdown && !voice_hud_is_active() && rect_contains(r, tx, ty));
        uint8_t alpha = pressed ? 248 : 236;
        gfx_fill_round_rect_alpha(r.x, r.y + 3, r.w, r.h, 20, kt->card_shadow, 90);
        gfx_fill_round_rect_alpha(r.x, r.y, r.w, r.h, 20, rgb565(255, 253, 250), alpha);
        gfx_stroke_round_rect(r.x, r.y, r.w, r.h, 20, 2, white);

        const char *ic_file = g_kids_tiles[i].icon_file;
        if (g_kids_tiles[i].screen == SCREEN_PET && strcmp(pet_get_name(), "大熊猫") == 0) {
            ic_file = "ic_panda.png";
        }
        if (assets_draw_icon(ic_file, r.x + 14, r.y + 16, 72, 72) != 0) {
            gfx_fill_round_rect(r.x + 14, r.y + 16, 72, 72, 18, g_kids_tiles[i].fallback_col);
        }
        gfx_draw_text_bold(r.x + 98, r.y + 24, g_kids_tiles[i].label, 25, kt->title_ink);
        if (g_kids_tiles[i].screen == SCREEN_PET) {
            char pmeta[48];
            snprintf(pmeta, sizeof(pmeta), "%s · 互动", pet_get_name());
            gfx_draw_text(r.x + 98, r.y + 62, pmeta, 14, kt->sub_ink);
        } else {
            gfx_draw_text(r.x + 98, r.y + 62, g_kids_tiles[i].meta, 14, kt->sub_ink);
        }
    }
}

int g_home_rail = 0;

static void render_home_dispatch(const AppState *st) {
    if (st->elder_mode) elder_home_render(st);
    else if (g_home_rail) render_home_rail(st);
    else render_home(st);
}

static void handle_home_event(AppState *st, const TouchEvent *ev) {
    if (st->elder_mode) {
        elder_home_handle_event(st, ev);
        return;
    }
    if (ev->type != TOUCH_TAP) return;

    Rect tiles[6], r_weather, r_wifi, r_voice;
    get_kids_home_rects(tiles, &r_weather, &r_wifi, &r_voice);

    /* 天气胶囊点击直达天气 */
    if (rect_contains((Rect){r_weather.x, r_weather.y, 240, r_weather.h}, ev->x, ev->y)) {
        st->screen = SCREEN_WEATHER;
        st->need_redraw = 1;
        return;
    }
    /* 右上 Wi-Fi 点击直达网络设置 */
    if (rect_contains(r_wifi, ev->x, ev->y)) {
        st->screen = SCREEN_WIFI;
        wifi_app_on_enter(st);
        st->need_redraw = 1;
        return;
    }
    /* 「找小智」语音唤醒 */
    if (rect_contains(r_voice, ev->x, ev->y)) {
        fm_pause_if_playing();
        zen_pause_if_playing();
        voice_hud_trigger_wakeup(st->now_ms);
        st->need_redraw = 1;
        return;
    }
    /* 6 大主入口卡片 */
    for (int i = 0; i < KIDS_TILE_COUNT; i++) {
        if (rect_contains(tiles[i], ev->x, ev->y)) {
            st->screen = g_kids_tiles[i].screen;
            st->need_redraw = 1;
            return;
        }
    }
}

static int run_self_test(void) {
    /* Kernel RTC on Zhiban 1X stores Beijing local time; keep TZ=UTC0 to prevent musl +8h double offset */
    setenv("TZ", "UTC0", 1);
    tzset();
    printf("=== zhiban_ui 3.0 self-test ===\n");
    if (fb_init(1) != 0) {
        fprintf(stderr, "FAIL: fb_init\n");
        return 1;
    }
    ui_theme_init(0);
    gfx_build_wallpaper(0);
    int pw = 0, ph = 0, bpp = 0, stride = 0, yv = 0;
    fb_get_info(&pw, &ph, &bpp, &stride, &yv);
    printf("FB: phys=%dx%d bpp=%d stride=%d yres_virt=%d logical=%dx%d\n",
           pw, ph, bpp, stride, yv, gfx_width(), gfx_height());

    if (font_init(FONT_PATH) != 0) {
        fprintf(stderr, "FAIL: font_init(%s)\n", FONT_PATH);
        fb_shutdown();
        return 1;
    }
    printf("FONT: loaded %s (glyphs: 智=%d 伴=%d 电=%d A=%d)\n",
           FONT_PATH,
           font_glyph_index(0x667A),
           font_glyph_index(0x4F34),
           font_glyph_index(0x7535),
           font_glyph_index('A'));

    if (touch_init() != 0) {
        fprintf(stderr, "FAIL: touch_init\n");
        font_shutdown();
        fb_shutdown();
        return 1;
    }
    char dev[64];
    int x0, x1, y0, y1;
    touch_get_info(dev, sizeof(dev), &x0, &x1, &y0, &y1);
    printf("TOUCH: dev=%s X=[%d..%d] Y=[%d..%d]\n", dev, x0, x1, y0, y1);

    AppState st;
    memset(&st, 0, sizeof(st));
    app_load_config(&st);
    app_update_sys_status(&st);
    printf("SYS: battery=%d%% charging=%d brightness=%d theme=%d ip=%s\n",
           st.battery_pct, st.battery_charging, st.brightness, st.wallpaper_theme, st.ip_addr);
    time_t tnow = time(NULL);
    struct tm tmv;
    localtime_r(&tnow, &tmv);
    printf("TIME: %04d-%02d-%02d %02d:%02d:%02d\n",
           tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
           tmv.tm_hour, tmv.tm_min, tmv.tm_sec);

    assets_shutdown();
    touch_shutdown();
    font_shutdown();
    fb_shutdown();
    printf("SELF_TEST: PASS\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--test") == 0) {
        return run_self_test();
    }

    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    setenv("TZ", "UTC0", 1);
    tzset();

    srand((unsigned int)time(NULL));

    AppState st;
    memset(&st, 0, sizeof(st));
    app_load_config(&st);
    st.screen = SCREEN_HOME;
    /* 调试：--screen=N 或 --wash / --screen=wash 直接进入指定页面 */
    int cli_wash = 0;
    if (argc > 1) {
        if (strcmp(argv[1], "--wash") == 0 || strcmp(argv[1], "--screen=wash") == 0) {
            cli_wash = 1;
        } else if (strncmp(argv[1], "--screen=", 9) == 0) {
            int sid = atoi(argv[1] + 9);
            if (sid >= 0 && sid <= SCREEN_STUDY_REPORT) st.screen = (ScreenId)sid;
        }
    }
    st.running = 1;
    st.need_redraw = 1;

    pause_native_launcher();
    if (fb_init(st.rot) != 0) {
        fprintf(stderr, "Fatal: cannot open /dev/fb0\n");
        resume_native_launcher();
        return 1;
    }
    ui_theme_apply_kid(st.kid_theme);
    gfx_build_wallpaper(st.wallpaper_theme);
    if (font_init(FONT_PATH) != 0) {
        fprintf(stderr, "Warning: failed to load %s, using fallback font\n", FONT_PATH);
    }
    if (touch_init() != 0) {
        fprintf(stderr, "Warning: failed to open touch input\n");
    } else {
        touch_set_rotation(st.rot);
        const char *gr = getenv("ZB_GRAB");
        int want_grab = (gr && strcmp(gr, "1") == 0) ? 1 : 0;
        int grab_ok = want_grab ? (touch_set_grab(1) == 0) : 0;
        char dev[64];
        int x0, x1, y0, y1;
        touch_get_info(dev, sizeof(dev), &x0, &x1, &y0, &y1);
        fprintf(stderr, "Touch ready: %s X=[%d..%d] Y=[%d..%d] rot=%d grab=%d\n",
                dev, x0, x1, y0, y1, st.rot, grab_ok);
    }

    app_set_brightness(&st, st.brightness);
    app_update_sys_status(&st);
    app_sync_time_async();
    voice_hud_init();
    screensaver_init();

    clock_app_init();
    weather_init();
    fm_init();
    zen_init();
    ebook_init();
    files_init();
    translate_init();
    aihub_init();
    todo_init();
    smarthome_init();
    notify_init();
    sysmon_init();
    flashcard_init();
    english_study_init();
    classical_study_init();
    storybook_init();
    photos_init();
    video_init();
    motion_init();
    game_init();
    settings_init();
    wifi_app_init();
    pet_init();
    study_kids_init();
    game_island_init();
    wakeup_init();
    elder_med_init();
    elder_family_init();
    elder_news_init();
    elder_memoir_init();
    elder_brain_init();
    web_ctrl_init();
    lcd_wash_init();
    if (cli_wash) lcd_wash_start(&st, 20);
    elder_record_activity("开机就绪");

    uint64_t last_sys_ms = 0;
    uint64_t last_fb_guard_ms = 0;

    /* 主循环节奏：默认 12ms，可用 ZB_LOOP_MS 调慢，便于排查显示/负载相关问题 */
    int loop_ms = 12;
    {
        const char *lm = getenv("ZB_LOOP_MS");
        if (lm && lm[0]) {
            int v = atoi(lm);
            if (v >= 5 && v <= 500) loop_ms = v;
        }
    }

    /* 开机触摸防抖保护窗口：默认 1500ms（仅清空启动前瞬间残留事件），可通过 ZB_BOOT_GUARD_MS 覆盖 */
    uint64_t boot_guard_ms = 1500;
    {
        const char *bg = getenv("ZB_BOOT_GUARD_MS");
        if (bg && bg[0]) {
            long v = strtol(bg, NULL, 10);
            if (v >= 0 && v <= 60000) boot_guard_ms = (uint64_t)v;
        }
    }

    g_ui_start_ms = monotonic_ms();
    g_last_activity_ms = g_ui_start_ms;

    while (st.running && !g_sig_exit) {
        st.now_ms = monotonic_ms();

        TouchEvent evs[16];
        int nev = touch_poll(evs, 16);

        if (!g_standby && st.now_ms - g_ui_start_ms < boot_guard_ms) {
            nev = 0;
        }

        if (nev > 0) {
            g_last_activity_ms = st.now_ms;
            screensaver_notify_activity(st.now_ms);
        }

        if (!g_standby && st.is_sleeping) {
            web_ctrl_tick(&st);
            clock_alarm_bg_tick(&st);
            elder_med_bg_tick(&st);
            voice_hud_tick(st.now_ms);
            int wake = (clock_alarm_is_ringing() || elder_med_is_ringing() || voice_hud_is_active());
            for (int i = 0; i < nev && !wake; i++) {
                if (evs[i].type == TOUCH_DOWN || evs[i].type == TOUCH_TAP ||
                    evs[i].type == TOUCH_KEY_DOWN) {
                    wake = 1;
                }
            }
            if (wake) {
                app_wake_from_sleep(&st);
            } else {
                usleep(120000);
                continue;
            }
            nev = 0; /* 吞掉唤醒手势，避免息屏误触按钮 */
        }

        if (g_standby) {
            for (int i = 0; i < nev; i++) {
                if (evs[i].type == TOUCH_TAP && evs[i].x < 180 && evs[i].y < 140) {
                    g_tap_times[g_tap_count % 3] = st.now_ms;
                    g_tap_count++;
                    if (g_tap_count >= 3) {
                        uint64_t oldest = g_tap_times[(g_tap_count - 3) % 3];
                        if (st.now_ms - oldest <= 1500) {
                            leave_standby(&st);
                            break;
                        }
                    }
                } else if (evs[i].type == TOUCH_KEY_DOWN &&
                           (evs[i].key_code == HW_KEY_HOME || is_hw_back_key(evs[i].key_code))) {
                    if (g_hold_key_down != evs[i].key_code) {
                        g_hold_key_down = evs[i].key_code;
                        g_hold_key_start = st.now_ms;
                    }
                    g_key_tap_times[g_key_tap_count % 3] = st.now_ms;
                    g_key_tap_count++;
                    if (g_key_tap_count >= 3) {
                        uint64_t oldest = g_key_tap_times[(g_key_tap_count - 3) % 3];
                        if (st.now_ms - oldest <= 1500) {
                            leave_standby(&st);
                            break;
                        }
                    }
                } else if (evs[i].type == TOUCH_KEY_UP && evs[i].key_code == g_hold_key_down) {
                    g_hold_key_down = 0;
                }
            }
            if (g_standby && g_hold_key_down && (st.now_ms - g_hold_key_start >= 1000)) {
                leave_standby(&st);
            }
            usleep(30000);
            continue;
        }

        if (st.now_ms - last_sys_ms >= 3000) {
            last_sys_ms = st.now_ms;
            app_update_sys_status(&st);
            st.need_redraw = 1;
        }

        web_ctrl_tick(&st);
        notify_bg_tick(&st);
        sysmon_bg_tick(&st);
        weather_tick(&st);
        clock_alarm_bg_tick(&st);
        elder_med_bg_tick(&st);
        elder_family_bg_tick(&st);
        if (!lcd_wash_is_active() && st.sleep_timeout_min > 0 && !st.is_sleeping && !voice_hud_is_active() &&
            !clock_alarm_is_ringing() && !elder_med_is_ringing() && st.screen != SCREEN_VIDEO &&
            !storybook_is_playing()) {
            if (st.now_ms > g_last_activity_ms &&
                (st.now_ms - g_last_activity_ms) >= (uint64_t)st.sleep_timeout_min * 60000ULL) {
                if (screensaver_is_active()) screensaver_exit(&st);
                app_enter_sleep(&st);
                continue;
            }
        }
        static ScreenId prev_screen = SCREEN_HOME;
        if (st.screen != prev_screen) {
            if (prev_screen == SCREEN_EBOOK) ebook_tts_stop();
            if (prev_screen == SCREEN_ENGLISH_STUDY) english_study_stop_audio();
            if (prev_screen == SCREEN_CLASSICAL_STUDY) classical_study_stop_audio();
            if (prev_screen == SCREEN_STORYBOOK) storybook_stop_audio();
            if (prev_screen == SCREEN_VIDEO) video_pause_if_playing();
            prev_screen = st.screen;
        }

        if (g_vol_osd_until_ms > 0 && st.now_ms >= g_vol_osd_until_ms) {
            g_vol_osd_until_ms = 0;
            st.need_redraw = 1;
        }
        if (voice_hud_tick(st.now_ms)) {
            st.need_redraw = 1;
        }
        if (st.elder_mode) elder_family_voice_emergency_tick(&st);
        if (voice_hud_is_active() && screensaver_is_active()) {
            screensaver_exit(&st);
        }
        if (voice_hud_is_session_busy()) {
            fm_pause_if_playing();
            zen_pause_if_playing();
            video_pause_if_playing();
            english_study_stop_audio();
            classical_study_stop_audio();
            storybook_stop_audio();
        }

        /* 洗屏模式激活时，独占事件处理并屏蔽屏保 */
        if (lcd_wash_is_active()) {
            for (int i = 0; i < nev; i++) {
                lcd_wash_handle_event(&st, &evs[i]);
            }
            nev = 0;
        }

        /* 若屏保激活，任意触摸或按键立即唤醒；语音键放行唤醒小智，其余事件消费防误触 */
        if (screensaver_is_active() && nev > 0) {
            int wake_saver = 0;
            int keep_record_idx = -1;
            for (int i = 0; i < nev; i++) {
                if (evs[i].type == TOUCH_KEY_DOWN) {
                    wake_saver = 1;
                    if (evs[i].key_code == HW_KEY_RECORD) keep_record_idx = i;
                } else if (evs[i].type == TOUCH_DOWN || evs[i].type == TOUCH_TAP ||
                           evs[i].type == TOUCH_SWIPE_LEFT || evs[i].type == TOUCH_SWIPE_RIGHT ||
                           evs[i].type == TOUCH_SWIPE_UP || evs[i].type == TOUCH_SWIPE_DOWN) {
                    wake_saver = 1;
                }
            }
            if (wake_saver) {
                screensaver_exit(&st);
                if (keep_record_idx >= 0) {
                    TouchEvent rec = evs[keep_record_idx];
                    evs[0] = rec;
                    nev = 1;
                } else {
                    nev = 0;
                }
            }
        }

        for (int i = 0; i < nev && !g_standby; i++) {
            if (evs[i].type == TOUCH_DOWN || evs[i].type == TOUCH_UP) {
                st.need_redraw = 1;
            }
            if (evs[i].type == TOUCH_TAP) {
                elder_record_activity("触屏交互");
            }

            if (evs[i].type == TOUCH_KEY_DOWN) {
                if (elder_med_is_ringing()) {
                    elder_med_handle_overlay(&st, -1, -1);
                    st.need_redraw = 1;
                    continue;
                }
                if (clock_alarm_is_ringing()) {
                    clock_alarm_handle_overlay(&st, -1, -1);
                    st.need_redraw = 1;
                    continue;
                }
                if (evs[i].key_code == HW_KEY_RECORD) {
                    /* 默认 grab=0，OS IPC 0x39 直接驱动 sair 唤醒/打断，避免重复发两次 wakeup */
                    fm_pause_if_playing();
                    zen_pause_if_playing();
                    voice_hud_on_hw_button(st.now_ms);
                    st.need_redraw = 1;
                    continue;
                } else if (evs[i].key_code == HW_KEY_VOLUP || evs[i].key_code == HW_KEY_VOLDN) {
                    int vol = settings_get_vol();
                    int delta = (evs[i].key_code == HW_KEY_VOLUP) ? 4 : -4;
                    vol += delta;
                    if (vol < 0) vol = 0;
                    if (vol > 40) vol = 40;
                    settings_set_vol(vol);
                    g_vol_osd_val = settings_get_vol();
                    g_vol_osd_until_ms = st.now_ms + 1800;
                    st.need_redraw = 1;
                    continue;
                } else if (evs[i].key_code == HW_KEY_HOME || is_hw_back_key(evs[i].key_code)) {
                    if (voice_hud_is_active()) {
                        voice_hud_trigger_abort();
                    } else if (is_hw_back_key(evs[i].key_code) && zen_fullscreen_active()) {
                        /* In ambient mode Back restores the controls, it does not leave the player */
                        zen_exit_fullscreen();
                        st.need_redraw = 1;
                        continue;
                    } else {
                        app_handle_back_to_home(&st);
                    }
                    st.need_redraw = 1;
                    continue;
                }
            }

            if (voice_hud_is_active() && evs[i].type == TOUCH_TAP) {
                if (voice_hud_handle_tap(evs[i].x, evs[i].y)) {
                    st.need_redraw = 1;
                    continue;
                }
            }

            if (elder_med_is_ringing() && evs[i].type == TOUCH_TAP) {
                elder_med_handle_overlay(&st, evs[i].x, evs[i].y);
                st.need_redraw = 1;
                continue;
            }

            if (clock_alarm_is_ringing() && evs[i].type == TOUCH_TAP) {
                clock_alarm_handle_overlay(&st, evs[i].x, evs[i].y);
                st.need_redraw = 1;
                continue;
            }

            if (pet_float_handle_touch(&st, &evs[i])) {
                continue;
            }

            switch (st.screen) {
                case SCREEN_HOME:        handle_home_event(&st, &evs[i]); break;
                case SCREEN_CLOCK:       clock_app_handle_event(&st, &evs[i]); break;
                case SCREEN_WEATHER:     weather_handle_event(&st, &evs[i]); break;
                case SCREEN_FM:          fm_handle_event(&st, &evs[i]); break;
                case SCREEN_AUDIO_ZEN:   zen_handle_event(&st, &evs[i]); break;
                case SCREEN_EBOOK:       ebook_handle_event(&st, &evs[i]); break;
                case SCREEN_FILES:       files_handle_event(&st, &evs[i]); break;
                case SCREEN_TRANSLATE:   translate_handle_event(&st, &evs[i]); break;
                case SCREEN_AI_HUB:      aihub_handle_event(&st, &evs[i]); break;
                case SCREEN_TODO_CAL:    todo_handle_event(&st, &evs[i]); break;
                case SCREEN_SMARTHOME:   smarthome_handle_event(&st, &evs[i]); break;
                case SCREEN_NOTIFY:      notify_handle_event(&st, &evs[i]); break;
                case SCREEN_SYSMON:      sysmon_handle_event(&st, &evs[i]); break;
                case SCREEN_FLASHCARD:       flashcard_handle_event(&st, &evs[i]); break;
                case SCREEN_ENGLISH_STUDY:   english_study_handle_event(&st, &evs[i]); break;
                case SCREEN_CLASSICAL_STUDY: classical_study_handle_event(&st, &evs[i]); break;
                case SCREEN_STORYBOOK:       storybook_handle_event(&st, &evs[i]); break;
                case SCREEN_PHOTOS:      photos_handle_event(&st, &evs[i]); break;
                case SCREEN_VIDEO:       video_handle_event(&st, &evs[i]); break;
                case SCREEN_MOTION_GAME: motion_handle_event(&st, &evs[i]); break;
                case SCREEN_GAME:        game_handle_event(&st, &evs[i]); break;
                case SCREEN_SETTINGS:    settings_handle_event(&st, &evs[i]); break;
                case SCREEN_WIFI:        wifi_app_handle_event(&st, &evs[i]); break;
                case SCREEN_PET:         pet_handle_event(&st, &evs[i]); break;
                case SCREEN_HUB_LEARN:
                case SCREEN_HUB_AUDIO:
                case SCREEN_HUB_TOOL:    hub_handle_event(&st, &evs[i]); break;
                case SCREEN_GAME_ISLAND: game_island_handle_event(&st, &evs[i]); break;
                case SCREEN_WAKEUP:      wakeup_handle_event(&st, &evs[i]); break;
                case SCREEN_STUDY_HANZI:
                case SCREEN_STUDY_MATH:
                case SCREEN_STUDY_POEM:
                case SCREEN_STUDY_REPORT: study_kids_handle_event(&st, &evs[i]); break;
                case SCREEN_ELDER_MED:    elder_med_handle_event(&st, &evs[i]); break;
                case SCREEN_ELDER_FAMILY: elder_family_handle_event(&st, &evs[i]); break;
                case SCREEN_ELDER_NEWS:   elder_news_handle_event(&st, &evs[i]); break;
                case SCREEN_ELDER_MEMOIR: elder_memoir_handle_event(&st, &evs[i]); break;
                case SCREEN_ELDER_BRAIN:  elder_brain_handle_event(&st, &evs[i]); break;
            }
        }

        if (g_standby) continue;

        switch (st.screen) {
            case SCREEN_CLOCK:       clock_app_tick(&st); break;
            case SCREEN_EBOOK:       ebook_tick(&st); break;
            case SCREEN_FM:          fm_tick(&st); break;
            case SCREEN_AUDIO_ZEN:   zen_tick(&st); break;
            case SCREEN_TRANSLATE:   translate_tick(&st); break;
            case SCREEN_PHOTOS:      photos_tick(&st); break;
            case SCREEN_VIDEO:       video_tick(&st); break;
            case SCREEN_SYSMON:          sysmon_tick(&st); break;
            case SCREEN_ENGLISH_STUDY:   english_study_tick(&st); break;
            case SCREEN_CLASSICAL_STUDY: classical_study_tick(&st); break;
            case SCREEN_STORYBOOK:       storybook_tick(&st); break;
            case SCREEN_MOTION_GAME: motion_tick(&st); break;
            case SCREEN_GAME:        game_tick(&st); break;
            case SCREEN_WIFI:        wifi_app_tick(&st); break;
            case SCREEN_PET:         pet_tick(&st); break;
            case SCREEN_GAME_ISLAND: game_island_tick(&st); break;
            case SCREEN_ELDER_MED:    elder_med_tick(&st); break;
            case SCREEN_ELDER_FAMILY: elder_family_tick(&st); break;
            case SCREEN_ELDER_NEWS:   elder_news_tick(&st); break;
            case SCREEN_ELDER_MEMOIR: elder_memoir_tick(&st); break;
            default: break;
        }

        if (lcd_wash_is_active()) {
            if (lcd_wash_tick(&st)) {
                st.need_redraw = 1;
            }
        } else if (screensaver_tick(&st)) {
            st.need_redraw = 1;
        }

        if (!st.need_redraw && (st.now_ms - last_fb_guard_ms >= 200)) {
            last_fb_guard_ms = st.now_ms;
            if (fb_was_overwritten()) {
                fb_reassert();
            }
        }

        if (st.need_redraw) {
            if (lcd_wash_is_active() && !st.is_sleeping) {
                lcd_wash_render(&st);
                fb_present();
                st.need_redraw = 0;
                usleep(20000);
                continue;
            }
            if (screensaver_is_active() && !st.is_sleeping) {
                screensaver_render(&st);
                clock_alarm_render_overlay(&st);
                elder_med_render_overlay(&st);
                fb_present();
                st.need_redraw = 0;
                usleep((useconds_t)loop_ms * 1000);
                continue;
            }
            switch (st.screen) {
                case SCREEN_HOME:        render_home_dispatch(&st); break;
                case SCREEN_CLOCK:       clock_app_render(&st); break;
                case SCREEN_WEATHER:     weather_render(&st); break;
                case SCREEN_FM:          fm_render(&st); break;
                case SCREEN_AUDIO_ZEN:   zen_render(&st); break;
                case SCREEN_EBOOK:       ebook_render(&st); break;
                case SCREEN_FILES:       files_render(&st); break;
                case SCREEN_TRANSLATE:   translate_render(&st); break;
                case SCREEN_AI_HUB:      aihub_render(&st); break;
                case SCREEN_TODO_CAL:    todo_render(&st); break;
                case SCREEN_SMARTHOME:   smarthome_render(&st); break;
                case SCREEN_NOTIFY:      notify_render(&st); break;
                case SCREEN_SYSMON:      sysmon_render(&st); break;
                case SCREEN_FLASHCARD:       flashcard_render(&st); break;
                case SCREEN_ENGLISH_STUDY:   english_study_render(&st); break;
                case SCREEN_CLASSICAL_STUDY: classical_study_render(&st); break;
                case SCREEN_STORYBOOK:       storybook_render(&st); break;
                case SCREEN_PHOTOS:      photos_render(&st); break;
                case SCREEN_VIDEO:       video_render(&st); break;
                case SCREEN_MOTION_GAME: motion_render(&st); break;
                case SCREEN_GAME:        game_render(&st); break;
                case SCREEN_SETTINGS:    settings_render(&st); break;
                case SCREEN_WIFI:        wifi_app_render(&st); break;
                case SCREEN_PET:         pet_render(&st); break;
                case SCREEN_HUB_LEARN:
                case SCREEN_HUB_AUDIO:
                case SCREEN_HUB_TOOL:    hub_render(&st); break;
                case SCREEN_GAME_ISLAND: game_island_render(&st); break;
                case SCREEN_WAKEUP:      wakeup_render(&st); break;
                case SCREEN_STUDY_HANZI:
                case SCREEN_STUDY_MATH:
                case SCREEN_STUDY_POEM:
                case SCREEN_STUDY_REPORT: study_kids_render(&st); break;
                case SCREEN_ELDER_MED:    elder_med_render(&st); break;
                case SCREEN_ELDER_FAMILY: elder_family_render(&st); break;
                case SCREEN_ELDER_NEWS:   elder_news_render(&st); break;
                case SCREEN_ELDER_MEMOIR: elder_memoir_render(&st); break;
                case SCREEN_ELDER_BRAIN:  elder_brain_render(&st); break;
            }
            pet_float_draw(&st);
            if (voice_hud_is_active()) {
                voice_hud_render(st.now_ms);
            }
            clock_alarm_render_overlay(&st);
            elder_med_render_overlay(&st);
            if (g_vol_osd_until_ms > 0) {
                if (st.now_ms < g_vol_osd_until_ms) {
                    int w = gfx_width();
                    int bw = 280, bh = 58;
                    int bx = (w - bw) / 2, by = TOPBAR_H + 14;
                    gfx_fill_round_rect_alpha(bx, by, bw, bh, 14, COL_CARD, 232);
                    gfx_stroke_round_rect(bx, by, bw, bh, 14, 1, COL_CYAN);
                    char vbuf[32];
                    int pct = (g_vol_osd_val * 100 + 20) / 40;
                    snprintf(vbuf, sizeof(vbuf), "音量 %d%%", pct);
                    gfx_draw_text_centered((Rect){bx, by + 6, bw, 28}, vbuf, 20, COL_TEXT);
                    int bar_x = bx + 20, bar_y = by + 38, bar_w = bw - 40, bar_h = 8;
                    gfx_fill_round_rect(bar_x, bar_y, bar_w, bar_h, 4, COL_BAR);
                    int fill_w = (bar_w * g_vol_osd_val) / 40;
                    if (fill_w > 0) {
                        gfx_fill_round_rect(bar_x, bar_y, fill_w, bar_h, 4, COL_CYAN);
                    }
                } else {
                    g_vol_osd_until_ms = 0;
                }
            }
            int down = 0, tx = 0, ty = 0;
            touch_get_state(&down, &tx, &ty);
            if (down) {
                gfx_stroke_circle(tx, ty, 12, 2, COL_CYAN);
            }
            fb_present();
            st.need_redraw = 0;
        }

        usleep((useconds_t)loop_ms * 1000);
    }

    web_ctrl_shutdown();
    elder_brain_shutdown();
    elder_memoir_shutdown();
    elder_news_shutdown();
    elder_family_shutdown();
    elder_med_shutdown();
    settings_shutdown();
    game_shutdown();
    motion_shutdown();
    video_shutdown();
    photos_shutdown();
    storybook_shutdown();
    classical_study_shutdown();
    english_study_shutdown();
    flashcard_shutdown();
    sysmon_shutdown();
    notify_shutdown();
    smarthome_shutdown();
    todo_shutdown();
    aihub_shutdown();
    translate_shutdown();
    files_shutdown();
    ebook_shutdown();
    zen_shutdown();
    fm_shutdown();
    weather_shutdown();
    clock_app_shutdown();

    assets_shutdown();
    touch_shutdown();
    font_shutdown();
    fb_shutdown();
    resume_native_launcher();
    return 0;
}

#ifdef ZB_PREVIEW
/* 桌面预览入口：切页与主题后重绘 */
void zb_preview_home(AppState *st, int page, int theme) {
    st->wallpaper_theme = theme;
    st->home_page = page;
    ui_theme_apply_kid(st->kid_theme);
    gfx_build_wallpaper(theme);
    if (getenv("ZB_HOME_RAIL")) g_home_rail = 1;
    render_home_dispatch(st);
}
#endif
