/* 桌面预览宿主：把 zhiban_ui 的界面渲染到本地 PPM，用于在没有机器人的情况下校验布局。
 * 构建：见 tools/build_preview.sh。不属于设备固件，不进 ARM 构建。 */
#include "apps.h"
#include "welcome_notice.h"
#include "fb_gfx.h"
#include "screensaver.h"
#include "touch_input.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- touch_input.c 的替身（桌面无 evdev） ---- */
int  touch_init(void) { return 0; }
void touch_shutdown(void) {}
int  touch_set_grab(int enable) { (void)enable; return 0; }
void touch_set_rotation(int rot) { (void)rot; }
int  touch_poll(TouchEvent *out, int max) { (void)out; (void)max; return 0; }
void touch_get_state(int *d, int *x, int *y) { *d = 0; *x = 0; *y = 0; }
void touch_get_info(char *p, int plen, int *a, int *b, int *c, int *d) {
    snprintf(p, (size_t)plen, "preview");
    *a = 0; *b = 800; *c = 0; *d = 480;
}

static int g_w = 800, g_h = 480;

extern const uint16_t *zb_preview_phys(void);
extern void zb_preview_home(AppState *st, int page, int theme);

static void dump_ppm(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", g_w, g_h);
    /* fb_present(rot=1) 把 shadow(y,x) 写到 phys[x][479-y]，这里按同样布局取回 */
    const uint16_t *phys = zb_preview_phys();
    for (int y = 0; y < g_h; y++) {
        int col = 479 - y;
        for (int x = 0; x < g_w; x++) {
            uint16_t c = phys[(size_t)x * 480 + (size_t)col];
            unsigned char rgb[3];
            rgb[0] = (unsigned char)(((c >> 11) & 0x1F) * 255 / 31);
            rgb[1] = (unsigned char)(((c >> 5) & 0x3F) * 255 / 63);
            rgb[2] = (unsigned char)((c & 0x1F) * 255 / 31);
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
}

static void render_screen_by_id(AppState *st, ScreenId id) {
    switch (id) {
        case SCREEN_HOME: zb_preview_home(st, st->home_page, st->wallpaper_theme); break;
        case SCREEN_CLOCK: clock_app_render(st); break;
        case SCREEN_WEATHER: weather_render(st); break;
        case SCREEN_FM: fm_render(st); break;
        case SCREEN_AUDIO_ZEN: zen_render(st); break;
        case SCREEN_EBOOK: ebook_render(st); break;
        case SCREEN_FILES: files_render(st); break;
        case SCREEN_TRANSLATE: translate_render(st); break;
        case SCREEN_AI_HUB: aihub_render(st); break;
        case SCREEN_TODO_CAL: todo_render(st); break;
        case SCREEN_SMARTHOME: smarthome_render(st); break;
        case SCREEN_NOTIFY: notify_render(st); break;
        case SCREEN_SYSMON: sysmon_render(st); break;
        case SCREEN_FLASHCARD: flashcard_render(st); break;
        case SCREEN_ENGLISH_STUDY: english_study_render(st); break;
        case SCREEN_CLASSICAL_STUDY: classical_study_render(st); break;
        case SCREEN_STORYBOOK: storybook_render(st); break;
        case SCREEN_PHOTOS: photos_render(st); break;
        case SCREEN_VIDEO: video_render(st); break;
        case SCREEN_MOTION_GAME: motion_render(st); break;
        case SCREEN_GAME: game_render(st); break;
        case SCREEN_SETTINGS: settings_render(st); break;
        default: break;
    }
}

static void finish(const char *path) {
    fb_present();
    dump_ppm(path);
    printf("wrote %s\n", path);
}

static void tap(AppState *st, int x, int y) {
    TouchEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = TOUCH_TAP;
    ev.x = x; ev.y = y; ev.start_x = x; ev.start_y = y;
    switch (st->screen) {
    case SCREEN_CLOCK: clock_app_handle_event(st, &ev); break;
    case SCREEN_WEATHER: weather_handle_event(st, &ev); break;
    case SCREEN_FM: fm_handle_event(st, &ev); break;
    case SCREEN_AUDIO_ZEN: zen_handle_event(st, &ev); break;
    case SCREEN_EBOOK: ebook_handle_event(st, &ev); break;
    case SCREEN_TRANSLATE: translate_handle_event(st, &ev); break;
    case SCREEN_ENGLISH_STUDY: english_study_handle_event(st, &ev); break;
    case SCREEN_CLASSICAL_STUDY: classical_study_handle_event(st, &ev); break;
    case SCREEN_STORYBOOK: storybook_handle_event(st, &ev); break;
    case SCREEN_SETTINGS: settings_handle_event(st, &ev); break;
    default: break;
    }
}

static void new_state(AppState *st, ScreenId screen) {
    memset(st, 0, sizeof(*st));
    st->screen = screen;
    {   const char *th = getenv("ZB_THEME");
        st->wallpaper_theme = th ? (atoi(th) & 3) : 0;
    }
    st->rot = 1;
    st->brightness = 200;
    st->battery_pct = 76;
    st->battery_charging = 0;
    st->running = 1;
    st->need_redraw = 1;
    st->now_ms = 123456;
    st->saver_timeout_sec = 45;
    st->time_12h = 0;
    snprintf(st->ip_addr, sizeof(st->ip_addr), "192.168.31.33");
}

extern void settings_preview_sub(int sub);
extern void study_kids_preview_math_ten(void);
int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "all";
    const char *outdir = argc > 2 ? argv[2] : "/tmp/pv";
    const char *font = argc > 3 ? argv[3] : "/System/Library/Fonts/Supplemental/Arial Unicode.ttf";
    {   const char *th0 = getenv("ZB_THEME");
        int theme0 = th0 ? atoi(th0) : 0;
        if (theme0) { ui_theme_init(theme0); gfx_build_wallpaper(theme0); }
    }

    if (fb_init(1) != 0) { fprintf(stderr, "fb_init failed\n"); return 1; }
    if (font_init(font) != 0) { fprintf(stderr, "font_init failed: %s\n", font); return 1; }
    {   const char *th1 = getenv("ZB_THEME");
        int t1 = th1 ? atoi(th1) : 0;
        ui_theme_init(t1);
        gfx_build_wallpaper(t1);
    }

    char path[512];
    AppState st;

    weather_init();
    /* 等网络数据回填 */
    for (int i = 0; i < 60; i++) {
        char brief[64];
        weather_get_brief(brief, sizeof(brief));
        if (brief[0]) break;
        usleep(200 * 1000);
    }
    clock_app_init();
    ebook_init();
    english_study_init();
    classical_study_init();
    storybook_init();
    fm_init();
    zen_init();
    if (!strcmp(what, "v6")) {
        pet_init();
        study_kids_init();
        game_island_init();
        wifi_app_preview_seed();

        /* 1. 蓝色奶糖犬戴暖暖围巾 */
        ui_theme_apply_kid(0); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_preview_set_dress(0, 0, 4);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/01_dog_scarf_glasses.ppm", outdir); finish(path);

        /* 2. 大熊猫竹林戴暖暖围巾 */
        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_preview_set_dress(1, 0, 4);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/02_panda_scarf.ppm", outdir); finish(path);

        /* 3. 大熊猫戴酷炫墨镜 */
        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_preview_set_dress(1, 0, 2);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/03_panda_glasses.ppm", outdir); finish(path);

        /* 4. 4x2 学习乐园 + 今日打卡横条 */
        new_state(&st, SCREEN_HUB_LEARN); st.kid_theme = 0;
        hub_render(&st);
        snprintf(path, sizeof(path), "%s/04_hub_learn_8.ppm", outdir); finish(path);

        /* 5. 趣味识字米字格大字 */
        new_state(&st, SCREEN_STUDY_HANZI); st.kid_theme = 0;
        study_kids_render(&st);
        snprintf(path, sizeof(path), "%s/05_study_hanzi.ppm", outdir); finish(path);

        /* 6. 趣味数学 凑十法图解 */
        new_state(&st, SCREEN_STUDY_MATH); st.kid_theme = 0;
        study_kids_preview_math_ten();
        study_kids_render(&st);
        snprintf(path, sizeof(path), "%s/06_study_math_ten.ppm", outdir); finish(path);

        /* 7. 古诗跟背与接龙 (女宝粉甜皮肤) */
        ui_theme_apply_kid(1); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_STUDY_POEM); st.kid_theme = 1;
        study_kids_render(&st);
        snprintf(path, sizeof(path), "%s/07_study_poem.ppm", outdir); finish(path);

        /* 8. 家长与电源页面 */
        ui_theme_apply_kid(0); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_SETTINGS); st.kid_theme = 0;
        st.game_daily_limit = 5; st.game_today_plays = 2;
        settings_preview_sub(3);
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/08_parent_guard.ppm", outdir); finish(path);

        /* 9. 游戏岛玩满今日局数护眼弹窗 */
        new_state(&st, SCREEN_GAME_ISLAND); st.kid_theme = 0;
        st.game_daily_limit = 5; st.game_today_plays = 5;
        game_island_preview_limit();
        game_island_render(&st);
        snprintf(path, sizeof(path), "%s/09_game_limit_modal.ppm", outdir); finish(path);

        /* 10. 手机直连真二维码扫码工作台 */
        new_state(&st, SCREEN_SETTINGS); st.kid_theme = 0;
        snprintf(st.ip_addr, sizeof(st.ip_addr), "192.168.31.33");
        settings_preview_sub(4);
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/10_mobile_qr.ppm", outdir); finish(path);

        /* 11. 首页带桌面悬浮宠物 + 气泡爱心 */
        new_state(&st, SCREEN_HOME); st.kid_theme = 0; st.float_pet_on = 1;
        pet_preview_set(0, 0, 0);
        pet_preview_float_tap(&st);
        zb_preview_home(&st, 0, 0);
        pet_float_draw(&st);
        snprintf(path, sizeof(path), "%s/11_home_float_pet.ppm", outdir); finish(path);

        /* 12. 语音唤醒重构页（8 固定萌名卡片 + 优化灵敏度） */
        new_state(&st, SCREEN_WAKEUP); st.kid_theme = 0;
        wakeup_init();
        wakeup_render(&st);
        snprintf(path, sizeof(path), "%s/12_wakeup_fixed.ppm", outdir); finish(path);
        return 0;
    }
    if (!strcmp(what, "v5")) {
        pet_init();

        /* 1. 蓝 · 飞行员奶糖犬 */
        ui_theme_apply_kid(0); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_preview_set(0, 0, 0);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/01_boy_dog.ppm", outdir); finish(path);

        /* 2. 粉 · 公主房奶糖犬 */
        ui_theme_apply_kid(1); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_PET); st.kid_theme = 1;
        pet_preview_set(0, 0, 0);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/02_girl_dog.ppm", outdir); finish(path);

        /* 3. 蓝 · 大熊猫竹林啃竹 */
        ui_theme_apply_kid(0); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_preview_set(1, 0, 0);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/03_boy_panda_eat.ppm", outdir); finish(path);

        /* 4. 蓝 · 大熊猫丛林荡秋千 */
        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_preview_set(1, 1, 0);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/04_boy_panda_play.ppm", outdir); finish(path);

        /* 5. 蓝 · 大熊猫泳池套泳圈 */
        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_preview_set(1, 2, 0);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/05_boy_panda_bath.ppm", outdir); finish(path);

        /* 6. 粉 · 大熊猫竹林啃竹 + 萌粉发卡 */
        ui_theme_apply_kid(1); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_PET); st.kid_theme = 1;
        pet_preview_set(1, 0, 0);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/06_girl_panda_eat.ppm", outdir); finish(path);

        /* 7. 4 套伙伴组合切换弹窗 */
        ui_theme_apply_kid(0); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_preview_set(0, 0, 4);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/07_pet_picker_4.ppm", outdir); finish(path);
        return 0;
    }
    if (!strcmp(what, "v4")) {
        pet_init();
        game_island_init();
        wakeup_init();
        screensaver_init();
        wifi_app_preview_seed();

        /* 男宝组 (8 张) */
        ui_theme_apply_kid(0); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_HOME); st.kid_theme = 0;
        zb_preview_home(&st, 0, 0);
        snprintf(path, sizeof(path), "%s/boy_01_home.ppm", outdir); finish(path);

        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/boy_02_pet.ppm", outdir); finish(path);

        new_state(&st, SCREEN_HUB_LEARN); st.kid_theme = 0;
        hub_render(&st);
        snprintf(path, sizeof(path), "%s/boy_03_hub_learn.ppm", outdir); finish(path);

        new_state(&st, SCREEN_ENGLISH_STUDY); st.kid_theme = 0;
        english_study_render(&st);
        snprintf(path, sizeof(path), "%s/boy_04_english_app.ppm", outdir); finish(path);

        new_state(&st, SCREEN_GAME_ISLAND); st.kid_theme = 0;
        game_island_render(&st);
        snprintf(path, sizeof(path), "%s/boy_05_game_island.ppm", outdir); finish(path);

        new_state(&st, SCREEN_WAKEUP); st.kid_theme = 0;
        wakeup_render(&st);
        snprintf(path, sizeof(path), "%s/boy_06_wakeup.ppm", outdir); finish(path);

        new_state(&st, SCREEN_WIFI); st.kid_theme = 0;
        wifi_app_render(&st);
        snprintf(path, sizeof(path), "%s/boy_07_wifi.ppm", outdir); finish(path);

        new_state(&st, SCREEN_HOME); st.kid_theme = 0;
        screensaver_render(&st);
        snprintf(path, sizeof(path), "%s/boy_08_screensaver.ppm", outdir); finish(path);

        /* 女宝组 (9 张) */
        ui_theme_apply_kid(1); gfx_build_wallpaper(0);
        new_state(&st, SCREEN_HOME); st.kid_theme = 1;
        zb_preview_home(&st, 0, 0);
        snprintf(path, sizeof(path), "%s/girl_01_home.ppm", outdir); finish(path);

        new_state(&st, SCREEN_PET); st.kid_theme = 1;
        pet_preview_show_levelup();
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/girl_02_pet_levelup.ppm", outdir); finish(path);

        new_state(&st, SCREEN_HUB_LEARN); st.kid_theme = 1;
        hub_render(&st);
        snprintf(path, sizeof(path), "%s/girl_03_hub_learn.ppm", outdir); finish(path);

        new_state(&st, SCREEN_ENGLISH_STUDY); st.kid_theme = 1;
        english_study_render(&st);
        snprintf(path, sizeof(path), "%s/girl_04_english_app.ppm", outdir); finish(path);

        new_state(&st, SCREEN_GAME_ISLAND); st.kid_theme = 1;
        game_island_render(&st);
        snprintf(path, sizeof(path), "%s/girl_05_game_island.ppm", outdir); finish(path);

        new_state(&st, SCREEN_WAKEUP); st.kid_theme = 1;
        wakeup_render(&st);
        snprintf(path, sizeof(path), "%s/girl_06_wakeup.ppm", outdir); finish(path);

        new_state(&st, SCREEN_WIFI); st.kid_theme = 1;
        wifi_app_render(&st);
        snprintf(path, sizeof(path), "%s/girl_07_wifi.ppm", outdir); finish(path);

        new_state(&st, SCREEN_HOME); st.kid_theme = 1;
        screensaver_render(&st);
        snprintf(path, sizeof(path), "%s/girl_08_screensaver.ppm", outdir); finish(path);

        new_state(&st, SCREEN_SETTINGS); st.kid_theme = 1;
        tap(&st, 660, 180); /* 进入「主题与屏幕」 */
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/girl_09_theme_panel.ppm", outdir); finish(path);
        return 0;
    }
    if (!strcmp(what, "v3")) {
        pet_init();
        game_island_init();
        wakeup_init();
        screensaver_init();
        wifi_app_preview_seed();

        /* 男宝蓝天版 (kid_theme = 0) */
        new_state(&st, SCREEN_HOME); st.kid_theme = 0;
        zb_preview_home(&st, 0, 0);
        snprintf(path, sizeof(path), "%s/boy_01_home.ppm", outdir); finish(path);

        new_state(&st, SCREEN_PET); st.kid_theme = 0;
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/boy_02_pet.ppm", outdir); finish(path);

        new_state(&st, SCREEN_WIFI); st.kid_theme = 0;
        wifi_app_render(&st);
        snprintf(path, sizeof(path), "%s/boy_03_wifi.ppm", outdir); finish(path);

        new_state(&st, SCREEN_HUB_LEARN); st.kid_theme = 0;
        hub_render(&st);
        snprintf(path, sizeof(path), "%s/boy_04_hub_learn.ppm", outdir); finish(path);

        new_state(&st, SCREEN_SETTINGS); st.kid_theme = 0;
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/boy_05_settings.ppm", outdir); finish(path);

        /* 女宝粉甜版 (kid_theme = 1) */
        new_state(&st, SCREEN_HOME); st.kid_theme = 1;
        zb_preview_home(&st, 0, 0);
        snprintf(path, sizeof(path), "%s/girl_01_home.ppm", outdir); finish(path);

        new_state(&st, SCREEN_PET); st.kid_theme = 1;
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/girl_02_pet.ppm", outdir); finish(path);

        new_state(&st, SCREEN_WIFI); st.kid_theme = 1;
        wifi_app_render(&st);
        snprintf(path, sizeof(path), "%s/girl_03_wifi.ppm", outdir); finish(path);

        new_state(&st, SCREEN_SETTINGS); st.kid_theme = 1;
        tap(&st, 660, 180); /* 点卡片3「主题与屏幕」进入主题面板 */
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/girl_04_theme_panel.ppm", outdir); finish(path);

        new_state(&st, SCREEN_WAKEUP); st.kid_theme = 1;
        wakeup_render(&st);
        snprintf(path, sizeof(path), "%s/girl_05_wakeup.ppm", outdir); finish(path);
        return 0;
    }
    if (!strcmp(what, "v2")) {
        pet_init();
        game_island_init();
        wakeup_init();
        screensaver_init();

        new_state(&st, SCREEN_HOME);
        zb_preview_home(&st, 0, 0);
        snprintf(path, sizeof(path), "%s/01_home.ppm", outdir); finish(path);

        new_state(&st, SCREEN_PET);
        pet_render(&st);
        snprintf(path, sizeof(path), "%s/02_pet.ppm", outdir); finish(path);

        new_state(&st, SCREEN_GAME_ISLAND);
        game_island_render(&st);
        snprintf(path, sizeof(path), "%s/03_game_island.ppm", outdir); finish(path);

        new_state(&st, SCREEN_HUB_LEARN);
        hub_render(&st);
        snprintf(path, sizeof(path), "%s/04_hub_learn.ppm", outdir); finish(path);

        new_state(&st, SCREEN_WAKEUP);
        wakeup_render(&st);
        snprintf(path, sizeof(path), "%s/05_wakeup.ppm", outdir); finish(path);

        new_state(&st, SCREEN_SETTINGS);
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/06_settings.ppm", outdir); finish(path);

        new_state(&st, SCREEN_HOME);
        screensaver_render(&st);
        snprintf(path, sizeof(path), "%s/07_screensaver.ppm", outdir); finish(path);

        new_state(&st, SCREEN_WIFI);
        wifi_app_render(&st);
        snprintf(path, sizeof(path), "%s/08_wifi.ppm", outdir); finish(path);

        new_state(&st, SCREEN_SETTINGS);
        tap(&st, 150, 370); /* 进入「萌眼屏保」子页 */
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/09_saver_settings.ppm", outdir); finish(path);
        return 0;
    }
    if (!strcmp(what, "screens")) {
        static const char *names[19] = {"home", "clock", "weather", "fm", "zen", "ebook", "files",
                                       "translate", "aihub", "todo", "smarthome", "notify", "sysmon",
                                       "flashcard", "photos", "video", "motion", "game", "settings"};
        for (int i = 0; i < 19; i++) {
            new_state(&st, (ScreenId)i);
            st.home_page = 0;
            render_screen_by_id(&st, (ScreenId)i);
            snprintf(path, sizeof(path), "%s/screen_%s.ppm", outdir, names[i]);
            finish(path);
        }
        if (!strcmp(what, "all") || !strcmp(what, "settings")) {
        new_state(&st, SCREEN_SETTINGS);
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/settings0.ppm", outdir);
        finish(path);
        tap(&st, 500, TOPBAR_H + 30);
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/settings1.ppm", outdir);
        finish(path);
        tap(&st, 660, TOPBAR_H + 135);
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/settings_confirm.ppm", outdir);
        finish(path);
    }
    if (!strcmp(what, "all") || !strcmp(what, "newstudy")) {
        new_state(&st, SCREEN_HOME);
        zb_preview_home(&st, 2, 0);
        snprintf(path, sizeof(path), "%s/home_p2.ppm", outdir); finish(path);

        new_state(&st, SCREEN_ENGLISH_STUDY);
        english_study_render(&st);
        snprintf(path, sizeof(path), "%s/en_learn.ppm", outdir); finish(path);
        tap(&st, 720, TOPBAR_H + 108); /* 拓展详情 */
        english_study_render(&st);
        snprintf(path, sizeof(path), "%s/en_detail.ppm", outdir); finish(path);
        tap(&st, 595, TOPBAR_H + 24);  /* 词表目录 */
        english_study_render(&st);
        snprintf(path, sizeof(path), "%s/en_list.ppm", outdir); finish(path);

        new_state(&st, SCREEN_CLASSICAL_STUDY);
        classical_study_render(&st);
        snprintf(path, sizeof(path), "%s/cl_orig.ppm", outdir); finish(path);
        tap(&st, 300, TOPBAR_H + 64); /* 译文赏析 */
        classical_study_render(&st);
        snprintf(path, sizeof(path), "%s/cl_trans.ppm", outdir); finish(path);
        tap(&st, 500, TOPBAR_H + 64); /* 知识点详拆 */
        classical_study_render(&st);
        snprintf(path, sizeof(path), "%s/cl_kps.ppm", outdir); finish(path);
        tap(&st, 700, TOPBAR_H + 64); /* 考点闯关 */
        classical_study_render(&st);
        snprintf(path, sizeof(path), "%s/cl_quiz.ppm", outdir); finish(path);
    }
    return 0;
    }
    if (!strcmp(what, "wall")) {
        extern void zb_preview_home(AppState *st, int page, int theme);
        new_state(&st, SCREEN_HOME);
        ui_theme_init(0);
        gfx_build_wallpaper(0);
        gfx_clear_wallpaper(0);
        snprintf(path, sizeof(path), "%s/wall.ppm", outdir);
        finish(path);
    }
    if (!strcmp(what, "home")) {
        extern void zb_preview_home(AppState *st, int page, int theme);
        const char *th = getenv("ZB_THEME");
        int theme = th ? atoi(th) : 0;
        for (int pg = 0; pg < 3; pg++) {
            new_state(&st, SCREEN_HOME);
            zb_preview_home(&st, pg, theme);
            snprintf(path, sizeof(path), "%s/home_t%d_p%d.ppm", outdir, theme, pg);
            finish(path);
        }
    }
    if (!strcmp(what, "all") || !strcmp(what, "clock")) {
        extern void zb_preview_alarm_demo(void);
        zb_preview_alarm_demo();
        for (int tab = 0; tab < 4; tab++) {
            new_state(&st, SCREEN_CLOCK);
            int tx = 20 + tab * 140 + 64;
            tap(&st, tx, TOPBAR_H + 10 + 26);
            clock_app_tick(&st);
            clock_app_render(&st);
            snprintf(path, sizeof(path), "%s/clock%d.ppm", outdir, tab);
            finish(path);
        }
        /* 闹钟编辑弹窗 */
        new_state(&st, SCREEN_CLOCK);
        tap(&st, 20 + 3 * 140 + 64, TOPBAR_H + 10 + 26);
        tap(&st, g_w - 172 + 70, TOPBAR_H + 10 + 26);
        clock_app_render(&st);
        snprintf(path, sizeof(path), "%s/clock_alarm_edit.ppm", outdir);
        finish(path);
    }
    if (!strcmp(what, "tr")) {
        int tab = argc > 4 ? atoi(argv[4]) : 0;
        new_state(&st, SCREEN_TRANSLATE);
        translate_reload();
        for (int i = 0; i <= tab && i < 3; i++) {
            int tw = (gfx_width() - 40 - 24) / 3;
            tap(&st, 20 + i * (tw + 12) + tw / 2, TOPBAR_H + 10 + 24);
        }
        translate_render(&st);
        snprintf(path, sizeof(path), "%s/tr_%d.ppm", outdir, tab);
        finish(path);
    }
    if (!strcmp(what, "all") || !strcmp(what, "alarmring")) {
        extern void zb_preview_alarm_ring(void);
        new_state(&st, SCREEN_CLOCK);
        tap(&st, 20 + 3 * 140 + 64, TOPBAR_H + 10 + 26);
        clock_app_render(&st);
        zb_preview_alarm_ring();
        clock_alarm_render_overlay(&st);
        snprintf(path, sizeof(path), "%s/alarm_ring.ppm", outdir);
        finish(path);
    }
    if (!strcmp(what, "all") || !strcmp(what, "weather")) {
        for (int tab = 0; tab < 3; tab++) {
            new_state(&st, SCREEN_WEATHER);
            if (tab > 0) tap(&st, 300 + tab * 100 + 50, TOPBAR_H + 10 + 22);
            weather_render(&st);
            snprintf(path, sizeof(path), "%s/weather%d.ppm", outdir, tab);
            finish(path);
        }
    }
    if (!strcmp(what, "all") || !strcmp(what, "fm")) {
        new_state(&st, SCREEN_FM);
        fm_render(&st);
        snprintf(path, sizeof(path), "%s/fm.ppm", outdir);
        finish(path);
    }
    if (!strcmp(what, "all") || !strcmp(what, "ebook")) {
        new_state(&st, SCREEN_EBOOK);
        ebook_render(&st);
        snprintf(path, sizeof(path), "%s/ebook.ppm", outdir);
        finish(path);
    }
    if (!strcmp(what, "all") || !strcmp(what, "zenfs")) {
        extern void zb_preview_zen_state(int playing, int vis_mode, int fs);
        const char *names[4] = {"fs_vinyl", "fs_spectrum", "fs_wave", "fs_lyrics"};
        for (int m = 0; m < 4; m++) {
            new_state(&st, SCREEN_AUDIO_ZEN);
            zb_preview_zen_state(1, m, 1);
            zen_render(&st);
            snprintf(path, sizeof(path), "%s/%s.ppm", outdir, names[m]);
            finish(path);
        }
    }
    if (!strcmp(what, "all") || !strcmp(what, "zen")) {
        new_state(&st, SCREEN_AUDIO_ZEN);
        zen_render(&st);
        snprintf(path, sizeof(path), "%s/zen.ppm", outdir);
        finish(path);
    }
    if (!strcmp(what, "all") || !strcmp(what, "settings")) {
        new_state(&st, SCREEN_SETTINGS);
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/settings0.ppm", outdir);
        finish(path);
        tap(&st, 500, TOPBAR_H + 30);
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/settings1.ppm", outdir);
        finish(path);
        tap(&st, 660, TOPBAR_H + 135);
        settings_render(&st);
        snprintf(path, sizeof(path), "%s/settings_confirm.ppm", outdir);
        finish(path);
    }
    if (!strcmp(what, "all") || !strcmp(what, "newstudy")) {
        new_state(&st, SCREEN_HOME);
        zb_preview_home(&st, 2, 0);
        snprintf(path, sizeof(path), "%s/home_p2.ppm", outdir); finish(path);

        new_state(&st, SCREEN_ENGLISH_STUDY);
        english_study_render(&st);
        snprintf(path, sizeof(path), "%s/en_learn.ppm", outdir); finish(path);
        tap(&st, 720, TOPBAR_H + 108); /* 拓展详情 */
        english_study_render(&st);
        snprintf(path, sizeof(path), "%s/en_detail.ppm", outdir); finish(path);
        tap(&st, 595, TOPBAR_H + 24);  /* 词表目录 */
        english_study_render(&st);
        snprintf(path, sizeof(path), "%s/en_list.ppm", outdir); finish(path);

        new_state(&st, SCREEN_CLASSICAL_STUDY);
        classical_study_render(&st);
        snprintf(path, sizeof(path), "%s/cl_orig.ppm", outdir); finish(path);
        tap(&st, 300, TOPBAR_H + 64); /* 译文赏析 */
        classical_study_render(&st);
        snprintf(path, sizeof(path), "%s/cl_trans.ppm", outdir); finish(path);
        tap(&st, 500, TOPBAR_H + 64); /* 知识点详拆 */
        classical_study_render(&st);
        snprintf(path, sizeof(path), "%s/cl_kps.ppm", outdir); finish(path);
        tap(&st, 700, TOPBAR_H + 64); /* 考点闯关 */
        classical_study_render(&st);
        snprintf(path, sizeof(path), "%s/cl_quiz.ppm", outdir); finish(path);
    }
    if (!strcmp(what, "welcome")) {
        new_state(&st, SCREEN_HOME);
        st.now_ms = 10000;
        zb_preview_home(&st, 0, 0);
        welcome_notice_preview_show(st.now_ms, 0);
        welcome_notice_render(&st);
        snprintf(path, sizeof(path), "%s/welcome_5s.ppm", outdir); finish(path);

        new_state(&st, SCREEN_HOME);
        st.now_ms = 16000;
        zb_preview_home(&st, 0, 0);
        welcome_notice_preview_show(st.now_ms, 5500);
        welcome_notice_render(&st);
        snprintf(path, sizeof(path), "%s/welcome_ready.ppm", outdir); finish(path);
    }
    return 0;
}
