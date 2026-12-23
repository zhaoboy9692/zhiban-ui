#include "apps.h"
#include "assets.h"
#include "kid_theme.h"
#include "lcd_wash.h"
#include "qr_mini.h"
#include "screensaver.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_vol = 28;
static int g_autostart = 1;
static int g_sub = 0;         /* 0=网格主页, 1=主题与屏幕, 2=萌眼屏保, 3=家长与电源, 4=手机直连 */
static int g_confirm_act = 0; /* 0=无, 1=确认重启, 2=确认关机, 3=家长算术锁, 4=确认重置宠物等级 */
static int g_parent_unlocked = 0;
static int g_pm_a = 15, g_pm_b = 8, g_pm_op = 0, g_pm_ans = 23;
static int g_pm_opts[4] = {21, 23, 25, 29};
/* 待执行动作：0=仅解锁, 1=设每日上限(g_pm_target_limit), 2=重置今日局数, 3=弹重置宠物确认 */
static int g_pm_action = 0;
static int g_pm_target_limit = -1;

static void gen_settings_math(void) {
    g_pm_a = 12 + (rand() % 18);
    g_pm_b = 4 + (rand() % 9);
    g_pm_op = rand() % 2;
    g_pm_ans = g_pm_op ? (g_pm_a - g_pm_b) : (g_pm_a + g_pm_b);
    int pos = rand() % 4;
    for (int i = 0; i < 4; i++) {
        if (i == pos) g_pm_opts[i] = g_pm_ans;
        else {
            int d = (i - pos) * 2;
            if (d == 0) d = 3;
            g_pm_opts[i] = g_pm_ans + d;
        }
    }
}

#ifdef ZB_PREVIEW
void settings_preview_sub(int sub) {
    g_sub = sub;
    g_confirm_act = 0;
    g_parent_unlocked = 0;
}
#endif

static const int g_sleep_presets[5] = {0, 1, 3, 5, 10};
static const int g_saver_presets[6] = {30, 45, 60, 120, 300, 0};

static const char *saver_label(int sec) {
    if (sec <= 0) return "关闭";
    if (sec == 30) return "30秒";
    if (sec == 45) return "45秒";
    if (sec == 60) return "1分钟";
    if (sec == 120) return "2分钟";
    if (sec == 300) return "5分钟";
    return "45秒";
}

static int read_vol(void) {
#ifdef ZB_PREVIEW
    return g_vol;
#else
    FILE *fp = popen("/var/upgrade/mp_cli vol", "r");
    if (!fp) return g_vol;
    char buf[64] = {0};
    if (fgets(buf, sizeof(buf), fp)) {
        char *p = strstr(buf, "VOL:");
        if (p) {
            int v = atoi(p + 4);
            if (v >= 0 && v <= 40) g_vol = v;
        }
    }
    pclose(fp);
    return g_vol;
#endif
}

static void set_vol(int v) {
    if (v < 0) v = 0;
    if (v > 40) v = 40;
    g_vol = v;
#ifndef ZB_PREVIEW
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "/var/upgrade/mp_cli vol %d", v);
    FILE *fp = popen(cmd, "r");
    if (fp) {
        char buf[64] = {0};
        if (fgets(buf, sizeof(buf), fp)) {
            char *p = strstr(buf, "VOL:");
            if (p) {
                int nv = atoi(p + 4);
                if (nv >= 0 && nv <= 40) g_vol = nv;
            }
        }
        pclose(fp);
    }
#endif
}

static int check_autostart(void) {
    FILE *f = fopen("/var/upgrade/test.sh", "r");
    if (!f) return 0;
    char line[256];
    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#') continue;
        if (strstr(p, "boot_ui.sh")) { found = 1; break; }
    }
    fclose(f);
    return found;
}

static void toggle_autostart(int enable) {
#ifdef ZB_PREVIEW
    g_autostart = enable ? 1 : 0;
#else
    FILE *f = fopen("/var/upgrade/test.sh", "r");
    FILE *out = fopen("/var/upgrade/test.sh.tmp", "w");
    if (!out) { if (f) fclose(f); return; }
    if (f) {
        char line[512];
        int skip_block = 0;
        while (fgets(line, sizeof(line), f)) {
            if (strstr(line, "# 自定义桌面开机自启")) { skip_block = 1; continue; }
            if (skip_block) {
                if (strstr(line, "fi") && strlen(line) < 10) skip_block = 0;
                continue;
            }
            if (strstr(line, "boot_ui.sh")) continue;
            fputs(line, out);
        }
        fclose(f);
    }
    if (enable) {
        fprintf(out, "\n# 自定义桌面开机自启\n");
        fprintf(out, "if [ -x /var/upgrade/boot_ui.sh ]; then\n");
        fprintf(out, "    /var/upgrade/boot_ui.sh </dev/null >/dev/null 2>&1 &\n");
        fprintf(out, "fi\n");
    }
    fclose(out);
    rename("/var/upgrade/test.sh.tmp", "/var/upgrade/test.sh");
    (void)system("chmod 755 /var/upgrade/test.sh; sync");
    g_autostart = check_autostart();
#endif
}

void settings_init(void) {
    read_vol();
    g_autostart = check_autostart();
}

void settings_shutdown(void) {}
int settings_get_vol(void) { return read_vol(); }
void settings_set_vol(int v) { set_vol(v); }
int settings_get_autostart(void) { return g_autostart; }
void settings_set_autostart(int enable) { toggle_autostart(enable ? 1 : 0); }

static void draw_settings_topbar(const AppState *st, const char *title, int show_theme_pill) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_fill_rect(0, 0, 800, 74, rgb565(255, 255, 255));
    gfx_fill_rect(0, 73, 800, 2, kt->topbar_line);
    Rect b_back = {18, 14, 108, 46};
    gfx_fill_round_rect(b_back.x, b_back.y, b_back.w, b_back.h, 23, kt->back_btn);
    gfx_draw_text_centered(b_back, "‹ 返回", 20, rgb565(255, 255, 255));
    gfx_draw_text_centered((Rect){180, 14, 440, 46}, title, 28, kt->title_ink);
    if (show_theme_pill) {
        Rect tp = {594, 14, 188, 46};
        gfx_fill_round_rect(tp.x, tp.y, tp.w, tp.h, 23, kt->accent);
        gfx_draw_text_centered(tp, st->kid_theme ? "主题: 女宝粉甜" : "主题: 男宝蓝天",
                               17, rgb565(255, 255, 255));
    }
}

static Rect grid_card_rect(int i) {
    int pad_x = 28, gap_x = 18, gap_y = 20;
    int cw = (800 - pad_x * 2 - gap_x * 2) / 3;
    int ch = 166;
    int r = i / 3, c = i % 3;
    return (Rect){pad_x + c * (cw + gap_x), 102 + r * (ch + gap_y), cw, ch};
}

static void get_confirm_rects(Rect *modal, Rect *b_cancel, Rect *b_ok) {
    *modal    = (Rect){160, 132, 480, 216};
    *b_cancel = (Rect){modal->x + 28, modal->y + modal->h - 74, 200, 54};
    *b_ok     = (Rect){modal->x + modal->w - 228, modal->y + modal->h - 74, 200, 54};
}

static void render_grid_home(AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    draw_settings_topbar(st, "系统设置", 1);

    const char *ssid = wifi_app_current_ssid();
    char s_wifi[64], s_wake[64], s_disp[64], s_saver[64], s_pow[64], s_app[64];
    snprintf(s_wifi,  sizeof(s_wifi),  "%s", (ssid && ssid[0]) ? ssid : "点击连接 Wi-Fi");
    snprintf(s_wake,  sizeof(s_wake),  "%s", wakeup_current_label());
    snprintf(s_disp,  sizeof(s_disp),  "%s · 亮度%d%%", kt->name, (st->brightness * 100) / 900);
    snprintf(s_saver, sizeof(s_saver), "%s无操作进入", saver_label(st->saver_timeout_sec));
    if (st->game_daily_limit > 0) {
        snprintf(s_pow, sizeof(s_pow), "每日限%d局 · %s",
                 st->game_daily_limit,
                 st->sleep_timeout_min > 0 ? "自动休眠" : "永不休眠");
    } else {
        snprintf(s_pow, sizeof(s_pow), "畅玩 · %s",
                 st->sleep_timeout_min > 0 ? "自动休眠" : "永不休眠");
    }
    snprintf(s_app,   sizeof(s_app),   "%s:9002", st->ip_addr[0] ? st->ip_addr : "设备IP");

    const char *titles[6] = {"无线网络", "语音唤醒", "主题与屏幕", "萌眼屏保", "家长与电源", "手机直连"};
    const char *subs[6]   = {s_wifi, s_wake, s_disp, s_saver, s_pow, s_app};
    const char *icons[6]  = {"ic_wifi.png", "ic_voice.png", "ic_settings.png", "ic_sleep.png", "ic_tool.png", "ic_audio.png"};
    uint16_t cols[6] = {
        kt->accent, kt->confirm, kt->accent2,
        rgb565(142, 118, 252), rgb565(255, 112, 138), rgb565(56, 204, 148)
    };

    for (int i = 0; i < 6; i++) {
        Rect r = grid_card_rect(i);
        gfx_fill_round_rect(r.x, r.y + 4, r.w, r.h, 24, kt->card_shadow);
        gfx_fill_round_rect(r.x, r.y, r.w, r.h, 24, rgb565(255, 255, 255));
        gfx_stroke_round_rect(r.x, r.y, r.w, r.h, 24, 2, cols[i]);

        if (assets_draw_icon(icons[i], r.x + (r.w - 68) / 2, r.y + 18, 68, 68) != 0) {
            gfx_fill_circle(r.x + r.w / 2, r.y + 52, 30, cols[i]);
        }
        gfx_draw_text_centered((Rect){r.x + 8, r.y + 96, r.w - 16, 32}, titles[i], 23, kt->title_ink);
        gfx_draw_text_centered((Rect){r.x + 8, r.y + 130, r.w - 16, 24}, subs[i], 14, kt->sub_ink);
    }
}

static void render_sub_display(AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    draw_settings_topbar(st, "主题与屏幕", 0);
    int w = 800, col_w = (w - 54) / 2, x2 = 20 + col_w + 14;

    /* 顶部两张并排超大可视化主题卡片 */
    Rect c_boy  = {20, 92, col_w, 108};
    Rect c_girl = {x2, 92, col_w, 108};

    int boy_on = (st->kid_theme == 0);
    gfx_fill_round_rect(c_boy.x, c_boy.y, c_boy.w, c_boy.h, 22, rgb565(224, 244, 254));
    gfx_stroke_round_rect(c_boy.x, c_boy.y, c_boy.w, c_boy.h, 22, boy_on ? 3 : 1,
                          boy_on ? rgb565(41, 182, 246) : rgb565(190, 222, 238));
    gfx_fill_circle(c_boy.x + 48, c_boy.y + 54, 26, rgb565(41, 182, 246));
    gfx_draw_text_centered((Rect){c_boy.x + 22, c_boy.y + 38, 52, 32}, "男", 24, rgb565(255, 255, 255));
    gfx_draw_text_bold(c_boy.x + 90, c_boy.y + 24, "男宝 · 蓝天飞行", 22, rgb565(28, 76, 114));
    gfx_draw_text(c_boy.x + 90, c_boy.y + 62, boy_on ? "使用中 · 清爽天蓝" : "点击切换到男宝主题",
                  15, boy_on ? rgb565(0, 137, 123) : rgb565(96, 132, 152));
    if (boy_on) {
        Rect badge = {c_boy.x + c_boy.w - 88, c_boy.y + 12, 74, 26};
        gfx_fill_round_rect(badge.x, badge.y, badge.w, badge.h, 13, rgb565(41, 182, 246));
        gfx_draw_text_centered(badge, "使用中", 14, rgb565(255, 255, 255));
    }

    int girl_on = (st->kid_theme == 1);
    gfx_fill_round_rect(c_girl.x, c_girl.y, c_girl.w, c_girl.h, 22, rgb565(255, 234, 242));
    gfx_stroke_round_rect(c_girl.x, c_girl.y, c_girl.w, c_girl.h, 22, girl_on ? 3 : 1,
                          girl_on ? rgb565(255, 92, 151) : rgb565(242, 198, 216));
    gfx_fill_circle(c_girl.x + 48, c_girl.y + 54, 26, rgb565(255, 92, 151));
    gfx_draw_text_centered((Rect){c_girl.x + 22, c_girl.y + 38, 52, 32}, "女", 24, rgb565(255, 255, 255));
    gfx_draw_text_bold(c_girl.x + 90, c_girl.y + 24, "女宝 · 粉甜公主", 22, rgb565(136, 36, 82));
    gfx_draw_text(c_girl.x + 90, c_girl.y + 62, girl_on ? "使用中 · 草莓粉甜" : "点击切换到女宝主题",
                  15, girl_on ? rgb565(236, 64, 122) : rgb565(168, 108, 134));
    if (girl_on) {
        Rect badge = {c_girl.x + c_girl.w - 88, c_girl.y + 12, 74, 26};
        gfx_fill_round_rect(badge.x, badge.y, badge.w, badge.h, 13, rgb565(255, 92, 151));
        gfx_draw_text_centered(badge, "使用中", 14, rgb565(255, 255, 255));
    }

    /* 亮度 + 音量 */
    int y1 = 212;
    gfx_fill_round_rect(20, y1, col_w, 108, 20, rgb565(255, 255, 255));
    gfx_stroke_round_rect(20, y1, col_w, 108, 20, 1, kt->card_border);
    char bp[32];
    snprintf(bp, sizeof(bp), "屏幕亮度  %d%%", (st->brightness * 100) / 900);
    gfx_draw_text_bold(36, y1 + 14, bp, 18, kt->title_ink);
    gfx_fill_round_rect(34, y1 + 46, 76, 48, 16, kt->key_fn_bg);
    gfx_draw_text_centered((Rect){34, y1 + 46, 76, 48}, "－", 22, kt->title_ink);
    gfx_fill_round_rect(20 + col_w - 90, y1 + 46, 76, 48, 16, kt->key_fn_bg);
    gfx_draw_text_centered((Rect){20 + col_w - 90, y1 + 46, 76, 48}, "＋", 22, kt->title_ink);
    gfx_fill_round_rect(124, y1 + 66, col_w - 228, 10, 5, rgb565(234, 238, 242));
    gfx_fill_round_rect(124, y1 + 66, ((col_w - 228) * st->brightness) / 900, 10, 5, rgb565(255, 176, 48));

    gfx_fill_round_rect(x2, y1, col_w, 108, 20, rgb565(255, 255, 255));
    gfx_stroke_round_rect(x2, y1, col_w, 108, 20, 1, kt->card_border);
    char vp[32];
    snprintf(vp, sizeof(vp), "系统音量  %d%%", (g_vol * 100) / 40);
    gfx_draw_text_bold(x2 + 16, y1 + 14, vp, 18, kt->title_ink);
    gfx_fill_round_rect(x2 + 14, y1 + 46, 76, 48, 16, kt->key_fn_bg);
    gfx_draw_text_centered((Rect){x2 + 14, y1 + 46, 76, 48}, "－", 22, kt->title_ink);
    gfx_fill_round_rect(x2 + col_w - 90, y1 + 46, 76, 48, 16, kt->key_fn_bg);
    gfx_draw_text_centered((Rect){x2 + col_w - 90, y1 + 46, 76, 48}, "＋", 22, kt->title_ink);
    gfx_fill_round_rect(x2 + 104, y1 + 66, col_w - 208, 10, 5, rgb565(234, 238, 242));
    gfx_fill_round_rect(x2 + 104, y1 + 66, ((col_w - 208) * g_vol) / 40, 10, 5, kt->accent);

    /* 时间制式 + 屏幕旋转 + 桌面悬浮宠物开关 */
    int y2 = 328, cw3 = (w - 40 - 24) / 3;
    Rect c_time = {20, y2, cw3, 88};
    Rect c_rot  = {20 + cw3 + 12, y2, cw3, 88};
    Rect c_fp   = {20 + (cw3 + 12) * 2, y2, cw3, 88};

    gfx_fill_round_rect(c_time.x, c_time.y, c_time.w, c_time.h, 18, rgb565(255, 255, 255));
    gfx_stroke_round_rect(c_time.x, c_time.y, c_time.w, c_time.h, 18, 1, kt->card_border);
    gfx_draw_text_centered((Rect){c_time.x, c_time.y + 8, c_time.w, 26}, "时间显示制式", 17, kt->title_ink);
    Rect bt = {c_time.x + 28, c_time.y + 38, c_time.w - 56, 40};
    gfx_fill_round_rect(bt.x, bt.y, bt.w, bt.h, 15, kt->accent);
    gfx_draw_text_centered(bt, st->time_12h ? "12 小时制" : "24 小时制", 16, rgb565(255, 255, 255));

    gfx_fill_round_rect(c_rot.x, c_rot.y, c_rot.w, c_rot.h, 18, rgb565(255, 255, 255));
    gfx_stroke_round_rect(c_rot.x, c_rot.y, c_rot.w, c_rot.h, 18, 1, kt->card_border);
    gfx_draw_text_centered((Rect){c_rot.x, c_rot.y + 8, c_rot.w, 26}, "屏幕显示方向", 17, kt->title_ink);
    Rect br = {c_rot.x + 28, c_rot.y + 38, c_rot.w - 56, 40};
    gfx_fill_round_rect(br.x, br.y, br.w, br.h, 15, kt->key_fn_bg);
    gfx_draw_text_centered(br, (st->rot == 3) ? "倒横屏 翻转" : "正横屏 翻转", 15, kt->title_ink);

    gfx_fill_round_rect(c_fp.x, c_fp.y, c_fp.w, c_fp.h, 18, rgb565(255, 255, 255));
    gfx_stroke_round_rect(c_fp.x, c_fp.y, c_fp.w, c_fp.h, 18, 1, kt->card_border);
    gfx_draw_text_centered((Rect){c_fp.x, c_fp.y + 8, c_fp.w, 26}, "桌面悬浮宠物", 17, kt->title_ink);
    Rect bfp = {c_fp.x + 28, c_fp.y + 38, c_fp.w - 56, 40};
    gfx_fill_round_rect(bfp.x, bfp.y, bfp.w, bfp.h, 15, st->float_pet_on ? kt->confirm : rgb565(190, 198, 206));
    gfx_draw_text_centered(bfp, st->float_pet_on ? "已开启" : "已关闭", 16, rgb565(255, 255, 255));

    /* 底部醒目入口：LCD 去残影洗屏护屏 */
    Rect b_wash = {20, 424, w - 40, 46};
    gfx_fill_round_rect(b_wash.x, b_wash.y, b_wash.w, b_wash.h, 18, rgb565(14, 158, 126));
    gfx_draw_text_centered(b_wash, "LCD 洗屏护屏 · 去除液晶残影与竖纹（默认 20 分钟）", 18, rgb565(255, 255, 255));
}

static void render_sub_saver(AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    draw_settings_topbar(st, "萌眼屏保", 0);

    Rect c1 = {34, 108, 732, 178};
    gfx_fill_round_rect(c1.x, c1.y, c1.w, c1.h, 24, rgb565(255, 255, 255));
    gfx_stroke_round_rect(c1.x, c1.y, c1.w, c1.h, 24, 2, kt->card_border);
    gfx_draw_text_bold(62, 132, "屏保自动出现时间", 22, kt->title_ink);
    gfx_draw_text(62, 166, "静置达到设定时间后，自动进入萌系大眼睛 + 大号时钟天气屏保", 15, kt->sub_ink);

    int bw = 104, gap = 12, x0 = 56, by = 204;
    for (int i = 0; i < 6; i++) {
        int active = (st->saver_timeout_sec == g_saver_presets[i]);
        Rect br = {x0 + i * (bw + gap), by, bw, 58};
        gfx_fill_round_rect(br.x, br.y, br.w, br.h, 18, active ? kt->accent : kt->key_fn_bg);
        gfx_stroke_round_rect(br.x, br.y, br.w, br.h, 18, 2, active ? kt->accent : kt->card_border);
        gfx_draw_text_centered(br, saver_label(g_saver_presets[i]), 19,
                               active ? rgb565(255, 255, 255) : kt->title_ink);
    }

    Rect b_prev = {210, 326, 380, 78};
    gfx_fill_round_rect(b_prev.x, b_prev.y, b_prev.w, b_prev.h, 26, kt->confirm);
    gfx_draw_text_centered(b_prev, "立即预览萌眼屏保", 26, rgb565(255, 255, 255));
}

static void render_sub_power(AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    draw_settings_topbar(st, "家长与电源", 0);
    int w = 800;

    /* 上半区：家长守护（每日游戏上限 + 重置今日局数 + 重置宠物等级） */
    Rect pcard = {20, 88, w - 40, 168};
    gfx_fill_round_rect(pcard.x, pcard.y, pcard.w, pcard.h, 22, rgb565(255, 255, 255));
    gfx_stroke_round_rect(pcard.x, pcard.y, pcard.w, pcard.h, 22, 2, kt->accent);
    char ph[96];
    snprintf(ph, sizeof(ph), "家长守护  ·  %s",
             g_parent_unlocked ? "已解锁（返回后自动上锁）" : "点击任意管理项需通过家长算术题验证");
    gfx_draw_text_bold(36, 102, ph, 17, kt->title_ink);
    char pstat[64];
    snprintf(pstat, sizeof(pstat), "今日已玩: %d 局", st->game_today_plays);
    gfx_draw_text(590, 105, pstat, 16, kt->accent);

    static const int lims[4] = {3, 5, 10, 0};
    static const char *lnames[4] = {"每日 3 局", "每日 5 局", "每日 10 局", "不限局数"};
    for (int i = 0; i < 4; i++) {
        int active = (st->game_daily_limit == lims[i]);
        Rect lr = {36 + i * 184, 140, 170, 48};
        gfx_fill_round_rect(lr.x, lr.y, lr.w, lr.h, 16, active ? kt->accent : kt->key_fn_bg);
        gfx_stroke_round_rect(lr.x, lr.y, lr.w, lr.h, 16, 1, active ? kt->accent : kt->card_border);
        gfx_draw_text_centered(lr, lnames[i], 17, active ? rgb565(255, 255, 255) : kt->title_ink);
    }

    Rect b_rplay = {36, 200, 352, 44};
    Rect b_rpet  = {412, 200, 352, 44};
    gfx_fill_round_rect(b_rplay.x, b_rplay.y, b_rplay.w, b_rplay.h, 16, kt->key_fn_bg);
    gfx_draw_text_centered(b_rplay, "重置今日游戏局数", 16, kt->accent);
    gfx_fill_round_rect(b_rpet.x, b_rpet.y, b_rpet.w, b_rpet.h, 16, rgb565(255, 232, 224));
    gfx_draw_text_centered(b_rpet, "重置宠物等级 (回 Lv.1)", 16, rgb565(212, 68, 52));

    /* 下半区：电源与休眠控制 */
    int pw = (w - 40 - 28 - 28) / 3;
    ui_card((Rect){20, 270, w - 40, 102}, 0);
    gfx_draw_text_bold(34, 282, "电源与休眠控制", 18, UI->ink);
    ui_btn((Rect){34, 314, pw, 48}, "立即休眠", UI_BTN_PRIMARY, 0, 18);
    ui_btn((Rect){34 + pw + 14, 314, pw, 48}, "重启设备", UI_BTN_GHOST, 0, 18);
    ui_btn((Rect){34 + (pw + 14) * 2, 314, pw, 48}, "安全关机", UI_BTN_DANGER, 0, 18);

    int cw3 = (w - 40 - 24) / 3;
    ui_card((Rect){20, 386, cw3, 80}, 0);
    gfx_draw_text_bold(34, 398, "自动休眠", 16, UI->ink);
    char sl_btn[24];
    if (st->sleep_timeout_min <= 0) snprintf(sl_btn, sizeof(sl_btn), "永不");
    else snprintf(sl_btn, sizeof(sl_btn), "%d 分钟", st->sleep_timeout_min);
    ui_btn((Rect){20 + cw3 - 108, 404, 96, 44}, sl_btn, UI_BTN_GHOST, 0, 16);

    int cx2 = 20 + cw3 + 12;
    ui_card((Rect){cx2, 386, cw3, 80}, 0);
    gfx_draw_text_bold(cx2 + 14, 398, "开机自启", 16, UI->ink);
    ui_switch(cx2 + cw3 - 74, 412, g_autostart);

    int cx3 = 20 + (cw3 + 12) * 2;
    ui_card((Rect){cx3, 386, cw3, 80}, 0);
    gfx_draw_text_bold(cx3 + 14, 398, "原厂桌面", 16, UI->ink);
    ui_btn((Rect){cx3 + cw3 - 108, 404, 96, 44}, "切换", UI_BTN_GHOST, 0, 16);
}

static void render_sub_app(AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    draw_settings_topbar(st, "手机直连", 0);
    Rect card = {28, 92, 744, 366};
    gfx_fill_round_rect(card.x, card.y, card.w, card.h, 28, rgb565(255, 255, 255));
    gfx_stroke_round_rect(card.x, card.y, card.w, card.h, 28, 2, kt->card_border);

    char url[64];
    const char *ip = st->ip_addr[0] ? st->ip_addr : "192.168.1.1";
    snprintf(url, sizeof(url), "http://%s:9002", ip);

    /* 左侧：标准真二维码（带 4-module 白边静区） */
    QrMini qr;
    Rect qbox = {60, 128, 294, 294};
    gfx_fill_round_rect(qbox.x, qbox.y, qbox.w, qbox.h, 16, rgb565(255, 255, 255));
    gfx_stroke_round_rect(qbox.x, qbox.y, qbox.w, qbox.h, 16, 2, kt->card_border);
    if (qr_mini_encode(url, &qr) == 0) {
        int quiet = 4;
        int total = qr.size + quiet * 2;
        int cell = 276 / total;
        if (cell < 4) cell = 4;
        int draw_sz = cell * total;
        int ox = qbox.x + (qbox.w - draw_sz) / 2;
        int oy = qbox.y + (qbox.h - draw_sz) / 2;
        gfx_fill_rect(ox, oy, draw_sz, draw_sz, rgb565(255, 255, 255));
        for (int y = 0; y < qr.size; y++) {
            for (int x = 0; x < qr.size; x++) {
                if (qr_mini_get(&qr, x, y)) {
                    gfx_fill_rect(ox + (x + quiet) * cell, oy + (y + quiet) * cell, cell, cell, rgb565(0, 0, 0));
                }
            }
        }
    } else {
        gfx_draw_text_centered(qbox, "二维码生成失败", 18, kt->sub_ink);
    }

    /* 右侧：网址与手机端工作台功能说明 */
    const char *ssid = wifi_app_current_ssid();
    gfx_draw_text_bold(384, 128, "微信 / 相机扫码直连", 26, kt->title_ink);
    gfx_fill_round_rect(384, 174, 356, 56, 18, kt->key_fn_bg);
    gfx_draw_text_centered((Rect){384, 174, 356, 56}, url, 24, kt->confirm);

    char wb[64];
    snprintf(wb, sizeof(wb), "当前 Wi-Fi：%s", (ssid && ssid[0]) ? ssid : "未连接");
    gfx_draw_text(384, 248, wb, 17, kt->accent);

    gfx_draw_text_bold(384, 290, "手机工作台支持：", 18, kt->title_ink);
    gfx_draw_text(384, 324, "· 查看宝宝今日 / 累计学习报告", 16, kt->sub_ink);
    gfx_draw_text(384, 354, "· 切换男宝蓝天 / 女宝粉甜主题", 16, kt->sub_ink);
    gfx_draw_text(384, 384, "· 每日游戏上限、悬浮宠物、重置宠物", 16, kt->sub_ink);
    gfx_draw_text(384, 414, "· 上传儿歌 / 绘本 / 设置闹钟", 16, kt->sub_ink);
}

void settings_render(AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_clear(kt->page_bg);

    if (g_sub == 0) render_grid_home(st);
    else if (g_sub == 1) render_sub_display(st);
    else if (g_sub == 2) render_sub_saver(st);
    else if (g_sub == 3) render_sub_power(st);
    else render_sub_app(st);

    if (g_confirm_act == 3) {
        gfx_fill_rect_alpha(0, 0, 800, 480, rgb565(0, 0, 0), 145);
        Rect p = {132, 76, 536, 328};
        gfx_fill_round_rect(p.x, p.y, p.w, p.h, 28, rgb565(255, 255, 255));
        gfx_stroke_round_rect(p.x, p.y, p.w, p.h, 28, 3, kt->accent);
        gfx_draw_text_centered((Rect){p.x, p.y + 22, p.w, 38}, "家长算术锁验证", 24, kt->title_ink);
        char q[32];
        snprintf(q, sizeof(q), "%d %c %d = ?", g_pm_a, g_pm_op ? '-' : '+', g_pm_b);
        gfx_draw_text_centered((Rect){p.x, p.y + 78, p.w, 54}, q, 40, kt->accent);
        for (int i = 0; i < 4; i++) {
            Rect or = {166 + i * 120, 224, 108, 72};
            gfx_fill_round_rect(or.x, or.y, or.w, or.h, 20, kt->key_fn_bg);
            gfx_stroke_round_rect(or.x, or.y, or.w, or.h, 20, 2, kt->card_border);
            char ob[16];
            snprintf(ob, sizeof(ob), "%d", g_pm_opts[i]);
            gfx_draw_text_centered(or, ob, 28, kt->title_ink);
        }
        Rect b_can = {280, 324, 240, 52};
        gfx_fill_round_rect(b_can.x, b_can.y, b_can.w, b_can.h, 26, rgb565(234, 238, 242));
        gfx_draw_text_centered(b_can, "取消", 20, kt->title_ink);
    } else if (g_confirm_act != 0) {
        gfx_fill_rect_alpha(0, 0, 800, 480, rgb565(0, 0, 0), 145);
        Rect modal, b_cancel, b_ok;
        get_confirm_rects(&modal, &b_cancel, &b_ok);
        ui_card(modal, 0);
        gfx_stroke_round_rect(modal.x, modal.y, modal.w, modal.h, UI_R_CARD, 2,
                              (g_confirm_act == 2 || g_confirm_act == 4) ? UI->danger : UI->accent);
        const char *mt = g_confirm_act == 4 ? "确认重置宠物等级？" :
                         (g_confirm_act == 2 ? "确认安全关机？" : "确认重启设备？");
        const char *ms = g_confirm_act == 4 ? "将回到 Lv.1、星星币恢复 50" :
                         (g_confirm_act == 2 ? "将保存配置并关闭电源" : "将保存配置并重新启动系统");
        const char *mb = g_confirm_act == 4 ? "确认重置" :
                         (g_confirm_act == 2 ? "立即关机" : "立即重启");
        gfx_draw_text_centered((Rect){modal.x, modal.y + 24, modal.w, 42}, mt, 24, UI->ink);
        gfx_draw_text_centered((Rect){modal.x + 24, modal.y + 78, modal.w - 48, 36}, ms, 15, UI->muted);
        ui_btn(b_cancel, "取消", UI_BTN_GHOST, 0, 18);
        ui_btn(b_ok, mb, (g_confirm_act == 2 || g_confirm_act == 4) ? UI_BTN_DANGER : UI_BTN_PRIMARY, 0, 18);
    }
}

void settings_handle_event(AppState *st, const TouchEvent *ev) {
    if (!ev || ev->type != TOUCH_TAP) return;

    if (g_confirm_act == 3) {
        for (int i = 0; i < 4; i++) {
            Rect or = {166 + i * 120, 224, 108, 72};
            if (rect_contains(or, ev->x, ev->y)) {
                if (g_pm_opts[i] == g_pm_ans) {
                    g_parent_unlocked = 1;
                    g_confirm_act = 0;
                    int act = g_pm_action;
                    int lim = g_pm_target_limit;
                    g_pm_action = 0;
                    g_pm_target_limit = -1;
                    if (act == 1 && lim >= 0) {
                        st->game_daily_limit = lim;
                        app_save_config(st);
                    } else if (act == 2) {
                        st->game_today_plays = 0;
                        app_save_config(st);
                    } else if (act == 3) {
                        g_confirm_act = 4;
                    }
                } else {
                    gen_settings_math();
                }
                st->need_redraw = 1;
                return;
            }
        }
        if (rect_contains((Rect){280, 324, 240, 52}, ev->x, ev->y)) {
            g_confirm_act = 0;
            g_pm_action = 0;
            g_pm_target_limit = -1;
            st->need_redraw = 1;
        }
        return;
    }

    if (g_confirm_act != 0) {
        Rect modal, b_cancel, b_ok;
        get_confirm_rects(&modal, &b_cancel, &b_ok);
        if (rect_contains(b_ok, ev->x, ev->y)) {
            int act = g_confirm_act;
            g_confirm_act = 0;
            if (act == 1) app_system_reboot(st);
            else if (act == 2) app_system_poweroff(st);
            else if (act == 4) { pet_reset_all(); st->need_redraw = 1; }
            return;
        }
        g_confirm_act = 0;
        st->need_redraw = 1;
        return;
    }

    Rect b_back = {18, 14, 108, 46};
    if (rect_contains(b_back, ev->x, ev->y)) {
        if (g_sub == 3) g_parent_unlocked = 0; /* 离开家长与电源自动重新上锁 */
        if (g_sub != 0) g_sub = 0;
        else st->screen = SCREEN_HOME;
        st->need_redraw = 1;
        return;
    }

    if (g_sub == 0) {
        /* 顶栏右侧快捷主题切换胶囊 */
        if (rect_contains((Rect){594, 14, 188, 46}, ev->x, ev->y)) {
            st->kid_theme = st->kid_theme ? 0 : 1;
            ui_theme_apply_kid(st->kid_theme);
            gfx_build_wallpaper(st->wallpaper_theme);
            app_save_config(st);
            st->need_redraw = 1;
            return;
        }
        for (int i = 0; i < 6; i++) {
            if (rect_contains(grid_card_rect(i), ev->x, ev->y)) {
                if (i == 0) {
                    st->screen = SCREEN_WIFI;
                    wifi_app_on_enter(st);
                } else if (i == 1) {
                    st->screen = SCREEN_WAKEUP;
                } else if (i == 2) g_sub = 1;
                else if (i == 3) g_sub = 2;
                else if (i == 4) g_sub = 3;
                else if (i == 5) g_sub = 4;
                st->need_redraw = 1;
                return;
            }
        }
        return;
    }

    int w = 800, col_w = (w - 54) / 2, x2 = 20 + col_w + 14;
    if (g_sub == 1) {
        if (rect_contains((Rect){20, 92, col_w, 108}, ev->x, ev->y)) {
            st->kid_theme = 0;
            ui_theme_apply_kid(0);
            gfx_build_wallpaper(st->wallpaper_theme);
            app_save_config(st);
            st->need_redraw = 1;
            return;
        }
        if (rect_contains((Rect){x2, 92, col_w, 108}, ev->x, ev->y)) {
            st->kid_theme = 1;
            ui_theme_apply_kid(1);
            gfx_build_wallpaper(st->wallpaper_theme);
            app_save_config(st);
            st->need_redraw = 1;
            return;
        }
        int y1 = 212, y2 = 328, cw3 = (w - 40 - 24) / 3;
        if (rect_contains((Rect){34, y1 + 46, 76, 48}, ev->x, ev->y)) {
            app_set_brightness(st, st->brightness - 100);
        } else if (rect_contains((Rect){20 + col_w - 90, y1 + 46, 76, 48}, ev->x, ev->y)) {
            app_set_brightness(st, st->brightness + 100);
        } else if (rect_contains((Rect){x2 + 14, y1 + 46, 76, 48}, ev->x, ev->y)) {
            set_vol(g_vol - 4);
        } else if (rect_contains((Rect){x2 + col_w - 90, y1 + 46, 76, 48}, ev->x, ev->y)) {
            set_vol(g_vol + 4);
        } else if (rect_contains((Rect){20 + 28, y2 + 38, cw3 - 56, 40}, ev->x, ev->y)) {
            st->time_12h = st->time_12h ? 0 : 1;
            app_save_config(st);
        } else if (rect_contains((Rect){20 + cw3 + 12 + 28, y2 + 38, cw3 - 56, 40}, ev->x, ev->y)) {
            st->rot = (st->rot == 1) ? 3 : 1;
            fb_set_rotation(st->rot);
            touch_set_rotation(st->rot);
            app_save_config(st);
        } else if (rect_contains((Rect){20 + (cw3 + 12) * 2 + 28, y2 + 38, cw3 - 56, 40}, ev->x, ev->y)) {
            st->float_pet_on = st->float_pet_on ? 0 : 1;
            app_save_config(st);
        } else if (rect_contains((Rect){20, 424, w - 40, 46}, ev->x, ev->y)) {
            lcd_wash_start(st, 20);
        }
        st->need_redraw = 1;
        return;
    }

    if (g_sub == 2) {
        int bw = 104, gap = 12, x0 = 56, by = 204;
        for (int i = 0; i < 6; i++) {
            Rect br = {x0 + i * (bw + gap), by, bw, 58};
            if (rect_contains(br, ev->x, ev->y)) {
                st->saver_timeout_sec = g_saver_presets[i];
                app_save_config(st);
                st->need_redraw = 1;
                return;
            }
        }
        if (rect_contains((Rect){210, 326, 380, 78}, ev->x, ev->y)) {
            screensaver_enter(st);
        }
        return;
    }

    if (g_sub == 3) {
        static const int lims[4] = {3, 5, 10, 0};
        for (int i = 0; i < 4; i++) {
            Rect lr = {36 + i * 184, 140, 170, 48};
            if (rect_contains(lr, ev->x, ev->y)) {
                if (g_parent_unlocked) {
                    st->game_daily_limit = lims[i];
                    app_save_config(st);
                } else {
                    g_pm_action = 1;
                    g_pm_target_limit = lims[i];
                    gen_settings_math();
                    g_confirm_act = 3;
                }
                st->need_redraw = 1;
                return;
            }
        }
        if (rect_contains((Rect){36, 200, 352, 44}, ev->x, ev->y)) {
            if (g_parent_unlocked) {
                st->game_today_plays = 0;
                app_save_config(st);
            } else {
                g_pm_action = 2;
                g_pm_target_limit = -1;
                gen_settings_math();
                g_confirm_act = 3;
            }
            st->need_redraw = 1;
            return;
        }
        if (rect_contains((Rect){412, 200, 352, 44}, ev->x, ev->y)) {
            if (g_parent_unlocked) {
                g_confirm_act = 4;
            } else {
                g_pm_action = 3;
                g_pm_target_limit = -1;
                gen_settings_math();
                g_confirm_act = 3;
            }
            st->need_redraw = 1;
            return;
        }
        int pw = (w - 40 - 28 - 28) / 3;
        int cw3 = (w - 40 - 24) / 3;
        if (rect_contains((Rect){34, 314, pw, 48}, ev->x, ev->y)) {
            app_enter_sleep(st);
        } else if (rect_contains((Rect){34 + pw + 14, 314, pw, 48}, ev->x, ev->y)) {
            g_confirm_act = 1;
            st->need_redraw = 1;
        } else if (rect_contains((Rect){34 + (pw + 14) * 2, 314, pw, 48}, ev->x, ev->y)) {
            g_confirm_act = 2;
            st->need_redraw = 1;
        } else if (rect_contains((Rect){20 + cw3 - 108, 404, 96, 44}, ev->x, ev->y)) {
            int next = 0;
            for (int i = 0; i < 5; i++) {
                if (g_sleep_presets[i] == st->sleep_timeout_min) { next = (i + 1) % 5; break; }
            }
            st->sleep_timeout_min = g_sleep_presets[next];
            app_save_config(st);
            st->need_redraw = 1;
        } else if (rect_contains((Rect){20 + cw3 + 12 + cw3 - 74, 412, 62, 34}, ev->x, ev->y)) {
            toggle_autostart(!g_autostart);
            st->need_redraw = 1;
        } else if (rect_contains((Rect){20 + (cw3 + 12) * 2 + cw3 - 108, 404, 96, 44}, ev->x, ev->y)) {
            app_enter_standby(st);
        }
    }
}
