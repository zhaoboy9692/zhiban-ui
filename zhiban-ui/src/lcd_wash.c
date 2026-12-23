#include "lcd_wash.h"

#include <stdio.h>
#include <stdlib.h>

#define BL_BRIGHTNESS_PATH "/sys/class/backlight/owl_backlight/brightness"
#define BL_POWER_PATH      "/sys/class/backlight/owl_backlight/bl_power"
#define WASH_BRIGHTNESS    650

static int g_active = 0;
static int g_saved_brightness = 500;
static uint64_t g_start_ms = 0;
static uint64_t g_end_ms = 0;
static uint64_t g_last_frame_ms = 0;
static uint64_t g_hud_until_ms = 0;
static uint32_t g_rng = 0x12345678U;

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

static uint32_t xorshift32(void) {
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static uint16_t hue_to_rgb565(int hue) {
    /* hue: 0..359 */
    hue %= 360;
    if (hue < 0) hue += 360;
    int seg = hue / 60;
    int rem = (hue % 60) * 255 / 60;
    int r = 0, g = 0, b = 0;
    switch (seg) {
        case 0: r = 255; g = rem; b = 0; break;
        case 1: r = 255 - rem; g = 255; b = 0; break;
        case 2: r = 0; g = 255; b = rem; break;
        case 3: r = 0; g = 255 - rem; b = 255; break;
        case 4: r = rem; g = 0; b = 255; break;
        default: r = 255; g = 0; b = 255 - rem; break;
    }
    return rgb565((uint8_t)r, (uint8_t)g, (uint8_t)b);
}

void lcd_wash_init(void) {
    g_active = 0;
    g_hud_until_ms = 0;
}

int lcd_wash_is_active(void) {
    return g_active;
}

void lcd_wash_start(AppState *st, int minutes) {
    if (!st) return;
    if (minutes <= 0) minutes = 20;
    if (minutes > 120) minutes = 120;
    if (!g_active) {
        g_saved_brightness = st->brightness;
        g_active = 1;
        g_start_ms = st->now_ms;
        g_last_frame_ms = 0;
        if (st->is_sleeping) app_wake_from_sleep(st);
        write_bl(BL_POWER_PATH, 0);
        write_bl(BL_BRIGHTNESS_PATH, WASH_BRIGHTNESS);
        fprintf(stderr, "LcdWash: started (%d min, bl=%d)\n", minutes, WASH_BRIGHTNESS);
    } else {
        fprintf(stderr, "LcdWash: duration updated to %d min\n", minutes);
    }
    g_end_ms = st->now_ms + (uint64_t)minutes * 60000ULL;
    g_hud_until_ms = 0; /* 默认 100% 纯净无静态文字 */
    st->need_redraw = 1;
}

void lcd_wash_stop(AppState *st, int enter_sleep) {
    if (!g_active) return;
    g_active = 0;
    g_hud_until_ms = 0;
    fprintf(stderr, "LcdWash: stopped (enter_sleep=%d)\n", enter_sleep);
    if (st) {
        if (enter_sleep) {
            app_enter_sleep(st);
        } else {
            write_bl(BL_POWER_PATH, 0);
            write_bl(BL_BRIGHTNESS_PATH, g_saved_brightness);
            st->need_redraw = 1;
        }
    }
}

int lcd_wash_tick(AppState *st) {
    if (!g_active || !st) return 0;
    if (st->now_ms >= g_end_ms) {
        lcd_wash_stop(st, 1); /* 倒计时归零 -> 自动真息屏 */
        return 1;
    }
    if (g_hud_until_ms > 0 && st->now_ms >= g_hud_until_ms) {
        g_hud_until_ms = 0;
    }
    if (g_last_frame_ms > 0 && (st->now_ms - g_last_frame_ms) < 60) {
        return 0;
    }
    g_last_frame_ms = st->now_ms;
    return 1;
}

static void get_hud_rects(Rect *b15, Rect *b30, Rect *b60, Rect *b_exit) {
    *b15    = (Rect){340, 412, 84, 48};
    *b30    = (Rect){434, 412, 84, 48};
    *b60    = (Rect){528, 412, 84, 48};
    *b_exit = (Rect){626, 412, 152, 48};
}

int lcd_wash_handle_event(AppState *st, const TouchEvent *ev) {
    if (!g_active || !st || !ev) return 0;

    if (ev->type == TOUCH_KEY_DOWN) {
        /* 机身 Home / 返回键直接退出洗屏 */
        if (ev->key_code == 102 /* HOME */ || ev->key_code == 158 /* BACK */ ||
            ev->key_code == 1 /* ESC */ || ev->key_code == 172) {
            lcd_wash_stop(st, 0);
            return 1;
        }
        return 1;
    }

    if (ev->type == TOUCH_TAP) {
        if (g_hud_until_ms > 0 && st->now_ms < g_hud_until_ms) {
            Rect b15, b30, b60, b_exit;
            get_hud_rects(&b15, &b30, &b60, &b_exit);
            if (rect_contains(b15, ev->x, ev->y)) {
                g_end_ms = st->now_ms + 15ULL * 60000ULL;
                g_hud_until_ms = st->now_ms + 4000ULL;
                st->need_redraw = 1;
                return 1;
            }
            if (rect_contains(b30, ev->x, ev->y)) {
                g_end_ms = st->now_ms + 30ULL * 60000ULL;
                g_hud_until_ms = st->now_ms + 4000ULL;
                st->need_redraw = 1;
                return 1;
            }
            if (rect_contains(b60, ev->x, ev->y)) {
                g_end_ms = st->now_ms + 60ULL * 60000ULL;
                g_hud_until_ms = st->now_ms + 4000ULL;
                st->need_redraw = 1;
                return 1;
            }
            if (rect_contains(b_exit, ev->x, ev->y)) {
                lcd_wash_stop(st, 0);
                return 1;
            }
        }
        /* 轻触屏幕任意处：弹出/刷新 4 秒自动消失的底部控制条 */
        g_hud_until_ms = st->now_ms + 4000ULL;
        st->need_redraw = 1;
        return 1;
    }
    return 1;
}

static const char *stage_name(uint32_t cyc_ms) {
    if (cyc_ms < 8000)  return "黑白高频反相";
    if (cyc_ms < 14000) return "RGB 补色轮换";
    if (cyc_ms < 18000) return "反相细竖纹冲刷";
    if (cyc_ms < 22000) return "反相棋盘格冲刷";
    if (cyc_ms < 27000) return "滚动彩虹色带";
    return "动态黑白雪花";
}

void lcd_wash_render(AppState *st) {
    if (!g_active || !st) return;
    int w = gfx_width();
    int h = gfx_height();
    uint64_t elapsed = (st->now_ms >= g_start_ms) ? (st->now_ms - g_start_ms) : 0;
    uint32_t cyc = (uint32_t)(elapsed % 32000ULL);
    uint16_t white = rgb565(255, 255, 255);
    uint16_t black = rgb565(0, 0, 0);

    if (cyc < 8000) {
        /* 阶段 1 (0~8s)：全屏纯白 <-> 纯黑高频反相翻转（每 300ms） */
        int inv = ((cyc / 300) & 1);
        gfx_clear(inv ? black : white);
    } else if (cyc < 14000) {
        /* 阶段 2 (8~14s)：RGB 三原色 + 补色全屏轮换（每 1s） */
        static const uint16_t cols[6] = {
            rgb565(255, 0, 0),   /* 红 */
            rgb565(0, 255, 0),   /* 绿 */
            rgb565(0, 0, 255),   /* 蓝 */
            rgb565(0, 255, 255), /* 青 */
            rgb565(255, 0, 255), /* 品红 */
            rgb565(255, 255, 0)  /* 黄 */
        };
        int idx = ((cyc - 8000) / 1000) % 6;
        gfx_clear(cols[idx]);
    } else if (cyc < 18000) {
        /* 阶段 3a (14~18s)：2px 宽纯白/纯黑纵向细竖纹每 200ms 反相交换 */
        int inv = (((cyc - 14000) / 200) & 1);
        gfx_clear(inv ? white : black);
        uint16_t stripe = inv ? black : white;
        for (int x = 0; x < w; x += 4) {
            gfx_fill_rect(x, 0, 2, h, stripe);
        }
    } else if (cyc < 22000) {
        /* 阶段 3b (18~22s)：8x8 反相黑白棋盘格每 200ms 互换 */
        int inv = (((cyc - 18000) / 200) & 1);
        gfx_clear(inv ? white : black);
        uint16_t cell_col = inv ? black : white;
        for (int y = 0; y < h; y += 8) {
            int row = (y >> 3) & 1;
            for (int x = (row ? 8 : 0); x < w; x += 16) {
                gfx_fill_rect(x, y, 8, 8, cell_col);
            }
        }
    } else if (cyc < 27000) {
        /* 阶段 4a (22~27s)：高速水平滚动彩虹色带 */
        int shift = (int)(((cyc - 22000) * 360) / 800);
        for (int x = 0; x < w; x += 4) {
            int hue = (x * 360 / w + shift) % 360;
            gfx_fill_rect(x, 0, 4, h, hue_to_rgb565(hue));
        }
    } else {
        /* 阶段 4b (27~32s)：全屏动态黑白雪花噪点（4x4 块兼顾速度与覆盖） */
        gfx_clear(black);
        for (int y = 0; y < h; y += 4) {
            for (int x = 0; x < w; x += 4) {
                if (xorshift32() & 1U) {
                    gfx_fill_rect(x, y, 4, 4, white);
                }
            }
        }
    }

    /* 默认 100% 纯净无静态元素；仅在轻触后 4 秒内弹出底部半透明控制条 */
    if (g_hud_until_ms > 0 && st->now_ms < g_hud_until_ms) {
        gfx_fill_round_rect_alpha(12, 396, w - 24, 76, 20, rgb565(18, 22, 28), 220);
        uint64_t rem_s = (g_end_ms > st->now_ms) ? ((g_end_ms - st->now_ms + 999) / 1000) : 0;
        char info[64];
        snprintf(info, sizeof(info), "剩余 %02llu:%02llu",
                 (unsigned long long)(rem_s / 60), (unsigned long long)(rem_s % 60));
        gfx_draw_text_bold(30, 408, info, 22, white);
        gfx_draw_text(30, 440, stage_name(cyc), 15, rgb565(180, 220, 255));

        Rect b15, b30, b60, b_exit;
        get_hud_rects(&b15, &b30, &b60, &b_exit);
        gfx_fill_round_rect(b15.x, b15.y, b15.w, b15.h, 14, rgb565(52, 68, 86));
        gfx_draw_text_centered(b15, "15分", 18, white);
        gfx_fill_round_rect(b30.x, b30.y, b30.w, b30.h, 14, rgb565(52, 68, 86));
        gfx_draw_text_centered(b30, "30分", 18, white);
        gfx_fill_round_rect(b60.x, b60.y, b60.w, b60.h, 14, rgb565(52, 68, 86));
        gfx_draw_text_centered(b60, "60分", 18, white);
        gfx_fill_round_rect(b_exit.x, b_exit.y, b_exit.w, b_exit.h, 14, rgb565(228, 62, 72));
        gfx_draw_text_centered(b_exit, "退出洗屏", 19, white);
    }
}
