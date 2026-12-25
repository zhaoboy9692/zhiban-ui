#include "apps.h"
#include "sound_fx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int game_island_consume_play(AppState *st);

#define AXIS_PATH "/sys/class/input/input1/axis_data"

static int g_mode = 0; /* 0=Tilt Maze, 1=Shake Decision */

/* G-sensor readings */
static int g_ax = 0, g_ay = 0, g_az = 1000;
static int g_cal_x = 0, g_cal_y = 0, g_cal_z = 0;
static int g_has_cal = 0;
static int g_prev_ax = 0, g_prev_ay = 0, g_prev_az = 0;

/* Invert flags default to (-1, -1) to match natural Zhiban 1X landscape orientation */
static int g_dir_preset = 0; /* 0:(-1,-1), 1:(+1,-1), 2:(-1,+1), 3:(+1,+1) */
static const int g_flip_x[4] = {-1,  1, -1,  1};
static const int g_flip_y[4] = {-1, -1,  1,  1};

/* Maze (15 cols x 9 rows) */
#define MW 15
#define MH 9
static const uint8_t g_mazes[3][MH][MW] = {
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,1,0,0,0,0,0,1,0,0,2,1},
        {1,0,1,0,1,0,1,1,1,0,1,0,1,1,1},
        {1,0,1,0,0,0,1,0,0,0,0,0,0,0,1},
        {1,0,1,1,1,0,1,0,1,1,1,1,1,0,1},
        {1,0,0,0,1,0,0,0,1,0,0,0,1,0,1},
        {1,1,1,0,1,1,1,0,1,0,1,0,1,0,1},
        {1,0,0,0,0,0,0,0,0,0,1,0,0,0,1},
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}
    },
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,1,0,0,0,0,0,0,0,1},
        {1,1,1,1,1,0,1,0,1,1,1,1,1,0,1},
        {1,0,0,0,1,0,0,0,1,0,0,0,0,0,1},
        {1,0,1,0,1,1,1,1,1,0,1,1,1,1,1},
        {1,0,1,0,0,0,0,0,0,0,1,0,0,2,1},
        {1,0,1,1,1,1,1,0,1,1,1,0,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}
    },
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,1,0,0,0,1,0,0,0,1,0,0,2,1},
        {1,0,1,0,1,0,1,0,1,0,1,0,1,1,1},
        {1,0,0,0,1,0,0,0,1,0,0,0,1,0,1},
        {1,1,1,0,1,1,1,0,1,1,1,0,1,0,1},
        {1,0,0,0,0,0,1,0,0,0,1,0,0,0,1},
        {1,0,1,1,1,0,1,1,1,0,1,1,1,0,1},
        {1,0,0,0,1,0,0,0,0,0,0,0,0,0,1},
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}
    }
};

static int g_level = 0;
static int g_won = 0;
static float g_bx = 1.5f, g_by = 1.5f;
static float g_vx = 0.0f, g_vy = 0.0f;
static uint64_t g_last_tick_ms = 0;

/* Shake decision */
static int g_shake_kind = 0; /* 0=Dice, 1=Fortune, 2=Coin */
static int g_roll_anim = 0;
static int g_dice_val = 6;
static int g_fortune_idx = 0;
static int g_coin_val = 0;
static uint64_t g_last_shake_ms = 0;

static const char *g_fortunes[8] = {
    "上上签 · 万事胜意，所求皆顺",
    "大吉签 · 灵感迸发，宜大胆尝试",
    "福运签 · 贵人相助，水到渠成",
    "安康签 · 宜早睡喝茶，保持好心情",
    "进取签 · 今日宜攻克一道难题",
    "悦读签 · 翻开一本书会有新收获",
    "财运签 · 稳扎稳打，积少成多",
    "惊喜签 · 很快会收到好消息"
};

static void read_gsensor(void) {
    FILE *f = fopen(AXIS_PATH, "r");
    if (!f) return;
    char buf[96] = {0};
    if (fgets(buf, sizeof(buf), f)) {
        int x = g_ax, y = g_ay, z = g_az;
        if (sscanf(buf, "x=%d;y=%d;z=%d", &x, &y, &z) == 3) {
            g_ax = x; g_ay = y; g_az = z;
            if (!g_has_cal) {
                g_cal_x = x; g_cal_y = y; g_cal_z = z;
                g_prev_ax = x; g_prev_ay = y; g_prev_az = z;
                g_has_cal = 1;
            }
        }
    }
    fclose(f);
}

static void reset_maze(int lvl) {
    g_level = ((lvl % 3) + 3) % 3;
    g_won = 0;
    g_vx = 0.0f;
    g_vy = 0.0f;
    g_bx = 1.5f;
    g_by = (g_level == 1) ? 1.5f : ((g_level == 2) ? 7.5f : 1.5f);
}

static void trigger_shake(uint64_t now_ms) {
    if (now_ms - g_last_shake_ms < 500) return;
    g_last_shake_ms = now_ms;
    g_roll_anim = 12;
    sound_fx_play(SFX_DICE);
}

void motion_init(void) {
    read_gsensor();
    reset_maze(0);
}

void motion_shutdown(void) {
}

static int wall_at(float fx, float fy) {
    int c = (int)fx;
    int r = (int)fy;
    if (c < 0 || c >= MW || r < 0 || r >= MH) return 1;
    return g_mazes[g_level][r][c] == 1;
}

static int hits_wall(float x, float y, float rad) {
    return wall_at(x - rad, y - rad) || wall_at(x + rad, y - rad) ||
           wall_at(x - rad, y + rad) || wall_at(x + rad, y + rad);
}

static void get_motion_rects(Rect *t0, Rect *t1, Rect *b_cal, Rect *b_flip, Rect *b_act, Rect *arena) {
    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 10;
    *t0     = (Rect){20, y, 156, 50};
    *t1     = (Rect){176, y, 156, 50};
    *b_cal  = (Rect){w - 394, y, 118, 50};
    *b_flip = (Rect){w - 266, y, 118, 50};
    *b_act  = (Rect){w - 138, y, 118, 50};
    *arena  = (Rect){20, y + 60, w - 40, h - (y + 60) - 14};
}

void motion_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type == TOUCH_SWIPE_LEFT && g_mode == 0)  { g_vx -= 0.14f; st->need_redraw = 1; }
    if (ev->type == TOUCH_SWIPE_RIGHT && g_mode == 0) { g_vx += 0.14f; st->need_redraw = 1; }
    if (ev->type == TOUCH_SWIPE_UP && g_mode == 0)    { g_vy -= 0.14f; st->need_redraw = 1; }
    if (ev->type == TOUCH_SWIPE_DOWN && g_mode == 0)  { g_vy += 0.14f; st->need_redraw = 1; }

    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    Rect t0, t1, b_cal, b_flip, b_act, arena;
    get_motion_rects(&t0, &t1, &b_cal, &b_flip, &b_act, &arena);

    if (rect_contains(t0, ev->x, ev->y)) {
        if (g_mode != 0) {
            if (!game_island_consume_play(st)) return;
            g_mode = 0;
        }
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(t1, ev->x, ev->y)) {
        if (g_mode != 1) {
            if (!game_island_consume_play(st)) return;
            g_mode = 1;
        }
        st->need_redraw = 1;
        return;
    }

    if (g_mode == 0 && rect_contains(b_cal, ev->x, ev->y)) {
        read_gsensor();
        g_cal_x = g_ax; g_cal_y = g_ay; g_cal_z = g_az;
        g_has_cal = 1;
        sound_fx_play(SFX_DING);
        st->need_redraw = 1;
        return;
    }

    if (g_mode == 0 && rect_contains(b_flip, ev->x, ev->y)) {
        g_dir_preset = (g_dir_preset + 1) & 3;
        g_vx = 0.0f; g_vy = 0.0f;
        st->need_redraw = 1;
        return;
    }

    if (rect_contains(b_act, ev->x, ev->y)) {
        if (g_mode == 0) {
            if (!game_island_consume_play(st)) return;
            reset_maze(g_won ? g_level + 1 : g_level);
        } else {
            trigger_shake(st->now_ms);
        }
        st->need_redraw = 1;
        return;
    }

    if (g_mode == 1 && rect_contains(arena, ev->x, ev->y)) {
        int sub_y = arena.y + 16;
        int bw = 176;
        int sx = arena.x + (arena.w - bw * 3 - 24) / 2;
        int hit_sub = 0;
        for (int i = 0; i < 3; i++) {
            Rect sb = {sx + i * (bw + 12), sub_y, bw, 48};
            if (rect_contains(sb, ev->x, ev->y)) {
                g_shake_kind = i;
                hit_sub = 1;
                break;
            }
        }
        if (!hit_sub) trigger_shake(st->now_ms);
        st->need_redraw = 1;
    }
}

void motion_tick(AppState *st) {
    if (st->now_ms - g_last_tick_ms < 30) return;
    g_last_tick_ms = st->now_ms;

    read_gsensor();

    if (g_mode == 0) {
        if (g_won) return;
        int dy = g_ay - g_cal_y;
        int dz = g_az - g_cal_z;
        /* Fixed polarity: left tilt moves left, right tilt moves right, tilt toward user rolls down */
        float ax_f = (float)(g_flip_x[g_dir_preset] * dy) / 1600.0f;
        float ay_f = (float)(g_flip_y[g_dir_preset] * (-dz)) / 1600.0f;
        if (fabsf(ax_f) < 0.015f) ax_f = 0.0f;
        if (fabsf(ay_f) < 0.015f) ay_f = 0.0f;

        float old_bx = g_bx, old_by = g_by;
        float old_vx = g_vx, old_vy = g_vy;

        g_vx = g_vx * 0.85f + ax_f * 0.15f;
        g_vy = g_vy * 0.85f + ay_f * 0.15f;
        if (fabsf(g_vx) < 0.002f) g_vx = 0.0f;
        if (fabsf(g_vy) < 0.002f) g_vy = 0.0f;
        if (g_vx > 0.22f) g_vx = 0.22f;
        if (g_vx < -0.22f) g_vx = -0.22f;
        if (g_vy > 0.22f) g_vy = 0.22f;
        if (g_vy < -0.22f) g_vy = -0.22f;

        float rad = 0.28f;
        float nx = g_bx + g_vx;
        if (!hits_wall(nx, g_by, rad)) g_bx = nx; else g_vx = 0.0f;
        float ny = g_by + g_vy;
        if (!hits_wall(g_bx, ny, rad)) g_by = ny; else g_vy = 0.0f;

        int mr = (int)g_by, mc = (int)g_bx;
        if (mr >= 0 && mr < MH && mc >= 0 && mc < MW && g_mazes[g_level][mr][mc] == 2) {
            g_won = 1;
            sound_fx_play(SFX_DING);
        }
        if (g_won || fabsf(g_bx - old_bx) > 0.002f || fabsf(g_by - old_by) > 0.002f ||
            fabsf(g_vx - old_vx) > 0.01f || fabsf(g_vy - old_vy) > 0.01f) {
            st->need_redraw = 1;
        }
    } else {
        int delta = abs(g_ax - g_prev_ax) + abs(g_ay - g_prev_ay) + abs(g_az - g_prev_az);
        g_prev_ax = g_ax; g_prev_ay = g_ay; g_prev_az = g_az;
        if (delta > 650) {
            trigger_shake(st->now_ms);
        }
        if (g_roll_anim > 0) {
            g_roll_anim--;
            g_dice_val = 1 + (rand() % 6);
            g_fortune_idx = rand() % 8;
            g_coin_val = rand() % 2;
            st->need_redraw = 1;
        }
    }
}

static void draw_dice_face(int cx, int cy, int sz, int val) {
    gfx_fill_round_rect(cx - sz / 2, cy - sz / 2, sz, sz, 18, rgb565(255, 255, 255));
    gfx_stroke_round_rect(cx - sz / 2, cy - sz / 2, sz, sz, 18, 2, UI->line_strong);
    uint16_t pip = (val == 1 || val == 4) ? COL_ROSE : rgb565(28, 36, 48);
    int d = sz / 4;
    int r = 10;
    if (val == 1 || val == 3 || val == 5) gfx_fill_circle(cx, cy, val == 1 ? 14 : r, pip);
    if (val >= 2) {
        gfx_fill_circle(cx - d, cy - d, r, pip);
        gfx_fill_circle(cx + d, cy + d, r, pip);
    }
    if (val >= 4) {
        gfx_fill_circle(cx + d, cy - d, r, pip);
        gfx_fill_circle(cx - d, cy + d, r, pip);
    }
    if (val == 6) {
        gfx_fill_circle(cx - d, cy, r, pip);
        gfx_fill_circle(cx + d, cy, r, pip);
    }
}

void motion_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "体感小游戏", 1);

    Rect t0, t1, b_cal, b_flip, b_act, arena;
    get_motion_rects(&t0, &t1, &b_cal, &b_flip, &b_act, &arena);

    const char *mtabs[2] = {"重力迷宫", "摇一摇"};
    ui_segmented((Rect){t0.x, t0.y, t1.x + t1.w - t0.x, t0.h}, mtabs, 2, g_mode, 17);

    if (g_mode == 0) {
        ui_btn(b_cal, "校准零点", UI_BTN_GHOST, 0, 16);
        ui_btn(b_flip, "反转方向", UI_BTN_GHOST, 0, 16);
    }
    ui_btn(b_act, g_mode == 0 ? (g_won ? "下一关" : "重玩") : "摇一摇", UI_BTN_PRIMARY, 0, 17);

    gfx_fill_round_rect(arena.x, arena.y, arena.w, arena.h, 16, UI->surface_alt);

    if (g_mode == 0) {
        int cell_w = (arena.w - 40) / MW;
        int cell_h = (arena.h - 46) / MH;
        int cell = (cell_w < cell_h) ? cell_w : cell_h;
        int ox = arena.x + (arena.w - cell * MW) / 2;
        int oy = arena.y + 10;

        for (int r = 0; r < MH; r++) {
            for (int c = 0; c < MW; c++) {
                int v = g_mazes[g_level][r][c];
                int rx = ox + c * cell, ry = oy + r * cell;
                if (v == 1) {
                    gfx_fill_round_rect(rx + 1, ry + 1, cell - 2, cell - 2, 4, UI->surface);
                } else if (v == 2) {
                    gfx_fill_round_rect(rx + 2, ry + 2, cell - 4, cell - 4, 8, COL_EMERALD);
                    gfx_draw_text_centered((Rect){rx, ry, cell, cell}, "终", 16, rgb565(255, 255, 255));
                }
            }
        }

        int bx = ox + (int)(g_bx * (float)cell);
        int by = oy + (int)(g_by * (float)cell);
        gfx_fill_circle(bx, by, cell / 3, COL_CYAN);
        gfx_fill_circle(bx - 3, by - 3, cell / 8, COL_TEXT);

        /* Mini live spirit-level indicator in bottom-right of arena */
        int lx = arena.x + arena.w - 36, ly = arena.y + arena.h - 24;
        gfx_stroke_circle(lx, ly, 16, 1, COL_MUTED);
        int dx = (int)(g_vx * 55.0f), dy = (int)(g_vy * 55.0f);
        gfx_fill_circle(lx + dx, ly + dy, 4, COL_AMBER);

        char ginfo[96];
        snprintf(ginfo, sizeof(ginfo), "第 %d/3 关 | 方向预设 %d/4 (倾斜方向不顺可点右上「反转方向」)",
                 g_level + 1, g_dir_preset + 1);
        gfx_draw_text(arena.x + 20, arena.y + arena.h - 30, ginfo, 17, COL_MUTED);

        if (g_won) {
            Rect wb = {arena.x + arena.w / 2 - 190, arena.y + arena.h / 2 - 38, 380, 76};
            gfx_fill_round_rect(wb.x, wb.y, wb.w, wb.h, 14, COL_EMERALD);
            gfx_draw_text_centered(wb, "通关成功！点右上角下一关", 20, rgb565(255, 255, 255));
        }
    } else {
        int sub_y = arena.y + 16;
        int bw = 176;
        int sx = arena.x + (arena.w - bw * 3 - 24) / 2;
        const char *sk[3] = {"幸运骰子", "每日一签", "抛个硬币"};
        for (int i = 0; i < 3; i++) {
            Rect sb = {sx + i * (bw + 12), sub_y, bw, 48};
            ui_btn(sb, sk[i], g_shake_kind == i ? UI_BTN_PRIMARY : UI_BTN_QUIET, 0, 16);
        }

        int cx = arena.x + arena.w / 2;
        int cy = arena.y + arena.h / 2 + 16;
        if (g_shake_kind == 0) {
            draw_dice_face(cx, cy, 124, g_dice_val);
            char ds[32];
            snprintf(ds, sizeof(ds), "点数: %d 点", g_dice_val);
            gfx_draw_text_centered((Rect){arena.x, arena.y + arena.h - 52, arena.w, 34}, ds, 22, UI->ink);
        } else if (g_shake_kind == 1) {
            ui_card((Rect){cx - 280, cy - 58, 560, 116}, 0);
            gfx_draw_text_centered((Rect){cx - 270, cy - 40, 540, 80}, g_fortunes[g_fortune_idx], 26, UI->ink);
        } else {
            gfx_fill_circle(cx, cy, 66, g_coin_val ? COL_AMBER : COL_CYAN);
            gfx_stroke_circle(cx, cy, 56, 3, COL_TEXT);
            gfx_draw_text_centered((Rect){cx - 60, cy - 20, 120, 40}, g_coin_val ? "正面" : "反面",
                                   28, rgb565(15, 23, 42));
        }
        gfx_draw_text_centered((Rect){arena.x, arena.y + 74, arena.w, 28},
                               "摇晃小智机身 或 点击屏幕随机生成", 14, UI->muted);
    }
}
