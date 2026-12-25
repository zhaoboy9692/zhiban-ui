#include "fb_gfx.h"
#include "ui_theme.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#define PHYS_MAX_W 800
#define PHYS_MAX_H 800
#define SHADOW_PIXELS (800 * 480)
#define GLYPH_CACHE_CAP 512

typedef struct {
    uint32_t cp;
    int px_size;
    int w, h;
    int xoff, yoff;
    int advance;
    uint64_t stamp;
    uint8_t *bitmap;
} GlyphEntry;

static int g_fb_fd = -1;
static struct fb_fix_screeninfo g_finfo;
static struct fb_var_screeninfo g_vinfo;
static uint8_t *g_fb_mem = NULL;
static size_t g_fb_size = 0;
static int g_phys_w = 480;
static int g_phys_h = 800;
static int g_stride_px = 480;
static int g_double_buf = 0;
static int g_back_idx = 0;
static int g_shown_buf = 0;
static int g_guard_ready = 0;
static int g_both_synced = 0;
static uint16_t g_guard_pix[12];
static int g_rot = 1;

static uint16_t g_shadow[SHADOW_PIXELS];
static uint16_t g_wallpaper[SHADOW_PIXELS];
static int g_wall_theme = -1;
static int g_wall_w = 0;
static int g_wall_h = 0;

static int g_font_fd = -1;
static uint8_t *g_font_data = NULL;
static size_t g_font_size = 0;
static stbtt_fontinfo g_ttf;
static int g_font_ready = 0;

static GlyphEntry g_cache[GLYPH_CACHE_CAP];
static uint64_t g_cache_clock = 1;
static int g_clip_active = 0;
static int g_clip_x0 = 0, g_clip_y0 = 0, g_clip_x1 = 800, g_clip_y1 = 480;

/* Minimal 8x8 ASCII fallback font for Printable ASCII (32..126) */
static const uint8_t s_font8x8_basic[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // space
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // !
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00}, // "
    {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00}, // #
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00}, // $
    {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00}, // %
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00}, // &
    {0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00}, // '
    {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00}, // (
    {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00}, // )
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // *
    {0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00}, // +
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06}, // ,
    {0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00}, // -
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00}, // .
    {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00}, // /
    {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00}, // 0
    {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00}, // 1
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00}, // 2
    {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00}, // 3
    {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00}, // 4
    {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00}, // 5
    {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00}, // 6
    {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00}, // 7
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00}, // 8
    {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00}, // 9
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00}, // :
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06}, // ;
    {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00}, // <
    {0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00}, // =
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00}, // >
    {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00}, // ?
    {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00}, // @
    {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00}, // A
    {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00}, // B
    {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00}, // C
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00}, // D
    {0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00}, // E
    {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00}, // F
    {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00}, // G
    {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00}, // H
    {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // I
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00}, // J
    {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00}, // K
    {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00}, // L
    {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00}, // M
    {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00}, // N
    {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00}, // O
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00}, // P
    {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00}, // Q
    {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00}, // R
    {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00}, // S
    {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // T
    {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00}, // U
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00}, // V
    {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}, // W
    {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00}, // X
    {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00}, // Y
    {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00}, // Z
    {0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00}, // [
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00}, // backslash
    {0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00}, // ]
    {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00}, // ^
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, // _
    {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00}, // `
    {0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00}, // a
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00}, // b
    {0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00}, // c
    {0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00}, // d
    {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00}, // e
    {0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00}, // f
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F}, // g
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00}, // h
    {0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00}, // i
    {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E}, // j
    {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00}, // k
    {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // l
    {0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00}, // m
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00}, // n
    {0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00}, // o
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F}, // p
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78}, // q
    {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00}, // r
    {0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00}, // s
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00}, // t
    {0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00}, // u
    {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00}, // v
    {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00}, // w
    {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00}, // x
    {0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F}, // y
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00}, // z
    {0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00}, // {
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, // |
    {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00}, // }
    {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00}, // ~
};

#ifdef ZB_PREVIEW
const uint16_t *zb_preview_phys(void) { return (const uint16_t *)g_fb_mem; }
#endif

int fb_init(int rot) {
    g_rot = rot & 3;
#ifdef ZB_PREVIEW
    /* 桌面预览构建：无 /dev/fb0，直接把旋转后画面写到内存缓冲 */
    g_phys_w = 480;
    g_phys_h = 800;
    g_stride_px = 480;
    g_double_buf = 0;
    g_back_idx = 0;
    g_fb_size = (size_t)g_stride_px * (size_t)g_phys_h * 2;
    g_fb_mem = (uint8_t *)calloc(1, g_fb_size);
    if (!g_fb_mem) return -1;
    return 0;
#endif
    g_fb_fd = open("/dev/fb0", O_RDWR);
    if (g_fb_fd < 0) {
        perror("open /dev/fb0");
        return -1;
    }
    if (ioctl(g_fb_fd, FBIOGET_FSCREENINFO, &g_finfo) < 0 ||
        ioctl(g_fb_fd, FBIOGET_VSCREENINFO, &g_vinfo) < 0) {
        perror("ioctl fb0");
        close(g_fb_fd);
        g_fb_fd = -1;
        return -1;
    }

    g_phys_w = (int)g_vinfo.xres;
    g_phys_h = (int)g_vinfo.yres;
    g_stride_px = (int)(g_finfo.line_length / 2);
    g_double_buf = (g_vinfo.yres_virtual >= g_vinfo.yres * 2) ? 1 : 0;
    /* ZB_NOPAN=1：关闭双缓冲翻页，只画第一帧缓冲。用于排查显示驱动相关的不稳定 */
    const char *nopan = getenv("ZB_NOPAN");
    if (nopan && nopan[0] == '1') g_double_buf = 0;
    g_fb_size = (size_t)g_finfo.smem_len;

    if (g_fb_size == 0) {
        g_fb_size = (size_t)g_finfo.line_length * (size_t)g_vinfo.yres_virtual;
    }

    g_fb_mem = (uint8_t *)mmap(NULL, g_fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, g_fb_fd, 0);
    if (g_fb_mem == MAP_FAILED) {
        perror("mmap /dev/fb0");
        g_fb_mem = NULL;
        close(g_fb_fd);
        g_fb_fd = -1;
        return -1;
    }

    if (g_double_buf) {
        int cur_buf = (g_vinfo.yoffset >= g_vinfo.yres) ? 1 : 0;
        g_back_idx = 1 - cur_buf;
    } else {
        g_back_idx = 0;
    }
    g_shown_buf = 0;
    g_guard_ready = 0;
    g_both_synced = 0;
    return 0;
}

void fb_shutdown(void) {
    if (g_fb_fd >= 0) {
        if (g_double_buf) {
            g_vinfo.yoffset = 0;
            g_vinfo.xoffset = 0;
            ioctl(g_fb_fd, FBIOPAN_DISPLAY, &g_vinfo);
        }
        if (g_fb_mem) {
            munmap(g_fb_mem, g_fb_size);
            g_fb_mem = NULL;
        }
        close(g_fb_fd);
        g_fb_fd = -1;
    }
}

void fb_get_info(int *phys_w, int *phys_h, int *bpp, int *stride, int *yres_virt) {
    if (phys_w) *phys_w = g_phys_w;
    if (phys_h) *phys_h = g_phys_h;
    if (bpp) *bpp = (int)g_vinfo.bits_per_pixel;
    if (stride) *stride = (int)g_finfo.line_length;
    if (yres_virt) *yres_virt = (int)g_vinfo.yres_virtual;
}

void fb_set_rotation(int rot) {
    g_rot = rot & 3;
    g_clip_active = 0;
    g_both_synced = 0;
}

int fb_get_rotation(void) {
    return g_rot;
}

int gfx_width(void) {
    return (g_rot & 1) ? g_phys_h : g_phys_w;
}

int gfx_height(void) {
    return (g_rot & 1) ? g_phys_w : g_phys_h;
}

uint16_t *gfx_shadow_buf(void) {
    return g_shadow;
}

static void blit_shadow_to_buf(int buf_idx) {
    uint16_t *dst_base = (uint16_t *)(g_fb_mem + (size_t)buf_idx * (size_t)g_phys_h * (size_t)g_finfo.line_length);
    const int lw = gfx_width();
    const int lh = gfx_height();
    const int pw = g_phys_w;
    const int ph = g_phys_h;
    const int spx = g_stride_px;

    if (g_rot == 0) {
        if (spx == pw) {
            memcpy(dst_base, g_shadow, (size_t)pw * (size_t)ph * 2);
        } else {
            for (int y = 0; y < ph; y++) {
                memcpy(dst_base + y * spx, g_shadow + y * lw, (size_t)pw * 2);
            }
        }
    } else if (g_rot == 1) {
        /* 90 deg CW: (x, y) -> (pw - 1 - y, x) */
        for (int y = 0; y < lh; y++) {
            const uint16_t *src = g_shadow + y * lw;
            int px = pw - 1 - y;
            uint16_t *d = dst_base + px;
            for (int x = 0; x < lw; x++) {
                *d = src[x];
                d += spx;
            }
        }
    } else if (g_rot == 2) {
        /* 180 deg: (x, y) -> (pw - 1 - x, ph - 1 - y) */
        for (int y = 0; y < lh; y++) {
            const uint16_t *src = g_shadow + y * lw;
            uint16_t *d = dst_base + (ph - 1 - y) * spx + (pw - 1);
            for (int x = 0; x < lw; x++) {
                *d-- = src[x];
            }
        }
    } else {
        /* 270 deg CW: (x, y) -> (y, ph - 1 - x) */
        for (int y = 0; y < lh; y++) {
            const uint16_t *src = g_shadow + y * lw;
            uint16_t *d = dst_base + (ph - 1) * spx + y;
            for (int x = 0; x < lw; x++) {
                *d = src[x];
                d -= spx;
            }
        }
    }
}

static void get_guard_coord(int idx, int *px, int *py) {
    static const int sx[12] = {24, 240, 456, 24, 240, 456, 24, 240, 456, 24, 240, 456};
    static const int sy[12] = {24,  24,  24,260, 260, 260,520, 520, 520,770, 770, 770};
    int x = sx[idx], y = sy[idx];
    if (x >= g_phys_w) x = g_phys_w - 1;
    if (y >= g_phys_h) y = g_phys_h - 1;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    *px = x;
    *py = y;
}

static void snapshot_guard_pixels(int buf_idx) {
    if (!g_fb_mem) return;
    uint16_t *base = (uint16_t *)(g_fb_mem + (size_t)buf_idx * (size_t)g_phys_h * (size_t)g_finfo.line_length);
    for (int i = 0; i < 12; i++) {
        int px, py;
        get_guard_coord(i, &px, &py);
        g_guard_pix[i] = base[py * g_stride_px + px];
    }
    g_guard_ready = 1;
}

void fb_present(void) {
    if (!g_fb_mem) return;
    int buf_idx = g_double_buf ? g_back_idx : 0;
    blit_shadow_to_buf(buf_idx);
    if (g_double_buf && !g_both_synced) {
        blit_shadow_to_buf(1 - buf_idx);
        g_both_synced = 1;
    }

    if (g_double_buf) {
        g_vinfo.xoffset = 0;
        g_vinfo.yoffset = (uint32_t)(buf_idx * g_phys_h);
        if (ioctl(g_fb_fd, FBIOPAN_DISPLAY, &g_vinfo) == 0) {
            g_shown_buf = buf_idx;
            g_back_idx = 1 - buf_idx;
        }
    } else {
        g_shown_buf = 0;
    }
    snapshot_guard_pixels(g_shown_buf);
}

int fb_was_overwritten(void) {
#ifdef ZB_PREVIEW
    return 0;
#else
    if (!g_fb_mem || g_fb_fd < 0 || !g_guard_ready) return 0;
    if (g_double_buf) {
        struct fb_var_screeninfo v;
        if (ioctl(g_fb_fd, FBIOGET_VSCREENINFO, &v) == 0) {
            if ((int)v.yoffset != g_shown_buf * g_phys_h) return 1;
        }
    }
    const uint16_t *base = (const uint16_t *)(g_fb_mem + (size_t)g_shown_buf * (size_t)g_phys_h * (size_t)g_finfo.line_length);
    int mismatches = 0;
    for (int i = 0; i < 12; i++) {
        int px, py;
        get_guard_coord(i, &px, &py);
        if (base[py * g_stride_px + px] != g_guard_pix[i]) {
            mismatches++;
            if (mismatches >= 2) return 1;
        }
    }
    return 0;
#endif
}

void fb_reassert(void) {
#ifdef ZB_PREVIEW
    return;
#else
    if (!g_fb_mem || g_fb_fd < 0) return;
    blit_shadow_to_buf(g_shown_buf);
    if (g_double_buf) {
        blit_shadow_to_buf(1 - g_shown_buf);
        g_vinfo.xoffset = 0;
        g_vinfo.yoffset = (uint32_t)(g_shown_buf * g_phys_h);
        ioctl(g_fb_fd, FBIOPAN_DISPLAY, &g_vinfo);
    }
    snapshot_guard_pixels(g_shown_buf);
#endif
}

void gfx_clear(uint16_t color) {
    int total = gfx_width() * gfx_height();
    for (int i = 0; i < total; i++) {
        g_shadow[i] = color;
    }
}

void gfx_build_wallpaper(int theme_id) {
    int w = gfx_width(), h = gfx_height();
    g_wall_theme = theme_id & 3;
    g_wall_w = w;
    g_wall_h = h;

    /* 统一由设计令牌给出纸/墨底色：只做纵向渐变，不画彩色光斑 */
    uint16_t top = UI->bg_top, bot = UI->bg_bot;
    int tr = ((top >> 11) & 0x1F) * 255 / 31;
    int tg = ((top >> 5) & 0x3F) * 255 / 63;
    int tb = (top & 0x1F) * 255 / 31;
    int br = ((bot >> 11) & 0x1F) * 255 / 31;
    int bg = ((bot >> 5) & 0x3F) * 255 / 63;
    int bb = (bot & 0x1F) * 255 / 31;

    /* 565 只有 5-6-5，平涂会出条带；用 4×4 有序抖动把台阶打散 */
    static const int bayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

    for (int y = 0; y < h; y++) {
        int base_r = tr + ((br - tr) * y) / (h > 1 ? h - 1 : 1);
        int base_g = tg + ((bg - tg) * y) / (h > 1 ? h - 1 : 1);
        int base_b = tb + ((bb - tb) * y) / (h > 1 ? h - 1 : 1);
        uint16_t *dst = g_wallpaper + y * w;
        for (int x = 0; x < w; x++) {
            int d4 = bayer4[((y & 3) << 2) | (x & 3)] - 8;
            int rr = base_r + d4 / 2;
            int gg = base_g + d4 / 2;
            int bq = base_b + d4 / 2;
            if (rr < 0) rr = 0; if (rr > 255) rr = 255;
            if (gg < 0) gg = 0; if (gg > 255) gg = 255;
            if (bq < 0) bq = 0; if (bq > 255) bq = 255;
            dst[x] = rgb565(rr, gg, bq);
        }
    }
}

void gfx_clear_wallpaper(int theme_id) {
    int w = gfx_width(), h = gfx_height();
    if (g_wall_theme != (theme_id & 3) || g_wall_w != w || g_wall_h != h) {
        gfx_build_wallpaper(theme_id);
    }
    memcpy(g_shadow, g_wallpaper, (size_t)w * (size_t)h * 2);
}

void gfx_set_clip(int x, int y, int w, int h) {
    int sw = gfx_width(), sh = gfx_height();
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > sw ? sw : x + w;
    int y1 = y + h > sh ? sh : y + h;
    g_clip_x0 = x0;
    g_clip_y0 = y0;
    g_clip_x1 = x1;
    g_clip_y1 = y1;
    g_clip_active = 1;
}

void gfx_reset_clip(void) {
    g_clip_active = 0;
}

void gfx_put_pixel(int x, int y, uint16_t color) {
    int w = gfx_width(), h = gfx_height();
    if (g_clip_active && (x < g_clip_x0 || x >= g_clip_x1 || y < g_clip_y0 || y >= g_clip_y1)) return;
    if ((unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h) {
        g_shadow[y * w + x] = color;
    }
}

void gfx_blend_pixel(int x, int y, uint16_t color, uint8_t alpha) {
    int w = gfx_width(), h = gfx_height();
    if (g_clip_active && (x < g_clip_x0 || x >= g_clip_x1 || y < g_clip_y0 || y >= g_clip_y1)) return;
    if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h || alpha == 0) return;
    if (alpha >= 250) {
        g_shadow[y * w + x] = color;
        return;
    }
    uint16_t bg = g_shadow[y * w + x];
    uint32_t inv = 255 - alpha;
    uint32_t sr = (color >> 11) & 0x1F;
    uint32_t sg = (color >> 5) & 0x3F;
    uint32_t sb = color & 0x1F;
    uint32_t br = (bg >> 11) & 0x1F;
    uint32_t bgc = (bg >> 5) & 0x3F;
    uint32_t bb = bg & 0x1F;

    uint32_t rr = (sr * alpha + br * inv) / 255;
    uint32_t rg = (sg * alpha + bgc * inv) / 255;
    uint32_t rb = (sb * alpha + bb * inv) / 255;
    g_shadow[y * w + x] = (uint16_t)((rr << 11) | (rg << 5) | rb);
}

void gfx_fill_rect(int x, int y, int w, int h, uint16_t color) {
    int sw = gfx_width(), sh = gfx_height();
    int min_x = g_clip_active ? (g_clip_x0 > 0 ? g_clip_x0 : 0) : 0;
    int min_y = g_clip_active ? (g_clip_y0 > 0 ? g_clip_y0 : 0) : 0;
    int max_x = g_clip_active ? (g_clip_x1 < sw ? g_clip_x1 : sw) : sw;
    int max_y = g_clip_active ? (g_clip_y1 < sh ? g_clip_y1 : sh) : sh;
    if (x < min_x) { w -= (min_x - x); x = min_x; }
    if (y < min_y) { h -= (min_y - y); y = min_y; }
    if (x + w > max_x) w = max_x - x;
    if (y + h > max_y) h = max_y - y;
    if (w <= 0 || h <= 0) return;

    for (int row = 0; row < h; row++) {
        uint16_t *dst = g_shadow + (y + row) * sw + x;
        for (int col = 0; col < w; col++) {
            dst[col] = color;
        }
    }
}

void gfx_stroke_rect(int x, int y, int w, int h, int thickness, uint16_t color) {
    if (thickness <= 0) return;
    gfx_fill_rect(x, y, w, thickness, color);
    gfx_fill_rect(x, y + h - thickness, w, thickness, color);
    gfx_fill_rect(x, y, thickness, h, color);
    gfx_fill_rect(x + w - thickness, y, thickness, h, color);
}

static void hline_clip(int x0, int x1, int y, uint16_t color) {
    int sw = gfx_width(), sh = gfx_height();
    int min_x = g_clip_active ? (g_clip_x0 > 0 ? g_clip_x0 : 0) : 0;
    int min_y = g_clip_active ? (g_clip_y0 > 0 ? g_clip_y0 : 0) : 0;
    int max_x = g_clip_active ? (g_clip_x1 < sw ? g_clip_x1 : sw) : sw;
    int max_y = g_clip_active ? (g_clip_y1 < sh ? g_clip_y1 : sh) : sh;
    if (y < min_y || y >= max_y) return;
    if (x0 < min_x) x0 = min_x;
    if (x1 >= max_x) x1 = max_x - 1;
    if (x0 > x1) return;
    uint16_t *dst = g_shadow + y * sw + x0;
    for (int x = x0; x <= x1; x++) {
        *dst++ = color;
    }
}

static void hline_clip_alpha(int x0, int x1, int y, uint16_t color, uint8_t alpha) {
    int sw = gfx_width(), sh = gfx_height();
    int min_x = g_clip_active ? (g_clip_x0 > 0 ? g_clip_x0 : 0) : 0;
    int min_y = g_clip_active ? (g_clip_y0 > 0 ? g_clip_y0 : 0) : 0;
    int max_x = g_clip_active ? (g_clip_x1 < sw ? g_clip_x1 : sw) : sw;
    int max_y = g_clip_active ? (g_clip_y1 < sh ? g_clip_y1 : sh) : sh;
    if (y < min_y || y >= max_y || alpha == 0) return;
    if (x0 < min_x) x0 = min_x;
    if (x1 >= max_x) x1 = max_x - 1;
    if (x0 > x1) return;
    if (alpha >= 250) {
        uint16_t *dst = g_shadow + y * sw + x0;
        for (int x = x0; x <= x1; x++) *dst++ = color;
        return;
    }
    uint32_t inv = 255 - alpha;
    uint32_t sr = ((color >> 11) & 0x1F) * alpha;
    uint32_t sg = ((color >> 5) & 0x3F) * alpha;
    uint32_t sb = (color & 0x1F) * alpha;
    uint16_t *dst = g_shadow + y * sw + x0;
    for (int x = x0; x <= x1; x++) {
        uint16_t bg = *dst;
        uint32_t rr = (sr + ((bg >> 11) & 0x1F) * inv) / 255;
        uint32_t rg = (sg + ((bg >> 5) & 0x3F) * inv) / 255;
        uint32_t rb = (sb + (bg & 0x1F) * inv) / 255;
        *dst++ = (uint16_t)((rr << 11) | (rg << 5) | rb);
    }
}

void gfx_fill_rect_alpha(int x, int y, int w, int h, uint16_t color, uint8_t alpha) {
    int sw = gfx_width(), sh = gfx_height();
    int min_x = g_clip_active ? (g_clip_x0 > 0 ? g_clip_x0 : 0) : 0;
    int min_y = g_clip_active ? (g_clip_y0 > 0 ? g_clip_y0 : 0) : 0;
    int max_x = g_clip_active ? (g_clip_x1 < sw ? g_clip_x1 : sw) : sw;
    int max_y = g_clip_active ? (g_clip_y1 < sh ? g_clip_y1 : sh) : sh;
    if (x < min_x) { w -= (min_x - x); x = min_x; }
    if (y < min_y) { h -= (min_y - y); y = min_y; }
    if (x + w > max_x) w = max_x - x;
    if (y + h > max_y) h = max_y - y;
    if (w <= 0 || h <= 0) return;
    for (int row = 0; row < h; row++) {
        hline_clip_alpha(x, x + w - 1, y + row, color, alpha);
    }
}

void gfx_fill_round_rect(int x, int y, int w, int h, int r, uint16_t color) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) {
        gfx_fill_rect(x, y, w, h, color);
        return;
    }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    gfx_fill_rect(x, y + r, w, h - 2 * r, color);

    int rr = r * r;
    for (int dy = 0; dy < r; dy++) {
        int cy = r - 1 - dy;
        int dx = 0;
        while ((dx + 1) * (dx + 1) + cy * cy <= rr && dx < r) dx++;
        int inset = r - dx;
        hline_clip(x + inset, x + w - 1 - inset, y + dy, color);
        hline_clip(x + inset, x + w - 1 - inset, y + h - 1 - dy, color);
    }
}

void gfx_fill_round_rect_alpha(int x, int y, int w, int h, int r, uint16_t color, uint8_t alpha) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) {
        gfx_fill_rect_alpha(x, y, w, h, color, alpha);
        return;
    }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    gfx_fill_rect_alpha(x, y + r, w, h - 2 * r, color, alpha);

    int rr = r * r;
    for (int dy = 0; dy < r; dy++) {
        int cy = r - 1 - dy;
        int dx = 0;
        while ((dx + 1) * (dx + 1) + cy * cy <= rr && dx < r) dx++;
        int inset = r - dx;
        hline_clip_alpha(x + inset, x + w - 1 - inset, y + dy, color, alpha);
        hline_clip_alpha(x + inset, x + w - 1 - inset, y + h - 1 - dy, color, alpha);
    }
}

static uint16_t lerp_rgb565(uint16_t a, uint16_t b, int num, int den) {
    if (den <= 0) return a;
    int ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
    int br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
    int rr = ar + ((br - ar) * num) / den;
    int rg = ag + ((bg - ag) * num) / den;
    int rb = ab + ((bb - ab) * num) / den;
    return (uint16_t)((rr << 11) | (rg << 5) | rb);
}

void gfx_fill_round_rect_grad(int x, int y, int w, int h, int r, uint16_t top_col, uint16_t bot_col) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r < 0) r = 0;
    int rr = r * r;
    int den = (h > 1) ? (h - 1) : 1;
    for (int row = 0; row < h; row++) {
        int inset = 0;
        if (row < r) {
            int cy = r - 1 - row;
            int dx = 0;
            while ((dx + 1) * (dx + 1) + cy * cy <= rr && dx < r) dx++;
            inset = r - dx;
        } else if (row >= h - r) {
            int dy = h - 1 - row;
            int cy = r - 1 - dy;
            int dx = 0;
            while ((dx + 1) * (dx + 1) + cy * cy <= rr && dx < r) dx++;
            inset = r - dx;
        }
        uint16_t c = lerp_rgb565(top_col, bot_col, row, den);
        hline_clip(x + inset, x + w - 1 - inset, y + row, c);
    }
}

void gfx_stroke_round_rect(int x, int y, int w, int h, int r, int thickness, uint16_t color) {
    if (thickness <= 0 || w <= 0 || h <= 0) return;
    if (r <= 0) {
        gfx_stroke_rect(x, y, w, h, thickness, color);
        return;
    }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    gfx_fill_rect(x + r, y, w - 2 * r, thickness, color);
    gfx_fill_rect(x + r, y + h - thickness, w - 2 * r, thickness, color);
    gfx_fill_rect(x, y + r, thickness, h - 2 * r, color);
    gfx_fill_rect(x + w - thickness, y + r, thickness, h - 2 * r, color);

    int r_out = r * r;
    int r_in = (r > thickness) ? (r - thickness) * (r - thickness) : 0;
    for (int dy = 0; dy < r; dy++) {
        int cy = r - dy;
        for (int dx = 0; dx < r; dx++) {
            int cx = r - dx;
            int d2 = cx * cx + cy * cy;
            if (d2 <= r_out && d2 >= r_in) {
                gfx_put_pixel(x + dx, y + dy, color);
                gfx_put_pixel(x + w - 1 - dx, y + dy, color);
                gfx_put_pixel(x + dx, y + h - 1 - dy, color);
                gfx_put_pixel(x + w - 1 - dx, y + h - 1 - dy, color);
            }
        }
    }
}

void gfx_fill_circle(int cx, int cy, int r, uint16_t color) {
    if (r <= 0) return;
    int rr = r * r;
    for (int dy = -r; dy <= r; dy++) {
        int dx = (int)sqrtf((float)(rr - dy * dy));
        hline_clip(cx - dx, cx + dx, cy + dy, color);
    }
}

void gfx_stroke_circle(int cx, int cy, int r, int thickness, uint16_t color) {
    if (r <= 0 || thickness <= 0) return;
    int r_out = r * r;
    int r_in = (r > thickness) ? (r - thickness) * (r - thickness) : 0;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= r_out && d2 >= r_in) {
                gfx_put_pixel(cx + dx, cy + dy, color);
            }
        }
    }
}

void gfx_draw_line(int x0, int y0, int x1, int y1, int thickness, uint16_t color) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int half = thickness / 2;
    while (1) {
        if (thickness <= 1) {
            gfx_put_pixel(x0, y0, color);
        } else {
            gfx_fill_rect(x0 - half, y0 - half, thickness, thickness, color);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_blit_rgb565(int dst_x, int dst_y, int dst_w, int dst_h,
                     const uint16_t *src, int src_w, int src_h) {
    if (!src || dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0) return;
    int sw = gfx_width(), sh = gfx_height();
    for (int dy = 0; dy < dst_h; dy++) {
        int py = dst_y + dy;
        if ((unsigned)py >= (unsigned)sh) continue;
        int sy = (dy * src_h) / dst_h;
        const uint16_t *srow = src + sy * src_w;
        uint16_t *drow = g_shadow + py * sw;
        for (int dx = 0; dx < dst_w; dx++) {
            int px = dst_x + dx;
            if ((unsigned)px >= (unsigned)sw) continue;
            int sx = (dx * src_w) / dst_w;
            drow[px] = srow[sx];
        }
    }
}

int font_init(const char *ttf_path) {
    if (g_font_ready) return 0;
    g_font_fd = open(ttf_path, O_RDONLY);
    if (g_font_fd < 0) {
        perror("open ttf");
        return -1;
    }
    struct stat st;
    if (fstat(g_font_fd, &st) < 0 || st.st_size <= 0) {
        close(g_font_fd);
        g_font_fd = -1;
        return -1;
    }
    g_font_size = (size_t)st.st_size;
    g_font_data = (uint8_t *)mmap(NULL, g_font_size, PROT_READ, MAP_SHARED, g_font_fd, 0);
    if (g_font_data == MAP_FAILED) {
        g_font_data = NULL;
        close(g_font_fd);
        g_font_fd = -1;
        return -1;
    }
    if (!stbtt_InitFont(&g_ttf, g_font_data, stbtt_GetFontOffsetForIndex(g_font_data, 0))) {
        munmap(g_font_data, g_font_size);
        g_font_data = NULL;
        close(g_font_fd);
        g_font_fd = -1;
        return -1;
    }
    memset(g_cache, 0, sizeof(g_cache));
    g_font_ready = 1;
    return 0;
}

void font_shutdown(void) {
    for (int i = 0; i < GLYPH_CACHE_CAP; i++) {
        free(g_cache[i].bitmap);
        g_cache[i].bitmap = NULL;
    }
    if (g_font_data) {
        munmap(g_font_data, g_font_size);
        g_font_data = NULL;
    }
    if (g_font_fd >= 0) {
        close(g_font_fd);
        g_font_fd = -1;
    }
    g_font_ready = 0;
}

int font_glyph_index(uint32_t codepoint) {
    if (!g_font_ready) return 0;
    return stbtt_FindGlyphIndex(&g_ttf, (int)codepoint);
}

static const GlyphEntry *get_glyph(uint32_t cp, int px_size) {
    if (!g_font_ready) return NULL;
    int oldest = 0;
    uint64_t oldest_stamp = UINT64_MAX;
    for (int i = 0; i < GLYPH_CACHE_CAP; i++) {
        if (g_cache[i].stamp != 0 && g_cache[i].cp == cp && g_cache[i].px_size == px_size) {
            g_cache[i].stamp = ++g_cache_clock;
            return &g_cache[i];
        }
        if (g_cache[i].stamp == 0 && oldest_stamp != 0) {
            oldest = i;
            oldest_stamp = 0;
        } else if (g_cache[i].stamp < oldest_stamp) {
            oldest_stamp = g_cache[i].stamp;
            oldest = i;
        }
    }

    GlyphEntry *e = &g_cache[oldest];
    free(e->bitmap);
    memset(e, 0, sizeof(*e));

    float scale = stbtt_ScaleForPixelHeight(&g_ttf, (float)px_size);
    int gid = stbtt_FindGlyphIndex(&g_ttf, (int)cp);
    if (gid == 0) {
        if (cp == 0x2039) gid = stbtt_FindGlyphIndex(&g_ttf, '<');
        else if (cp == 0x203A) gid = stbtt_FindGlyphIndex(&g_ttf, '>');
        else if (cp == 0x25BE || cp == 0x25BC) gid = stbtt_FindGlyphIndex(&g_ttf, 'v');
        else if (cp == 0x00B7) {
            gid = stbtt_FindGlyphIndex(&g_ttf, 0x30FB);
            if (gid == 0) {
                /* GB2312 字库缺失中点时自绘居中圆点，避免显示 ? */
                int ascent = 0, descent = 0, line_gap = 0;
                stbtt_GetFontVMetrics(&g_ttf, &ascent, &descent, &line_gap);
                int d = px_size / 5;
                if (d < 3) d = 3;
                if (d > 8) d = 8;
                uint8_t *dot = (uint8_t *)malloc((size_t)d * (size_t)d);
                if (dot) {
                    memset(dot, 255, (size_t)d * (size_t)d);
                    if (d >= 4) {
                        dot[0] = 96;
                        dot[d - 1] = 96;
                        dot[(d - 1) * d] = 96;
                        dot[d * d - 1] = 96;
                    }
                    e->cp = cp;
                    e->px_size = px_size;
                    e->w = d;
                    e->h = d;
                    e->xoff = px_size / 6;
                    e->yoff = -(int)roundf((float)ascent * scale) + (px_size - d) / 2;
                    e->advance = d + (px_size / 3);
                    e->bitmap = dot;
                    e->stamp = ++g_cache_clock;
                    return e;
                }
            }
        }
        if (gid == 0 && cp > 127) {
            gid = stbtt_FindGlyphIndex(&g_ttf, '?');
        }
    }

    int adv = 0, lsb = 0;
    stbtt_GetGlyphHMetrics(&g_ttf, gid, &adv, &lsb);

    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBox(&g_ttf, gid, scale, scale, &x0, &y0, &x1, &y1);
    int w = x1 - x0;
    int h = y1 - y0;
    uint8_t *bmp = NULL;
    if (w > 0 && h > 0 && w < 256 && h < 256) {
        bmp = (uint8_t *)malloc((size_t)w * (size_t)h);
        if (bmp) {
            stbtt_MakeGlyphBitmap(&g_ttf, bmp, w, h, w, scale, scale, gid);
        } else {
            w = h = 0;
        }
    } else {
        w = h = 0;
    }

    e->cp = cp;
    e->px_size = px_size;
    e->w = w;
    e->h = h;
    e->xoff = x0;
    e->yoff = y0;
    e->advance = (int)roundf((float)adv * scale);
    e->bitmap = bmp;
    e->stamp = ++g_cache_clock;
    return e;
}

uint32_t utf8_next(const char **p, const char *end) {
    const uint8_t *s = (const uint8_t *)(*p);
    const uint8_t *e = (const uint8_t *)end;
    if (!s || s >= e || *s == 0) return 0;

    uint8_t c = *s;
    if (c < 0x80) {
        *p = (const char *)(s + 1);
        return c;
    } else if ((c & 0xE0) == 0xC0 && s + 1 < e && (s[1] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
        *p = (const char *)(s + 2);
        return cp;
    } else if ((c & 0xF0) == 0xE0 && s + 2 < e && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (uint32_t)(s[2] & 0x3F);
        *p = (const char *)(s + 3);
        return cp;
    } else if ((c & 0xF8) == 0xF0 && s + 3 < e && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) | ((uint32_t)(s[2] & 0x3F) << 6) | (uint32_t)(s[3] & 0x3F);
        *p = (const char *)(s + 4);
        return cp;
    }
    *p = (const char *)(s + 1);
    return '?';
}

static void draw_fallback_char(int x, int y, uint32_t cp, int px_size, uint16_t color) {
    int scale = px_size / 8;
    if (scale < 1) scale = 1;
    if (cp < 32 || cp > 126) cp = '?';
    const uint8_t *rows = s_font8x8_basic[cp - 32];
    for (int r = 0; r < 8; r++) {
        uint8_t bits = rows[r];
        for (int c = 0; c < 8; c++) {
            if (bits & (1 << c)) {
                gfx_fill_rect(x + c * scale, y + r * scale, scale, scale, color);
            }
        }
    }
}

/* 适老化 / 儿童友好的字号放大：小字统一放大，标题以上保持原样，
   避免版面被撑破。所有文本绘制入口都经过这里，保证测量与绘制一致。 */
int g_text_boost = 1;

static int fbx_scale_px(int px) {
    if (!g_text_boost || px <= 0) return px;
    if (px <= 12) return px + 5;        /* 12→17 */
    if (px <= 14) return px + 5;        /* 13→18 14→19 */
    if (px <= 17) return px + 5;        /* 15→20 17→22 */
    if (px <= 20) return px + 4;        /* 19→23 20→24 */
    if (px <= 26) return px * 6 / 5;    /* 22→26 24→28 26→31 */
    if (px <= 30) return px * 11 / 10;  /* 30→33 */
    return px;
}

int gfx_scale_font_px(int px) {
    return fbx_scale_px(px);
}

int gfx_measure_text(const char *utf8, int px_size) {
    if (!utf8) return 0;
    px_size = fbx_scale_px(px_size);
    const char *p = utf8;
    const char *end = utf8 + strlen(utf8);
    int w = 0;
    if (!g_font_ready) {
        int scale = px_size / 8;
        if (scale < 1) scale = 1;
        while (p < end) {
            utf8_next(&p, end);
            w += 8 * scale;
        }
        return w;
    }
    while (p < end) {
        uint32_t cp = utf8_next(&p, end);
        if (!cp) break;
        const GlyphEntry *g = get_glyph(cp, px_size);
        w += g ? g->advance : px_size / 2;
    }
    return w;
}

void gfx_draw_text(int x, int y, const char *utf8, int px_size, uint16_t color) {
    if (!utf8) return;
    px_size = fbx_scale_px(px_size);
    const char *p = utf8;
    const char *end = utf8 + strlen(utf8);

    if (!g_font_ready) {
        int scale = px_size / 8;
        if (scale < 1) scale = 1;
        int cx = x;
        while (p < end) {
            uint32_t cp = utf8_next(&p, end);
            if (!cp) break;
            draw_fallback_char(cx, y, cp, px_size, color);
            cx += 8 * scale;
        }
        return;
    }

    int ascent = 0, descent = 0, line_gap = 0;
    stbtt_GetFontVMetrics(&g_ttf, &ascent, &descent, &line_gap);
    float scale = stbtt_ScaleForPixelHeight(&g_ttf, (float)px_size);
    int baseline = y + (int)roundf((float)ascent * scale);
    int cx = x;

    while (p < end) {
        uint32_t cp = utf8_next(&p, end);
        if (!cp) break;
        const GlyphEntry *g = get_glyph(cp, px_size);
        if (!g) continue;
        if (g->bitmap && g->w > 0 && g->h > 0) {
            int gx = cx + g->xoff;
            int gy = baseline + g->yoff;
            for (int row = 0; row < g->h; row++) {
                for (int col = 0; col < g->w; col++) {
                    uint8_t a = g->bitmap[row * g->w + col];
                    if (a > 12) {
                        gfx_blend_pixel(gx + col, gy + row, color, a);
                    }
                }
            }
        }
        cx += g->advance;
    }
}

void gfx_draw_text_bold(int x, int y, const char *utf8, int px_size, uint16_t color) {
    gfx_draw_text(x, y, utf8, px_size, color);
    gfx_draw_text(x + 1, y, utf8, px_size, color);
}

void gfx_draw_text_centered(Rect r, const char *utf8, int px_size, uint16_t color) {
    int tw = gfx_measure_text(utf8, px_size);
    int tx = r.x + (r.w - tw) / 2;
    int ty = r.y + (r.h - fbx_scale_px(px_size)) / 2 - 1;
    gfx_draw_text(tx, ty, utf8, px_size, color);
}

int gfx_draw_text_page(Rect area, const char *utf8, int len, int start_offset,
                       int px_size, int line_spacing, uint16_t color) {
    if (!utf8 || start_offset >= len) return len;
    px_size = fbx_scale_px(px_size);
    const char *p = utf8 + start_offset;
    const char *end = utf8 + len;

    int ascent = 0, descent = 0, line_gap = 0;
    float scale = 1.0f;
    if (g_font_ready) {
        stbtt_GetFontVMetrics(&g_ttf, &ascent, &descent, &line_gap);
        scale = stbtt_ScaleForPixelHeight(&g_ttf, (float)px_size);
    }

    int line_h = px_size + line_spacing;
    int cy = area.y;
    int cx = area.x;
    int max_x = area.x + area.w;
    int max_y = area.y + area.h;

    while (p < end) {
        if (cy + px_size > max_y) break;
        const char *cur = p;
        uint32_t cp = utf8_next(&p, end);
        if (!cp) break;
        if (cp == '\r') continue;
        if (cp == '\n') {
            cx = area.x;
            cy += line_h;
            continue;
        }
        if (cp == '\t') cp = ' ';

        int adv = px_size / 2;
        const GlyphEntry *g = NULL;
        if (g_font_ready) {
            g = get_glyph(cp, px_size);
            if (g) adv = g->advance;
        } else {
            int fscale = px_size / 8;
            if (fscale < 1) fscale = 1;
            adv = 8 * fscale;
        }

        if (cx + adv > max_x && cx > area.x) {
            p = cur;
            cx = area.x;
            cy += line_h;
            continue;
        }

        if (g_font_ready && g && g->bitmap && g->w > 0 && g->h > 0) {
            int baseline = cy + (int)roundf((float)ascent * scale);
            int gx = cx + g->xoff;
            int gy = baseline + g->yoff;
            for (int row = 0; row < g->h; row++) {
                for (int col = 0; col < g->w; col++) {
                    uint8_t a = g->bitmap[row * g->w + col];
                    if (a > 12) {
                        gfx_blend_pixel(gx + col, gy + row, color, a);
                    }
                }
            }
        } else if (!g_font_ready) {
            draw_fallback_char(cx, cy, cp, px_size, color);
        }
        cx += adv;
    }

    return (int)(p - utf8);
}
