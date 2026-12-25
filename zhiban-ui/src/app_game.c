#include "apps.h"
#include "sound_fx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern int game_island_consume_play(AppState *st);

#define MUYU_PATH "/mnt/udisk/muyu.txt"

/* 0=2048, 1=Breakout, 2=Snake, 3=Gomoku, 4=Wooden Fish */
static int g_mode = 0;

/* --- 2048 State --- */
static int g_board[4][4];
static int g_score_2048 = 0;
static int g_best_2048 = 0;
static int g_game_over_2048 = 0;

/* --- Breakout State --- */
#define BRK_ROWS 5
#define BRK_COLS 8
static uint8_t g_bricks[BRK_ROWS][BRK_COLS];
static float g_ball_x, g_ball_y, g_ball_vx, g_ball_vy;
static int g_paddle_x, g_paddle_w;
static int g_brk_score = 0;
static int g_brk_lives = 3;
static int g_brk_paused = 0;
static int g_brk_over = 0;
static uint64_t g_last_brk_ms = 0;

/* --- Snake State --- */
#define SNK_W 20
#define SNK_H 13
static int g_snk_x[SNK_W * SNK_H];
static int g_snk_y[SNK_W * SNK_H];
static int g_snk_len = 4;
static int g_snk_dir = 1; /* 0=up,1=right,2=down,3=left */
static int g_snk_next_dir = 1;
static int g_snk_fx = 12, g_snk_fy = 6;
static int g_snk_score = 0;
static int g_snk_best = 0;
static int g_snk_over = 0;
static uint64_t g_last_snk_ms = 0;

/* --- Gomoku (11x11) --- */
#define GM_N 11
static uint8_t g_gm[GM_N][GM_N]; /* 0=empty, 1=player(black), 2=AI(white) */
static int g_gm_hist_r[GM_N * GM_N];
static int g_gm_hist_c[GM_N * GM_N];
static int g_gm_moves = 0;
static int g_gm_winner = 0; /* 0=none,1=player,2=AI,3=draw */

/* --- Electronic Wooden Fish (Muyu) --- */
static long g_muyu_count = 0;
static int g_muyu_date = 0;
static int g_muyu_bounce = 0;
static int g_muyu_auto = 0;
static uint64_t g_last_muyu_ms = 0;

/* ================== 2048 ================== */
static void spawn_tile(void) {
    int empty_r[16], empty_c[16], cnt = 0;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (g_board[r][c] == 0) {
                empty_r[cnt] = r; empty_c[cnt] = c; cnt++;
            }
        }
    }
    if (cnt == 0) return;
    int pick = rand() % cnt;
    g_board[empty_r[pick]][empty_c[pick]] = (rand() % 10 == 0) ? 4 : 2;
}

static int check_2048_over(void) {
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (g_board[r][c] == 0) return 0;
            if (r + 1 < 4 && g_board[r][c] == g_board[r + 1][c]) return 0;
            if (c + 1 < 4 && g_board[r][c] == g_board[r][c + 1]) return 0;
        }
    }
    return 1;
}

static void reset_2048(void) {
    memset(g_board, 0, sizeof(g_board));
    g_score_2048 = 0;
    g_game_over_2048 = 0;
    spawn_tile();
    spawn_tile();
}

static int slide_line(int *line) {
    int moved = 0, tmp[4] = {0, 0, 0, 0}, idx = 0;
    for (int i = 0; i < 4; i++) if (line[i] != 0) tmp[idx++] = line[i];
    for (int i = 0; i < 3; i++) {
        if (tmp[i] != 0 && tmp[i] == tmp[i + 1]) {
            tmp[i] *= 2;
            g_score_2048 += tmp[i];
            if (g_score_2048 > g_best_2048) g_best_2048 = g_score_2048;
            for (int j = i + 1; j < 3; j++) tmp[j] = tmp[j + 1];
            tmp[3] = 0;
        }
    }
    for (int i = 0; i < 4; i++) {
        if (line[i] != tmp[i]) moved = 1;
        line[i] = tmp[i];
    }
    return moved;
}

static void move_2048(int dir) {
    if (g_game_over_2048) return;
    int moved = 0, line[4];
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            if (dir == 0) line[j] = g_board[i][j];
            else if (dir == 1) line[j] = g_board[i][3 - j];
            else if (dir == 2) line[j] = g_board[j][i];
            else line[j] = g_board[3 - j][i];
        }
        if (slide_line(line)) moved = 1;
        for (int j = 0; j < 4; j++) {
            if (dir == 0) g_board[i][j] = line[j];
            else if (dir == 1) g_board[i][3 - j] = line[j];
            else if (dir == 2) g_board[j][i] = line[j];
            else g_board[3 - j][i] = line[j];
        }
    }
    if (moved) {
        spawn_tile();
        g_game_over_2048 = check_2048_over();
    }
}

/* ================== Breakout ================== */
static void get_brk_field(Rect *field) {
    int w = gfx_width(), h = gfx_height();
    *field = (Rect){20, TOPBAR_H + 62, w - 40, h - TOPBAR_H - 76};
}

static void reset_ball(const Rect *f) {
    g_ball_x = (float)(f->x + f->w / 2);
    g_ball_y = (float)(f->y + f->h - 50);
    g_ball_vx = 4.2f;
    g_ball_vy = -4.6f;
}

static void reset_breakout(void) {
    Rect f;
    get_brk_field(&f);
    memset(g_bricks, 1, sizeof(g_bricks));
    g_brk_score = 0;
    g_brk_lives = 3;
    g_brk_over = 0;
    g_brk_paused = 0;
    g_paddle_w = f.w / 5;
    if (g_paddle_w < 84) g_paddle_w = 84;
    g_paddle_x = f.x + (f.w - g_paddle_w) / 2;
    reset_ball(&f);
}

/* ================== Snake ================== */
static void spawn_snk_food(void) {
    int free_x[SNK_W * SNK_H], free_y[SNK_W * SNK_H], nfree = 0;
    uint8_t occ[SNK_H][SNK_W];
    memset(occ, 0, sizeof(occ));
    for (int i = 0; i < g_snk_len; i++) {
        if (g_snk_x[i] >= 0 && g_snk_x[i] < SNK_W && g_snk_y[i] >= 0 && g_snk_y[i] < SNK_H)
            occ[g_snk_y[i]][g_snk_x[i]] = 1;
    }
    for (int y = 0; y < SNK_H; y++) {
        for (int x = 0; x < SNK_W; x++) {
            if (!occ[y][x]) { free_x[nfree] = x; free_y[nfree] = y; nfree++; }
        }
    }
    if (nfree == 0) {
        g_snk_over = 2; /* 满格通关 */
        return;
    }
    int pick = rand() % nfree;
    g_snk_fx = free_x[pick];
    g_snk_fy = free_y[pick];
}

static void reset_snake(void) {
    g_snk_len = 4;
    for (int i = 0; i < g_snk_len; i++) {
        g_snk_x[i] = 8 - i;
        g_snk_y[i] = 6;
    }
    g_snk_dir = 1;
    g_snk_next_dir = 1;
    g_snk_score = 0;
    g_snk_over = 0;
    spawn_snk_food();
}

static void set_snake_dir(int d) {
    if ((g_snk_dir + 2) % 4 != d) g_snk_next_dir = d;
}

/* ================== Gomoku ================== */
static void reset_gomoku(void) {
    memset(g_gm, 0, sizeof(g_gm));
    g_gm_moves = 0;
    g_gm_winner = 0;
}

static int gm_check_win(int r, int c, uint8_t side) {
    const int dr[4] = {0, 1, 1, 1};
    const int dc[4] = {1, 0, 1, -1};
    for (int d = 0; d < 4; d++) {
        int cnt = 1;
        for (int s = 1; s < 5; s++) {
            int nr = r + dr[d] * s, nc = c + dc[d] * s;
            if (nr < 0 || nr >= GM_N || nc < 0 || nc >= GM_N || g_gm[nr][nc] != side) break;
            cnt++;
        }
        for (int s = 1; s < 5; s++) {
            int nr = r - dr[d] * s, nc = c - dc[d] * s;
            if (nr < 0 || nr >= GM_N || nc < 0 || nc >= GM_N || g_gm[nr][nc] != side) break;
            cnt++;
        }
        if (cnt >= 5) return 1;
    }
    return 0;
}

static int gm_eval_pos(int r, int c, uint8_t side) {
    const int dr[4] = {0, 1, 1, 1};
    const int dc[4] = {1, 0, 1, -1};
    int score = 0;
    for (int d = 0; d < 4; d++) {
        int len = 1, open = 0;
        for (int s = 1; s < 5; s++) {
            int nr = r + dr[d] * s, nc = c + dc[d] * s;
            if (nr < 0 || nr >= GM_N || nc < 0 || nc >= GM_N) break;
            if (g_gm[nr][nc] == side) len++;
            else { if (g_gm[nr][nc] == 0) open++; break; }
        }
        for (int s = 1; s < 5; s++) {
            int nr = r - dr[d] * s, nc = c - dc[d] * s;
            if (nr < 0 || nr >= GM_N || nc < 0 || nc >= GM_N) break;
            if (g_gm[nr][nc] == side) len++;
            else { if (g_gm[nr][nc] == 0) open++; break; }
        }
        if (len >= 5) score += 100000;
        else if (len == 4 && open == 2) score += 12000;
        else if (len == 4 && open == 1) score += 2500;
        else if (len == 3 && open == 2) score += 1800;
        else if (len == 3 && open == 1) score += 200;
        else if (len == 2 && open == 2) score += 150;
        else if (len == 2 && open == 1) score += 30;
        else score += 5;
    }
    return score;
}

static void gm_ai_move(void) {
    if (g_gm_winner || g_gm_moves >= GM_N * GM_N) return;
    int best_r = -1, best_c = -1, best_val = -1;
    for (int r = 0; r < GM_N; r++) {
        for (int c = 0; c < GM_N; c++) {
            if (g_gm[r][c] != 0) continue;
            int atk = gm_eval_pos(r, c, 2);
            int def = gm_eval_pos(r, c, 1);
            int center = 10 - (abs(r - GM_N / 2) + abs(c - GM_N / 2));
            int val = atk + (def * 9) / 10 + center;
            if (val > best_val) {
                best_val = val;
                best_r = r;
                best_c = c;
            }
        }
    }
    if (best_r >= 0) {
        g_gm[best_r][best_c] = 2;
        g_gm_hist_r[g_gm_moves] = best_r;
        g_gm_hist_c[g_gm_moves] = best_c;
        g_gm_moves++;
        if (gm_check_win(best_r, best_c, 2)) g_gm_winner = 2;
        else if (g_gm_moves >= GM_N * GM_N) g_gm_winner = 3;
    }
}

/* ================== Muyu ================== */
static int muyu_today(void) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    return (tmv.tm_year + 1900) * 10000 + (tmv.tm_mon + 1) * 100 + tmv.tm_mday;
}

static void save_muyu(void) {
    FILE *f = fopen(MUYU_PATH, "w");
    if (f) {
        fprintf(f, "%d %ld\n", g_muyu_date, g_muyu_count);
        fclose(f);
    }
}

static void muyu_roll_day(void) {
    int today = muyu_today();
    if (g_muyu_date != today) {
        g_muyu_date = today;
        g_muyu_count = 0;
        save_muyu();
    }
}

static void load_muyu(void) {
    g_muyu_date = muyu_today();
    g_muyu_count = 0;
    FILE *f = fopen(MUYU_PATH, "r");
    if (f) {
        int d = 0;
        long c = 0;
        int n = fscanf(f, "%d %ld", &d, &c);
        fclose(f);
        if (n == 2) {
            if (d == g_muyu_date) g_muyu_count = c;
            else { g_muyu_count = 0; save_muyu(); }
        } else if (n == 1) {
            g_muyu_count = (long)d;
        }
    }
}

static void tap_muyu(void) {
    muyu_roll_day();
    g_muyu_count++;
    g_muyu_bounce = 6;
    if ((g_muyu_count % 5) == 0) save_muyu();
    sound_fx_play(SFX_MUYU);
}

/* ================== Layout ================== */
static void get_tab_rects(Rect tabs[5], Rect *btn_reset) {
    int w = gfx_width();
    int y = TOPBAR_H + 8;
    int total_w = w - 16 - 134;
    int seg = total_w / 5;
    for (int i = 0; i < 5; i++) {
        tabs[i] = (Rect){16 + i * seg, y, seg, 50};
    }
    *btn_reset = (Rect){w - 126, y, 110, 50};
}

void game_init(void) {
    reset_2048();
    reset_breakout();
    reset_snake();
    reset_gomoku();
    load_muyu();
}

void game_shutdown(void) {
    save_muyu();
}

void game_handle_event(AppState *st, const TouchEvent *ev) {
    if (g_mode == 1 && (ev->type == TOUCH_DOWN || ev->type == TOUCH_MOVE)) {
        Rect f;
        get_brk_field(&f);
        if (ev->y >= TOPBAR_H + 48) {
            int nx = ev->x - g_paddle_w / 2;
            if (nx < f.x) nx = f.x;
            if (nx + g_paddle_w > f.x + f.w) nx = f.x + f.w - g_paddle_w;
            g_paddle_x = nx;
            st->need_redraw = 1;
        }
    }

    if (g_mode == 0) {
        if (ev->type == TOUCH_SWIPE_LEFT)  { move_2048(0); st->need_redraw = 1; return; }
        if (ev->type == TOUCH_SWIPE_RIGHT) { move_2048(1); st->need_redraw = 1; return; }
        if (ev->type == TOUCH_SWIPE_UP)    { move_2048(2); st->need_redraw = 1; return; }
        if (ev->type == TOUCH_SWIPE_DOWN)  { move_2048(3); st->need_redraw = 1; return; }
    } else if (g_mode == 2) {
        if (ev->type == TOUCH_SWIPE_UP)    { set_snake_dir(0); return; }
        if (ev->type == TOUCH_SWIPE_RIGHT) { set_snake_dir(1); return; }
        if (ev->type == TOUCH_SWIPE_DOWN)  { set_snake_dir(2); return; }
        if (ev->type == TOUCH_SWIPE_LEFT)  { set_snake_dir(3); return; }
    }

    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    Rect tabs[5], brst;
    get_tab_rects(tabs, &brst);
    for (int i = 0; i < 5; i++) {
        if (rect_contains(tabs[i], ev->x, ev->y)) {
            if (i != g_mode) {
                if (!game_island_consume_play(st)) return;
                g_mode = i;
                if (i == 1) reset_breakout();
            }
            st->need_redraw = 1;
            return;
        }
    }
    if (rect_contains(brst, ev->x, ev->y)) {
        if (g_mode != 4 && !game_island_consume_play(st)) return;
        if (g_mode == 0) reset_2048();
        else if (g_mode == 1) reset_breakout();
        else if (g_mode == 2) reset_snake();
        else if (g_mode == 3) reset_gomoku();
        else { g_muyu_count = 0; save_muyu(); }
        st->need_redraw = 1;
        return;
    }

    int w = gfx_width(), h = gfx_height();
    if (g_mode == 0) {
        int pad_cx = (w >= h) ? (w - 170) : (w / 2);
        int pad_cy = (w >= h) ? (TOPBAR_H + 260) : (h - 110);
        Rect b_up    = {pad_cx - 38, pad_cy - 86, 76, 56};
        Rect b_down  = {pad_cx - 38, pad_cy + 30, 76, 56};
        Rect b_left  = {pad_cx - 116, pad_cy - 28, 76, 56};
        Rect b_right = {pad_cx + 40, pad_cy - 28, 76, 56};
        if (rect_contains(b_left, ev->x, ev->y)) move_2048(0);
        else if (rect_contains(b_right, ev->x, ev->y)) move_2048(1);
        else if (rect_contains(b_up, ev->x, ev->y)) move_2048(2);
        else if (rect_contains(b_down, ev->x, ev->y)) move_2048(3);
        st->need_redraw = 1;
    } else if (g_mode == 1) {
        if (g_brk_over) {
            if (!game_island_consume_play(st)) return;
            reset_breakout();
            st->need_redraw = 1;
        }
    } else if (g_mode == 2) {
        int pad_cx = w - 126, pad_cy = TOPBAR_H + 264;
        Rect b_up    = {pad_cx - 36, pad_cy - 84, 72, 54};
        Rect b_down  = {pad_cx - 36, pad_cy + 30, 72, 54};
        Rect b_left  = {pad_cx - 108, pad_cy - 27, 72, 54};
        Rect b_right = {pad_cx + 36, pad_cy - 27, 72, 54};
        if (g_snk_over) {
            if (!game_island_consume_play(st)) return;
            reset_snake();
        }
        else if (rect_contains(b_up, ev->x, ev->y)) set_snake_dir(0);
        else if (rect_contains(b_right, ev->x, ev->y)) set_snake_dir(1);
        else if (rect_contains(b_down, ev->x, ev->y)) set_snake_dir(2);
        else if (rect_contains(b_left, ev->x, ev->y)) set_snake_dir(3);
        st->need_redraw = 1;
    } else if (g_mode == 3) {
        Rect b_undo = {w - 220, h - 78, 170, 50};
        if (rect_contains(b_undo, ev->x, ev->y)) {
            if (g_gm_winner) {
                if (!game_island_consume_play(st)) return;
                reset_gomoku();
                st->need_redraw = 1;
                return;
            }
            int undo = 2;
            while (undo-- > 0 && g_gm_moves > 0) {
                g_gm_moves--;
                g_gm[g_gm_hist_r[g_gm_moves]][g_gm_hist_c[g_gm_moves]] = 0;
            }
            g_gm_winner = 0;
            st->need_redraw = 1;
            return;
        }
        if (g_gm_winner) {
            if (!game_island_consume_play(st)) return;
            reset_gomoku();
            st->need_redraw = 1;
            return;
        }
        int cell = 31;
        int bx = 56, by = TOPBAR_H + 74;
        int c = (ev->x - bx + cell / 2) / cell;
        int r = (ev->y - by + cell / 2) / cell;
        if (r >= 0 && r < GM_N && c >= 0 && c < GM_N && g_gm[r][c] == 0) {
            g_gm[r][c] = 1;
            g_gm_hist_r[g_gm_moves] = r;
            g_gm_hist_c[g_gm_moves] = c;
            g_gm_moves++;
            if (gm_check_win(r, c, 1)) g_gm_winner = 1;
            else if (g_gm_moves >= GM_N * GM_N) g_gm_winner = 3;
            else gm_ai_move();
            st->need_redraw = 1;
        }
    } else if (g_mode == 4) {
        Rect b_auto = {w - 200, h - 76, 170, 48};
        if (rect_contains(b_auto, ev->x, ev->y)) {
            g_muyu_auto = !g_muyu_auto;
        } else {
            tap_muyu();
        }
        st->need_redraw = 1;
    }
}

void game_tick(AppState *st) {
    if (g_mode == 1 && !g_brk_paused && !g_brk_over) {
        if (st->now_ms - g_last_brk_ms < 16) return;
        g_last_brk_ms = st->now_ms;

        Rect f;
        get_brk_field(&f);
        g_ball_x += g_ball_vx;
        g_ball_y += g_ball_vy;

        const int br = 8;
        if (g_ball_x - br < f.x) { g_ball_x = (float)(f.x + br); g_ball_vx = -g_ball_vx; }
        if (g_ball_x + br > f.x + f.w) { g_ball_x = (float)(f.x + f.w - br); g_ball_vx = -g_ball_vx; }
        if (g_ball_y - br < f.y) { g_ball_y = (float)(f.y + br); g_ball_vy = -g_ball_vy; }

        int py = f.y + f.h - 28;
        if (g_ball_vy > 0 &&
            g_ball_y + br >= py && g_ball_y - br <= py + 14 &&
            g_ball_x >= g_paddle_x - 6 && g_ball_x <= g_paddle_x + g_paddle_w + 6) {
            g_ball_y = (float)(py - br);
            float rel = ((g_ball_x - (g_paddle_x + g_paddle_w * 0.5f)) / (g_paddle_w * 0.5f));
            g_ball_vx = rel * 5.6f;
            if (g_ball_vx > -1.0f && g_ball_vx < 1.0f) g_ball_vx = (rel >= 0) ? 1.5f : -1.5f;
            g_ball_vy = -g_ball_vy;
        }

        int bw = (f.w - 20) / BRK_COLS;
        int bh = 22, bx0 = f.x + 10, by0 = f.y + 40;
        int alive_cnt = 0, hit_done = 0;
        for (int r = 0; r < BRK_ROWS; r++) {
            for (int c = 0; c < BRK_COLS; c++) {
                if (!g_bricks[r][c]) continue;
                alive_cnt++;
                if (hit_done) continue;
                int rx = bx0 + c * bw + 3, ry = by0 + r * (bh + 6), rw = bw - 6;
                if (g_ball_x + br >= rx && g_ball_x - br <= rx + rw &&
                    g_ball_y + br >= ry && g_ball_y - br <= ry + bh) {
                    g_bricks[r][c] = 0;
                    g_brk_score += 10 * (BRK_ROWS - r);
                    g_ball_vy = -g_ball_vy;
                    hit_done = 1;
                }
            }
        }
        if (alive_cnt == 0) { memset(g_bricks, 1, sizeof(g_bricks)); reset_ball(&f); }
        if (g_ball_y - br > f.y + f.h) {
            g_brk_lives--;
            if (g_brk_lives <= 0) g_brk_over = 1;
            else reset_ball(&f);
        }
        st->need_redraw = 1;
    } else if (g_mode == 2 && !g_snk_over) {
        if (st->now_ms - g_last_snk_ms < 150) return;
        g_last_snk_ms = st->now_ms;

        g_snk_dir = g_snk_next_dir;
        int nx = g_snk_x[0], ny = g_snk_y[0];
        if (g_snk_dir == 0) ny--;
        else if (g_snk_dir == 1) nx++;
        else if (g_snk_dir == 2) ny++;
        else nx--;

        if (nx < 0 || nx >= SNK_W || ny < 0 || ny >= SNK_H) {
            g_snk_over = 1; st->need_redraw = 1; return;
        }
        for (int i = 0; i < g_snk_len - 1; i++) {
            if (g_snk_x[i] == nx && g_snk_y[i] == ny) {
                g_snk_over = 1; st->need_redraw = 1; return;
            }
        }

        int ate = (nx == g_snk_fx && ny == g_snk_fy);
        if (ate && g_snk_len < SNK_W * SNK_H) g_snk_len++;
        for (int i = g_snk_len - 1; i > 0; i--) {
            g_snk_x[i] = g_snk_x[i - 1];
            g_snk_y[i] = g_snk_y[i - 1];
        }
        g_snk_x[0] = nx;
        g_snk_y[0] = ny;
        if (ate) {
            g_snk_score += 10;
            if (g_snk_score > g_snk_best) g_snk_best = g_snk_score;
            spawn_snk_food();
            sound_fx_play(SFX_DING);
        }
        st->need_redraw = 1;
    } else if (g_mode == 4) {
        if (g_muyu_auto && st->now_ms - g_last_muyu_ms >= 900) {
            g_last_muyu_ms = st->now_ms;
            tap_muyu();
            st->need_redraw = 1;
        }
        if (g_muyu_bounce > 0 && st->now_ms - g_last_brk_ms >= 35) {
            g_last_brk_ms = st->now_ms;
            g_muyu_bounce--;
            st->need_redraw = 1;
        }
    }
}

static uint16_t tile_color(int v) {
    switch (v) {
        case 0:    return rgb565(234, 229, 218);
        case 2:    return rgb565(238, 228, 218);
        case 4:    return rgb565(237, 224, 200);
        case 8:    return rgb565(242, 177, 121);
        case 16:   return rgb565(245, 149, 99);
        case 32:   return rgb565(246, 124, 95);
        case 64:   return rgb565(246, 94, 59);
        case 128:  return rgb565(237, 207, 114);
        case 256:  return rgb565(237, 204, 97);
        case 512:  return rgb565(237, 200, 80);
        case 1024: return rgb565(237, 197, 63);
        default:   return rgb565(237, 194, 46);
    }
}

void game_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "经典游戏厅 (5合一)", 1);

    Rect tabs[5], brst;
    get_tab_rects(tabs, &brst);
    const char *tnames[5] = {"2048", "打砖块", "贪吃蛇", "五子棋", "电子木鱼"};
    ui_segmented((Rect){tabs[0].x, tabs[0].y, tabs[4].x + tabs[4].w - tabs[0].x, tabs[0].h},
                 tnames, 5, g_mode, 16);
    ui_btn(brst, g_mode == 4 ? "清零" : "重来", UI_BTN_GHOST, 0, 16);
    int w = gfx_width(), h = gfx_height();

    if (g_mode == 0) {
        int bsize = 342;
        int bx = 36, by = TOPBAR_H + 62;
        gfx_fill_round_rect(bx, by, bsize, bsize, 14, UI->surface_alt);
        int gap = 10, cell = (bsize - gap * 5) / 4;
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                int v = g_board[r][c];
                int cx = bx + gap + c * (cell + gap), cy = by + gap + r * (cell + gap);
                gfx_fill_round_rect(cx, cy, cell, cell, 8, tile_color(v));
                if (v > 0) {
                    char num[12]; snprintf(num, sizeof(num), "%d", v);
                    uint16_t tc = (v <= 4) ? rgb565(60, 50, 40) : rgb565(255, 255, 255);
                    int fs = (v >= 1000) ? 22 : (v >= 100 ? 26 : 30);
                    gfx_draw_text_centered((Rect){cx, cy, cell, cell}, num, fs, tc);
                }
            }
        }
        int ix = bx + bsize + 30, iy = by;
        char s1[48], s2[48];
        snprintf(s1, sizeof(s1), "当前得分: %d", g_score_2048);
        snprintf(s2, sizeof(s2), "最高纪录: %d", g_best_2048);
        gfx_draw_text(ix, iy, s1, 21, UI->ink);
        gfx_draw_text(ix, iy + 32, s2, 16, UI->muted);
        gfx_draw_text(ix, iy + 58, "滑动棋盘或点方向键", 14, UI->muted);

        int pad_cx = w - 170, pad_cy = TOPBAR_H + 260;
        Rect b_up = {pad_cx - 38, pad_cy - 86, 76, 56}, b_dn = {pad_cx - 38, pad_cy + 30, 76, 56};
        Rect b_lt = {pad_cx - 116, pad_cy - 28, 76, 56}, b_rt = {pad_cx + 40, pad_cy - 28, 76, 56};
        ui_btn(b_up, "上", UI_BTN_QUIET, 0, 20);
        ui_btn(b_dn, "下", UI_BTN_QUIET, 0, 20);
        ui_btn(b_lt, "左", UI_BTN_QUIET, 0, 20);
        ui_btn(b_rt, "右", UI_BTN_QUIET, 0, 20);

        if (g_game_over_2048) {
            Rect ob = {bx + 40, by + bsize / 2 - 36, bsize - 80, 72};
            gfx_fill_round_rect(ob.x, ob.y, ob.w, ob.h, 12, COL_ROSE);
            gfx_draw_text_centered(ob, "游戏结束，点重来", 20, rgb565(255, 255, 255));
        }
    } else if (g_mode == 1) {
        Rect f;
        get_brk_field(&f);
        gfx_fill_round_rect(f.x, f.y, f.w, f.h, 12, UI->surface_alt);

        char hud[64];
        snprintf(hud, sizeof(hud), "得分: %d   生命: %d   拖动底部挡板接球", g_brk_score, g_brk_lives);
        gfx_draw_text(f.x + 12, f.y + 8, hud, 15, UI->ink_soft);

        const uint16_t row_cols[BRK_ROWS] = {COL_ROSE, COL_AMBER, COL_EMERALD, COL_CYAN, COL_BLUE};
        int bw = (f.w - 20) / BRK_COLS, bh = 22, bx0 = f.x + 10, by0 = f.y + 40;
        for (int r = 0; r < BRK_ROWS; r++) {
            for (int c = 0; c < BRK_COLS; c++) {
                if (!g_bricks[r][c]) continue;
                gfx_fill_round_rect(bx0 + c * bw + 3, by0 + r * (bh + 6), bw - 6, bh, 4, row_cols[r]);
            }
        }
        int py = f.y + f.h - 28;
        gfx_fill_round_rect(g_paddle_x, py, g_paddle_w, 14, 7, COL_TEXT);
        gfx_fill_circle((int)g_ball_x, (int)g_ball_y, 8, COL_AMBER);
        if (g_brk_over) {
            Rect over = {f.x + f.w / 2 - 150, f.y + f.h / 2 - 36, 300, 72};
            gfx_fill_round_rect(over.x, over.y, over.w, over.h, 12, COL_ROSE);
            gfx_draw_text_centered(over, "游戏结束 · 点击屏幕重来", 20, rgb565(255, 255, 255));
        }
    } else if (g_mode == 2) {
        int cs = 26;
        int fx = 24, fy = TOPBAR_H + 64;
        int fw = SNK_W * cs, fh = SNK_H * cs;
        gfx_fill_round_rect(fx, fy, fw, fh, 12, UI->surface_alt);

        /* Food */
        gfx_fill_circle(fx + g_snk_fx * cs + cs / 2, fy + g_snk_fy * cs + cs / 2, cs / 2 - 3, COL_AMBER);
        /* Snake */
        for (int i = 0; i < g_snk_len; i++) {
            uint16_t sc = (i == 0) ? COL_CYAN : COL_EMERALD;
            gfx_fill_round_rect(fx + g_snk_x[i] * cs + 2, fy + g_snk_y[i] * cs + 2, cs - 4, cs - 4, 6, sc);
        }

        char s1[32], s2[32];
        snprintf(s1, sizeof(s1), "得分: %d", g_snk_score);
        snprintf(s2, sizeof(s2), "最高: %d", g_snk_best);
        gfx_draw_text(fx + fw + 22, fy + 8, s1, 21, UI->ink);
        gfx_draw_text(fx + fw + 22, fy + 40, s2, 16, UI->muted);

        int pad_cx = w - 126, pad_cy = TOPBAR_H + 264;
        Rect b_up = {pad_cx - 36, pad_cy - 84, 72, 54}, b_dn = {pad_cx - 36, pad_cy + 30, 72, 54};
        Rect b_lt = {pad_cx - 108, pad_cy - 27, 72, 54}, b_rt = {pad_cx + 36, pad_cy - 27, 72, 54};
        ui_btn(b_up, "上", UI_BTN_QUIET, 0, 20);
        ui_btn(b_dn, "下", UI_BTN_QUIET, 0, 20);
        ui_btn(b_lt, "左", UI_BTN_QUIET, 0, 20);
        ui_btn(b_rt, "右", UI_BTN_QUIET, 0, 20);

        if (g_snk_over) {
            Rect ob = {fx + fw / 2 - 150, fy + fh / 2 - 36, 300, 72};
            gfx_fill_round_rect(ob.x, ob.y, ob.w, ob.h, 12, g_snk_over == 2 ? COL_EMERALD : COL_ROSE);
            gfx_draw_text_centered(ob, g_snk_over == 2 ? "满格通关 · 点击重玩" : "撞墙啦 · 点击重玩",
                                   20, rgb565(255, 255, 255));
        }
    } else if (g_mode == 3) {
        int cell = 31;
        int bx = 56, by = TOPBAR_H + 74;
        int bsz = (GM_N - 1) * cell;
        gfx_fill_round_rect(bx - 22, by - 18, bsz + 44, bsz + 36, 14, rgb565(202, 162, 102));
        for (int i = 0; i < GM_N; i++) {
            gfx_draw_line(bx, by + i * cell, bx + bsz, by + i * cell, 1, rgb565(92, 68, 36));
            gfx_draw_line(bx + i * cell, by, bx + i * cell, by + bsz, 1, rgb565(92, 68, 36));
        }
        gfx_fill_circle(bx + 5 * cell, by + 5 * cell, 4, rgb565(60, 40, 20));
        for (int r = 0; r < GM_N; r++) {
            for (int c = 0; c < GM_N; c++) {
                if (g_gm[r][c] == 0) continue;
                int px = bx + c * cell, py = by + r * cell;
                uint16_t sc = (g_gm[r][c] == 1) ? rgb565(20, 24, 30) : rgb565(244, 246, 250);
                gfx_fill_circle(px, py, 13, sc);
                if (g_gm_moves > 0 && g_gm_hist_r[g_gm_moves - 1] == r && g_gm_hist_c[g_gm_moves - 1] == c) {
                    gfx_fill_circle(px, py, 4, COL_ROSE);
                }
            }
        }
        int rx = bx + bsz + 46;
        gfx_fill_round_rect_alpha(rx, TOPBAR_H + 64, w - rx - 24, h - TOPBAR_H - 80, 16, COL_CARD, 200);
        gfx_draw_text(rx + 20, TOPBAR_H + 86, "11x11 人机对弈", 24, COL_TEXT);
        gfx_draw_text(rx + 20, TOPBAR_H + 124, "黑棋: 玩家   白棋: 小智AI", 19, COL_MUTED);
        const char *st_s = (g_gm_winner == 1) ? "恭喜你获胜！" :
                           (g_gm_winner == 2) ? "小智 AI 获胜！" :
                           (g_gm_winner == 3) ? "棋逢对手 · 平局" : "请点击棋盘交叉点落子";
        gfx_draw_text(rx + 20, TOPBAR_H + 176, st_s, 23,
                      g_gm_winner == 1 ? COL_EMERALD : (g_gm_winner == 2 ? COL_ROSE : COL_AMBER));

        Rect b_undo = {w - 220, h - 78, 170, 50};
        gfx_fill_round_rect_alpha(b_undo.x, b_undo.y, b_undo.w, b_undo.h, 12, COL_BLUE, 225);
        gfx_draw_text_centered(b_undo, g_gm_winner ? "再来一局" : "悔棋一步", 21, COL_TEXT);
    } else {
        muyu_roll_day();
        int cx = w / 2, cy = TOPBAR_H + 260;
        char cnt_s[48];
        snprintf(cnt_s, sizeof(cnt_s), "今日累计功德: %ld", g_muyu_count);
        gfx_draw_text_centered((Rect){40, TOPBAR_H + 64, w - 80, 42}, cnt_s, 30, COL_AMBER);

        int scale_off = g_muyu_bounce > 0 ? 5 : 0;
        int rw = 98 - scale_off;
        /* Tactile vector Wooden Fish */
        gfx_fill_circle(cx, cy, rw, rgb565(146, 94, 46));
        gfx_stroke_circle(cx, cy, rw - 6, 4, rgb565(217, 165, 96));
        gfx_fill_round_rect(cx - rw + 14, cy - 6, rw + 10, 14, 7, rgb565(42, 24, 12));
        gfx_fill_circle(cx - rw / 2 + 12, cy - 26, 11, rgb565(245, 208, 140));
        gfx_draw_text_centered((Rect){cx - 70, cy + 24, 140, 32}, "点击敲击", 22, rgb565(255, 255, 255));

        if (g_muyu_bounce > 0) {
            /* 标题底边在 TOPBAR_H+106=172，木鱼顶边在 cy-rw=228，飘字完全落在 184..220 无重叠 */
            gfx_draw_text_centered((Rect){cx - 80, TOPBAR_H + 116 + g_muyu_bounce * 2, 160, 32},
                                   "功德 +1", 24, COL_EMERALD);
        }

        Rect b_auto = {w - 200, h - 76, 170, 48};
        gfx_fill_round_rect_alpha(b_auto.x, b_auto.y, b_auto.w, b_auto.h, 12,
                                  g_muyu_auto ? COL_EMERALD : COL_CARD, 225);
        gfx_draw_text_centered(b_auto, g_muyu_auto ? "自动敲击: 开" : "自动敲击: 关", 20,
                               g_muyu_auto ? rgb565(255, 255, 255) : UI->ink);
    }
}
