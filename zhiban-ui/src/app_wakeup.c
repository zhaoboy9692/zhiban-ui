#include "apps.h"
#include "assets.h"
#include "kid_theme.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WAKEUP_CONF "/var/upgrade/wakeup_word.conf"

typedef struct {
    const char *label;
    const char *pinyin;
    const char *note;
} WakePreset;

static const WakePreset g_presets[8] = {
    {"智伴智伴", "zhi ban zhi ban",   "原厂最稳"},
    {"你好小智", "ni hao xiao zhi",   "清脆响亮"},
    {"小智小智", "xiao zhi xiao zhi", "叠词好喊"},
    {"你好胖墩", "ni hao pang dun",   "可爱萌名"},
    {"你好豆豆", "ni hao dou dou",    "朗朗上口"},
    {"你好乐乐", "ni hao le le",      "快乐活泼"},
    {"你好宝宝", "ni hao bao bao",    "温馨亲切"},
    {"你好糖糖", "ni hao tang tang",  "甜美软萌"}
};

static int g_enabled = 1;
static char g_label[48] = "智伴智伴";
static char g_pinyin[64] = "zhi ban zhi ban";
static float g_thresh = 0.22f; /* 0.16=儿童, 0.22=标准, 0.30=防误唤醒 */
static char g_tip[96] = "";
static int g_need_reboot = 0;
static int g_loaded = 0;

static void sh_single_quote(const char *src, char *dst, size_t dst_sz) {
    size_t j = 0;
    if (dst_sz < 3) { if (dst_sz) dst[0] = '\0'; return; }
    dst[j++] = '\'';
    for (size_t i = 0; src && src[i]; i++) {
        if (src[i] == '\'') {
            if (j + 4 >= dst_sz) break;
            dst[j++] = '\''; dst[j++] = '\\'; dst[j++] = '\''; dst[j++] = '\'';
        } else {
            if (j + 2 >= dst_sz) break;
            dst[j++] = src[i];
        }
    }
    if (j + 1 < dst_sz) dst[j++] = '\'';
    dst[j] = '\0';
}

static void wakeup_load(void) {
    if (g_loaded) return;
    g_loaded = 1;
    FILE *f = fopen(WAKEUP_CONF, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (strncmp(line, "enabled=", 8) == 0) g_enabled = atoi(line + 8) ? 1 : 0;
        else if (strncmp(line, "label=", 6) == 0) snprintf(g_label, sizeof(g_label), "%s", line + 6);
        else if (strncmp(line, "pinyin=", 7) == 0) snprintf(g_pinyin, sizeof(g_pinyin), "%s", line + 7);
        else if (strncmp(line, "thresh=", 7) == 0) g_thresh = (float)atof(line + 7);
    }
    fclose(f);
}

#ifndef ZB_PREVIEW
static void *wakeup_apply_worker(void *arg) {
    char *cmd = (char *)arg;
    if (cmd) {
        (void)system(cmd);
        free(cmd);
    }
    return NULL;
}
#endif

static void wakeup_save_apply(void) {
#ifndef ZB_PREVIEW
    FILE *f = fopen(WAKEUP_CONF, "w");
    if (f) {
        fprintf(f, "enabled=%d\nlabel=%s\npinyin=%s\nthresh=%.2f\n",
                g_enabled, g_label, g_pinyin, g_thresh);
        fclose(f);
    }
    char q_py[256], cmd[512];
    float eff_thresh = g_enabled ? g_thresh : 0.99f;
    sh_single_quote(g_pinyin, q_py, sizeof(q_py));
    /* 安全异步保存配置，严禁强杀 sair（防止 ALSA/共享内存信号量死锁），由用户点击右上「重启生效」 */
    snprintf(cmd, sizeof(cmd),
             "/var/upgrade/mp_cli set_cfg MAIN_WAKE_WORD %s >/dev/null 2>&1; "
             "/var/upgrade/mp_cli set_cfg MAIN_WAKE_THRESH %.2f >/dev/null 2>&1; "
             "sync",
             q_py, eff_thresh);
    char *copy = strdup(cmd);
    if (copy) {
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&th, &attr, wakeup_apply_worker, copy) != 0) {
            free(copy);
        }
        pthread_attr_destroy(&attr);
    }
    g_need_reboot = 1;
    snprintf(g_tip, sizeof(g_tip), g_enabled ? "已保存！点击右上「重启生效」后即可呼叫新名字" : "已关闭唤醒！点击右上「重启生效」");
#else
    g_need_reboot = 1;
    snprintf(g_tip, sizeof(g_tip), "已保存！点击右上「重启生效」后即可呼叫新名字");
#endif
}

void wakeup_init(void) {
    wakeup_load();
}

const char *wakeup_current_label(void) {
    wakeup_load();
    return g_label;
}

static void draw_wakeup_topbar(const KidTheme *kt) {
    gfx_fill_rect(0, 0, 800, 74, rgb565(255, 255, 255));
    gfx_fill_rect(0, 73, 800, 2, kt->topbar_line);
    Rect b_back = {18, 14, 108, 46};
    gfx_fill_round_rect(b_back.x, b_back.y, b_back.w, b_back.h, 23, kt->back_btn);
    gfx_draw_text_centered(b_back, "< 返回", 20, rgb565(255, 255, 255));
    gfx_draw_text_centered((Rect){180, 14, 440, 46}, "语音唤醒", 28, kt->title_ink);

    Rect b_reb = {632, 14, 150, 46};
    gfx_fill_round_rect(b_reb.x, b_reb.y, b_reb.w, b_reb.h, 23,
                        g_need_reboot ? rgb565(255, 138, 48) : kt->key_fn_bg);
    gfx_stroke_round_rect(b_reb.x, b_reb.y, b_reb.w, b_reb.h, 23, 2,
                          g_need_reboot ? rgb565(235, 112, 24) : kt->card_border);
    gfx_draw_text_centered(b_reb, "重启生效", 19,
                           g_need_reboot ? rgb565(255, 255, 255) : kt->title_ink);
}

static void get_mid_btns(Rect b[4]) {
    int pad = 26, gap = 12;
    int w0 = 188;
    int rem = 800 - pad * 2 - w0 - gap * 3;
    int w1 = rem / 3;
    b[0] = (Rect){pad, 196, w0, 52};
    b[1] = (Rect){pad + w0 + gap, 196, w1, 52};
    b[2] = (Rect){pad + w0 + gap + (w1 + gap), 196, w1, 52};
    b[3] = (Rect){pad + w0 + gap + (w1 + gap) * 2, 196, w1, 52};
}

static Rect get_preset_rect(int i) {
    int pad = 26, gap_x = 14, gap_y = 14;
    int cw = (800 - pad * 2 - gap_x * 3) / 4;
    int ch = 88;
    int r = i / 4, c = i % 4;
    return (Rect){pad + c * (cw + gap_x), 268 + r * (ch + gap_y), cw, ch};
}

void wakeup_render(AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    wakeup_load();

    gfx_clear(kt->page_bg);
    gfx_fill_rect(0, 240, 800, 240, kt->page_bg_bot);
    draw_wakeup_topbar(kt);

    /* 上部紧凑圆角横幅（高 92px，男宝翠绿 / 女宝莓粉） */
    Rect hero = {26, 88, 748, 92};
    gfx_fill_round_rect(hero.x, hero.y + 4, hero.w, hero.h, 24, kt->wake_banner_shadow);
    gfx_fill_round_rect(hero.x, hero.y, hero.w, hero.h, 24, kt->wake_banner);
    if (assets_draw_icon("ic_voice.png", hero.x + 24, hero.y + 15, 62, 62) != 0) {
        gfx_fill_circle(hero.x + 55, hero.y + 46, 28, rgb565(255, 255, 255));
    }
    gfx_draw_text_bold(hero.x + 104, hero.y + 14, g_label, 34, rgb565(255, 255, 255));
    gfx_draw_text(hero.x + 104, hero.y + 56,
                  g_tip[0] ? g_tip : "选好名字或灵敏度后，点击右上「重启生效」",
                  15, rgb565(245, 255, 252));

    /* 中间控制条：开关 + 3 档灵敏度 (0.16 / 0.22 / 0.30) */
    Rect mb[4];
    get_mid_btns(mb);

    gfx_fill_round_rect(mb[0].x, mb[0].y, mb[0].w, mb[0].h, 18,
                        g_enabled ? kt->confirm : rgb565(184, 194, 198));
    gfx_draw_text_centered(mb[0], g_enabled ? "语音唤醒 开" : "语音唤醒 关",
                           18, rgb565(255, 255, 255));

    static const char *snames[3] = {"儿童 (0.16)", "标准 (0.22)", "防误唤醒 (0.30)"};
    static const float svals[3] = {0.16f, 0.22f, 0.30f};
    for (int i = 0; i < 3; i++) {
        int active = (g_thresh > svals[i] - 0.03f && g_thresh < svals[i] + 0.03f);
        gfx_fill_round_rect(mb[i + 1].x, mb[i + 1].y, mb[i + 1].w, mb[i + 1].h, 18,
                            active ? kt->accent : rgb565(255, 255, 255));
        gfx_stroke_round_rect(mb[i + 1].x, mb[i + 1].y, mb[i + 1].w, mb[i + 1].h, 18, 2,
                              active ? kt->accent : kt->card_border);
        gfx_draw_text_centered(mb[i + 1], snames[i], 16,
                               active ? rgb565(255, 255, 255) : kt->title_ink);
    }

    /* 下半区：4×2 共 8 个固定萌名圆角大卡片 */
    for (int i = 0; i < 8; i++) {
        Rect cr = get_preset_rect(i);
        int sel = (strcmp(g_label, g_presets[i].label) == 0);
        gfx_fill_round_rect(cr.x, cr.y + 3, cr.w, cr.h, 20, kt->card_shadow);
        gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 20,
                            sel ? kt->accent : rgb565(255, 255, 255));
        gfx_stroke_round_rect(cr.x, cr.y, cr.w, cr.h, 20, sel ? 3 : 2,
                              sel ? kt->accent : kt->card_border);
        gfx_draw_text_centered((Rect){cr.x + 6, cr.y + 14, cr.w - 12, 34},
                               g_presets[i].label, 23,
                               sel ? rgb565(255, 255, 255) : kt->title_ink);
        gfx_draw_text_centered((Rect){cr.x + 6, cr.y + 52, cr.w - 12, 24},
                               sel ? "当前使用中" : g_presets[i].note, 13,
                               sel ? rgb565(235, 250, 255) : kt->sub_ink);
    }
}

void wakeup_handle_event(AppState *st, const TouchEvent *ev) {
    if (!ev || ev->type != TOUCH_TAP) return;
    wakeup_load();

    Rect b_back = {18, 14, 108, 46};
    if (rect_contains(b_back, ev->x, ev->y)) {
        st->screen = SCREEN_SETTINGS;
        st->need_redraw = 1;
        return;
    }

    Rect b_reb = {632, 14, 150, 46};
    if (rect_contains(b_reb, ev->x, ev->y)) {
        snprintf(g_tip, sizeof(g_tip), "正在安全重启，约 15 秒完成...");
        g_need_reboot = 0;
        st->need_redraw = 1;
#ifndef ZB_PREVIEW
        app_system_reboot(st);
#endif
        return;
    }

    Rect mb[4];
    get_mid_btns(mb);
    if (rect_contains(mb[0], ev->x, ev->y)) {
        g_enabled = !g_enabled;
        wakeup_save_apply();
        st->need_redraw = 1;
        return;
    }
    static const float svals[3] = {0.16f, 0.22f, 0.30f};
    for (int i = 0; i < 3; i++) {
        if (rect_contains(mb[i + 1], ev->x, ev->y)) {
            g_thresh = svals[i];
            wakeup_save_apply();
            st->need_redraw = 1;
            return;
        }
    }

    for (int i = 0; i < 8; i++) {
        if (rect_contains(get_preset_rect(i), ev->x, ev->y)) {
            snprintf(g_label, sizeof(g_label), "%s", g_presets[i].label);
            snprintf(g_pinyin, sizeof(g_pinyin), "%s", g_presets[i].pinyin);
            wakeup_save_apply();
            st->need_redraw = 1;
            return;
        }
    }
}
