#include "assets.h"
#include "fb_gfx.h"
#include "stb_image.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_BG_CACHE   1
#define MAX_ICON_CACHE 28

typedef struct {
    char name[64];
    int w;
    int h;
    uint16_t *rgb565;
    int failed;
} BgEntry;

typedef struct {
    char name[64];
    int w;
    int h;
    uint8_t *rgba;
    int failed;
} IconEntry;

static BgEntry g_bgs[MAX_BG_CACHE];
static int g_bg_count = 0;

static IconEntry g_icons[MAX_ICON_CACHE];
static int g_icon_count = 0;

static int resolve_asset_path(const char *name, char *out, size_t cap) {
    if (!name || !name[0]) return -1;
    const char *env = getenv("ZB_ASSETS_DIR");
    const char *dirs[3] = {env, "/mnt/udisk/assets", "/var/upgrade/assets"};
    for (int i = 0; i < 3; i++) {
        if (!dirs[i] || !dirs[i][0]) continue;
        snprintf(out, cap, "%s/%s", dirs[i], name);
        if (access(out, R_OK) == 0) return 0;
    }
    return -1;
}

static BgEntry *get_or_load_bg(const char *name) {
    if (!name || !name[0]) return NULL;
    if (g_bg_count > 0 && strcmp(g_bgs[0].name, name) == 0) {
        return g_bgs[0].failed ? NULL : &g_bgs[0];
    }
    /* 单槽位背景缓存：切换主题壁纸时释放旧壁纸，防止小内存设备堆积两份 RGB565 */
    if (g_bg_count > 0) {
        free(g_bgs[0].rgb565);
        g_bgs[0].rgb565 = NULL;
        g_bg_count = 0;
    }
    BgEntry *e = &g_bgs[0];
    g_bg_count = 1;
    memset(e, 0, sizeof(*e));
    snprintf(e->name, sizeof(e->name), "%s", name);

    char path[320];
    if (resolve_asset_path(name, path, sizeof(path)) != 0) {
        e->failed = 1;
        return NULL;
    }

    int iw = 0, ih = 0, ch = 0;
    unsigned char *pix = stbi_load(path, &iw, &ih, &ch, 3);
    if (!pix || iw <= 0 || ih <= 0) {
        if (pix) stbi_image_free(pix);
        e->failed = 1;
        return NULL;
    }

    int tw = gfx_width(), th = gfx_height();
    uint16_t *buf = (uint16_t *)malloc((size_t)tw * (size_t)th * sizeof(uint16_t));
    if (!buf) {
        stbi_image_free(pix);
        e->failed = 1;
        return NULL;
    }

    /* 缩放铺满画布并预转为 RGB565 */
    for (int y = 0; y < th; y++) {
        int sy = (y * ih) / th;
        if (sy >= ih) sy = ih - 1;
        const unsigned char *srow = pix + (size_t)sy * (size_t)iw * 3;
        uint16_t *drow = buf + (size_t)y * (size_t)tw;
        for (int x = 0; x < tw; x++) {
            int sx = (x * iw) / tw;
            if (sx >= iw) sx = iw - 1;
            const unsigned char *p = srow + (size_t)sx * 3;
            drow[x] = rgb565(p[0], p[1], p[2]);
        }
    }

    stbi_image_free(pix);
    e->w = tw;
    e->h = th;
    e->rgb565 = buf;
    return e;
}

int assets_draw_bg(const char *name) {
    BgEntry *e = get_or_load_bg(name);
    if (!e || !e->rgb565) return -1;
    int tw = gfx_width(), th = gfx_height();
    uint16_t *dst = gfx_shadow_buf();
    if (!dst) return -1;
    if (e->w == tw && e->h == th) {
        memcpy(dst, e->rgb565, (size_t)tw * (size_t)th * sizeof(uint16_t));
        return 0;
    }
    gfx_blit_rgb565(0, 0, tw, th, e->rgb565, e->w, e->h);
    return 0;
}

static IconEntry *get_or_load_icon(const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < g_icon_count; i++) {
        if (strcmp(g_icons[i].name, name) == 0) {
            return g_icons[i].failed ? NULL : &g_icons[i];
        }
    }
    if (g_icon_count >= MAX_ICON_CACHE) return NULL;
    IconEntry *e = &g_icons[g_icon_count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->name, sizeof(e->name), "%s", name);

    char path[320];
    if (resolve_asset_path(name, path, sizeof(path)) != 0) {
        e->failed = 1;
        return NULL;
    }

    int iw = 0, ih = 0, ch = 0;
    unsigned char *pix = stbi_load(path, &iw, &ih, &ch, 4);
    if (!pix || iw <= 0 || ih <= 0) {
        if (pix) stbi_image_free(pix);
        e->failed = 1;
        return NULL;
    }

    size_t sz = (size_t)iw * (size_t)ih * 4;
    uint8_t *copy = (uint8_t *)malloc(sz);
    if (!copy) {
        stbi_image_free(pix);
        e->failed = 1;
        return NULL;
    }
    memcpy(copy, pix, sz);
    stbi_image_free(pix);

    e->w = iw;
    e->h = ih;
    e->rgba = copy;
    return e;
}

int assets_draw_icon(const char *name, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return -1;
    IconEntry *e = get_or_load_icon(name);
    if (!e || !e->rgba) return -1;

    int scr_w = gfx_width(), scr_h = gfx_height();
    int dx0 = (x < 0) ? 0 : x;
    int dy0 = (y < 0) ? 0 : y;
    int dx1 = (x + w > scr_w) ? scr_w : x + w;
    int dy1 = (y + h > scr_h) ? scr_h : y + h;
    if (dx0 >= dx1 || dy0 >= dy1) return 0;

    for (int dy = dy0; dy < dy1; dy++) {
        int sy = ((dy - y) * e->h) / h;
        if (sy < 0) sy = 0;
        if (sy >= e->h) sy = e->h - 1;
        const uint8_t *srow = e->rgba + (size_t)sy * (size_t)e->w * 4;
        for (int dx = dx0; dx < dx1; dx++) {
            int sx = ((dx - x) * e->w) / w;
            if (sx < 0) sx = 0;
            if (sx >= e->w) sx = e->w - 1;
            const uint8_t *p = srow + (size_t)sx * 4;
            uint8_t a = p[3];
            if (a < 8) continue;
            uint16_t col = rgb565(p[0], p[1], p[2]);
            if (a >= 248) {
                gfx_put_pixel(dx, dy, col);
            } else {
                gfx_blend_pixel(dx, dy, col, a);
            }
        }
    }
    return 0;
}

void assets_shutdown(void) {
    for (int i = 0; i < g_bg_count; i++) {
        free(g_bgs[i].rgb565);
        g_bgs[i].rgb565 = NULL;
    }
    g_bg_count = 0;
    for (int i = 0; i < g_icon_count; i++) {
        free(g_icons[i].rgba);
        g_icons[i].rgba = NULL;
    }
    g_icon_count = 0;
}
