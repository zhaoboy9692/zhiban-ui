#ifndef FB_GFX_H
#define FB_GFX_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int x, y, w, h;
} Rect;

#define rgb565(r, g, b) \
    ((uint16_t)((((uint16_t)(r) & 0xF8U) << 8) | (((uint16_t)(g) & 0xFCU) << 3) | ((uint16_t)(b) >> 3)))

static inline bool rect_contains(Rect r, int x, int y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static inline bool rect_contains_pad(Rect r, int x, int y, int pad) {
    return x >= r.x - pad && x < r.x + r.w + pad && y >= r.y - pad && y < r.y + r.h + pad;
}

int  fb_init(int rot);
void fb_shutdown(void);
void fb_set_rotation(int rot);
int  fb_get_rotation(void);
int  gfx_width(void);
int  gfx_height(void);
void fb_present(void);
int  fb_was_overwritten(void);
void fb_reassert(void);
uint16_t *gfx_shadow_buf(void);
void fb_get_info(int *phys_w, int *phys_h, int *bpp, int *stride, int *yres_virt);

int  font_init(const char *ttf_path);
void font_shutdown(void);
int  font_glyph_index(uint32_t codepoint);

void gfx_clear(uint16_t color);
void gfx_set_clip(int x, int y, int w, int h);
void gfx_reset_clip(void);
void gfx_build_wallpaper(int theme_id);
void gfx_clear_wallpaper(int theme_id);
void gfx_put_pixel(int x, int y, uint16_t color);
void gfx_blend_pixel(int x, int y, uint16_t color, uint8_t alpha);
void gfx_fill_rect(int x, int y, int w, int h, uint16_t color);
void gfx_fill_rect_alpha(int x, int y, int w, int h, uint16_t color, uint8_t alpha);
void gfx_stroke_rect(int x, int y, int w, int h, int thickness, uint16_t color);
void gfx_fill_round_rect(int x, int y, int w, int h, int radius, uint16_t color);
void gfx_fill_round_rect_alpha(int x, int y, int w, int h, int radius, uint16_t color, uint8_t alpha);
void gfx_fill_round_rect_grad(int x, int y, int w, int h, int radius, uint16_t top_col, uint16_t bot_col);
void gfx_stroke_round_rect(int x, int y, int w, int h, int radius, int thickness, uint16_t color);
void gfx_fill_circle(int cx, int cy, int r, uint16_t color);
void gfx_stroke_circle(int cx, int cy, int r, int thickness, uint16_t color);
void gfx_draw_line(int x0, int y0, int x1, int y1, int thickness, uint16_t color);
void gfx_blit_rgb565(int dst_x, int dst_y, int dst_w, int dst_h,
                     const uint16_t *src, int src_w, int src_h);

int  gfx_scale_font_px(int px);
int  gfx_measure_text(const char *utf8, int px_size);
void gfx_draw_text(int x, int y, const char *utf8, int px_size, uint16_t color);
/* 字库只有常规字重，用 1px 双描边模拟半粗，用于标题与数字 */
void gfx_draw_text_bold(int x, int y, const char *utf8, int px_size, uint16_t color);
void gfx_draw_text_centered(Rect r, const char *utf8, int px_size, uint16_t color);
/* Draws wrapped UTF-8 text starting at byte offset *offset; returns next byte offset (or total len if EOF) */
int  gfx_draw_text_page(Rect area, const char *utf8, int len, int start_offset,
                        int px_size, int line_spacing, uint16_t color);

/* UTF-8 helper */
uint32_t utf8_next(const char **p, const char *end);

#ifdef __cplusplus
}
#endif

#endif
