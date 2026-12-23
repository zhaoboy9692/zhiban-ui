#ifndef LCD_WASH_H
#define LCD_WASH_H

#include "apps.h"

void lcd_wash_init(void);
int  lcd_wash_is_active(void);
void lcd_wash_start(AppState *st, int minutes);
void lcd_wash_stop(AppState *st, int enter_sleep);
int  lcd_wash_tick(AppState *st);
int  lcd_wash_handle_event(AppState *st, const TouchEvent *ev);
void lcd_wash_render(AppState *st);

#endif
