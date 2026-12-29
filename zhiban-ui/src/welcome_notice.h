#ifndef WELCOME_NOTICE_H
#define WELCOME_NOTICE_H

#include "apps.h"
#include <stdint.h>

void welcome_notice_init(uint64_t now_ms);
int  welcome_notice_is_active(void);
void welcome_notice_tick(AppState *st);
int  welcome_notice_handle_event(AppState *st, const TouchEvent *ev);
void welcome_notice_render(AppState *st);

#ifdef ZB_PREVIEW
void welcome_notice_preview_show(uint64_t now_ms, uint64_t elapsed_ms);
#endif

#endif
