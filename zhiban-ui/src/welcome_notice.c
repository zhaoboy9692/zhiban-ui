#include "welcome_notice.h"
#include "author_avatar.h"
#include "fb_gfx.h"
#include "screensaver.h"
#include "stb_image.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WELCOME_FLAG_PATH "/mnt/udisk/.welcome_notice_v1"
#define WELCOME_LOCK_MS   5000ULL

static int g_active = 0;
static uint64_t g_start_ms = 0;
static int g_last_rem_sec = -1;

static uint16_t *g_avatar_rgb565 = NULL;
static int g_avatar_w = 0;
static int g_avatar_h = 0;

static void load_embedded_avatar(void) {
    if (g_avatar_rgb565) return;
    int w = 0, h = 0, ch = 0;
    unsigned char *rgb = stbi_load_from_memory(
        g_author_avatar_jpg, (int)g_author_avatar_jpg_len, &w, &h, &ch, 3);
    if (!rgb || w <= 0 || h <= 0) {
        if (rgb) stbi_image_free(rgb);
        return;
    }
    uint16_t *buf = (uint16_t *)malloc((size_t)w * (size_t)h * sizeof(uint16_t));
    if (!buf) {
        stbi_image_free(rgb);
        return;
    }
    for (int i = 0; i < w * h; i++) {
        buf[i] = rgb565(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
    }
    stbi_image_free(rgb);
    g_avatar_rgb565 = buf;
    g_avatar_w = w;
    g_avatar_h = h;
}

static void free_embedded_avatar(void) {
    if (g_avatar_rgb565) {
        free(g_avatar_rgb565);
        g_avatar_rgb565 = NULL;
    }
    g_avatar_w = 0;
    g_avatar_h = 0;
}

static void mark_welcome_done(void) {
    int fd = open(WELCOME_FLAG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        const char *msg = "ok\n";
        (void)write(fd, msg, 3);
        fsync(fd);
        close(fd);
    }
}

static int calc_rem_sec(uint64_t now_ms) {
    if (now_ms <= g_start_ms) return 5;
    uint64_t elapsed = now_ms - g_start_ms;
    if (elapsed >= WELCOME_LOCK_MS) return 0;
    return (int)((WELCOME_LOCK_MS - elapsed + 999ULL) / 1000ULL);
}

static Rect welcome_btn_rect(void) {
    return (Rect){78, 368, 644, 52};
}

void welcome_notice_init(uint64_t now_ms) {
    if (access(WELCOME_FLAG_PATH, F_OK) == 0) {
        g_active = 0;
        return;
    }
    g_active = 1;
    g_start_ms = now_ms;
    g_last_rem_sec = 5;
    load_embedded_avatar();
}

int welcome_notice_is_active(void) {
    return g_active;
}

void welcome_notice_tick(AppState *st) {
    if (!g_active || !st) return;
    if (g_start_ms == 0 && st->now_ms > 0) {
        g_start_ms = st->now_ms;
    }
    /* 弹窗展示期间阻止进入屏保 */
    screensaver_notify_activity(st->now_ms);
    int rem = calc_rem_sec(st->now_ms);
    if (rem != g_last_rem_sec) {
        g_last_rem_sec = rem;
        st->need_redraw = 1;
    }
}

int welcome_notice_handle_event(AppState *st, const TouchEvent *ev) {
    if (!g_active) return 0;
    if (!st || !ev) return 1;
    screensaver_notify_activity(st->now_ms);

    if (ev->type == TOUCH_TAP) {
        int rem = calc_rem_sec(st->now_ms);
        if (rem == 0 && rect_contains_pad(welcome_btn_rect(), ev->x, ev->y, 10)) {
            mark_welcome_done();
            free_embedded_avatar();
            g_active = 0;
            st->need_redraw = 1;
        }
    }
    /* 吞掉所有按键与触摸事件，防止跳过防盗卖提示 */
    return 1;
}

void welcome_notice_render(AppState *st) {
    if (!g_active || !st) return;

    int w = gfx_width(), h = gfx_height();
    gfx_fill_rect_alpha(0, 0, w, h, rgb565(12, 18, 32), 215);

    /* 居中主卡片 */
    Rect card = {44, 34, w - 88, h - 68}; /* 712 x 412 */
    gfx_fill_round_rect(card.x + 4, card.y + 6, card.w, card.h, 24, rgb565(8, 12, 22));
    gfx_fill_round_rect(card.x, card.y, card.w, card.h, 24, rgb565(255, 255, 255));
    gfx_stroke_round_rect(card.x, card.y, card.w, card.h, 24, 2, rgb565(235, 92, 68));

    /* 顶部醒目红橙防伪横条 */
    gfx_fill_round_rect(card.x, card.y, card.w, 60, 24, rgb565(228, 76, 56));
    gfx_fill_rect(card.x, card.y + 34, card.w, 26, rgb565(228, 76, 56));
    gfx_draw_text_centered((Rect){card.x + 16, card.y + 8, card.w - 32, 46},
                           "正版认准作者 - 防盗卖提示", 24, rgb565(255, 255, 255));

    /* 左侧：硬编码作者头像 + 认证标签 */
    int av_x = card.x + 34;
    int av_y = card.y + 82;
    int av_sz = 176;
    gfx_fill_round_rect(av_x - 6, av_y - 6, av_sz + 12, av_sz + 12, 18, rgb565(255, 236, 214));
    gfx_stroke_round_rect(av_x - 6, av_y - 6, av_sz + 12, av_sz + 12, 18, 3, rgb565(242, 154, 48));
    if (g_avatar_rgb565 && g_avatar_w > 0 && g_avatar_h > 0) {
        gfx_blit_rgb565(av_x, av_y, av_sz, av_sz, g_avatar_rgb565, g_avatar_w, g_avatar_h);
    } else {
        gfx_fill_rect(av_x, av_y, av_sz, av_sz, rgb565(220, 226, 236));
    }
    Rect tag_r = {av_x - 10, av_y + av_sz + 14, av_sz + 20, 34};
    gfx_fill_round_rect(tag_r.x, tag_r.y, tag_r.w, tag_r.h, 17, rgb565(255, 242, 222));
    gfx_stroke_round_rect(tag_r.x, tag_r.y, tag_r.w, tag_r.h, 17, 1, rgb565(242, 154, 48));
    gfx_draw_text_centered(tag_r, "闲鱼: TB_19903612", 15, rgb565(196, 72, 24));

    /* 右侧：正版保障 + 防倒卖警示双段卡片 */
    int rx = av_x + av_sz + 28;
    int rw = (card.x + card.w) - rx - 28;

    Rect p1_box = {rx, av_y - 6, rw, 114};
    gfx_fill_round_rect(p1_box.x, p1_box.y, p1_box.w, p1_box.h, 16, rgb565(244, 249, 255));
    gfx_stroke_round_rect(p1_box.x, p1_box.y, p1_box.w, p1_box.h, 16, 1, rgb565(188, 218, 250));
    const char *p1 = "欢迎使用！如从开源地址自行下载，直接免费使用即可；若在闲鱼付费购买，请认准左侧头像与昵称「TB_19903612」才是作者本人，享更新与售后！";
    gfx_set_clip(p1_box.x + 14, p1_box.y + 8, p1_box.w - 28, p1_box.h - 14);
    gfx_draw_text_page((Rect){p1_box.x + 14, p1_box.y + 10, p1_box.w - 28, p1_box.h - 16},
                       p1, (int)strlen(p1), 0, 16, 5, rgb565(32, 48, 72));
    gfx_reset_clip();

    Rect p2_box = {rx, p1_box.y + p1_box.h + 10, rw, 114};
    gfx_fill_round_rect(p2_box.x, p2_box.y, p2_box.w, p2_box.h, 16, rgb565(255, 241, 238));
    gfx_stroke_round_rect(p2_box.x, p2_box.y, p2_box.w, p2_box.h, 16, 2, rgb565(235, 92, 68));
    const char *p2 = "若闲鱼卖家不是此头像与昵称，说明遇到盗卖二道贩子，无任何售后保障，请帮我直接开骂、申请退款并举报！";
    gfx_set_clip(p2_box.x + 14, p2_box.y + 10, p2_box.w - 28, p2_box.h - 16);
    gfx_draw_text_page((Rect){p2_box.x + 14, p2_box.y + 12, p2_box.w - 28, p2_box.h - 18},
                       p2, (int)strlen(p2), 0, 16, 5, rgb565(190, 36, 28));
    gfx_reset_clip();

    /* 底部 5 秒倒计时 / 确认按钮 */
    Rect btn = welcome_btn_rect();
    int rem = calc_rem_sec(st->now_ms);
    char blbl[64];
    if (rem > 0) {
        snprintf(blbl, sizeof(blbl), "请仔细阅读提示 (%d 秒后可进入)", rem);
        gfx_fill_round_rect(btn.x, btn.y, btn.w, btn.h, 26, rgb565(222, 226, 234));
        gfx_draw_text_centered(btn, blbl, 19, rgb565(112, 120, 134));
    } else {
        snprintf(blbl, sizeof(blbl), "我已了解，进入系统");
        gfx_fill_round_rect(btn.x, btn.y, btn.w, btn.h, 26, rgb565(34, 152, 242));
        gfx_draw_text_centered(btn, blbl, 20, rgb565(255, 255, 255));
    }
}

#ifdef ZB_PREVIEW
void welcome_notice_preview_show(uint64_t now_ms, uint64_t elapsed_ms) {
    g_active = 1;
    g_start_ms = (now_ms >= elapsed_ms) ? (now_ms - elapsed_ms) : 0;
    g_last_rem_sec = calc_rem_sec(now_ms);
    load_embedded_avatar();
}
#endif
