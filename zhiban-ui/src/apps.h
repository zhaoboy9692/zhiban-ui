#ifndef APPS_H
#define APPS_H

#include "fb_gfx.h"
#include "touch_input.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SCREEN_HOME = 0,
    /* Page 0: Daily Essentials (6 apps, 2x3) */
    SCREEN_CLOCK,
    SCREEN_WEATHER,
    SCREEN_FM,
    SCREEN_AUDIO_ZEN,
    SCREEN_EBOOK,
    SCREEN_FILES,
    /* Page 1: Translate & Productivity (6 apps, 2x3) */
    SCREEN_TRANSLATE,
    SCREEN_AI_HUB,
    SCREEN_TODO_CAL,
    SCREEN_SMARTHOME,
    SCREEN_NOTIFY,
    SCREEN_SYSMON,
    /* Page 2: Study & Media */
    SCREEN_ENGLISH_STUDY,
    SCREEN_CLASSICAL_STUDY,
    SCREEN_STORYBOOK,
    SCREEN_FLASHCARD,
    SCREEN_PHOTOS,
    SCREEN_VIDEO,
    /* Page 3: Fun & Settings */
    SCREEN_MOTION_GAME,
    SCREEN_GAME,
    SCREEN_SETTINGS,
    /* Elder Companion Screens */
    SCREEN_ELDER_MED,
    SCREEN_ELDER_FAMILY,
    SCREEN_ELDER_NEWS,
    SCREEN_ELDER_MEMOIR,
    SCREEN_ELDER_BRAIN,
    /* Wi-Fi Settings */
    SCREEN_WIFI,
    /* Kids OS 3D Cartoon Screens */
    SCREEN_PET,
    SCREEN_HUB_LEARN,
    SCREEN_HUB_AUDIO,
    SCREEN_HUB_TOOL,
    SCREEN_GAME_ISLAND,
    SCREEN_WAKEUP,
    /* Kids Study Modules */
    SCREEN_STUDY_HANZI,
    SCREEN_STUDY_MATH,
    SCREEN_STUDY_POEM,
    SCREEN_STUDY_REPORT
} ScreenId;

#define TOPBAR_H 66

typedef struct {
    ScreenId screen;
    int home_page;       /* 0..2 */
    int elder_mode;      /* 0=standard desktop, 1=elder big-font companion */
    int elder_page;      /* 0..1 */
    int wallpaper_theme; /* 0..3 */
    int kid_theme;             /* 0=男宝蓝天版, 1=女宝粉甜版 */
    int game_daily_limit;       /* 3/5/10/0(不限), 默认 5 */
    int game_today_date;        /* YYYYMMDD */
    int game_today_plays;       /* 今日已玩局数 */
    int game_today_reward_mask; /* 按游戏独立记录今日已领星星位掩码 (每游戏每天仅 1 次, +1 星星) */
    int float_pet_on;           /* 桌面悬浮宠物开关: 1=开启(默认), 0=关闭 */
    int rot;
    int brightness;
    int time_12h;          /* 0=24h (default), 1=12h */
    int saver_timeout_sec; /* 0=off, 30/45/60/120/300 sec */
    int sleep_timeout_min; /* 0=never, 1/3/5/10 min auto screen-off */
    int is_sleeping;       /* 1=backlight off low-power sleep */
    int battery_pct;
    int battery_charging;
    int running;
    int need_redraw;
    uint64_t now_ms;
    char ip_addr[32];
} AppState;

/* Common palette */
/* 统一由 ui_theme.h 的设计令牌驱动；旧名保留以免大范围改动 */
#include "ui_theme.h"

#define COL_BG          (UI->bg_top)
#define COL_BAR         (UI->surface_alt)
#define COL_CARD        (UI->surface)
#define COL_CARD_BORDER (UI->hairline)
#define COL_TEXT        (UI->ink)
#define COL_MUTED       (UI->muted)
#define COL_BLUE        (UI->accent_soft)   /* 旧代码里当“填充底”用 */
#define COL_ON_ACCENT   (UI->on_accent)
#define COL_ACCENT      (UI->accent)
#define COL_EMERALD     (UI->ok)
#define COL_AMBER       (UI->warn)
#define COL_ROSE        (UI->danger)
#define COL_PURPLE      (UI->surface_alt)
#define COL_CYAN        (UI->accent)

/* Sysfs & config helpers implemented in main.c */
void app_load_config(AppState *st);
void app_save_config(const AppState *st);
void app_update_sys_status(AppState *st);
void app_set_brightness(AppState *st, int val);
void app_draw_topbar(const AppState *st, const char *title, int is_subpage);
/* Returns 1 if tap was consumed by topbar */
int  app_handle_topbar_tap(AppState *st, int x, int y, int is_subpage);
void app_enter_standby(AppState *st);   /* 切回原厂桌面（设置页入口） */
void app_enter_sleep(AppState *st);     /* 立即息屏休眠（触摸/按键/闹钟唤醒） */
void app_wake_from_sleep(AppState *st);
void app_system_reboot(AppState *st);
void app_system_poweroff(AppState *st);
int  app_handle_back_to_home(AppState *st);
void app_sync_time_async(void);
const char *app_time_period_zh(int hour);

/* 1. Clock & Pomodoro */
void clock_app_init(void);
void clock_app_shutdown(void);
void clock_app_handle_event(AppState *st, const TouchEvent *ev);
void clock_app_tick(AppState *st);
void clock_app_render(AppState *st);

/* 1b. Alarm: background tick + ringing overlay, driven from main loop */
void clock_alarm_init(void);
void clock_alarm_reload(void);
void clock_alarm_next_summary(char *buf, size_t cap);
void clock_alarm_bg_tick(AppState *st);
int  clock_alarm_is_ringing(void);
int  clock_alarm_handle_overlay(AppState *st, int x, int y);
void clock_alarm_render_overlay(AppState *st);

/* 2. Weather */
void weather_init(void);
void weather_shutdown(void);
void weather_handle_event(AppState *st, const TouchEvent *ev);
void weather_tick(AppState *st);
void weather_render(AppState *st);
void weather_get_brief(char *out, size_t len);
void weather_refresh_if_needed(void);

/* 3. Network FM */
void fm_init(void);
void fm_shutdown(void);
void fm_handle_event(AppState *st, const TouchEvent *ev);
void fm_tick(AppState *st);
void fm_render(AppState *st);
void fm_pause_if_playing(void);
int  fm_is_playing(void);
void fm_reload(void);
void fm_enter_elder_opera(void);
void fm_get_status(char *name_out, size_t ncap, char *status_out, size_t scap, int *playing_out);
void fm_remote_ctl(const char *action);

/* 4. White Noise & Local Music */
void zen_init(void);
void zen_shutdown(void);
void zen_handle_event(AppState *st, const TouchEvent *ev);
void zen_tick(AppState *st);
void zen_render(AppState *st);
void zen_pause_if_playing(void);
int  zen_is_playing(void);
void zen_play_file(const char *path);
void zen_reload(void);
/* Ambient fullscreen: controls hide after 5s of no touch while playing */
int  zen_fullscreen_active(void);
void zen_exit_fullscreen(void);

/* 5. E-Book */
void ebook_init(void);
void ebook_shutdown(void);
void ebook_handle_event(AppState *st, const TouchEvent *ev);
void ebook_render(AppState *st);
void ebook_open_file(const char *path);
void ebook_reload(void);
void ebook_tick(AppState *st);
/* Auto reading: Youdao TTS sentence by sentence */
void ebook_tts_stop(void);

/* 6. Storage & TF Card File Manager */
void files_init(void);
void files_shutdown(void);
void files_handle_event(AppState *st, const TouchEvent *ev);
void files_render(AppState *st);

/* 7. Standalone Bilingual Translator */
void translate_init(void);
void translate_shutdown(void);
void translate_handle_event(AppState *st, const TouchEvent *ev);
void translate_tick(AppState *st);
void translate_render(AppState *st);
void translate_reload(void);

/* 8. AI Voice Roles */
void aihub_init(void);
void aihub_shutdown(void);
void aihub_handle_event(AppState *st, const TouchEvent *ev);
void aihub_render(AppState *st);

/* 9. Todo & Calendar */
void todo_init(void);
void todo_shutdown(void);
void todo_handle_event(AppState *st, const TouchEvent *ev);
void todo_render(AppState *st);
void todo_reload(void);

/* 10. Smart Home */
void smarthome_init(void);
void smarthome_shutdown(void);
void smarthome_handle_event(AppState *st, const TouchEvent *ev);
void smarthome_render(AppState *st);
void smarthome_reload(void);

/* 11. Notification Center */
void notify_init(void);
void notify_shutdown(void);
void notify_bg_tick(AppState *st);
void notify_handle_event(AppState *st, const TouchEvent *ev);
void notify_render(AppState *st);
int  notify_unread_count(void);

/* 12. PC / System Monitor */
void sysmon_init(void);
void sysmon_shutdown(void);
void sysmon_bg_tick(AppState *st);
void sysmon_handle_event(AppState *st, const TouchEvent *ev);
void sysmon_tick(AppState *st);
void sysmon_render(AppState *st);

/* 13. Study Flashcards (with real voice pronunciation) */
void flashcard_init(void);
void flashcard_shutdown(void);
void flashcard_handle_event(AppState *st, const TouchEvent *ev);
void flashcard_render(AppState *st);
void flashcard_reload(void);

/* 13b. K12 Progressive English Academy */
void english_study_init(void);
void english_study_shutdown(void);
void english_study_handle_event(AppState *st, const TouchEvent *ev);
void english_study_tick(AppState *st);
void english_study_render(AppState *st);
void english_study_reload(void);
void english_study_stop_audio(void);

/* 13c. K12 Classical Chinese Academy (Full texts + Knowledge Points) */
void classical_study_init(void);
void classical_study_shutdown(void);
void classical_study_handle_event(AppState *st, const TouchEvent *ev);
void classical_study_tick(AppState *st);
void classical_study_render(AppState *st);
void classical_study_reload(void);
void classical_study_stop_audio(void);

/* 13d. Grade 1-3 English Picture Books & Bedtime Stories */
void storybook_init(void);
void storybook_shutdown(void);
void storybook_handle_event(AppState *st, const TouchEvent *ev);
void storybook_tick(AppState *st);
void storybook_render(AppState *st);
void storybook_reload(void);
void storybook_stop_audio(void);
int  storybook_is_playing(void);

/* 14. Photo Frame */
void photos_init(void);
void photos_shutdown(void);
void photos_handle_event(AppState *st, const TouchEvent *ev);
void photos_tick(AppState *st);
void photos_render(AppState *st);
void photos_open_file(const char *path);
void photos_reload(void);

/* 15. Video Player */
void video_init(void);
void video_reload(void);
void video_shutdown(void);
void video_handle_event(AppState *st, const TouchEvent *ev);
void video_tick(AppState *st);
void video_render(AppState *st);
void video_open_file(const char *path);
void video_pause_if_playing(void);

/* 16. Motion Games (G-Sensor) */
void motion_init(void);
void motion_shutdown(void);
void motion_handle_event(AppState *st, const TouchEvent *ev);
void motion_tick(AppState *st);
void motion_render(AppState *st);

/* 17. Classic Arcade (5-in-1) */
void game_init(void);
void game_shutdown(void);
void game_handle_event(AppState *st, const TouchEvent *ev);
void game_tick(AppState *st);
void game_render(AppState *st);

/* 18. Appearance & Settings */
void settings_init(void);
void settings_shutdown(void);
void settings_handle_event(AppState *st, const TouchEvent *ev);
void settings_render(AppState *st);
int  settings_get_vol(void);
void settings_set_vol(int v);
int  settings_get_autostart(void);
void settings_set_autostart(int enable);

/* 18b. On-Device HTTP Control & Mobile App Server (:9002) */
void web_ctrl_init(void);
void web_ctrl_shutdown(void);
void web_ctrl_tick(AppState *st);
void notify_add_external(const char *title, const char *body, AppState *st);

/* 19. Elder Companion Modules */
void elder_home_render(const AppState *st);
void elder_home_handle_event(AppState *st, const TouchEvent *ev);

void elder_med_init(void);
void elder_med_shutdown(void);
void elder_med_reload(void);
void elder_med_bg_tick(AppState *st);
void elder_med_tick(AppState *st);
int  elder_med_is_ringing(void);
int  elder_med_handle_overlay(AppState *st, int x, int y);
void elder_med_render_overlay(AppState *st);
void elder_med_handle_event(AppState *st, const TouchEvent *ev);
void elder_med_render(AppState *st);
int  elder_med_pending_count(void);

void elder_family_init(void);
void elder_family_shutdown(void);
void elder_family_reload(void);
void elder_family_open_sos_tab(void);
void elder_family_tick(AppState *st);
void elder_family_handle_event(AppState *st, const TouchEvent *ev);
void elder_family_render(AppState *st);
int  elder_family_unread_count(void);
void elder_family_bg_tick(AppState *st);
void elder_family_voice_emergency_tick(AppState *st);
int  elder_family_checked_in_today(char *out, size_t cap);

void elder_news_init(void);
void elder_news_shutdown(void);
void elder_news_reload(void);
void elder_news_tick(AppState *st);
void elder_news_handle_event(AppState *st, const TouchEvent *ev);
void elder_news_render(AppState *st);

void elder_memoir_init(void);
void elder_memoir_shutdown(void);
void elder_memoir_reload(void);
void elder_memoir_tick(AppState *st);
void elder_memoir_handle_event(AppState *st, const TouchEvent *ev);
void elder_memoir_render(AppState *st);

void elder_brain_init(void);
void elder_brain_shutdown(void);
void elder_brain_handle_event(AppState *st, const TouchEvent *ev);
void elder_brain_render(AppState *st);

/* 20. Wi-Fi Settings (paginated scan + on-screen full keyboard) */
void wifi_app_init(void);
void wifi_app_on_enter(AppState *st);
void wifi_app_tick(AppState *st);
void wifi_app_handle_event(AppState *st, const TouchEvent *ev);
void wifi_app_render(AppState *st);
const char *wifi_app_current_ssid(void);
#ifdef ZB_PREVIEW
void wifi_app_preview_seed(void);
#endif

/* 21. Pet Companion (奶糖犬) */
void pet_init(void);
void pet_tick(AppState *st);
void pet_handle_event(AppState *st, const TouchEvent *ev);
void pet_render(AppState *st);
int  pet_get_stars(void);
void pet_add_stars(int delta);
void pet_reset_all(void);
const char *pet_get_name(void);
int  pet_get_level(void);
const char *pet_get_title(void);
void pet_float_draw(AppState *st);
int  pet_float_handle_touch(AppState *st, const TouchEvent *ev);
#ifdef ZB_PREVIEW
void pet_preview_show_levelup(void);
void pet_preview_set(int species, int panda_scene, int modal);
void pet_preview_set_dress(int species, int panda_scene, int dress);
void pet_preview_float_tap(AppState *st);
#endif

/* 22. Kids Secondary Hub Menus (学习乐园 / 听读乐园 / 宝宝工具) */
void hub_handle_event(AppState *st, const TouchEvent *ev);
void hub_render(AppState *st);

/* 23. Game Island (8 mini-games including 6 built-in kids games) */
void game_island_init(void);
void game_island_tick(AppState *st);
void game_island_handle_event(AppState *st, const TouchEvent *ev);
void game_island_render(AppState *st);
#ifdef ZB_PREVIEW
void game_island_preview_limit(void);
#endif

/* 24. Wakeup Word & Sensitivity Settings */
void wakeup_init(void);
void wakeup_handle_event(AppState *st, const TouchEvent *ev);
void wakeup_render(AppState *st);
const char *wakeup_current_label(void);

/* 25. Kids Study (趣味识字 / 凑十法数学 / 古诗接龙 / 学习成长报告 & 打卡) */
void study_kids_init(void);
void study_kids_handle_event(AppState *st, const TouchEvent *ev);
void study_kids_render(AppState *st);
/* kind: 0=识字, 1=数学, 2=古诗, 3=英语 */
void study_log_add(int kind);
void study_log_get(int *t_hanzi, int *t_math, int *t_poem, int *t_en,
                   int *tot_hanzi, int *tot_math, int *tot_poem, int *tot_en);

#ifdef __cplusplus
}
#endif

#endif
