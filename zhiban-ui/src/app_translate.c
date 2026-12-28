#include "apps.h"
#include "net_http.h"
#include "sound_fx.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int cat; /* 0=日常问候, 1=生活饮食, 2=校园学习, 3=外出游玩 */
    const char *zh;
    const char *en;
    const char *key;
} PhraseItem;

#define PHRASE_PER_CAT 10
#define PHRASE_TOTAL   40

static const char *g_cats[4] = {"日常问候", "生活饮食", "校园学习", "外出游玩"};

static const PhraseItem g_phrases[PHRASE_TOTAL] = {
    /* 0: 日常问候 */
    {0, "你好，很高兴认识你！", "Hello, nice to meet you!", "greet_01"},
    {0, "早上好！今天天气真不错。", "Good morning! It is a sunny day.", "greet_02"},
    {0, "非常感谢你的帮助。", "Thank you very much for your help.", "greet_03"},
    {0, "没关系，不用客气。", "You are welcome, no problem.", "greet_04"},
    {0, "请问现在几点了？", "Excuse me, what time is it now?", "greet_05"},
    {0, "请再说一遍好吗？", "Could you please say that again?", "greet_06"},
    {0, "你今天过得开心吗？", "Did you have a happy day today?", "greet_07"},
    {0, "对不起，我不是故意的。", "I am sorry, I did not mean to.", "greet_08"},
    {0, "晚安，祝你做个好梦！", "Good night, sweet dreams!", "greet_09"},
    {0, "再见，明天见！", "Goodbye, see you tomorrow!", "greet_10"},

    /* 1: 生活饮食 */
    {1, "我饿了，今天吃什么呀？", "I am hungry, what is for dinner?", "food_01"},
    {1, "我想喝一杯温水。", "I would like a glass of warm water.", "food_02"},
    {1, "这个菜真好吃，谢谢！", "This dish is delicious, thank you!", "food_03"},
    {1, "饭前要记得认真洗手。", "Remember to wash your hands before meals.", "food_04"},
    {1, "请问有苹果和香蕉吗？", "Do you have apples and bananas?", "food_05"},
    {1, "我想点一份这个，少辣谢谢。", "I want this one, less spicy please.", "food_06"},
    {1, "这个多少钱？", "How much is this, please?", "food_07"},
    {1, "我已经吃饱了。", "I am full now, thank you.", "food_08"},
    {1, "请帮我拿一把小勺子。", "Could you pass me a spoon please?", "food_09"},
    {1, "多吃蔬菜身体才健康。", "Eating vegetables keeps us healthy.", "food_10"},

    /* 2: 校园学习 */
    {2, "老师好，同学们好！", "Hello teacher, hello everyone!", "study_01"},
    {2, "请打开课本翻到第十页。", "Please open your book to page ten.", "study_02"},
    {2, "这个问题我知道答案！", "I know the answer to this question!", "study_03"},
    {2, "请问这个单词怎么读？", "How do you pronounce this word?", "study_04"},
    {2, "我喜欢画画和讲故事。", "I like drawing and telling stories.", "study_05"},
    {2, "我们可以一起玩积木吗？", "Can we play with blocks together?", "study_06"},
    {2, "你的英语说得非常棒！", "Your English is really great!", "study_07"},
    {2, "写完作业要收拾好书包。", "Pack your schoolbag after homework.", "study_08"},
    {2, "请借我一支铅笔好吗？", "May I borrow a pencil please?", "study_09"},
    {2, "天天学习，每天进步一点点！", "Learn every day, grow a little each day!", "study_10"},

    /* 3: 外出游玩 */
    {3, "周末我们去动物园吧！", "Let us go to the zoo this weekend!", "trip_01"},
    {3, "看呀，那只大熊猫真可爱！", "Look, that giant panda is so cute!", "trip_02"},
    {3, "请问洗手间在哪里？", "Excuse me, where is the restroom?", "trip_03"},
    {3, "过马路要注意看红绿灯。", "Watch the traffic lights when crossing.", "trip_04"},
    {3, "请问最近的地铁站怎么走？", "How do I get to the nearest subway?", "trip_05"},
    {3, "我想去公园荡秋千。", "I want to play on the swing in the park.", "trip_06"},
    {3, "今天风好大，记得穿外套。", "It is windy today, put on your coat.", "trip_07"},
    {3, "我迷路了，能帮帮我吗？", "I am lost, could you please help me?", "trip_08"},
    {3, "我们在这里拍张合影吧！", "Let us take a photo together here!", "trip_09"},
    {3, "今天玩得太开心啦！", "We had so much fun today!", "trip_10"}
};

/* Tabs: 0=情景口语（默认单机免配置可用）, 1=英文查词（有道免费直连） */
static int g_tab = 0;
static int g_cat = 0;
static int g_phrase_idx = 0;

/* Online keyboard lookup state (Direct Youdao free HTTP API, no Studio needed) */
static char g_input[48] = "apple";
static char g_result[256] = "n. 苹果；苹果树";
static char g_status[96] = "输入英文单词后点「翻译」即可在线查词朗读";
static volatile int g_querying = 0;
static int g_dirty = 0;
static pthread_mutex_t g_tlock = PTHREAD_MUTEX_INITIALIZER;

static const char *g_quick_words[6] = {"apple", "panda", "happy", "school", "family", "friend"};
static const char *g_kb_rows[3] = {
    "QWERTYUIOP",
    "ASDFGHJKL",
    "ZXCVBNM"
};

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static size_t append_utf8(char *dst, size_t j, size_t cap, uint32_t cp) {
    if (cp < 0x80) {
        if (j + 1 < cap) dst[j++] = (char)cp;
    } else if (cp < 0x800) {
        if (j + 2 < cap) {
            dst[j++] = (char)(0xC0 | (cp >> 6));
            dst[j++] = (char)(0x80 | (cp & 0x3F));
        }
    } else if (cp < 0x10000) {
        if (j + 3 < cap) {
            dst[j++] = (char)(0xE0 | (cp >> 12));
            dst[j++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[j++] = (char)(0x80 | (cp & 0x3F));
        }
    } else {
        if (j + 4 < cap) {
            dst[j++] = (char)(0xF0 | (cp >> 18));
            dst[j++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            dst[j++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[j++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    return j;
}

static int json_get_string(const char *json, const char *key, char *out, size_t cap) {
    if (!json || !key || !out || cap == 0) return 0;
    out[0] = '\0';
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p != '"') return 0;
    p++;

    size_t j = 0;
    while (*p && *p != '"' && j + 1 < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n' || *p == 'r' || *p == 't') {
                if (j + 1 < cap) out[j++] = ' ';
            } else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                int h0 = hex_val(p[1]), h1 = hex_val(p[2]), h2 = hex_val(p[3]), h3 = hex_val(p[4]);
                if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
                    uint32_t cp = (uint32_t)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                    j = append_utf8(out, j, cap, cp);
                    p += 4;
                }
            } else {
                out[j++] = *p;
            }
            p++;
        } else {
            out[j++] = *p++;
        }
    }
    out[j] = '\0';
    return j > 0;
}

static void url_encode(const char *src, char *dst, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 4 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            dst[j++] = (char)c;
        } else {
            dst[j++] = '%';
            dst[j++] = hex[(c >> 4) & 0xF];
            dst[j++] = hex[c & 0xF];
        }
    }
    dst[j] = '\0';
}

/* ================== Online Word / Phrase Lookup (Free Youdao HTTP) ================== */
static void *lookup_thread(void *arg) {
    char *q = (char *)arg;
    char parsed[256] = "";
    char enc[192], url[320], resp[4096];

    url_encode(q, enc, sizeof(enc));
    snprintf(url, sizeof(url), "http://dict.youdao.com/suggest?num=2&doctype=json&q=%s", enc);
    int code = http_get(url, resp, sizeof(resp));
    if (code == 200) {
        json_get_string(resp, "explain", parsed, sizeof(parsed));
    }

    pthread_mutex_lock(&g_tlock);
    if (parsed[0]) {
        snprintf(g_result, sizeof(g_result), "%s", parsed);
        snprintf(g_status, sizeof(g_status), "查询成功，点「朗读」可听真人发音");
    } else if (code == 200) {
        snprintf(g_result, sizeof(g_result), "未找到匹配释义，可直接点「朗读」听发音");
        snprintf(g_status, sizeof(g_status), "无匹配词条: %s", q);
    } else {
        snprintf(g_result, sizeof(g_result), "请检查 2.4G Wi-Fi 网络连接后重试");
        snprintf(g_status, sizeof(g_status), "网络请求失败 (HTTP %d)", code);
    }
    g_querying = 0;
    g_dirty = 1;
    pthread_mutex_unlock(&g_tlock);

    free(q);
    return NULL;
}

static void start_lookup(void) {
    if (g_querying || !g_input[0]) return;
    g_querying = 1;
    pthread_mutex_lock(&g_tlock);
    g_result[0] = '\0';
    snprintf(g_status, sizeof(g_status), "正在查询 %s ...", g_input);
    pthread_mutex_unlock(&g_tlock);

    char *copy = strdup(g_input);
    if (!copy) { g_querying = 0; return; }
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, lookup_thread, copy) != 0) {
        free(copy);
        g_querying = 0;
    }
    pthread_attr_destroy(&attr);
}

static void speak_tts(const char *text, int is_zh, const char *cache_tag) {
    if (!text || !text[0]) return;
    char enc[384], url[512], cache[256];
    url_encode(text, enc, sizeof(enc));
    if (is_zh) {
        snprintf(url, sizeof(url), "http://dict.youdao.com/dictvoice?audio=%s&le=zh", enc);
    } else {
        snprintf(url, sizeof(url), "http://dict.youdao.com/dictvoice?audio=%s&type=2", enc);
    }
    if (cache_tag && cache_tag[0]) {
        snprintf(cache, sizeof(cache), "/mnt/udisk/tts_cache/tr_%s_%s.mp3",
                 cache_tag, is_zh ? "zh" : "en");
    } else {
        cache[0] = '\0';
    }
    sound_fx_play_mp3_url(url, cache);
}

static int phrase_index_in_cat(int cat, int nth) {
    int seen = 0;
    for (int i = 0; i < PHRASE_TOTAL; i++) {
        if (g_phrases[i].cat == cat) {
            if (seen == nth) return i;
            seen++;
        }
    }
    return 0;
}

void translate_init(void) {}
void translate_reload(void) {}
void translate_shutdown(void) {}

void translate_tick(AppState *st) {
    if (g_dirty) {
        g_dirty = 0;
        st->need_redraw = 1;
    }
}

void translate_handle_event(AppState *st, const TouchEvent *ev) {
    if (g_tab == 0) {
        if (ev->type == TOUCH_SWIPE_LEFT) {
            g_phrase_idx = (g_phrase_idx + 1) % PHRASE_PER_CAT;
            st->need_redraw = 1;
            return;
        }
        if (ev->type == TOUCH_SWIPE_RIGHT) {
            g_phrase_idx = (g_phrase_idx + PHRASE_PER_CAT - 1) % PHRASE_PER_CAT;
            st->need_redraw = 1;
            return;
        }
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) {
        return;
    }

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 10;
    int tw = (w - 40 - 12) / 2;
    Rect t0 = {20, y, tw, 46};
    Rect t1 = {20 + tw + 12, y, tw, 46};
    if (rect_contains(t0, ev->x, ev->y)) { g_tab = 0; st->need_redraw = 1; return; }
    if (rect_contains(t1, ev->x, ev->y)) { g_tab = 1; st->need_redraw = 1; return; }

    if (g_tab == 0) {
        int cy = y + 56;
        int cw = (w - 40 - 36) / 4;
        for (int i = 0; i < 4; i++) {
            Rect cb = {20 + i * (cw + 12), cy, cw, 46};
            if (rect_contains(cb, ev->x, ev->y)) {
                g_cat = i;
                g_phrase_idx = 0;
                st->need_redraw = 1;
                return;
            }
        }
        int pi = phrase_index_in_cat(g_cat, g_phrase_idx);
        PhraseItem item = g_phrases[pi];

        int by = h - 68;
        int bw = (w - 40 - 36) / 4;
        Rect btns[4];
        for (int i = 0; i < 4; i++) btns[i] = (Rect){20 + i * (bw + 12), by, bw, 54};

        if (rect_contains(btns[0], ev->x, ev->y)) {
            g_phrase_idx = (g_phrase_idx + PHRASE_PER_CAT - 1) % PHRASE_PER_CAT;
            st->need_redraw = 1;
        } else if (rect_contains(btns[1], ev->x, ev->y)) {
            speak_tts(item.en, 0, item.key);
            st->need_redraw = 1;
        } else if (rect_contains(btns[2], ev->x, ev->y)) {
            speak_tts(item.zh, 1, item.key);
            st->need_redraw = 1;
        } else if (rect_contains(btns[3], ev->x, ev->y)) {
            g_phrase_idx = (g_phrase_idx + 1) % PHRASE_PER_CAT;
            st->need_redraw = 1;
        }
    } else {
        int ry = y + 56;
        int qx = w - 280;
        Rect b_spk = {qx, ry, 130, 50};
        Rect b_go  = {qx + 142, ry, 118, 50};
        if (rect_contains(b_spk, ev->x, ev->y)) {
            speak_tts(g_input, 0, NULL);
            st->need_redraw = 1;
            return;
        }
        if (rect_contains(b_go, ev->x, ev->y)) {
            start_lookup();
            st->need_redraw = 1;
            return;
        }

        int chip_y = ry + 114;
        int chip_w = (w - 40 - 50) / 6;
        for (int i = 0; i < 6; i++) {
            Rect ch = {20 + i * (chip_w + 10), chip_y, chip_w, 40};
            if (rect_contains(ch, ev->x, ev->y)) {
                snprintf(g_input, sizeof(g_input), "%s", g_quick_words[i]);
                start_lookup();
                st->need_redraw = 1;
                return;
            }
        }

        int ky0 = chip_y + 48;
        int kh = 48;
        int gap = 6;
        for (int r = 0; r < 3; r++) {
            const char *row_s = g_kb_rows[r];
            int len = (int)strlen(row_s);
            int kw = 68;
            int total_w = len * kw + (len - 1) * gap;
            int ox = (r == 2) ? 20 : (w - total_w) / 2;
            int ky = ky0 + r * (kh + 6);
            for (int c = 0; c < len; c++) {
                Rect kr = {ox + c * (kw + gap), ky, kw, kh};
                if (rect_contains(kr, ev->x, ev->y)) {
                    size_t n = strlen(g_input);
                    if (n + 1 < sizeof(g_input)) {
                        char ch = row_s[c];
                        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
                        g_input[n] = ch;
                        g_input[n + 1] = '\0';
                    }
                    st->need_redraw = 1;
                    return;
                }
            }
            if (r == 2) {
                int rx = ox + len * (kw + gap);
                Rect b_spc = {rx, ky, 80, kh};
                Rect b_del = {rx + 86, ky, 80, kh};
                Rect b_clr = {rx + 172, ky, 70, kh};
                if (rect_contains(b_spc, ev->x, ev->y)) {
                    size_t n = strlen(g_input);
                    if (n > 0 && n + 1 < sizeof(g_input)) { g_input[n] = ' '; g_input[n + 1] = '\0'; }
                    st->need_redraw = 1;
                    return;
                }
                if (rect_contains(b_del, ev->x, ev->y)) {
                    size_t n = strlen(g_input);
                    if (n > 0) g_input[n - 1] = '\0';
                    st->need_redraw = 1;
                    return;
                }
                if (rect_contains(b_clr, ev->x, ev->y)) {
                    g_input[0] = '\0';
                    pthread_mutex_lock(&g_tlock);
                    g_result[0] = '\0';
                    pthread_mutex_unlock(&g_tlock);
                    st->need_redraw = 1;
                    return;
                }
            }
        }
    }
}

void translate_render(AppState *st) {
    if (g_dirty) g_dirty = 0;
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "双语翻译", 1);

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 10;
    const char *ttabs[2] = {"情景口语 (40句)", "英文在线查词"};
    ui_segmented((Rect){20, y, w - 40, 46}, ttabs, 2, g_tab, 17);

    if (g_tab == 0) {
        int cy = y + 56;
        int cw = (w - 40 - 36) / 4;
        for (int i = 0; i < 4; i++) {
            Rect cb = {20 + i * (cw + 12), cy, cw, 46};
            ui_btn(cb, g_cats[i], g_cat == i ? UI_BTN_PRIMARY : UI_BTN_QUIET, 0, 17);
        }

        int pi = phrase_index_in_cat(g_cat, g_phrase_idx);
        PhraseItem item = g_phrases[pi];

        int card_y = cy + 56;
        int tip_h = 26;
        int card_h = (h - 78 - tip_h - card_y) / 2 - 5;
        Rect zh_box = {20, card_y, w - 40, card_h};
        Rect en_box = {20, card_y + card_h + 10, w - 40, card_h};

        ui_card(zh_box, 0);
        char idx_s[32];
        snprintf(idx_s, sizeof(idx_s), "中文 %d/%d", g_phrase_idx + 1, PHRASE_PER_CAT);
        gfx_draw_text(zh_box.x + 18, zh_box.y + 8, idx_s, 13, UI->muted);
        Rect za = {zh_box.x + 18, zh_box.y + 28, zh_box.w - 36, zh_box.h - 32};
        gfx_set_clip(za.x, za.y, za.w, za.h);
        gfx_draw_text_page(za, item.zh, (int)strlen(item.zh), 0, 22, 4, UI->ink);
        gfx_reset_clip();

        ui_card(en_box, 0);
        gfx_draw_text(en_box.x + 18, en_box.y + 8, "ENGLISH", 12, UI->muted);
        Rect ea = {en_box.x + 18, en_box.y + 28, en_box.w - 36, en_box.h - 32};
        gfx_set_clip(ea.x, ea.y, ea.w, ea.h);
        gfx_draw_text_page(ea, item.en, (int)strlen(item.en), 0, 19, 4, UI->ink);
        gfx_reset_clip();

        /* 底部轻量提示：语音同声翻译直接喊小智 */
        Rect tip_r = {20, en_box.y + en_box.h + 4, w - 40, tip_h};
        gfx_set_clip(tip_r.x, tip_r.y, tip_r.w, tip_r.h);
        gfx_draw_text_centered(tip_r, "提示: 需要语音实时翻译，直接喊小智唤醒词提问即可", 13, UI->muted);
        gfx_reset_clip();

        int by = h - 68;
        int bw = (w - 40 - 36) / 4;
        const char *bl[4] = {"上一句", "朗读英文", "朗读中文", "下一句"};
        const int bk[4] = {UI_BTN_GHOST, UI_BTN_PRIMARY, UI_BTN_QUIET, UI_BTN_GHOST};
        for (int i = 0; i < 4; i++) {
            Rect r = {20 + i * (bw + 12), by, bw, 54};
            ui_btn(r, bl[i], bk[i], 0, 17);
        }
    } else {
        int ry = y + 56;
        Rect inp = {20, ry, w - 314, 50};
        ui_card(inp, 0);
        gfx_stroke_round_rect(inp.x, inp.y, inp.w, inp.h, UI_R_CARD, 2, UI->accent);
        gfx_set_clip(inp.x + 12, inp.y, inp.w - 24, inp.h);
        gfx_draw_text(inp.x + 16, inp.y + 13, g_input[0] ? g_input : "点下方键盘输入英文...", 21,
                      g_input[0] ? UI->ink : UI->muted);
        gfx_reset_clip();

        int qx = w - 280;
        Rect b_spk = {qx, ry, 130, 50};
        Rect b_go  = {qx + 142, ry, 118, 50};
        ui_btn(b_spk, "朗读", UI_BTN_GHOST, 0, 17);
        ui_btn(b_go, g_querying ? "查询中" : "翻译", UI_BTN_PRIMARY, 0, 17);

        char res_cp[256], st_cp[96];
        pthread_mutex_lock(&g_tlock);
        snprintf(res_cp, sizeof(res_cp), "%s", g_result);
        snprintf(st_cp, sizeof(st_cp), "%s", g_status);
        pthread_mutex_unlock(&g_tlock);

        Rect rcard = {20, ry + 56, w - 40, 54};
        const char *rtxt = res_cp[0] ? res_cp : st_cp;
        gfx_set_clip(rcard.x, rcard.y, rcard.w, rcard.h);
        gfx_draw_text_page((Rect){rcard.x + 4, rcard.y + 4, rcard.w - 8, rcard.h - 4},
                           rtxt, (int)strlen(rtxt), 0, 17, 3,
                           res_cp[0] ? UI->ink : UI->muted);
        gfx_reset_clip();

        int chip_y = ry + 114;
        int chip_w = (w - 40 - 50) / 6;
        for (int i = 0; i < 6; i++) {
            Rect ch = {20 + i * (chip_w + 10), chip_y, chip_w, 40};
            ui_btn(ch, g_quick_words[i], UI_BTN_GHOST, 0, 15);
        }

        int ky0 = chip_y + 48;
        int kh = 48;
        int gap = 6;
        for (int r = 0; r < 3; r++) {
            const char *row_s = g_kb_rows[r];
            int len = (int)strlen(row_s);
            int kw = 68;
            int total_w = len * kw + (len - 1) * gap;
            int ox = (r == 2) ? 20 : (w - total_w) / 2;
            int ky = ky0 + r * (kh + 6);
            for (int c = 0; c < len; c++) {
                Rect kr = {ox + c * (kw + gap), ky, kw, kh};
                char ch_s[2] = {row_s[c], '\0'};
                ui_btn(kr, ch_s, UI_BTN_QUIET, 0, 20);
            }
            if (r == 2) {
                int rx = ox + len * (kw + gap);
                Rect b_spc = {rx, ky, 80, kh};
                Rect b_del = {rx + 86, ky, 80, kh};
                Rect b_clr = {rx + 172, ky, 70, kh};
                ui_btn(b_spc, "空格", UI_BTN_GHOST, 0, 16);
                ui_btn(b_del, "退格", UI_BTN_GHOST, 0, 16);
                ui_btn(b_clr, "清空", UI_BTN_DANGER, 0, 16);
            }
        }
    }
}
