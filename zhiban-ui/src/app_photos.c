#include "apps.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_LINEAR
#include "stb_image.h"

#define MAX_PHOTOS 24
#define PHOTO_W 800
#define PHOTO_H 480

typedef struct {
    char title[64];
    char path[256];
    int builtin_id; /* >= 0 if built-in artwork */
    dev_t dev;
    ino_t ino;
} PhotoItem;

static PhotoItem g_photos[MAX_PHOTOS];
static int g_photo_count = 0;
static int g_photo_idx = 0;
static int g_auto_play = 1;
static int g_clock_overlay = 1;
static int g_fullscreen = 0;
static uint64_t g_last_slide_ms = 0;
static uint64_t g_last_clk_check_ms = 0;
static int g_last_clk_min = -1;

static uint16_t *g_img_buf = NULL;
static int g_loaded_idx = -1;
static int g_img_w = 0, g_img_h = 0;
static char g_photo_err[128] = "";

static int photo_exists(const char *path, dev_t dev, ino_t ino) {
    for (int i = 0; i < g_photo_count; i++) {
        if (strcasecmp(g_photos[i].path, path) == 0) return 1;
        if (ino != 0 && g_photos[i].ino == ino && g_photos[i].dev == dev) return 1;
    }
    return 0;
}

static void scan_photos(void) {
    g_photo_count = 0;
    const char *dirs[4] = {"/mnt/udisk/photos", "/mnt/card/Photos", "/mnt/card/photos", "/mnt/card"};
    for (int di = 0; di < 4; di++) {
        DIR *d = opendir(dirs[di]);
        if (!d) continue;
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && g_photo_count < MAX_PHOTOS) {
            if (ent->d_name[0] == '.') continue;
            size_t n = strlen(ent->d_name);
            if ((n > 4 && (strcasecmp(ent->d_name + n - 4, ".jpg") == 0 ||
                           strcasecmp(ent->d_name + n - 4, ".png") == 0 ||
                           strcasecmp(ent->d_name + n - 4, ".bmp") == 0)) ||
                (n > 5 && strcasecmp(ent->d_name + n - 5, ".jpeg") == 0)) {
                char full[256];
                snprintf(full, sizeof(full), "%s/%s", dirs[di], ent->d_name);
                struct stat st;
                dev_t dev = 0;
                ino_t ino = 0;
                if (stat(full, &st) == 0) {
                    if (!S_ISREG(st.st_mode)) continue;
                    dev = st.st_dev;
                    ino = st.st_ino;
                }
                if (photo_exists(full, dev, ino)) continue;
                snprintf(g_photos[g_photo_count].title, 64, "%s", ent->d_name);
                snprintf(g_photos[g_photo_count].path, 256, "%s", full);
                g_photos[g_photo_count].builtin_id = -1;
                g_photos[g_photo_count].dev = dev;
                g_photos[g_photo_count].ino = ino;
                g_photo_count++;
            }
        }
        closedir(d);
    }
    /* Only show built-in demo artworks when user has no photos yet */
    if (g_photo_count == 0) {
        const char *art_names[3] = {"日落海平线 (内置)", "雪山极光 (内置)", "几何艺术 (内置)"};
        for (int i = 0; i < 3; i++) {
            snprintf(g_photos[g_photo_count].title, 64, "%s", art_names[i]);
            g_photos[g_photo_count].path[0] = '\0';
            g_photos[g_photo_count].builtin_id = i;
            g_photo_count++;
        }
    }
    if (g_photo_idx >= g_photo_count) g_photo_idx = 0;
}

void photos_open_file(const char *path) {
    if (!path || !path[0]) return;
    scan_photos();
    for (int i = 0; i < g_photo_count; i++) {
        if (strcmp(g_photos[i].path, path) == 0) {
            g_photo_idx = i;
            g_loaded_idx = -1;
            return;
        }
    }
    int slot = (g_photo_count < MAX_PHOTOS) ? g_photo_count++ : (MAX_PHOTOS - 1);
    const char *slash = strrchr(path, '/');
    snprintf(g_photos[slot].title, 64, "%s", slash ? slash + 1 : path);
    snprintf(g_photos[slot].path, 256, "%s", path);
    g_photos[slot].builtin_id = -1;
    g_photo_idx = slot;
    g_loaded_idx = -1;
    g_fullscreen = 0;
}

static void render_builtin_art(int id, int w, int h) {
    for (int y = 0; y < h; y++) {
        uint16_t *row = g_img_buf + y * w;
        for (int x = 0; x < w; x++) {
            if (id == 0) {
                /* Sunset horizon */
                int hor = (h * 62) / 100;
                if (y < hor) {
                    int r = 28 + (210 * y) / hor;
                    int g = 24 + (95 * y) / hor;
                    int b = 78 + (40 * (hor - y)) / hor;
                    int dx = x - w / 2, dy = y - (hor - 30);
                    if (dx * dx + dy * dy < 54 * 54) { r = 255; g = 215; b = 90; }
                    row[x] = rgb565((uint8_t)(r > 255 ? 255 : r), (uint8_t)g, (uint8_t)b);
                } else {
                    int wy = y - hor;
                    int wave = (int)(sinf(x * 0.05f + wy * 0.3f) * 18.0f);
                    int b = 90 + wave + (wy * 30) / (h - hor);
                    int r = 30 + (120 * (h - y)) / (h - hor);
                    if (abs(x - w / 2) < 42 + wy / 4) r += 70;
                    row[x] = rgb565((uint8_t)(r > 255 ? 255 : r), 48, (uint8_t)(b < 0 ? 0 : (b > 255 ? 255 : b)));
                }
            } else if (id == 1) {
                /* Aurora mountains */
                float ridge1 = h * 0.62f - sinf(x * 0.012f) * 45.0f - cosf(x * 0.03f) * 18.0f;
                float ridge2 = h * 0.74f - cosf(x * 0.015f) * 35.0f;
                if (y > ridge2) {
                    row[x] = rgb565(12, 22, 34);
                } else if (y > ridge1) {
                    row[x] = rgb565(22, 36, 56);
                } else {
                    int aur = (int)(sinf(x * 0.015f + y * 0.02f) * 60.0f + 60.0f);
                    row[x] = rgb565(10, (uint8_t)(30 + aur), (uint8_t)(60 + aur / 2));
                }
            } else {
                /* Modern geometric circles */
                int r = 40 + (x * 140) / w;
                int g = 35 + (y * 120) / h;
                int b = 120 + ((x ^ y) & 63);
                int d1 = (x - w / 3) * (x - w / 3) + (y - h / 2) * (y - h / 2);
                int d2 = (x - (w * 2) / 3) * (x - (w * 2) / 3) + (y - h / 2) * (y - h / 2);
                if (d1 < 110 * 110) { r = 245; g = 158; b = 11; }
                else if (d2 < 90 * 90) { r = 16; g = 185; b = 129; }
                row[x] = rgb565((uint8_t)(r > 255 ? 255 : r), (uint8_t)(g > 255 ? 255 : g), (uint8_t)(b > 255 ? 255 : b));
            }
        }
    }
}

static void ensure_photo_loaded(int idx) {
    if (idx < 0 || idx >= g_photo_count) return;
    int w = gfx_width(), h = gfx_height();
    if (!g_img_buf) {
        g_img_buf = (uint16_t *)malloc(PHOTO_W * PHOTO_H * sizeof(uint16_t));
        if (!g_img_buf) return;
    }
    if (g_loaded_idx == idx && g_img_w == w && g_img_h == h) return;
    g_loaded_idx = idx;
    g_img_w = w;
    g_img_h = h;
    g_photo_err[0] = '\0';

    if (g_photos[idx].builtin_id >= 0) {
        render_builtin_art(g_photos[idx].builtin_id, w, h);
        return;
    }

    int iw = 0, ih = 0, ch = 0;
    if (!stbi_info(g_photos[idx].path, &iw, &ih, &ch) || iw <= 0 || ih <= 0) {
        memset(g_img_buf, 0, (size_t)w * (size_t)h * 2);
        snprintf(g_photo_err, sizeof(g_photo_err), "图片格式不支持或文件已损坏");
        return;
    }
    if ((long long)iw * (long long)ih > 2048LL * 2048LL) {
        memset(g_img_buf, 0, (size_t)w * (size_t)h * 2);
        snprintf(g_photo_err, sizeof(g_photo_err),
                 "图片分辨率过大 (%dx%d)，请缩放至 2048x2048 以内", iw, ih);
        return;
    }

    uint8_t *rgb = stbi_load(g_photos[idx].path, &iw, &ih, &ch, 3);
    if (!rgb || iw <= 0 || ih <= 0) {
        memset(g_img_buf, 0, (size_t)w * (size_t)h * 2);
        snprintf(g_photo_err, sizeof(g_photo_err), "图片解码失败（内存不足或文件异常）");
        return;
    }
    /* Letterbox scale into w x h */
    memset(g_img_buf, 0, (size_t)w * (size_t)h * 2);
    float sx = (float)w / (float)iw;
    float sy = (float)h / (float)ih;
    float sc = sx < sy ? sx : sy;
    int dw = (int)(iw * sc), dh = (int)(ih * sc);
    int ox = (w - dw) / 2, oy = (h - dh) / 2;
    for (int dy = 0; dy < dh; dy++) {
        int src_y = (dy * ih) / dh;
        uint16_t *dst_row = g_img_buf + (oy + dy) * w + ox;
        const uint8_t *src_row = rgb + src_y * iw * 3;
        for (int dx = 0; dx < dw; dx++) {
            int src_x = (dx * iw) / dw;
            const uint8_t *p = src_row + src_x * 3;
            dst_row[dx] = rgb565(p[0], p[1], p[2]);
        }
    }
    stbi_image_free(rgb);
}

void photos_init(void) { scan_photos(); }
void photos_reload(void) { g_loaded_idx = -1; g_fullscreen = 0; g_photo_err[0] = '\0'; scan_photos(); }
void photos_on_leave(void) {
    free(g_img_buf);
    g_img_buf = NULL;
    g_loaded_idx = -1;
    g_fullscreen = 0;
}
void photos_shutdown(void) { photos_on_leave(); }

void photos_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type == TOUCH_SWIPE_LEFT) {
        if (g_photo_count > 0) g_photo_idx = (g_photo_idx + 1) % g_photo_count;
        g_last_slide_ms = st->now_ms;
        st->need_redraw = 1;
        return;
    }
    if (ev->type == TOUCH_SWIPE_RIGHT) {
        if (g_photo_count > 0) g_photo_idx = (g_photo_idx - 1 + g_photo_count) % g_photo_count;
        g_last_slide_ms = st->now_ms;
        st->need_redraw = 1;
        return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (g_fullscreen) {
        g_fullscreen = 0;
        st->need_redraw = 1;
        return;
    }
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) {
        photos_on_leave();
        return;
    }

    int w = gfx_width(), h = gfx_height();
    Rect b_auto = {16, h - 64, 132, 52};
    Rect b_clk  = {158, h - 64, 132, 52};
    Rect b_full = {300, h - 64, 114, 52};
    Rect b_next = {w - 146, h - 64, 130, 52};
    if (rect_contains(b_auto, ev->x, ev->y)) {
        g_auto_play = !g_auto_play;
        g_last_slide_ms = st->now_ms;
    } else if (rect_contains(b_clk, ev->x, ev->y)) {
        g_clock_overlay = !g_clock_overlay;
    } else if (rect_contains(b_full, ev->x, ev->y) || (ev->y >= TOPBAR_H && ev->y < h - 72)) {
        g_fullscreen = 1;
    } else if (rect_contains(b_next, ev->x, ev->y)) {
        if (g_photo_count > 0) g_photo_idx = (g_photo_idx + 1) % g_photo_count;
        g_last_slide_ms = st->now_ms;
    }
    st->need_redraw = 1;
}

void photos_tick(AppState *st) {
    if (g_auto_play && g_photo_count > 1 && st->now_ms - g_last_slide_ms >= 6000) {
        g_last_slide_ms = st->now_ms;
        g_photo_idx = (g_photo_idx + 1) % g_photo_count;
        st->need_redraw = 1;
    }
    if (g_clock_overlay && st->now_ms - g_last_clk_check_ms >= 1000) {
        g_last_clk_check_ms = st->now_ms;
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        int cm = tmv.tm_hour * 60 + tmv.tm_min;
        if (cm != g_last_clk_min) {
            g_last_clk_min = cm;
            st->need_redraw = 1;
        }
    }
}

void photos_render(AppState *st) {
    int w = gfx_width(), h = gfx_height();
    ensure_photo_loaded(g_photo_idx);
    if (g_img_buf) {
        gfx_blit_rgb565(0, 0, w, h, g_img_buf, g_img_w, g_img_h);
    } else {
        gfx_clear(COL_BG);
    }
    if (g_photo_err[0]) {
        Rect eb = {80, h / 2 - 42, w - 160, 84};
        gfx_fill_round_rect_alpha(eb.x, eb.y, eb.w, eb.h, 16, rgb565(24, 32, 48), 220);
        gfx_set_clip(eb.x + 12, eb.y, eb.w - 24, eb.h);
        gfx_draw_text_centered(eb, g_photo_err, 18, rgb565(255, 255, 255));
        gfx_reset_clip();
    }

    if (g_fullscreen) {
        if (g_clock_overlay) {
            time_t now = time(NULL);
            struct tm tmv;
            localtime_r(&now, &tmv);
            char tbuf[16];
            snprintf(tbuf, sizeof(tbuf), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
            gfx_fill_round_rect_alpha(22, 18, 190, 74, 16, rgb565(10, 12, 16), 150);
            gfx_draw_text_centered((Rect){22, 18, 190, 74}, tbuf, 50, rgb565(250, 247, 243));
        }
        return;
    }

    app_draw_topbar(st, "相册", 1);

    if (g_photo_count == 0) {
        int ww = gfx_width(), hh = gfx_height();
        gfx_draw_text_centered((Rect){0, hh / 2 - 34, ww, 40}, "相册里还没有照片", 24, UI->ink);
        gfx_draw_text_centered((Rect){0, hh / 2 + 14, ww, 30},
                               "把照片放进 U 盘 photos 目录后重新进入", 15, UI->muted);
        return;
    }

    if (g_clock_overlay) {
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
        gfx_fill_round_rect_alpha(24, TOPBAR_H + 18, 190, 74, 16, rgb565(10, 12, 16), 150);
        gfx_draw_text_centered((Rect){24, TOPBAR_H + 18, 190, 74}, tbuf, 50, rgb565(250, 247, 243));
    }

    const uint16_t on_scrim = rgb565(250, 247, 243);
    gfx_fill_rect_alpha(0, h - 72, w, 72, rgb565(10, 12, 16), 150);
    Rect b_auto = {16, h - 64, 132, 52};
    Rect b_clk  = {158, h - 64, 132, 52};
    Rect b_full = {300, h - 64, 114, 52};
    Rect b_next = {w - 146, h - 64, 130, 52};
    gfx_fill_round_rect_alpha(b_auto.x, b_auto.y, b_auto.w, b_auto.h, b_auto.h / 2,
                              g_auto_play ? UI->accent : rgb565(255, 255, 255), g_auto_play ? 235 : 40);
    gfx_draw_text_centered(b_auto, g_auto_play ? "轮播 开" : "轮播 关", 15,
                           g_auto_play ? UI->on_accent : on_scrim);
    gfx_fill_round_rect_alpha(b_clk.x, b_clk.y, b_clk.w, b_clk.h, b_clk.h / 2,
                              g_clock_overlay ? UI->accent : rgb565(255, 255, 255), g_clock_overlay ? 235 : 40);
    gfx_draw_text_centered(b_clk, g_clock_overlay ? "时钟 开" : "时钟 关", 15,
                           g_clock_overlay ? UI->on_accent : on_scrim);
    gfx_fill_round_rect_alpha(b_full.x, b_full.y, b_full.w, b_full.h, b_full.h / 2,
                              rgb565(255, 255, 255), 40);
    gfx_draw_text_centered(b_full, "全屏", 15, on_scrim);

    gfx_set_clip(422, h - 64, w - 576, 52);
    gfx_draw_text_centered((Rect){422, h - 64, w - 576, 52}, g_photos[g_photo_idx].title, 15, on_scrim);
    gfx_reset_clip();

    gfx_fill_round_rect_alpha(b_next.x, b_next.y, b_next.w, b_next.h, b_next.h / 2,
                              rgb565(255, 255, 255), 40);
    gfx_draw_text_centered(b_next, "下一张 >", 15, on_scrim);
}
