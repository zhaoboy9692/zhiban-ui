#include "voice_hud.h"
#include "apps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SAIR_STATUS_PATH "/tmp/sair_status.json"
#define SAIR_CMD_PATH    "/tmp/sair_cmd.json"
#define SAIR_CMD_TMP     "/tmp/sair_cmd.json.tmp"
#define XIAOZHI_LOG_PATH "/var/upgrade/xiaozhi.log"

typedef enum {
    VH_IDLE = 0,
    VH_PENDING_WAKEUP,
    VH_CONNECTING,
    VH_LISTENING,
    VH_SPEAKING,
    VH_CLEANING,
    VH_POST_HOLD
} VoiceState;

static VoiceState g_vstate = VH_IDLE;
static char g_raw_state[32] = "Idle";
static char g_asr_text[384] = "";
static char g_tts_text[384] = "";
static off_t g_log_offset = -1;
static uint64_t g_last_poll_ms = 0;
static uint64_t g_last_anim_ms = 0;
static uint64_t g_wakeup_until_ms = 0;
static uint64_t g_hold_until_ms = 0;
static uint64_t g_abort_guard_until_ms = 0;
static int g_wait_idle_after_abort = 0;
static int g_wave_phase = 0;
static int g_dismissed = 0;

static uint64_t vh_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static void write_sair_cmd(const char *json_str) {
    FILE *f = fopen(SAIR_CMD_TMP, "w");
    if (!f) return;
    fputs(json_str, f);
    fclose(f);
    rename(SAIR_CMD_TMP, SAIR_CMD_PATH);
}

static void parse_status_json(char *out_state, size_t len) {
    FILE *f = fopen(SAIR_STATUS_PATH, "r");
    if (!f) return;
    char buf[512];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';

    char *p = strstr(buf, "\"state\"");
    if (!p) return;
    p = strchr(p + 7, '"');
    if (!p) return;
    p++;
    char *e = strchr(p, '"');
    if (!e) return;
    size_t sl = (size_t)(e - p);
    if (sl >= len) sl = len - 1;
    memcpy(out_state, p, sl);
    out_state[sl] = '\0';
}

static void tail_xiaozhi_log(int *changed) {
    struct stat st;
    if (stat(XIAOZHI_LOG_PATH, &st) != 0) return;

    if (g_log_offset < 0 || st.st_size < g_log_offset) {
        g_log_offset = st.st_size;
        return;
    }
    if (st.st_size == g_log_offset) return;

    FILE *f = fopen(XIAOZHI_LOG_PATH, "r");
    if (!f) return;
    if (fseek(f, g_log_offset, SEEK_SET) != 0) {
        fclose(f);
        return;
    }

    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        char *sub = strstr(line, "[SUB] ");
        if (!sub) continue;
        char *tp = strstr(sub, "type=");
        char *tx = strstr(sub, "text='");
        if (!tp || !tx) continue;
        int type = atoi(tp + 5);
        tx += 6;
        char *endq = strrchr(tx, '\'');
        if (!endq || endq <= tx) continue;
        size_t len = (size_t)(endq - tx);
        if (type == 1) {
            if (len >= sizeof(g_asr_text)) len = sizeof(g_asr_text) - 1;
            memcpy(g_asr_text, tx, len);
            g_asr_text[len] = '\0';
            *changed = 1;
        } else if (type == 2) {
            if (len >= sizeof(g_tts_text)) len = sizeof(g_tts_text) - 1;
            memcpy(g_tts_text, tx, len);
            g_tts_text[len] = '\0';
            *changed = 1;
        }
    }
    g_log_offset = ftell(f);
    fclose(f);
}

void voice_hud_init(void) {
    struct stat st;
    if (stat(XIAOZHI_LOG_PATH, &st) == 0) {
        g_log_offset = st.st_size;
    } else {
        g_log_offset = 0;
    }
    parse_status_json(g_raw_state, sizeof(g_raw_state));
    g_vstate = VH_IDLE;
}

void voice_hud_trigger_wakeup(uint64_t now_ms) {
    g_dismissed = 0;
    g_wait_idle_after_abort = 0;
    g_abort_guard_until_ms = 0;
    g_asr_text[0] = '\0';
    g_tts_text[0] = '\0';
    g_wakeup_until_ms = now_ms + 4000;
    g_hold_until_ms = 0;
    if (g_vstate == VH_IDLE || g_vstate == VH_POST_HOLD) {
        g_vstate = VH_PENDING_WAKEUP;
    }
    write_sair_cmd("{\"cmd\":\"wakeup\"}\n");
}

void voice_hud_trigger_interrupt(uint64_t now_ms) {
    g_dismissed = 0;
    g_wait_idle_after_abort = 0;
    g_abort_guard_until_ms = 0;
    g_hold_until_ms = 0;
    g_asr_text[0] = '\0';
    g_tts_text[0] = '\0';
    g_wakeup_until_ms = now_ms + 3000;
    g_vstate = (g_vstate == VH_SPEAKING) ? VH_LISTENING : VH_PENDING_WAKEUP;
    write_sair_cmd("{\"cmd\":\"wakeup\"}\n");
}

void voice_hud_on_hw_button(uint64_t now_ms) {
    g_dismissed = 0;
    g_wait_idle_after_abort = 0;
    g_abort_guard_until_ms = 0;
    g_hold_until_ms = 0;
    if (g_vstate == VH_IDLE || g_vstate == VH_POST_HOLD || g_vstate == VH_CLEANING) {
        g_asr_text[0] = '\0';
        g_tts_text[0] = '\0';
        g_wakeup_until_ms = now_ms + 3500;
        g_vstate = VH_PENDING_WAKEUP;
    } else if (g_vstate == VH_SPEAKING) {
        g_asr_text[0] = '\0';
        g_tts_text[0] = '\0';
        g_wakeup_until_ms = now_ms + 2500;
    }
}

void voice_hud_trigger_abort(void) {
    write_sair_cmd("{\"cmd\":\"abort\"}\n");
    g_wakeup_until_ms = 0;
    g_hold_until_ms = 0;
    g_vstate = VH_IDLE;
    g_dismissed = 1;
    g_wait_idle_after_abort = 1;
    g_abort_guard_until_ms = vh_now_ms() + 2200;
}

int voice_hud_is_active(void) {
    return g_vstate != VH_IDLE;
}

int voice_hud_is_session_busy(void) {
    return g_vstate == VH_PENDING_WAKEUP || g_vstate == VH_CONNECTING ||
           g_vstate == VH_LISTENING || g_vstate == VH_SPEAKING;
}

int voice_hud_tick(uint64_t now_ms) {
    int redraw = 0;
    if (now_ms - g_last_poll_ms >= 150) {
        g_last_poll_ms = now_ms;
        char prev_raw[32];
        snprintf(prev_raw, sizeof(prev_raw), "%s", g_raw_state);
        parse_status_json(g_raw_state, sizeof(g_raw_state));
        tail_xiaozhi_log(&redraw);

        VoiceState prev_vs = g_vstate;
        if (g_wait_idle_after_abort) {
            if (strcmp(g_raw_state, "Idle") == 0) {
                g_wait_idle_after_abort = 0;
                g_dismissed = 0;
                g_abort_guard_until_ms = 0;
                g_vstate = VH_IDLE;
            } else if (now_ms < g_abort_guard_until_ms) {
                g_vstate = VH_IDLE;
            } else {
                g_wait_idle_after_abort = 0;
                g_dismissed = 0;
            }
        }
        if (!g_wait_idle_after_abort) {
            if (strcmp(g_raw_state, "Connecting") == 0) {
                g_dismissed = 0;
                g_wakeup_until_ms = 0;
                g_vstate = VH_CONNECTING;
            } else if (strcmp(g_raw_state, "Listening") == 0) {
                g_dismissed = 0;
                g_wakeup_until_ms = 0;
                g_vstate = VH_LISTENING;
            } else if (strcmp(g_raw_state, "Speaking") == 0) {
                g_dismissed = 0;
                g_wakeup_until_ms = 0;
                g_vstate = VH_SPEAKING;
            } else if (strcmp(g_raw_state, "Cleaning") == 0) {
                g_vstate = VH_CLEANING;
            } else {
                /* Idle or Starting/Activating */
                if (g_wakeup_until_ms > now_ms && !g_dismissed) {
                    g_vstate = VH_PENDING_WAKEUP;
                } else if ((prev_vs == VH_LISTENING || prev_vs == VH_SPEAKING || prev_vs == VH_CLEANING) && !g_dismissed) {
                    g_hold_until_ms = now_ms + 2200;
                    g_vstate = VH_POST_HOLD;
                } else if (prev_vs == VH_POST_HOLD && g_hold_until_ms > now_ms && !g_dismissed) {
                    g_vstate = VH_POST_HOLD;
                } else {
                    g_vstate = VH_IDLE;
                    g_dismissed = 0;
                }
            }
        }
        if (g_vstate != prev_vs || strcmp(prev_raw, g_raw_state) != 0) {
            redraw = 1;
        }
    }

    if (g_vstate != VH_IDLE && now_ms - g_last_anim_ms >= 120) {
        g_last_anim_ms = now_ms;
        g_wave_phase = (g_wave_phase + 1) & 63;
        redraw = 1;
    }
    return redraw;
}

static void get_overlay_rects(Rect *card, Rect *btn_barge, Rect *btn_stop) {
    int w = gfx_width(), h = gfx_height();
    int cw = (w >= h) ? 720 : (w - 36);
    int ch = (w >= h) ? 270 : 320;
    *card = (Rect){(w - cw) / 2, (h - ch) / 2 + 12, cw, ch};
    *btn_stop  = (Rect){card->x + card->w - 166, card->y + card->h - 62, 148, 48};
    *btn_barge = (Rect){card->x + card->w - 352, card->y + card->h - 62, 174, 48};
}

int voice_hud_handle_tap(int x, int y) {
    if (g_vstate == VH_IDLE) return 0;
    Rect card, btn_barge, btn_stop;
    get_overlay_rects(&card, &btn_barge, &btn_stop);
    if ((g_vstate == VH_SPEAKING || g_vstate == VH_POST_HOLD) &&
        rect_contains_pad(btn_barge, x, y, 6)) {
        voice_hud_trigger_interrupt(vh_now_ms());
        return 1;
    }
    if (rect_contains_pad(btn_stop, x, y, 6)) {
        voice_hud_trigger_abort();
        return 1;
    }
    if (!rect_contains(card, x, y) && g_vstate == VH_POST_HOLD) {
        g_vstate = VH_IDLE;
        g_hold_until_ms = 0;
        return 1;
    }
    return 1;
}

void voice_hud_render(uint64_t now_ms) {
    (void)now_ms;
    if (g_vstate == VH_IDLE) return;

    Rect card, btn_barge, btn_stop;
    get_overlay_rects(&card, &btn_barge, &btn_stop);

    /* Shadow border + dark card (always light text on dark surface, independent of kids light theme) */
    uint16_t hud_white = rgb565(255, 255, 255);
    uint16_t hud_muted = rgb565(186, 204, 228);
    uint16_t hud_tip   = rgb565(125, 211, 252);

    gfx_fill_round_rect(card.x - 4, card.y - 4, card.w + 8, card.h + 8, 22, rgb565(10, 15, 28));
    gfx_fill_round_rect(card.x, card.y, card.w, card.h, 18, rgb565(22, 32, 52));
    gfx_stroke_round_rect(card.x, card.y, card.w, card.h, 18, 3, rgb565(56, 189, 248));

    const char *hdr = "小智语音助手";
    uint16_t hdr_col = rgb565(37, 99, 235);
    if (g_vstate == VH_PENDING_WAKEUP) {
        hdr = "正在唤醒小智...";
        hdr_col = rgb565(14, 116, 144);
    } else if (g_vstate == VH_CONNECTING) {
        hdr = "正在连接小智云端...";
        hdr_col = rgb565(37, 99, 235);
    } else if (g_vstate == VH_LISTENING) {
        hdr = "正在聆听，请说话...";
        hdr_col = rgb565(16, 140, 96);
    } else if (g_vstate == VH_SPEAKING) {
        hdr = "小智正在回答";
        hdr_col = rgb565(109, 40, 217);
    } else if (g_vstate == VH_CLEANING || g_vstate == VH_POST_HOLD) {
        hdr = "本轮对话已结束";
        hdr_col = rgb565(71, 85, 105);
    }

    gfx_fill_round_rect(card.x + 14, card.y + 14, card.w - 28, 52, 12, hdr_col);
    gfx_draw_text(card.x + 30, card.y + 25, hdr, 26, hud_white);

    /* Animated 7-bar voice wave on right side of header */
    int wx = card.x + card.w - 118;
    int wy = card.y + 40;
    for (int i = 0; i < 7; i++) {
        int amp = 4;
        if (g_vstate == VH_LISTENING || g_vstate == VH_SPEAKING || g_vstate == VH_PENDING_WAKEUP) {
            int p = (g_wave_phase + i * 3) % 10;
            amp = 6 + (p < 5 ? p * 4 : (9 - p) * 4);
        }
        gfx_fill_round_rect(wx + i * 12, wy - amp, 7, amp * 2, 3, hud_white);
    }

    /* Subtitle display */
    Rect text_box = {card.x + 24, card.y + 82, card.w - 48, card.h - 150};
    gfx_set_clip(text_box.x, text_box.y, text_box.w, text_box.h);
    if (g_tts_text[0] && (g_vstate == VH_SPEAKING || g_vstate == VH_CLEANING || g_vstate == VH_POST_HOLD)) {
        char line[416];
        snprintf(line, sizeof(line), "小智：%s", g_tts_text);
        gfx_draw_text_page(text_box, line, (int)strlen(line), 0, 26, 8, hud_white);
    } else if (g_asr_text[0]) {
        char line[416];
        snprintf(line, sizeof(line), "你说：%s", g_asr_text);
        gfx_draw_text_page(text_box, line, (int)strlen(line), 0, 26, 8, rgb565(167, 243, 208));
    } else if (g_vstate == VH_LISTENING) {
        gfx_draw_text(text_box.x, text_box.y + 18, "请直接对机器人说出你的问题...", 24, hud_muted);
    } else if (g_vstate == VH_PENDING_WAKEUP || g_vstate == VH_CONNECTING) {
        gfx_draw_text(text_box.x, text_box.y + 18, "语音通道准备中，请稍候...", 24, hud_muted);
    }
    gfx_reset_clip();

    /* Bottom tip (clipped left of barge button), Barge-in button & Abort button */
    {
        extern const char *wakeup_current_label(void);
        char wake_tip[128];
        snprintf(wake_tip, sizeof(wake_tip), "喊「%s」随时打断", wakeup_current_label());
        int tip_max_w = btn_barge.x - (card.x + 22) - 10;
        if (tip_max_w > 40) {
            gfx_set_clip(card.x + 22, card.y + card.h - 56, tip_max_w, 44);
            gfx_draw_text(card.x + 22, card.y + card.h - 46, wake_tip, 17, hud_tip);
            gfx_reset_clip();
        }
    }

    if (g_vstate == VH_SPEAKING || g_vstate == VH_POST_HOLD) {
        gfx_fill_round_rect(btn_barge.x, btn_barge.y, btn_barge.w, btn_barge.h, 12, rgb565(16, 140, 96));
        gfx_draw_text_centered(btn_barge, (g_vstate == VH_SPEAKING) ? "打断并说话" : "继续说话", 20, hud_white);
    }

    gfx_fill_round_rect(btn_stop.x, btn_stop.y, btn_stop.w, btn_stop.h, 12, rgb565(220, 53, 69));
    gfx_draw_text_centered(btn_stop, "结束对话", 20, hud_white);
}

void voice_hud_get_texts(char *asr, size_t alen, char *tts, size_t tlen) {
    if (asr && alen > 0) snprintf(asr, alen, "%s", g_asr_text);
    if (tts && tlen > 0) snprintf(tts, tlen, "%s", g_tts_text);
}
