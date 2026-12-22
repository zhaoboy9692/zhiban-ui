#ifndef ASSETS_H
#define ASSETS_H

#ifdef __cplusplus
extern "C" {
#endif

/* Draw cached 800x480 background image (JPG/PNG) onto shadow buffer. Returns 0 on success, -1 on miss/error. */
int  assets_draw_bg(const char *name);
/* Draw cached RGBA PNG icon scaled to (w, h) with proper alpha blending. Returns 0 on success, -1 on miss/error. */
int  assets_draw_icon(const char *name, int x, int y, int w, int h);
void assets_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
