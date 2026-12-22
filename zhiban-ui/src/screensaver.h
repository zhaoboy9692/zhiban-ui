#ifndef SCREENSAVER_H
#define SCREENSAVER_H

#include "apps.h"

#ifdef __cplusplus
extern "C" {
#endif

void screensaver_init(void);
void screensaver_notify_activity(uint64_t now_ms);
void screensaver_enter(AppState *st);
void screensaver_exit(AppState *st);
int  screensaver_is_active(void);
/* Returns 1 when a redraw is required */
int  screensaver_tick(AppState *st);
void screensaver_render(AppState *st);

#ifdef __cplusplus
}
#endif

#endif
