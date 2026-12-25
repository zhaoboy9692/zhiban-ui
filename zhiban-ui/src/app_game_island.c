#include "apps.h"
#include "assets.h"
#include "kid_theme.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef enum {
    GI_MENU = 0,
    GI_MOLE,
    GI_COLOR,
    GI_MEMORY,
    GI_DIFF,
    GI_TTT,
    GI_BLOCKS
} GiMode;

static GiMode g_mode = GI_MENU;
static char g_banner[128] = "";
static uint64_t g_banner_until = 0;

/* 防沉迷与家长算术锁弹窗：0=无, 1=温馨护眼, 2=家长算术解锁 */
static int g_guard_modal = 0;
static int g_temp_bonus_plays = 0; /* 仅内存态临时加局，跨天清零，绝不改 game_daily_limit */
static int g_math_a = 16, g_math_b = 7, g_math_op = 0, g_math_ans = 23;
static int g_math_opts[4] = {21, 23, 25, 29};

static int gi_today(void) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    return (tmv.tm_year + 1900) * 10000 + (tmv.tm_mon + 1) * 100 + tmv.tm_mday;
}

static void gi_roll_day(AppState *st) {
    if (!st) return;
    int today = gi_today();
    if (st->game_today_date != today) {
        st->game_today_date = today;
        st->game_today_plays = 0;
        st->game_today_reward_mask = 0;
        g_temp_bonus_plays = 0;
    }
}

void game_island_on_leave(void) {
    g_mode = GI_MENU;
    g_guard_modal = 0;
    g_banner_until = 0;
}

int game_island_consume_play(AppState *st) {
    if (!st) return 1;
    gi_roll_day(st);
    if (st->game_daily_limit > 0) {
        int eff_limit = st->game_daily_limit + g_temp_bonus_plays;
        if (st->game_today_plays >= eff_limit) {
            g_mode = GI_MENU;
            g_guard_modal = 1;
            st->screen = SCREEN_GAME_ISLAND;
            st->need_redraw = 1;
            return 0;
        }
    }
    st->game_today_plays++;
    app_save_config(st);
    return 1;
}

static void gen_parent_math(void) {
    g_math_a = 12 + (rand() % 18);
    g_math_b = 4 + (rand() % 9);
    g_math_op = rand() % 2;
    g_math_ans = g_math_op ? (g_math_a - g_math_b) : (g_math_a + g_math_b);
    int pos = rand() % 4;
    for (int i = 0; i < 4; i++) {
        if (i == pos) {
            g_math_opts[i] = g_math_ans;
        } else {
            int d = (i - pos) * 2;
            if (d == 0) d = 3;
            int v = g_math_ans + d;
            if (v < 0) v = g_math_ans + (i + 1) * 2;
            g_math_opts[i] = v;
        }
    }
    for (int i = 0; i < 4; i++) {
        if (i == pos) continue;
        int guard = 0;
        while (guard++ < 32) {
            int dup = (g_math_opts[i] == g_math_ans || g_math_opts[i] < 0);
            for (int j = 0; j < i && !dup; j++) {
                if (g_math_opts[i] == g_math_opts[j]) dup = 1;
            }
            if (!dup) break;
            g_math_opts[i] += 2;
        }
    }
}

#ifdef ZB_PREVIEW
void game_island_preview_limit(void) {
    g_mode = GI_MENU;
    g_guard_modal = 1;
}
#endif

/* 1. 打地鼠 */
static int g_mole_idx = -1;
static int g_mole_score = 0;
static uint64_t g_mole_next_ms = 0;

/* 2. 颜色配对 */
static int g_col_target = 0; /* 0红 1蓝 2黄 3绿 */
static int g_col_score = 0;
static int g_col_order[4] = {0, 1, 2, 3};

/* 3. 记忆翻牌 4x2 */
static int g_mem_vals[8];
static int g_mem_state[8]; /* 0=背面, 1=翻开, 2=已配对 */
static int g_mem_pick1 = -1;
static int g_mem_pick2 = -1;
static uint64_t g_mem_hide_ms = 0;

/* 4. 找不同 3x2 */
static int g_diff_target = 0;
static int g_diff_score = 0;
static int g_diff_shape = 0; /* 0=圆, 1=方 */

/* 5. 井字棋 */
static int g_ttt[9]; /* 0=空, 1=宝宝O, 2=小智X */
static int g_ttt_over = 0; /* 0=进行中, 1=宝宝赢, 2=小智赢, 3=平局 */

/* 6. 打砖块 */
static float g_bx = 400, g_by = 300, g_vx = 4.2f, g_vy = -4.2f;
static int g_pad_x = 340;
static int g_bricks[3][8];
static int g_brk_score = 0;
static uint64_t g_brk_last_ms = 0;

static void show_win(AppState *st, int game_bit, const char *msg) {
    if (st) {
        gi_roll_day(st);
        int mask = (1 << (game_bit & 7));
        if ((st->game_today_reward_mask & mask) == 0) {
            st->game_today_reward_mask |= mask;
            pet_add_stars(1);
            app_save_config(st);
            snprintf(g_banner, sizeof(g_banner), "%s +1 星星！", msg);
        } else {
            snprintf(g_banner, sizeof(g_banner), "这个游戏今天的星星领过啦，去学习乐园可以拿更多星星哦！");
        }
        g_banner_until = st->now_ms + 2600;
        st->need_redraw = 1;
    }
}

static void start_mole(AppState *st) {
    g_mode = GI_MOLE;
    g_mole_score = 0;
    g_mole_idx = rand() % 9;
    g_mole_next_ms = (st ? st->now_ms : 0) + 1400;
}

static void shuffle_colors(void) {
    g_col_target = rand() % 4;
    for (int i = 0; i < 4; i++) g_col_order[i] = i;
    for (int i = 3; i > 0; i--) {
        int j = rand() % (i + 1);
        int t = g_col_order[i]; g_col_order[i] = g_col_order[j]; g_col_order[j] = t;
    }
}

static void start_color(void) {
    g_mode = GI_COLOR;
    g_col_score = 0;
    shuffle_colors();
}

static void start_memory(void) {
    g_mode = GI_MEMORY;
    int base[8] = {0, 0, 1, 1, 2, 2, 3, 3};
    for (int i = 7; i > 0; i--) {
        int j = rand() % (i + 1);
        int t = base[i]; base[i] = base[j]; base[j] = t;
    }
    for (int i = 0; i < 8; i++) { g_mem_vals[i] = base[i]; g_mem_state[i] = 0; }
    g_mem_pick1 = g_mem_pick2 = -1;
    g_mem_hide_ms = 0;
}

static void next_diff(void) {
    g_diff_target = rand() % 6;
    g_diff_shape = rand() % 2;
}

static void start_diff(void) {
    g_mode = GI_DIFF;
    g_diff_score = 0;
    next_diff();
}

static void start_ttt(void) {
    g_mode = GI_TTT;
    memset(g_ttt, 0, sizeof(g_ttt));
    g_ttt_over = 0;
}

static void start_blocks(AppState *st) {
    g_mode = GI_BLOCKS;
    g_bx = 400; g_by = 300; g_vx = 4.2f; g_vy = -4.2f;
    g_pad_x = 340;
    g_brk_score = 0;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 8; c++)
            g_bricks[r][c] = 1;
    g_brk_last_ms = st ? st->now_ms : 0;
}

void game_island_init(void) {
    g_mode = GI_MENU;
}

static int ttt_check_win(int p) {
    static const int lines[8][3] = {
        {0,1,2},{3,4,5},{6,7,8},
        {0,3,6},{1,4,7},{2,5,8},
        {0,4,8},{2,4,6}
    };
    for (int i = 0; i < 8; i++) {
        if (g_ttt[lines[i][0]] == p && g_ttt[lines[i][1]] == p && g_ttt[lines[i][2]] == p) return 1;
    }
    return 0;
}

void game_island_tick(AppState *st) {
    if (!st) return;
    if (g_banner_until > 0 && st->now_ms >= g_banner_until) {
        g_banner_until = 0;
        st->need_redraw = 1;
    }
    if (g_mode == GI_MOLE) {
        if (st->now_ms >= g_mole_next_ms) {
            g_mole_idx = rand() % 9;
            g_mole_next_ms = st->now_ms + 1350;
            st->need_redraw = 1;
        }
    } else if (g_mode == GI_MEMORY) {
        if (g_mem_hide_ms > 0 && st->now_ms >= g_mem_hide_ms) {
            if (g_mem_pick1 >= 0) g_mem_state[g_mem_pick1] = 0;
            if (g_mem_pick2 >= 0) g_mem_state[g_mem_pick2] = 0;
            g_mem_pick1 = g_mem_pick2 = -1;
            g_mem_hide_ms = 0;
            st->need_redraw = 1;
        }
    } else if (g_mode == GI_BLOCKS) {
        if (g_brk_last_ms == 0) g_brk_last_ms = st->now_ms;
        if (st->now_ms - g_brk_last_ms >= 28) {
            g_brk_last_ms = st->now_ms;
            g_bx += g_vx;
            g_by += g_vy;
            if (g_bx < 24 || g_bx > 776) g_vx = -g_vx;
            if (g_by < 92) g_vy = -g_vy;
            if (g_by >= 412 && g_by <= 434 && g_bx >= g_pad_x && g_bx <= g_pad_x + 128 && g_vy > 0) {
                g_vy = -g_vy;
            }
            if (g_by > 474) {
                g_bx = 400; g_by = 300; g_vy = -4.2f;
            }
            int alive = 0;
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 8; c++) {
                    if (!g_bricks[r][c]) continue;
                    alive++;
                    int bx = 34 + c * 92, by = 104 + r * 38;
                    if (g_bx >= bx && g_bx <= bx + 84 && g_by >= by && g_by <= by + 30) {
                        g_bricks[r][c] = 0;
                        g_vy = -g_vy;
                        g_brk_score++;
                        alive--;
                    }
                }
            }
            if (alive == 0) {
                show_win(st, 5, "砖块全清空！");
                if (!game_island_consume_play(st)) return;
                start_blocks(st);
            }
            st->need_redraw = 1;
        }
    }
}

static void draw_gi_topbar(AppState *st, const char *title) {
    gi_roll_day(st);
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_fill_rect(0, 0, 800, 74, rgb565(255, 255, 255));
    gfx_fill_rect(0, 73, 800, 2, kt->topbar_line);

    Rect b_back = {18, 14, 108, 46};
    gfx_fill_round_rect(b_back.x, b_back.y, b_back.w, b_back.h, 23, kt->back_btn);
    gfx_draw_text_centered(b_back, "< 返回", 20, rgb565(255, 255, 255));

    gfx_draw_text_centered((Rect){150, 14, 270, 46}, title, 28, kt->title_ink);

    Rect rem_r = {432, 16, 178, 42};
    gfx_fill_round_rect(rem_r.x, rem_r.y, rem_r.w, rem_r.h, 21, kt->key_fn_bg);
    char rb[40];
    if (st->game_daily_limit <= 0) {
        snprintf(rb, sizeof(rb), "畅玩模式");
    } else {
        int left = (st->game_daily_limit + g_temp_bonus_plays) - st->game_today_plays;
        if (left < 0) left = 0;
        snprintf(rb, sizeof(rb), "今日剩余 %d 局", left);
    }
    gfx_draw_text_centered(rem_r, rb, 16, kt->accent);

    Rect sp = {626, 14, 156, 46};
    gfx_fill_round_rect(sp.x, sp.y, sp.w, sp.h, 23, kt->star_bg);
    char sb[32];
    snprintf(sb, sizeof(sb), "星星: %d", pet_get_stars());
    gfx_draw_text_centered(sp, sb, 19, kt->star_fg);
}

static const char *g_gi_names[8]  = {"打地鼠", "颜色配对", "记忆翻牌", "找不同", "井字棋", "打砖块", "经典游戏", "体感游戏"};
static const char *g_gi_icons[8]  = {"ic_mole.png", "ic_color.png", "ic_memory.png", "ic_diff.png",
                                     "ic_ttt.png", "ic_blocks.png", "ic_game.png", "ic_play.png"};
static const uint16_t g_gi_cols[8] = {
    rgb565(255, 164, 72), rgb565(255, 102, 146), rgb565(132, 118, 252), rgb565(52, 202, 148),
    rgb565(58, 178, 248), rgb565(255, 196, 56),  rgb565(112, 142, 255), rgb565(255, 126, 98)
};

static Rect gi_menu_rect(int i) {
    int pad_x = 28, gap_x = 18, gap_y = 20;
    int cw = (800 - pad_x * 2 - gap_x * 3) / 4;
    int ch = 166;
    int r = i / 4, c = i % 4;
    return (Rect){pad_x + c * (cw + gap_x), 102 + r * (ch + gap_y), cw, ch};
}

void game_island_render(AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_clear(kt->page_bg);
    gfx_fill_rect(0, 240, 800, 240, kt->page_bg_bot);

    if (g_mode == GI_MENU) {
        draw_gi_topbar(st, "游戏岛");
        for (int i = 0; i < 8; i++) {
            Rect r = gi_menu_rect(i);
            gfx_fill_round_rect(r.x, r.y + 4, r.w, r.h, 24, kt->card_shadow);
            gfx_fill_round_rect(r.x, r.y, r.w, r.h, 24, rgb565(255, 255, 255));
            gfx_stroke_round_rect(r.x, r.y, r.w, r.h, 24, 2, g_gi_cols[i]);
            if (assets_draw_icon(g_gi_icons[i], r.x + (r.w - 72) / 2, r.y + 22, 72, 72) != 0) {
                gfx_fill_circle(r.x + r.w / 2, r.y + 58, 32, g_gi_cols[i]);
            }
            gfx_draw_text_centered((Rect){r.x + 6, r.y + 108, r.w - 12, 36}, g_gi_names[i], 22, kt->title_ink);
        }
        if (g_guard_modal == 1) {
            gfx_fill_rect_alpha(0, 0, 800, 480, rgb565(0, 0, 0), 140);
            Rect p = {112, 86, 576, 308};
            gfx_fill_round_rect(p.x, p.y, p.w, p.h, 28, rgb565(255, 255, 255));
            gfx_stroke_round_rect(p.x, p.y, p.w, p.h, 28, 3, kt->accent);
            gfx_draw_text_centered((Rect){p.x, p.y + 26, p.w, 44}, "护眼休息时间到", 28, kt->title_ink);
            char msg[96];
            int eff_limit = (st->game_daily_limit > 0 ? st->game_daily_limit : 5) + g_temp_bonus_plays;
            snprintf(msg, sizeof(msg), "今天已经玩够 %d 局啦！", eff_limit);
            gfx_draw_text_centered((Rect){p.x, p.y + 88, p.w, 34}, msg, 22, kt->accent);
            gfx_draw_text_centered((Rect){p.x, p.y + 132, p.w, 32},
                                   "让小眼睛休息一下，去学习乐园逛逛吧~", 18, kt->sub_ink);
            Rect b_rest = {148, 296, 236, 62};
            Rect b_unlock = {416, 296, 236, 62};
            gfx_fill_round_rect(b_rest.x, b_rest.y, b_rest.w, b_rest.h, 24, kt->confirm);
            gfx_draw_text_centered(b_rest, "好的去休息", 21, rgb565(255, 255, 255));
            gfx_fill_round_rect(b_unlock.x, b_unlock.y, b_unlock.w, b_unlock.h, 24, kt->key_fn_bg);
            gfx_stroke_round_rect(b_unlock.x, b_unlock.y, b_unlock.w, b_unlock.h, 24, 2, kt->accent);
            gfx_draw_text_centered(b_unlock, "家长临时解锁", 20, kt->accent);
        } else if (g_guard_modal == 2) {
            gfx_fill_rect_alpha(0, 0, 800, 480, rgb565(0, 0, 0), 145);
            Rect p = {132, 76, 536, 328};
            gfx_fill_round_rect(p.x, p.y, p.w, p.h, 28, rgb565(255, 255, 255));
            gfx_stroke_round_rect(p.x, p.y, p.w, p.h, 28, 3, kt->accent);
            gfx_draw_text_centered((Rect){p.x, p.y + 22, p.w, 38}, "家长算术验证（答对 +3 局）", 22, kt->title_ink);
            char q[32];
            snprintf(q, sizeof(q), "%d %c %d = ?", g_math_a, g_math_op ? '-' : '+', g_math_b);
            gfx_draw_text_centered((Rect){p.x, p.y + 78, p.w, 54}, q, 40, kt->accent);
            for (int i = 0; i < 4; i++) {
                Rect or = {166 + i * 120, 224, 108, 72};
                gfx_fill_round_rect(or.x, or.y, or.w, or.h, 20, kt->key_fn_bg);
                gfx_stroke_round_rect(or.x, or.y, or.w, or.h, 20, 2, kt->card_border);
                char ob[16];
                snprintf(ob, sizeof(ob), "%d", g_math_opts[i]);
                gfx_draw_text_centered(or, ob, 28, kt->title_ink);
            }
            Rect b_can = {280, 324, 240, 52};
            gfx_fill_round_rect(b_can.x, b_can.y, b_can.w, b_can.h, 26, rgb565(234, 238, 242));
            gfx_draw_text_centered(b_can, "取消", 20, kt->title_ink);
        }
        return;
    }

    if (g_mode == GI_MOLE) {
        draw_gi_topbar(st, "打地鼠");
        char sb[32];
        snprintf(sb, sizeof(sb), "得分: %d / 8", g_mole_score);
        gfx_draw_text_centered((Rect){0, 82, 800, 32}, sb, 22, rgb565(120, 84, 34));
        for (int i = 0; i < 9; i++) {
            int r = i / 3, c = i % 3;
            int cx = 210 + c * 190, cy = 170 + r * 112;
            gfx_fill_round_rect(cx - 64, cy + 12, 128, 34, 17, rgb565(128, 92, 62));
            if (i == g_mole_idx) {
                if (assets_draw_icon("ic_mole.png", cx - 44, cy - 48, 88, 88) != 0) {
                    gfx_fill_circle(cx, cy - 6, 36, rgb565(255, 168, 76));
                }
            } else {
                gfx_fill_round_rect(cx - 46, cy + 18, 92, 20, 10, rgb565(76, 52, 36));
            }
        }
    } else if (g_mode == GI_COLOR) {
        draw_gi_topbar(st, "颜色配对");
        static const char *cnames[4] = {"红色", "蓝色", "黄色", "绿色"};
        static const uint16_t cvals[4] = {
            rgb565(255, 86, 102), rgb565(56, 158, 255), rgb565(255, 212, 52), rgb565(54, 204, 118)
        };
        char prompt[64];
        snprintf(prompt, sizeof(prompt), "找一找：%s   (%d / 5)", cnames[g_col_target], g_col_score);
        gfx_draw_text_centered((Rect){0, 96, 800, 42}, prompt, 28, rgb565(46, 62, 68));
        gfx_fill_circle(400, 198, 42, cvals[g_col_target]);
        gfx_stroke_circle(400, 198, 42, 4, rgb565(255, 255, 255));
        for (int i = 0; i < 4; i++) {
            int ci = g_col_order[i];
            int cx = 136 + i * 176, cy = 344;
            gfx_fill_circle(cx, cy, 58, cvals[ci]);
            gfx_stroke_circle(cx, cy, 58, 4, rgb565(255, 255, 255));
            gfx_draw_text_centered((Rect){cx - 44, cy - 16, 88, 32}, cnames[ci], 22,
                                   ci == 2 ? rgb565(92, 64, 8) : rgb565(255, 255, 255));
        }
    } else if (g_mode == GI_MEMORY) {
        draw_gi_topbar(st, "记忆翻牌");
        static const char *mnames[4] = {"红", "蓝", "黄", "绿"};
        static const uint16_t mcols[4] = {
            rgb565(255, 96, 112), rgb565(64, 168, 255), rgb565(255, 212, 64), rgb565(62, 208, 128)
        };
        for (int i = 0; i < 8; i++) {
            int r = i / 4, c = i % 4;
            Rect cr = {96 + c * 158, 126 + r * 158, 134, 134};
            if (g_mem_state[i] == 0) {
                gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 24, rgb565(82, 186, 248));
                gfx_stroke_round_rect(cr.x, cr.y, cr.w, cr.h, 24, 3, rgb565(255, 255, 255));
                gfx_draw_text_centered(cr, "?", 46, rgb565(255, 255, 255));
            } else {
                uint16_t col = mcols[g_mem_vals[i]];
                gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 24, col);
                gfx_stroke_round_rect(cr.x, cr.y, cr.w, cr.h, 24, 3, rgb565(255, 255, 255));
                gfx_draw_text_centered(cr, mnames[g_mem_vals[i]], 42,
                                       g_mem_vals[i] == 2 ? rgb565(92, 64, 8) : rgb565(255, 255, 255));
            }
        }
    } else if (g_mode == GI_DIFF) {
        draw_gi_topbar(st, "找不同");
        char prompt[64];
        snprintf(prompt, sizeof(prompt), "点出不一样的图形！   (%d / 5)", g_diff_score);
        gfx_draw_text_centered((Rect){0, 90, 800, 34}, prompt, 24, rgb565(46, 62, 68));
        for (int i = 0; i < 6; i++) {
            int r = i / 3, c = i % 3;
            Rect cr = {104 + c * 206, 146 + r * 148, 178, 124};
            gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 24, rgb565(255, 255, 255));
            int is_diff = (i == g_diff_target);
            uint16_t col = is_diff ? rgb565(255, 102, 138) : rgb565(56, 192, 232);
            int cx = cr.x + cr.w / 2, cy = cr.y + cr.h / 2;
            if ((g_diff_shape == 0) ^ is_diff) {
                gfx_fill_circle(cx, cy, 38, col);
            } else {
                gfx_fill_round_rect(cx - 36, cy - 36, 72, 72, 16, col);
            }
        }
    } else if (g_mode == GI_TTT) {
        draw_gi_topbar(st, "井字棋");
        const char *st_txt = (g_ttt_over == 0) ? "轮到宝宝下棋（蓝色圆圈）" :
                             (g_ttt_over == 1) ? "宝宝赢啦！点任意格重玩" :
                             (g_ttt_over == 2) ? "小智赢啦！点任意格再来" : "平局啦！点任意格重玩";
        gfx_draw_text_centered((Rect){0, 86, 800, 34}, st_txt, 22, rgb565(52, 72, 78));
        for (int i = 0; i < 9; i++) {
            int r = i / 3, c = i % 3;
            Rect cr = {224 + c * 120, 130 + r * 112, 110, 102};
            gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 18, rgb565(255, 255, 255));
            gfx_stroke_round_rect(cr.x, cr.y, cr.w, cr.h, 18, 2, rgb565(184, 222, 214));
            if (g_ttt[i] == 1) {
                gfx_stroke_circle(cr.x + 55, cr.y + 51, 30, 8, rgb565(56, 168, 248));
            } else if (g_ttt[i] == 2) {
                int cx = cr.x + 55, cy = cr.y + 51;
                gfx_draw_line(cx - 24, cy - 24, cx + 24, cy + 24, 8, rgb565(255, 112, 128));
                gfx_draw_line(cx + 24, cy - 24, cx - 24, cy + 24, 8, rgb565(255, 112, 128));
            }
        }
    } else if (g_mode == GI_BLOCKS) {
        draw_gi_topbar(st, "打砖块");
        uint16_t rcols[3] = {rgb565(255, 112, 146), rgb565(255, 198, 62), rgb565(56, 204, 152)};
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 8; c++) {
                if (!g_bricks[r][c]) continue;
                gfx_fill_round_rect(34 + c * 92, 104 + r * 38, 84, 30, 10, rcols[r]);
            }
        }
        gfx_fill_circle((int)g_bx, (int)g_by, 12, rgb565(56, 168, 248));
        gfx_fill_round_rect(g_pad_x, 422, 128, 22, 11, rgb565(42, 82, 92));
    }

    if (g_banner_until > 0 && st->now_ms < g_banner_until) {
        int bw = gfx_measure_text(g_banner, 18) + 56;
        if (bw < 360) bw = 360;
        if (bw > 740) bw = 740;
        Rect br = {400 - bw / 2, 200, bw, 80};
        gfx_fill_round_rect(br.x, br.y, br.w, br.h, 28, rgb565(255, 214, 72));
        gfx_stroke_round_rect(br.x, br.y, br.w, br.h, 28, 3, rgb565(255, 255, 255));
        gfx_draw_text_centered(br, g_banner, 18, rgb565(98, 52, 6));
    }
}

void game_island_handle_event(AppState *st, const TouchEvent *ev) {
    if (!ev) return;

    /* 弹窗打开时优先拦截并吞掉全部点击（含左上角返回与拖拽），防止穿透 */
    if (g_guard_modal != 0) {
        if (ev->type != TOUCH_TAP) return;
        if (g_guard_modal == 1) {
            if (rect_contains((Rect){148, 296, 236, 62}, ev->x, ev->y)) {
                g_guard_modal = 0;
                st->screen = SCREEN_HUB_LEARN;
                st->need_redraw = 1;
            } else if (rect_contains((Rect){416, 296, 236, 62}, ev->x, ev->y)) {
                gen_parent_math();
                g_guard_modal = 2;
                st->need_redraw = 1;
            }
            return;
        }
        if (g_guard_modal == 2) {
            for (int i = 0; i < 4; i++) {
                Rect or = {166 + i * 120, 224, 108, 72};
                if (rect_contains(or, ev->x, ev->y)) {
                    if (g_math_opts[i] == g_math_ans) {
                        g_temp_bonus_plays += 3;
                        g_guard_modal = 0;
                    } else {
                        gen_parent_math();
                    }
                    st->need_redraw = 1;
                    return;
                }
            }
            if (rect_contains((Rect){280, 324, 240, 52}, ev->x, ev->y)) {
                g_guard_modal = 0;
                st->need_redraw = 1;
            }
            return;
        }
        return;
    }

    if (g_mode == GI_BLOCKS && (ev->type == TOUCH_DOWN || ev->type == TOUCH_MOVE || ev->type == TOUCH_TAP)) {
        if (ev->y > 74) {
            g_pad_x = ev->x - 64;
            if (g_pad_x < 16) g_pad_x = 16;
            if (g_pad_x > 656) g_pad_x = 656;
            st->need_redraw = 1;
            if (ev->type != TOUCH_TAP) return;
        }
    }

    if (ev->type != TOUCH_TAP) return;

    Rect b_back = {18, 14, 108, 46};
    if (rect_contains(b_back, ev->x, ev->y)) {
        if (g_mode == GI_MENU) {
            st->screen = SCREEN_HOME;
        } else {
            g_mode = GI_MENU;
            g_banner_until = 0;
        }
        st->need_redraw = 1;
        return;
    }

    if (g_mode == GI_MENU) {
        for (int i = 0; i < 8; i++) {
            if (rect_contains(gi_menu_rect(i), ev->x, ev->y)) {
                if (!game_island_consume_play(st)) return;
                if (i == 0) start_mole(st);
                else if (i == 1) start_color();
                else if (i == 2) start_memory();
                else if (i == 3) start_diff();
                else if (i == 4) start_ttt();
                else if (i == 5) start_blocks(st);
                else if (i == 6) st->screen = SCREEN_GAME;
                else if (i == 7) st->screen = SCREEN_MOTION_GAME;
                st->need_redraw = 1;
                return;
            }
        }
        return;
    }

    if (g_mode == GI_MOLE) {
        for (int i = 0; i < 9; i++) {
            int r = i / 3, c = i % 3;
            Rect hr = {210 + c * 190 - 70, 170 + r * 112 - 54, 140, 100};
            if (rect_contains(hr, ev->x, ev->y) && i == g_mole_idx) {
                g_mole_score++;
                g_mole_idx = rand() % 9;
                g_mole_next_ms = st->now_ms + 1350;
                if (g_mole_score >= 8) {
                    show_win(st, 0, "打地鼠过关！");
                    if (!game_island_consume_play(st)) return;
                    g_mole_score = 0;
                }
                st->need_redraw = 1;
                return;
            }
        }
    } else if (g_mode == GI_COLOR) {
        for (int i = 0; i < 4; i++) {
            int cx = 136 + i * 176, cy = 344;
            int dx = ev->x - cx, dy = ev->y - cy;
            if (dx * dx + dy * dy <= 66 * 66) {
                if (g_col_order[i] == g_col_target) {
                    g_col_score++;
                    if (g_col_score >= 5) {
                        show_win(st, 1, "色彩小达人！");
                        if (!game_island_consume_play(st)) return;
                        g_col_score = 0;
                    }
                    shuffle_colors();
                    st->need_redraw = 1;
                }
                return;
            }
        }
    } else if (g_mode == GI_MEMORY) {
        if (g_mem_hide_ms > 0) return;
        for (int i = 0; i < 8; i++) {
            int r = i / 4, c = i % 4;
            Rect cr = {96 + c * 158, 126 + r * 158, 134, 134};
            if (rect_contains(cr, ev->x, ev->y) && g_mem_state[i] == 0) {
                g_mem_state[i] = 1;
                if (g_mem_pick1 < 0) {
                    g_mem_pick1 = i;
                } else {
                    g_mem_pick2 = i;
                    if (g_mem_vals[g_mem_pick1] == g_mem_vals[g_mem_pick2]) {
                        g_mem_state[g_mem_pick1] = 2;
                        g_mem_state[g_mem_pick2] = 2;
                        g_mem_pick1 = g_mem_pick2 = -1;
                        int all = 1;
                        for (int k = 0; k < 8; k++) if (g_mem_state[k] != 2) all = 0;
                        if (all) {
                            show_win(st, 2, "记忆力超强！");
                            if (!game_island_consume_play(st)) return;
                            start_memory();
                        }
                    } else {
                        g_mem_hide_ms = st->now_ms + 700;
                    }
                }
                st->need_redraw = 1;
                return;
            }
        }
    } else if (g_mode == GI_DIFF) {
        for (int i = 0; i < 6; i++) {
            int r = i / 3, c = i % 3;
            Rect cr = {104 + c * 206, 146 + r * 148, 178, 124};
            if (rect_contains(cr, ev->x, ev->y) && i == g_diff_target) {
                g_diff_score++;
                if (g_diff_score >= 5) {
                    show_win(st, 3, "火眼金睛！");
                    if (!game_island_consume_play(st)) return;
                    g_diff_score = 0;
                }
                next_diff();
                st->need_redraw = 1;
                return;
            }
        }
    } else if (g_mode == GI_TTT) {
        if (g_ttt_over) {
            if (!game_island_consume_play(st)) return;
            start_ttt();
            st->need_redraw = 1;
            return;
        }
        for (int i = 0; i < 9; i++) {
            int r = i / 3, c = i % 3;
            Rect cr = {224 + c * 120, 130 + r * 112, 110, 102};
            if (rect_contains(cr, ev->x, ev->y) && g_ttt[i] == 0) {
                g_ttt[i] = 1;
                if (ttt_check_win(1)) {
                    g_ttt_over = 1;
                    show_win(st, 4, "宝宝赢啦！");
                } else {
                    int empty[9], ne = 0;
                    for (int k = 0; k < 9; k++) if (g_ttt[k] == 0) empty[ne++] = k;
                    if (ne == 0) {
                        g_ttt_over = 3;
                    } else {
                        int pick = empty[rand() % ne];
                        g_ttt[pick] = 2;
                        if (ttt_check_win(2)) g_ttt_over = 2;
                    }
                }
                st->need_redraw = 1;
                return;
            }
        }
    }
}
