#include "screensaver.h"
#include "voice_hud.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define BL_BRIGHTNESS_PATH "/sys/class/backlight/owl_backlight/brightness"
#define BL_POWER_PATH      "/sys/class/backlight/owl_backlight/bl_power"

#define COL_BLACK     rgb565(0, 0, 0)
#define COL_EYE_NEON  rgb565(56, 232, 255)   /* #38E8FF */
#define COL_EYE_GLOW  rgb565(18, 92, 112)    /* 柔和外晕 */
#define COL_EYE_SPEC  rgb565(240, 252, 255)  /* 白色灵动高光 */
#define COL_BLUSH     rgb565(255, 122, 158)  /* #FF7A9E 腮红 */
#define COL_PERIOD    rgb565(92, 225, 255)   /* #5CE1FF 时段词徽章 */
#define COL_PERIOD_BG rgb565(10, 34, 44)     /* 暗青底 */
#define COL_TIME_BIG  rgb565(230, 250, 255)  /* #E6FAFF 超大号时间 */
#define COL_DATE_SUB  rgb565(137, 178, 198)  /* #89B2C6 日期星期 */
#define COL_W_BG      rgb565(12, 28, 36)     /* 天气胶囊暗底 */
#define COL_W_BORDER  rgb565(36, 86, 106)    /* 天气胶囊细边 */
#define COL_W_TEXT    rgb565(255, 212, 121)  /* #FFD479 暖琥珀高亮 */
#define COL_W_WAIT    rgb565(88, 118, 132)   /* 等待天气弱提示 */
#define COL_HINT_DIM  rgb565(48, 66, 78)     /* #30424E 极弱提示 */

typedef enum {
    MOOD_IDLE = 0,
    MOOD_HAPPY,   /* 弯弯笑眼 ^ ^ + 腮红 */
    MOOD_SLEEPY   /* 微眯打盹 */
} EyeMood;

static int g_active = 0;
static int g_saved_brightness = 500;
static uint64_t g_saver_timeout_ms = 45000ULL;
static int g_saver_env_override = 0;
static uint64_t g_last_activity_ms = 0;
static uint64_t g_last_frame_ms = 0;

/* 动画状态 */
static float g_dx = 0.0f, g_dy = 0.0f;
static float g_target_dx = 0.0f, g_target_dy = 0.0f;
static float g_scale_l = 1.0f, g_scale_r = 1.0f;
static float g_target_sl = 1.0f, g_target_sr = 1.0f;

static EyeMood g_mood = MOOD_IDLE;
static uint64_t g_mood_until_ms = 0;
static uint64_t g_next_mood_ms = 0;
static uint64_t g_next_look_ms = 0;

static int g_blinking = 0;
static int g_blink_double = 0;
static uint64_t g_blink_start_ms = 0;
static uint64_t g_next_blink_ms = 0;

static void write_bl(const char *path, int val) {
#ifndef ZB_PREVIEW
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%d\n", val);
    fclose(f);
#else
    (void)path;
    (void)val;
#endif
}

static uint64_t rand_range_ms(uint64_t lo, uint64_t hi) {
    if (hi <= lo) return lo;
    return lo + ((uint64_t)rand() % (hi - lo + 1));
}

void screensaver_init(void) {
    g_active = 0;
    g_saver_timeout_ms = 45000ULL;
    g_saver_env_override = 0;
    const char *env = getenv("ZB_SAVER_SEC");
    if (env && env[0]) {
        long sec = strtol(env, NULL, 10);
        if (sec == 0) { g_saver_timeout_ms = 0; g_saver_env_override = 1; }
        else if (sec >= 5 && sec <= 3600) { g_saver_timeout_ms = (uint64_t)sec * 1000ULL; g_saver_env_override = 1; }
    }
    g_last_activity_ms = 0;
    g_last_frame_ms = 0;
    g_mood = MOOD_IDLE;
    g_blinking = 0;
}

void screensaver_notify_activity(uint64_t now_ms) {
    g_last_activity_ms = now_ms;
}

int screensaver_is_active(void) {
    return g_active;
}

void screensaver_enter(AppState *st) {
    if (!st || g_active) return;
    g_active = 1;
    g_saved_brightness = st->brightness;
    int dim = st->brightness / 3;
    if (dim < 35) dim = 35;
    if (dim > st->brightness) dim = st->brightness;
    write_bl(BL_POWER_PATH, 0);
    write_bl(BL_BRIGHTNESS_PATH, dim);
    fprintf(stderr, "Screensaver: entered (saved_bl=%d, dim=%d)\n", g_saved_brightness, dim);

    g_dx = g_dy = g_target_dx = g_target_dy = 0.0f;
    g_scale_l = g_scale_r = g_target_sl = g_target_sr = 1.0f;
    g_mood = MOOD_IDLE;
    g_blinking = 0;
    g_blink_double = 0;
    g_last_frame_ms = 0;
    g_next_blink_ms = st->now_ms + rand_range_ms(1800, 3200);
    g_next_look_ms  = st->now_ms + rand_range_ms(2200, 4200);
    g_next_mood_ms  = st->now_ms + rand_range_ms(9500, 14000);
    weather_refresh_if_needed();
    st->need_redraw = 1;
}

void screensaver_exit(AppState *st) {
    if (!st || !g_active) return;
    g_active = 0;
    g_last_activity_ms = st->now_ms;
    if (!st->is_sleeping) {
        int restore_bl = st->brightness;
        if (restore_bl < 50) restore_bl = 50;
        if (restore_bl > 900) restore_bl = 900;
        write_bl(BL_POWER_PATH, 0);
        write_bl(BL_BRIGHTNESS_PATH, restore_bl);
        fprintf(stderr, "Screensaver: exited (restored_bl=%d)\n", restore_bl);
    }
    st->need_redraw = 1;
}

static void pick_new_look(void) {
    int r = rand() % 6;
    if (r == 0) {
        /* 居中 */
        g_target_dx = 0.0f;
        g_target_dy = 0.0f;
        g_target_sl = 1.0f;
        g_target_sr = 1.0f;
    } else if (r == 1) {
        /* 向左张望 + 好奇微大小眼 */
        g_target_dx = -44.0f - (float)(rand() % 14);
        g_target_dy = (float)((rand() % 16) - 8);
        g_target_sl = 1.06f;
        g_target_sr = 0.94f;
    } else if (r == 2) {
        /* 向右张望 + 好奇微大小眼 */
        g_target_dx = 44.0f + (float)(rand() % 14);
        g_target_dy = (float)((rand() % 16) - 8);
        g_target_sl = 0.94f;
        g_target_sr = 1.06f;
    } else if (r == 3) {
        /* 微上方偷瞄 */
        g_target_dx = (float)((rand() % 28) - 14);
        g_target_dy = -24.0f;
        g_target_sl = 1.03f;
        g_target_sr = 1.03f;
    } else if (r == 4) {
        /* 略低头左看 */
        g_target_dx = -28.0f;
        g_target_dy = 14.0f;
        g_target_sl = 1.0f;
        g_target_sr = 0.96f;
    } else {
        /* 略低头右看 */
        g_target_dx = 28.0f;
        g_target_dy = 14.0f;
        g_target_sl = 0.96f;
        g_target_sr = 1.0f;
    }
}

int screensaver_tick(AppState *st) {
    if (!st) return 0;
    if (g_last_activity_ms == 0) {
        g_last_activity_ms = st->now_ms;
    }

    if (!g_active) {
        uint64_t timeout_ms = g_saver_env_override ? g_saver_timeout_ms :
                              ((st->saver_timeout_sec > 0) ? (uint64_t)st->saver_timeout_sec * 1000ULL : 0);
        if (timeout_ms > 0 &&
            !st->is_sleeping &&
            !voice_hud_is_session_busy() &&
            !clock_alarm_is_ringing() &&
            st->screen != SCREEN_VIDEO &&
            !zen_fullscreen_active()) {
            if (st->now_ms > g_last_activity_ms &&
                (st->now_ms - g_last_activity_ms) >= timeout_ms) {
                screensaver_enter(st);
                return 1;
            }
        }
        return 0;
    }

    /* 约 20fps（50ms/帧） */
    if (g_last_frame_ms > 0 && st->now_ms - g_last_frame_ms < 50) {
        return 0;
    }
    g_last_frame_ms = st->now_ms;

    /* 表情状态机 */
    if (g_mood != MOOD_IDLE && st->now_ms >= g_mood_until_ms) {
        g_mood = MOOD_IDLE;
        g_next_mood_ms = st->now_ms + rand_range_ms(10000, 15000);
        g_next_blink_ms = st->now_ms + rand_range_ms(1500, 3000);
    } else if (g_mood == MOOD_IDLE && !g_blinking && st->now_ms >= g_next_mood_ms) {
        if ((rand() % 4) == 0) {
            g_mood = MOOD_SLEEPY;
            g_mood_until_ms = st->now_ms + 2000ULL;
            g_target_dx = 0.0f;
            g_target_dy = 6.0f;
            g_target_sl = 1.0f;
            g_target_sr = 1.0f;
        } else {
            g_mood = MOOD_HAPPY;
            g_mood_until_ms = st->now_ms + 1800ULL;
            g_target_dx = 0.0f;
            g_target_dy = -6.0f;
            g_target_sl = 1.04f;
            g_target_sr = 1.04f;
        }
    }

    /* 随机左右张望 */
    if (g_mood == MOOD_IDLE && st->now_ms >= g_next_look_ms) {
        pick_new_look();
        g_next_look_ms = st->now_ms + rand_range_ms(3000, 5500);
    }

    /* 眨眼触发 */
    if (g_mood == MOOD_IDLE && !g_blinking && st->now_ms >= g_next_blink_ms) {
        g_blinking = 1;
        g_blink_double = ((rand() % 3) == 0) ? 1 : 0; /* 1/3 概率俏皮连眨两下 */
        g_blink_start_ms = st->now_ms;
    }

    if (g_blinking) {
        uint64_t elapsed = st->now_ms - g_blink_start_ms;
        uint64_t dur = g_blink_double ? 520ULL : 230ULL;
        if (elapsed >= dur) {
            g_blinking = 0;
            g_next_blink_ms = st->now_ms + rand_range_ms(2200, 4500);
        }
    }

    /* 平滑插值眼神偏移与好奇大小眼 */
    g_dx += (g_target_dx - g_dx) * 0.18f;
    g_dy += (g_target_dy - g_dy) * 0.18f;
    g_scale_l += (g_target_sl - g_scale_l) * 0.16f;
    g_scale_r += (g_target_sr - g_scale_r) * 0.16f;
    return 1;
}

static float compute_blink_open(uint64_t now_ms) {
    if (!g_blinking) return 1.0f;
    uint64_t el = now_ms - g_blink_start_ms;
    /* 第一次眨眼 0..220ms，若连眨第二次 300..520ms */
    if (el > 220 && el < 300) return 1.0f;
    uint64_t local = (el >= 300) ? (el - 300) : el;
    if (local >= 220) return 1.0f;
    float p = (float)local / 220.0f;
    float s = sinf(p * 3.1415926f);
    float open = 1.0f - 0.92f * s;
    return (open < 0.08f) ? 0.08f : open;
}

static void draw_blush_oval(int cx, int cy, int rx, int ry, uint16_t col) {
    for (int y = -ry; y <= ry; y++) {
        float ny = (float)y / (float)ry;
        float rem = 1.0f - ny * ny;
        if (rem <= 0.0f) continue;
        int hw = (int)(rx * sqrtf(rem));
        gfx_fill_rect(cx - hw, cy + y, hw * 2, 1, col);
    }
}

static void draw_one_eye(int cx, int cy, int base_w, int base_h,
                         float scale, float open_ratio, EyeMood mood,
                         int is_girl, int is_right) {
    uint16_t eye_col  = is_girl ? rgb565(255, 124, 200) : COL_EYE_NEON;  /* 女宝粉紫霓虹 / 男宝青蓝霓虹 */
    uint16_t glow_col = is_girl ? rgb565(106, 34, 72)   : COL_EYE_GLOW;
    uint16_t lash_col = rgb565(255, 174, 224);

    int ew = (int)((float)base_w * scale);
    int eh = (int)((float)base_h * scale * open_ratio);
    if (eh < 14) eh = 14;
    int rad = (eh < 108) ? (eh / 2) : 54;
    if (rad > ew / 2) rad = ew / 2;

    int x = cx - ew / 2;
    int y = cy - eh / 2;

    if (mood == MOOD_HAPPY) {
        int hh = (int)((float)base_h * scale * 0.72f);
        int hrad = 56;
        if (hrad > hh / 2) hrad = hh / 2;
        if (hrad > ew / 2) hrad = ew / 2;
        gfx_fill_round_rect(x - 3, cy - hh / 2 - 3, ew + 6, hh + 6, hrad + 3, glow_col);
        gfx_fill_round_rect(x, cy - hh / 2, ew, hh, hrad, eye_col);
        gfx_fill_circle(cx, cy + (int)(hh * 0.62f), (int)(ew * 0.60f), COL_BLACK);
    } else if (mood == MOOD_SLEEPY) {
        int sh = (int)((float)base_h * 0.44f);
        int srad = sh / 2;
        gfx_fill_round_rect(x - 2, cy - sh / 2 - 2, ew + 4, sh + 4, srad + 2, glow_col);
        gfx_fill_round_rect(x, cy - sh / 2, ew, sh, srad, eye_col);
        gfx_fill_rect(x - 2, cy - sh / 2 - 4, ew + 4, sh / 3, COL_BLACK);
    } else {
        gfx_fill_round_rect(x - 3, y - 3, ew + 6, eh + 6, rad + 3, glow_col);
        gfx_fill_round_rect(x, y, ew, eh, rad, eye_col);
        if (open_ratio > 0.55f) {
            int hx = cx - ew / 5 + (int)(g_dx * 0.08f);
            int hy = cy - eh / 5 + (int)(g_dy * 0.08f);
            gfx_fill_circle(hx, hy, 14, COL_EYE_SPEC);
            gfx_fill_circle(hx + 24, hy + 20, 6, COL_EYE_SPEC);
        }
    }

    /* 女宝专属：双眼外上角 3 根俏皮微翘小睫毛 */
    if (is_girl && open_ratio > 0.45f) {
        int dir = is_right ? 1 : -1;
        int ex = cx + dir * (ew / 2 - 14);
        int ey = (mood == MOOD_HAPPY) ? (cy - (int)(base_h * scale * 0.30f)) : (y + 18);
        gfx_draw_line(ex, ey, ex + dir * 20, ey - 20, 5, lash_col);
        gfx_draw_line(ex + dir * 8, ey + 14, ex + dir * 28, ey + 2, 5, lash_col);
        gfx_draw_line(ex + dir * 12, ey + 30, ex + dir * 30, ey + 26, 4, lash_col);
    }
}

static void draw_tiny_sun_cloud(int cx, int cy, uint16_t sun_col, uint16_t cloud_col) {
    /* 精致小太阳 + 云朵点缀 */
    gfx_fill_circle(cx - 4, cy - 3, 5, sun_col);
    gfx_fill_round_rect(cx - 6, cy, 16, 8, 4, cloud_col);
    gfx_fill_circle(cx - 1, cy, 5, cloud_col);
    gfx_fill_circle(cx + 5, cy + 1, 4, cloud_col);
}

void screensaver_render(AppState *st) {
    int w = gfx_width();
    int is_girl = (st && st->kid_theme) ? 1 : 0;
    uint16_t period_fg = is_girl ? rgb565(255, 154, 213) : COL_PERIOD;
    uint16_t period_bg = is_girl ? rgb565(46, 16, 36)    : COL_PERIOD_BG;
    uint16_t time_fg   = is_girl ? rgb565(255, 240, 248) : COL_TIME_BIG;
    uint16_t date_fg   = is_girl ? rgb565(216, 164, 194) : COL_DATE_SUB;
    uint16_t w_bg      = is_girl ? rgb565(38, 16, 30)    : COL_W_BG;
    uint16_t w_border  = is_girl ? rgb565(120, 48, 90)   : COL_W_BORDER;
    uint16_t w_text    = is_girl ? rgb565(255, 210, 235) : COL_W_TEXT;

    gfx_clear(COL_BLACK);

    /* 上半区（Y ≈ 18..220）：萌系大眼睛，男宝青蓝 / 女宝粉紫带俏皮睫毛 */
    int base_w = 136;
    int base_h = 138;
    int gap_half = 118;
    int cy = 120 + (int)(g_dy * 0.60f);
    if (cy < 92) cy = 92;
    if (cy > 144) cy = 144;
    int lcx = w / 2 - gap_half + (int)g_dx;
    int rcx = w / 2 + gap_half + (int)g_dx;

    float open_r = compute_blink_open(st ? st->now_ms : 0);

    draw_one_eye(lcx, cy, base_w, base_h, g_scale_l, open_r, g_mood, is_girl, 0);
    draw_one_eye(rcx, cy, base_w, base_h, g_scale_r, open_r, g_mood, is_girl, 1);

    if (g_mood == MOOD_HAPPY || is_girl) {
        if (g_mood == MOOD_HAPPY) {
            draw_blush_oval(lcx - 36, cy + 44, 22, 10, COL_BLUSH);
            draw_blush_oval(rcx + 36, cy + 44, 22, 10, COL_BLUSH);
        }
    }

    /* 下半区三行清晰排布 */
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    const char *period = app_time_period_zh(tmv.tm_hour);
    int hh = tmv.tm_hour;
    if (st && st->time_12h) {
        hh = hh % 12;
        if (hh == 0) hh = 12;
    }

    char tbuf[32];
    snprintf(tbuf, sizeof(tbuf), "%02d:%02d:%02d", hh, tmv.tm_min, tmv.tm_sec);

    int badge_w = gfx_measure_text(period, 22) + 28;
    int badge_h = 38;
    int time_px = 62;
    int time_w = gfx_measure_text(tbuf, time_px);
    int gap = 18;
    int total_w = badge_w + gap + time_w;
    int row_x = (w - total_w) / 2;
    if (row_x < 16) row_x = 16;
    int time_y = 242;

    Rect badge_r = {row_x, time_y + 13, badge_w, badge_h};
    gfx_fill_round_rect(badge_r.x, badge_r.y, badge_r.w, badge_r.h, badge_r.h / 2, period_bg);
    gfx_stroke_round_rect(badge_r.x, badge_r.y, badge_r.w, badge_r.h, badge_r.h / 2, 1, period_fg);
    gfx_draw_text_centered(badge_r, period, 22, period_fg);

    gfx_draw_text_bold(row_x + badge_w + gap, time_y, tbuf, time_px, time_fg);

    static const char *wdays[7] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
    char dbuf[64];
    snprintf(dbuf, sizeof(dbuf), "%d年%d月%d日  %s",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, wdays[tmv.tm_wday % 7]);
    gfx_draw_text_centered((Rect){0, 330, w, 34}, dbuf, 25, date_fg);

    char wbuf[64];
    weather_get_brief(wbuf, sizeof(wbuf));
    int wy = 382, wh = 42;
    if (wbuf[0]) {
        int tw = gfx_measure_text(wbuf, 22);
        int pill_w = tw + 68;
        if (pill_w > w - 40) pill_w = w - 40;
        Rect wr = {(w - pill_w) / 2, wy, pill_w, wh};
        gfx_fill_round_rect(wr.x, wr.y, wr.w, wr.h, wr.h / 2, w_bg);
        gfx_stroke_round_rect(wr.x, wr.y, wr.w, wr.h, wr.h / 2, 1, w_border);
        draw_tiny_sun_cloud(wr.x + 28, wr.y + wh / 2 + 1, w_text, COL_EYE_SPEC);
        gfx_draw_text(wr.x + 48, wr.y + 9, wbuf, 22, w_text);
    } else {
        const char *wait_s = "正在获取实时天气...";
        int tw = gfx_measure_text(wait_s, 18);
        int pill_w = tw + 44;
        Rect wr = {(w - pill_w) / 2, wy, pill_w, wh};
        gfx_fill_round_rect(wr.x, wr.y, wr.w, wr.h, wr.h / 2, w_bg);
        gfx_stroke_round_rect(wr.x, wr.y, wr.w, wr.h, wr.h / 2, 1, COL_HINT_DIM);
        gfx_draw_text_centered(wr, wait_s, 18, COL_W_WAIT);
    }

    {
        extern const char *wakeup_current_label(void);
        char wake_hint[96];
        snprintf(wake_hint, sizeof(wake_hint), "轻触屏幕或喊「%s」唤醒", wakeup_current_label());
        gfx_draw_text_centered((Rect){0, 444, w, 24}, wake_hint, 13, COL_HINT_DIM);
    }
}
