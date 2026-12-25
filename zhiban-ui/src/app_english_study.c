#include "apps.h"
#include "sound_fx.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EN_DATA_PATH "/mnt/udisk/k12_english.txt"
#define EN_PROG_PATH "/mnt/udisk/k12_en_progress.txt"
#define MAX_EN_WORDS 1200

typedef struct {
    int stage;             /* 1=小学 2=初中 3=高中 */
    int unit;              /* 1..6 */
    char unit_name[36];
    char word[44];
    char phonetic[44];
    char meaning[96];
    char collocation[96];
    char example_en[152];
    char example_cn[144];
    char tip[112];
} EnWord;

static EnWord *g_words = NULL;
static int g_word_cnt = 0;
static int g_en_cap = 0;
static int g_en_loaded = 0;
static uint8_t *g_stars = NULL;  /* 0..3 熟练度星级 */
static uint8_t *g_wrong = NULL;  /* 错题计数 */

static int g_stage = 1;          /* 1=小学 2=初中 3=高中 */
static int g_unit_flt = 0;       /* 0=全部单元, 1..6=指定单元 */
static int g_mode = 0;           /* 0=精学 1=四选一 2=例句填空 3=听音辨词 */
static int g_card_view = 0;      /* 精学卡子视图: 0=主卡 1=详细拓展 2=遮罩背诵 */
static int g_quiz_rev = 0;       /* 四选一方向: 0=英选汉 1=汉选英 */
static int g_wrong_only = 0;
static int g_list_open = 0;
static int g_list_page = 0;
static int g_hint = 0;

static int g_view[MAX_EN_WORDS];
static int g_view_cnt = 0;
static int g_pos = 0;

static int g_opts[4] = {0, 0, 0, 0};
static int g_opt_ok = 0;
static int g_opt_pick = -1;
static int g_streak = 0, g_right = 0, g_total = 0;
static char g_cloze_line[220] = "";
static char g_studio_url[160] = "";
static int g_en_spoke = 0;

static const EnWord g_fallback_en[6] = {
    {1, 1, "校园与学习", "school", "/sku:l/", "n. 学校；上学", "go to school; primary school", "We walk to school together every morning.", "我们每天早晨一起步行去上学。", "sch+ool，像两扇圆窗的教室"},
    {1, 2, "家庭与生活", "morning", "/'mo:ning/", "n. 早晨；上午", "good morning; early morning", "Fresh air makes the morning feel great.", "清新的空气让早晨格外舒爽。", "早中晚 morning / afternoon / evening"},
    {2, 1, "中考核心动词", "achieve", "/e'tshi:v/", "v. 实现；达到", "achieve a goal; achieve success", "You can achieve your goal step by step.", "你可以一步步实现自己的目标。", "名词 achievement(成就)"},
    {2, 2, "学习与方法", "strategy", "/'straetedji/", "n. 策略；战略", "learning strategy; smart strategy", "A clear review strategy saves half the time.", "清晰的复习策略能省下一半时间。", "形容词 strategic(战略性的)"},
    {3, 1, "思辨与逻辑", "coherent", "/keu'hierent/", "adj. 连贯的；条理清楚的", "coherent essay; coherent argument", "Build a coherent essay with clear topic sentences.", "用清晰的主题句写出条理连贯的文章。", "co(共同)+her(粘连)+ent"},
    {3, 4, "心理与品格", "resilient", "/ri'zilient/", "adj. 有韧性的；能迅速恢复的", "resilient spirit; mentally resilient", "Resilient students treat setbacks as stepping stones.", "有韧性的学生把挫折当作成长垫脚石。", "re(回)+sil(跳)+ient -> 迅速弹回"}
};

static unsigned int en_hash(const char *s) {
    unsigned int h = 2166136261u;
    for (; s && *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
    return h;
}

static void en_load_studio(void) {
    g_studio_url[0] = '\0';
    FILE *f = fopen("/mnt/udisk/studio.conf", "r");
    if (!f) return;
    char line[192];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "STUDIO_URL=", 11) != 0) continue;
        char *v = line + 11, *nl = strpbrk(v, "\r\n \t");
        if (nl) *nl = '\0';
        if (strncmp(v, "http://", 7) == 0) {
            size_t l = strlen(v);
            while (l > 0 && v[l - 1] == '/') v[--l] = '\0';
            snprintf(g_studio_url, sizeof(g_studio_url), "%s", v);
        }
    }
    fclose(f);
}

static void en_speak(const char *text, int slow) {
    if (!text || !text[0]) return;
    sound_fx_stop();
    static const char hex[] = "0123456789ABCDEF";
    char enc[384], url[512], cache[160];
    size_t j = 0;
    const char *p = text;
    const char *end = text + strlen(text);
    while (p < end) {
        const char *cur = p;
        utf8_next(&p, end);
        size_t clen = (size_t)(p - cur);
        size_t need = 0;
        for (size_t k = 0; k < clen; k++) {
            unsigned char c = (unsigned char)cur[k];
            need += (isalnum(c) || c == '-' || c == '_' || c == '.') ? 1 : 3;
        }
        if (j + need >= sizeof(enc)) break;
        for (size_t k = 0; k < clen; k++) {
            unsigned char c = (unsigned char)cur[k];
            if (isalnum(c) || c == '-' || c == '_' || c == '.') enc[j++] = (char)c;
            else { enc[j++] = '%'; enc[j++] = hex[(c >> 4) & 0xF]; enc[j++] = hex[c & 0xF]; }
        }
    }
    enc[j] = '\0';
    unsigned int h = en_hash(text);
    char fb_url[512] = "";
    snprintf(fb_url, sizeof(fb_url), "http://dict.youdao.com/dictvoice?audio=%s&type=%d", enc, slow ? 1 : 2);
    if (g_studio_url[0]) {
        snprintf(url, sizeof(url), "%s/api/tts?text=%s&lang=en&rate=%s",
                 g_studio_url, enc, slow ? "slow" : "normal");
        snprintf(cache, sizeof(cache), "/mnt/udisk/tts_cache/en_%c_%08x.mp3", slow ? 's' : 'n', h);
        g_en_spoke = 1;
        sound_fx_play_mp3_url_fb(url, fb_url, cache);
    } else {
        snprintf(cache, sizeof(cache), "/mnt/udisk/tts_cache/eny_%d_%08x.mp3", slow ? 1 : 2, h);
        g_en_spoke = 1;
        sound_fx_play_mp3_url(fb_url, cache);
    }
}

static int en_split(char *line, char *f[], int maxf) {
    int n = 0; char *p = line;
    while (n < maxf) {
        f[n++] = p;
        char *b = strchr(p, '|');
        if (!b) break;
        *b = '\0'; p = b + 1;
    }
    return n;
}

static void en_save_prog(void) {
    if (!g_words || !g_stars || !g_wrong) return;
    FILE *f = fopen(EN_PROG_PATH ".tmp", "w");
    if (!f) return;
    for (int i = 0; i < g_word_cnt; i++) {
        if (g_stars[i] || g_wrong[i])
            fprintf(f, "%d|%s|%d|%d\n", g_words[i].stage, g_words[i].word, g_stars[i], g_wrong[i]);
    }
    fclose(f);
    rename(EN_PROG_PATH ".tmp", EN_PROG_PATH);
}

static void en_load_prog(void) {
    if (!g_words || !g_stars || !g_wrong || g_en_cap <= 0) return;
    memset(g_stars, 0, (size_t)g_en_cap);
    memset(g_wrong, 0, (size_t)g_en_cap);
    FILE *f = fopen(EN_PROG_PATH, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n"); if (nl) *nl = '\0';
        char *fld[4];
        if (en_split(line, fld, 4) < 4) continue;
        int stg = atoi(fld[0]), st = atoi(fld[2]), wr = atoi(fld[3]);
        for (int i = 0; i < g_word_cnt; i++) {
            if (g_words[i].stage == stg && strcmp(g_words[i].word, fld[1]) == 0) {
                g_stars[i] = (uint8_t)(st > 3 ? 3 : st);
                g_wrong[i] = (uint8_t)(wr > 9 ? 9 : wr);
                break;
            }
        }
    }
    fclose(f);
}

static void en_build_quiz(void);

static void en_free_storage(void) {
    free(g_words); g_words = NULL;
    free(g_stars); g_stars = NULL;
    free(g_wrong); g_wrong = NULL;
    g_word_cnt = 0;
    g_en_cap = 0;
    g_view_cnt = 0;
    g_en_loaded = 0;
}

static FILE *en_open_data_file(void) {
    FILE *fp = fopen(EN_DATA_PATH, "r");
#ifdef ZB_PREVIEW
    if (!fp) fp = fopen("../zhiban-studio/data/k12_english_default.txt", "r");
#endif
    return fp;
}

static void en_load_words(void) {
    /* 统计文件实际词条数，按需分配内存（56MB RAM 下避免开机固定预占 858KB） */
    int need = 0;
    FILE *fp = en_open_data_file();
    if (fp) {
        char line[768];
        while (fgets(line, sizeof(line), fp) && need < MAX_EN_WORDS) {
            if (!line[0] || line[0] == '#' || line[0] == '\r' || line[0] == '\n') continue;
            if (strchr(line, '|')) need++;
        }
        fclose(fp);
    }
    if (need < 6) need = 6;
    if (need > MAX_EN_WORDS) need = MAX_EN_WORDS;

    if (!g_words || !g_stars || !g_wrong || g_en_cap < need) {
        en_free_storage();
        g_words = (EnWord *)calloc((size_t)need, sizeof(EnWord));
        g_stars = (uint8_t *)calloc((size_t)need, 1);
        g_wrong = (uint8_t *)calloc((size_t)need, 1);
        if (!g_words || !g_stars || !g_wrong) {
            en_free_storage();
            return;
        }
        g_en_cap = need;
    }

    g_word_cnt = 0;
    fp = en_open_data_file();
    if (fp) {
        char line[768];
        while (fgets(line, sizeof(line), fp) && g_word_cnt < g_en_cap) {
            char *nl = strpbrk(line, "\r\n"); if (nl) *nl = '\0';
            if (!line[0] || line[0] == '#') continue;
            char *f[10];
            int n = en_split(line, f, 10);
            if (n < 5) continue;
            EnWord *w = &g_words[g_word_cnt++];
            memset(w, 0, sizeof(*w));
            w->stage = atoi(f[0]); if (w->stage < 1 || w->stage > 3) w->stage = 1;
            w->unit  = atoi(f[1]); if (w->unit < 1 || w->unit > 6) w->unit = 1;
            if (n >= 10) {
                snprintf(w->unit_name, sizeof(w->unit_name), "%s", f[2]);
                snprintf(w->word, sizeof(w->word), "%s", f[3]);
                snprintf(w->phonetic, sizeof(w->phonetic), "%s", f[4]);
                snprintf(w->meaning, sizeof(w->meaning), "%s", f[5]);
                snprintf(w->collocation, sizeof(w->collocation), "%s", f[6]);
                snprintf(w->example_en, sizeof(w->example_en), "%s", f[7]);
                snprintf(w->example_cn, sizeof(w->example_cn), "%s", f[8]);
                snprintf(w->tip, sizeof(w->tip), "%s", f[9]);
            } else {
                snprintf(w->unit_name, sizeof(w->unit_name), "第%d单元", w->unit);
                snprintf(w->word, sizeof(w->word), "%s", f[2]);
                snprintf(w->phonetic, sizeof(w->phonetic), "%s", f[3]);
                snprintf(w->meaning, sizeof(w->meaning), "%s", f[4]);
                if (n >= 6) snprintf(w->example_en, sizeof(w->example_en), "%s", f[5]);
                if (n >= 7) snprintf(w->tip, sizeof(w->tip), "%s", f[6]);
            }
        }
        fclose(fp);
    }
    if (g_word_cnt == 0) {
        for (int i = 0; i < 6 && i < g_en_cap; i++) g_words[g_word_cnt++] = g_fallback_en[i];
    }
    g_en_loaded = 1;
    en_load_prog();
}

static void en_rebuild_view(void);

static void en_ensure_loaded(void) {
    if (g_en_loaded && g_words && g_stars && g_wrong) return;
    en_load_studio();
    en_load_words();
    en_rebuild_view();
}

static void en_rebuild_view(void) {
    g_view_cnt = 0;
    if (!g_words || !g_stars || !g_wrong) return;
    for (int u = 1; u <= 6; u++) {
        if (g_unit_flt > 0 && u != g_unit_flt) continue;
        for (int i = 0; i < g_word_cnt; i++) {
            if (g_words[i].stage != g_stage || g_words[i].unit != u) continue;
            if (g_wrong_only && g_wrong[i] == 0) continue;
            g_view[g_view_cnt++] = i;
        }
    }
    if (g_pos >= g_view_cnt) g_pos = 0;
    if (g_pos < 0) g_pos = 0;
    g_list_page = g_pos / 6;
    en_build_quiz();
}

static void en_replace_ci(const char *src, const char *needle, const char *rep, char *out, size_t cap) {
    size_t nlen = strlen(needle);
    if (!nlen) { snprintf(out, cap, "%s", src); return; }
    /* 按完整单词边界匹配，并吞并常见屈折词尾（s/es/ed/ing 等）避免露出 ______s / ______ed */
    for (const char *p = src; *p; p++) {
        if (p > src && isalpha((unsigned char)p[-1])) continue;
        if (strncasecmp(p, needle, nlen) == 0) {
            const char *after = p + nlen;
            while (isalpha((unsigned char)*after)) after++;
            /* 词尾超出原词不超过 4 字母（如 -ing/-ed/-es/-ies/-er/-est/-ly）视为同一单词变形 */
            if ((size_t)(after - (p + nlen)) <= 4) {
                snprintf(out, cap, "%.*s%s%s", (int)(p - src), src, rep, after);
                return;
            }
        }
    }
    /* 回退：检查去掉末尾 e/y 后的词干（如 achieve->achieving, study->studied） */
    if (nlen >= 4 && (needle[nlen - 1] == 'e' || needle[nlen - 1] == 'y')) {
        size_t stem = nlen - 1;
        for (const char *p = src; *p; p++) {
            if (p > src && isalpha((unsigned char)p[-1])) continue;
            if (strncasecmp(p, needle, stem) == 0) {
                const char *after = p + stem;
                while (isalpha((unsigned char)*after)) after++;
                if ((size_t)(after - (p + stem)) <= 5) {
                    snprintf(out, cap, "%.*s%s%s", (int)(p - src), src, rep, after);
                    return;
                }
            }
        }
    }
    snprintf(out, cap, "%s", src);
}

static void en_build_quiz(void) {
    g_opt_pick = -1;
    g_hint = 0;
    if (g_view_cnt <= 0 || !g_words) return;
    int cur = g_view[g_pos];
    g_opt_ok = rand() % 4;
    int chosen[4] = {-1, -1, -1, -1};
    chosen[g_opt_ok] = cur;
    for (int s = 0; s < 4; s++) {
        if (s == g_opt_ok) continue;
        int cand = -1;
        for (int t = 0; t < 64; t++) {
            int r = rand() % g_word_cnt;
            int dup = 0;
            for (int k = 0; k < 4; k++) if (chosen[k] == r) dup = 1;
            if (dup) continue;
            if (t < 40 && g_words[r].stage != g_stage) continue;
            cand = r; break;
        }
        chosen[s] = (cand >= 0) ? cand : ((cur + s + 1) % g_word_cnt);
    }
    for (int i = 0; i < 4; i++) g_opts[i] = chosen[i];

    const EnWord *w = &g_words[cur];
    char masked[168], hint[64];
    en_replace_ci(w->example_en, w->word, "______", masked, sizeof(masked));
    size_t wl = strlen(w->word), j = 0;
    for (size_t i = 0; i < wl && j + 2 < sizeof(hint); i++) {
        hint[j++] = (i == 0 || i == wl - 1) ? w->word[i] : '_';
        if (i + 1 < wl) hint[j++] = ' ';
    }
    hint[j] = '\0';
    if (strcmp(masked, w->example_en) != 0)
        snprintf(g_cloze_line, sizeof(g_cloze_line), "%s  [%s]", masked, hint);
    else
        snprintf(g_cloze_line, sizeof(g_cloze_line), "根据释义补全单词：[%s]  %s", hint, w->phonetic);
}

typedef struct {
    Rect seg_stage;
    Rect btn_unit;
    Rect btn_list;
    Rect btn_wrong;
    Rect seg_mode;
    Rect card;
    Rect btn_detail;
    Rect list_cells[6];
    Rect opts[4];
    Rect btn_listen;
    Rect btn_hint;
    Rect bot5[5];
    Rect bot4[4];
} EnLayout;

static void get_en_layout(EnLayout *L) {
    int w = gfx_width(), h = gfx_height();
    int y1 = TOPBAR_H + 6;
    L->seg_stage = (Rect){18, y1, 246, 40};
    L->btn_unit  = (Rect){274, y1, 254, 40};
    L->btn_list  = (Rect){538, y1, 114, 40};
    L->btn_wrong = (Rect){660, y1, w - 678, 40};

    int y2 = y1 + 46;
    L->seg_mode = (Rect){18, y2, w - 36, 38};
    int cy = y2 + 44;
    L->card = (Rect){18, cy, w - 36, h - cy - 64};
    L->btn_detail = (Rect){L->card.x + L->card.w - 134, L->card.y + 8, 120, 34};

    int cw = (L->card.w - 42) / 2, ch = (L->card.h - 44) / 3;
    for (int i = 0; i < 6; i++) {
        L->list_cells[i] = (Rect){L->card.x + 14 + (i % 2) * (cw + 14),
                                  L->card.y + 12 + (i / 2) * (ch + 10), cw, ch};
    }

    int ow = (L->card.w - 44) / 2, oh = 54, oy = L->card.y + L->card.h - 122;
    L->opts[0] = (Rect){L->card.x + 16, oy, ow, oh};
    L->opts[1] = (Rect){L->card.x + 28 + ow, oy, ow, oh};
    L->opts[2] = (Rect){L->card.x + 16, oy + oh + 8, ow, oh};
    L->opts[3] = (Rect){L->card.x + 28 + ow, oy + oh + 8, ow, oh};
    L->btn_listen = (Rect){L->card.x + 16, L->card.y + 38, 248, 48};
    L->btn_hint   = (Rect){L->card.x + 276, L->card.y + 38, 140, 48};

    int by = h - 56;
    int bw5 = (w - 36 - 40) / 5;
    for (int i = 0; i < 5; i++) L->bot5[i] = (Rect){18 + i * (bw5 + 10), by, bw5, 46};
    int bw4 = (w - 36 - 36) / 4;
    for (int i = 0; i < 4; i++) L->bot4[i] = (Rect){18 + i * (bw4 + 12), by, bw4, 46};
}

static void en_step(int dir) {
    if (g_view_cnt <= 0) return;
    g_pos = (g_pos + dir + g_view_cnt) % g_view_cnt;
    g_list_page = g_pos / 6;
    en_build_quiz();
    if (g_mode == 3) en_speak(g_words[g_view[g_pos]].word, 0);
}

void english_study_init(void) {
    /* 首次进入时按需分配，开机不预占 858KB RAM */
    en_load_studio();
}
void english_study_reload(void) {
    en_load_studio();
    en_load_words();
    en_rebuild_view();
}
void english_study_stop_audio(void) { if (g_en_spoke) { g_en_spoke = 0; sound_fx_stop(); } }
void english_study_tick(AppState *st) { (void)st; }
void english_study_shutdown(void) {
    english_study_stop_audio();
    en_save_prog();
    en_free_storage();
}

static int en_seg_hit(Rect r, int n, int x, int y) {
    if (!rect_contains(r, x, y) || n <= 0) return -1;
    int i = (x - r.x) * n / r.w;
    return (i < 0) ? 0 : (i >= n ? n - 1 : i);
}

void english_study_handle_event(AppState *st, const TouchEvent *ev) {
    en_ensure_loaded();
    if (ev->type == TOUCH_SWIPE_LEFT) {
        if (g_list_open) { int mp = (g_view_cnt + 5) / 6; if (mp > 0) g_list_page = (g_list_page + 1) % mp; }
        else en_step(1);
        st->need_redraw = 1; return;
    }
    if (ev->type == TOUCH_SWIPE_RIGHT) {
        if (g_list_open) { int mp = (g_view_cnt + 5) / 6; if (mp > 0) g_list_page = (g_list_page + mp - 1) % mp; }
        else en_step(-1);
        st->need_redraw = 1; return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) {
        if (st->screen != SCREEN_ENGLISH_STUDY) english_study_stop_audio();
        return;
    }
    if (!g_words || !g_stars || !g_wrong) return;

    EnLayout L; get_en_layout(&L);

    int h = en_seg_hit(L.seg_stage, 3, ev->x, ev->y);
    if (h >= 0) {
        if (g_stage != h + 1) { g_stage = h + 1; g_unit_flt = 0; g_pos = 0; g_wrong_only = 0; en_rebuild_view(); }
        st->need_redraw = 1; return;
    }
    if (rect_contains(L.btn_unit, ev->x, ev->y)) {
        g_unit_flt = (g_unit_flt + 1) % 7;
        g_pos = 0; en_rebuild_view(); st->need_redraw = 1; return;
    }
    if (rect_contains(L.btn_list, ev->x, ev->y)) {
        g_list_open = !g_list_open; g_list_page = g_pos / 6; st->need_redraw = 1; return;
    }
    if (rect_contains(L.btn_wrong, ev->x, ev->y)) {
        g_wrong_only = !g_wrong_only; g_pos = 0; en_rebuild_view(); st->need_redraw = 1; return;
    }
    h = en_seg_hit(L.seg_mode, 4, ev->x, ev->y);
    if (h >= 0) {
        g_mode = h; g_list_open = 0; en_build_quiz();
        if (g_mode == 3 && g_view_cnt > 0) en_speak(g_words[g_view[g_pos]].word, 0);
        st->need_redraw = 1; return;
    }

    if (g_view_cnt <= 0) return;

    if (g_list_open) {
        int mp = (g_view_cnt + 5) / 6;
        for (int i = 0; i < 6; i++) {
            int idx = g_list_page * 6 + i;
            if (idx < g_view_cnt && rect_contains(L.list_cells[i], ev->x, ev->y)) {
                g_pos = idx; g_list_open = 0; g_card_view = 0; en_build_quiz();
                st->need_redraw = 1; return;
            }
        }
        if (rect_contains(L.bot4[0], ev->x, ev->y) && mp > 0) g_list_page = (g_list_page + mp - 1) % mp;
        else if (rect_contains(L.bot4[2], ev->x, ev->y) && mp > 0) g_list_page = (g_list_page + 1) % mp;
        else if (rect_contains(L.bot4[3], ev->x, ev->y) || rect_contains(L.bot4[1], ev->x, ev->y)) g_list_open = 0;
        st->need_redraw = 1; return;
    }

    int cur = g_view[g_pos];
    if (g_mode == 0) {
        if (rect_contains(L.btn_detail, ev->x, ev->y) || rect_contains(L.bot5[3], ev->x, ev->y)) {
            g_card_view = (g_card_view + 1) % 3;
        } else if (rect_contains(L.bot5[0], ev->x, ev->y)) { en_step(-1); }
        else if (rect_contains(L.bot5[1], ev->x, ev->y)) { en_speak(g_words[cur].word, 0); }
        else if (rect_contains(L.bot5[2], ev->x, ev->y)) { en_speak(g_words[cur].example_en, 1); }
        else if (rect_contains(L.bot5[4], ev->x, ev->y)) { en_step(1); }
        else if (rect_contains(L.card, ev->x, ev->y)) { g_card_view = (g_card_view + 1) % 3; }
        st->need_redraw = 1; return;
    }

    if (g_mode == 3 && rect_contains(L.btn_listen, ev->x, ev->y)) { en_speak(g_words[cur].word, 0); st->need_redraw = 1; return; }
    if (g_mode == 3 && rect_contains(L.btn_hint, ev->x, ev->y)) { g_hint = !g_hint; st->need_redraw = 1; return; }
    for (int i = 0; i < 4; i++) {
        if (rect_contains(L.opts[i], ev->x, ev->y)) {
            if (g_opt_pick < 0) {
                g_opt_pick = i; g_total++;
                if (i == g_opt_ok) {
                    g_right++; g_streak++;
                    if (g_stars[cur] < 3) g_stars[cur]++;
                    if (g_wrong[cur] > 0) g_wrong[cur]--;
                    study_log_add(3);
                    sound_fx_play(SFX_DING);
                } else {
                    g_streak = 0;
                    if (g_wrong[cur] < 9) g_wrong[cur]++;
                }
                en_save_prog();
            } else { en_step(1); }
            st->need_redraw = 1; return;
        }
    }
    if (rect_contains(L.bot4[0], ev->x, ev->y)) en_speak(g_words[cur].word, 0);
    else if (rect_contains(L.bot4[1], ev->x, ev->y)) {
        if (g_mode == 1) { g_quiz_rev = !g_quiz_rev; en_build_quiz(); }
        else en_speak(g_words[cur].example_en, 1);
    } else if (rect_contains(L.bot4[2], ev->x, ev->y)) {
        g_stars[cur] = (g_stars[cur] >= 3) ? 0 : 3;
        if (g_stars[cur] == 3) g_wrong[cur] = 0;
        en_save_prog(); sound_fx_play(SFX_DING);
    } else if (rect_contains(L.bot4[3], ev->x, ev->y)) en_step(1);
    st->need_redraw = 1;
}

static void en_utf8_trunc(char *dst, size_t cap, const char *src, int max_chars) {
    const char *p = src, *end = src + strlen(src);
    int n = 0;
    while (p < end && n < max_chars) {
        const char *prev = p;
        utf8_next(&p, end);
        if ((size_t)(p - src) + 4 >= cap) { p = prev; break; }
        n++;
    }
    size_t b = (size_t)(p - src);
    memcpy(dst, src, b);
    if (p < end && b + 3 < cap) memcpy(dst + b, "..", 3);
    else dst[b] = '\0';
}

static void render_en_list(const EnLayout *L) {
    for (int i = 0; i < 6; i++) {
        int idx = g_list_page * 6 + i;
        if (idx >= g_view_cnt) break;
        int wi = g_view[idx];
        const EnWord *w = &g_words[wi];
        Rect r = L->list_cells[i];
        int active = (idx == g_pos);
        gfx_fill_round_rect(r.x, r.y, r.w, r.h, 12, active ? UI->accent_soft : UI->surface_alt);
        gfx_stroke_round_rect(r.x, r.y, r.w, r.h, 12, 1, active ? UI->accent : UI->hairline);

        char top[64], sub[64];
        snprintf(top, sizeof(top), "%d. %s", idx + 1, w->word);
        gfx_set_clip(r.x + 10, r.y + 4, r.w - 88, 28);
        gfx_draw_text_bold(r.x + 12, r.y + 8, top, 15, UI->ink);
        gfx_reset_clip();

        const char *st_s = (g_stars[wi] >= 3) ? "熟3/3" : (g_stars[wi] == 2 ? "熟2/3" : (g_stars[wi] == 1 ? "熟1/3" : "未学"));
        int stw = gfx_measure_text(st_s, 12);
        gfx_draw_text(r.x + r.w - stw - 10, r.y + 8, st_s, 12, g_stars[wi] >= 3 ? UI->ok : UI->muted);
        en_utf8_trunc(sub, sizeof(sub), w->meaning, 15);
        gfx_set_clip(r.x + 10, r.y + 32, r.w - 20, r.h - 34);
        gfx_draw_text(r.x + 12, r.y + 36, sub, 12, UI->ink_soft);
        gfx_reset_clip();
    }
}

static void render_en_learn(const EnLayout *L, int cur) {
    const EnWord *w = &g_words[cur];
    Rect c = L->card;
    const char *st_s = (g_stars[cur] >= 3) ? "熟3/3" : (g_stars[cur] == 2 ? "熟2/3" : (g_stars[cur] == 1 ? "熟1/3" : "未学"));
    char meta[112];
    snprintf(meta, sizeof(meta), "U%d·%s · %d/%d · %s%s",
             w->unit, w->unit_name, g_pos + 1, g_view_cnt, st_s,
             g_wrong[cur] ? " · 错题" : "");
    gfx_set_clip(c.x + 12, c.y + 6, c.w - 154, 28);
    gfx_draw_text(c.x + 16, c.y + 10, meta, 12, g_wrong[cur] ? UI->danger : UI->muted);
    gfx_reset_clip();

    static const char *v_lbls[3] = {"看详情 >", "遮罩背诵", "回主卡"};
    ui_btn(L->btn_detail, v_lbls[g_card_view], UI_BTN_QUIET, 0, 12);

    if (g_card_view == 0) {
        gfx_set_clip(c.x + 14, c.y + 30, c.w - 28, 44);
        gfx_draw_text_bold(c.x + 18, c.y + 34, w->word, 32, UI->ink);
        int ww = gfx_measure_text(w->word, 32);
        gfx_draw_text(c.x + 28 + ww, c.y + 42, w->phonetic, 14, UI->accent);
        gfx_reset_clip();
        ui_hairline(c.x + 16, c.y + 76, c.w - 32);
        gfx_set_clip(c.x + 14, c.y + 80, c.w - 28, 56);
        gfx_draw_text_bold(c.x + 18, c.y + 84, w->meaning, 16, UI->ink);
        if (w->collocation[0]) {
            char col[128];
            snprintf(col, sizeof(col), "搭配: %s", w->collocation);
            gfx_draw_text(c.x + 18, c.y + 114, col, 12, UI->accent);
        }
        gfx_reset_clip();
        Rect eb = {c.x + 18, c.y + 142, c.w - 36, 48};
        gfx_draw_text_page(eb, w->example_en, (int)strlen(w->example_en), 0, 13, 4, UI->ink);
        if (w->example_cn[0]) {
            gfx_set_clip(c.x + 14, c.y + c.h - 34, c.w - 28, 28);
            gfx_draw_text(c.x + 18, c.y + c.h - 32, w->example_cn, 12, UI->muted);
            gfx_reset_clip();
        }
    } else if (g_card_view == 1) {
        /* 拓展详卡：完整搭配、双语例句与词根巧记 */
        char hdr[96];
        snprintf(hdr, sizeof(hdr), "%s  %s  (%s)", w->word, w->phonetic, w->meaning);
        gfx_draw_text_bold(c.x + 18, c.y + 42, hdr, 14, UI->ink);
        ui_hairline(c.x + 16, c.y + 70, c.w - 32);

        char blk[512];
        snprintf(blk, sizeof(blk),
                 "【常用搭配】%s\n"
                 "【地道例句】%s\n"
                 "【例句译文】%s\n"
                 "【词根巧记】%s",
                 w->collocation[0] ? w->collocation : "暂无",
                 w->example_en[0] ? w->example_en : "暂无",
                 w->example_cn[0] ? w->example_cn : "暂无",
                 w->tip[0] ? w->tip : "结合例句反复朗读加深记忆");
        Rect db = {c.x + 18, c.y + 78, c.w - 36, c.h - 86};
        gfx_draw_text_page(db, blk, (int)strlen(blk), 0, 13, 5, UI->ink_soft);
    } else {
        /* 遮罩背诵模式 */
        gfx_draw_text_centered((Rect){c.x + 20, c.y + 52, c.w - 40, 48}, w->word, 38, UI->ink);
        gfx_draw_text_centered((Rect){c.x + 20, c.y + 104, c.w - 40, 30}, w->phonetic, 17, UI->accent);
        gfx_draw_text_centered((Rect){c.x + 20, c.y + 150, c.w - 40, 36},
                               "[ 遮罩背诵中 · 先默想中文释义，再点卡片核对 ]", 14, UI->muted);
    }
}

static void render_en_quiz(const EnLayout *L, int cur) {
    const EnWord *w = &g_words[cur];
    Rect c = L->card;
    char hdr[96];
    snprintf(hdr, sizeof(hdr), "第 %d/%d 题 · 连对 %d · 正确 %d/%d",
             g_pos + 1, g_view_cnt, g_streak, g_right, g_total);
    gfx_draw_text(c.x + 16, c.y + 8, hdr, 12, UI->muted);

    if (g_mode == 1) {
        if (!g_quiz_rev) {
            gfx_draw_text_bold(c.x + 18, c.y + 34, w->word, 30, UI->ink);
            int ww = gfx_measure_text(w->word, 30);
            gfx_draw_text(c.x + 28 + ww, c.y + 42, w->phonetic, 14, UI->accent);
            gfx_draw_text(c.x + 18, c.y + 72, "英选汉 · 请选择正确释义：", 12, UI->muted);
        } else {
            gfx_draw_text_bold(c.x + 18, c.y + 38, w->meaning, 18, UI->ink);
            gfx_draw_text(c.x + 18, c.y + 72, "汉选英 · 请选出对应英文单词：", 12, UI->muted);
        }
    } else if (g_mode == 2) {
        gfx_draw_text_bold(c.x + 18, c.y + 30, w->meaning, 15, UI->accent);
        Rect cb = {c.x + 18, c.y + 56, c.w - 36, 48};
        gfx_draw_text_page(cb, g_cloze_line, (int)strlen(g_cloze_line), 0, 13, 3, UI->ink);
    } else {
        ui_btn(L->btn_listen, "点击播放发音 (重听)", UI_BTN_PRIMARY, 0, 14);
        ui_btn(L->btn_hint, g_hint ? "隐藏提示" : "音标提示", UI_BTN_GHOST, 0, 13);
        if (g_hint || g_opt_pick >= 0) {
            char ht[160];
            snprintf(ht, sizeof(ht), "%s  %s", w->phonetic, w->meaning);
            Rect hb = {L->btn_hint.x + L->btn_hint.w + 12, c.y + 34, c.x + c.w - (L->btn_hint.x + L->btn_hint.w + 20), 62};
            gfx_draw_text_page(hb, ht, (int)strlen(ht), 0, 12, 3, UI->ink_soft);
        }
    }

    for (int i = 0; i < 4; i++) {
        int kind = UI_BTN_QUIET;
        if (g_opt_pick >= 0) {
            if (i == g_opt_ok) kind = UI_BTN_PRIMARY;
            else if (i == g_opt_pick) kind = UI_BTN_DANGER;
        }
        char lbl[84], sh[64];
        const char *src = (g_mode == 1 && !g_quiz_rev) ? g_words[g_opts[i]].meaning : g_words[g_opts[i]].word;
        en_utf8_trunc(sh, sizeof(sh), src, 14);
        snprintf(lbl, sizeof(lbl), "%c. %s", 'A' + i, sh);
        ui_btn(L->opts[i], lbl, kind, 0, 13);
    }
}

void english_study_render(AppState *st) {
    en_ensure_loaded();
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "英语学堂 · 小初高词书", 1);

    EnLayout L; get_en_layout(&L);
    const char *stages[3] = {"小学", "初中", "高中"};
    ui_segmented(L.seg_stage, stages, 3, g_stage - 1, 13);

    int wcnt = 0;
    char uname[36] = "";
    if (g_words && g_wrong) {
        for (int i = 0; i < g_word_cnt; i++) {
            if (g_words[i].stage == g_stage) {
                if (g_wrong[i]) wcnt++;
                if (g_unit_flt > 0 && g_words[i].unit == g_unit_flt && !uname[0])
                    snprintf(uname, sizeof(uname), "%s", g_words[i].unit_name);
            }
        }
    }
    char ubtn[64], wrbtn[32];
    if (g_unit_flt == 0) snprintf(ubtn, sizeof(ubtn), "全部单元 (%d词)", g_view_cnt);
    else snprintf(ubtn, sizeof(ubtn), "U%d·%s (%d)", g_unit_flt, uname[0] ? uname : "单元", g_view_cnt);
    ui_btn(L.btn_unit, ubtn, UI_BTN_GHOST, 0, 12);
    ui_btn(L.btn_list, g_list_open ? "关闭词表" : "词表目录", g_list_open ? UI_BTN_PRIMARY : UI_BTN_QUIET, 0, 12);
    snprintf(wrbtn, sizeof(wrbtn), "错题(%d)", wcnt);
    ui_btn(L.btn_wrong, wrbtn, g_wrong_only ? UI_BTN_DANGER : UI_BTN_GHOST, 0, 12);

    const char *modes[4] = {"精学详解", "四选一测", "例句填空", "听音辨词"};
    ui_segmented(L.seg_mode, modes, 4, g_mode, 13);

    ui_card(L.card, 0);
    if (!g_words || !g_stars || !g_wrong) {
        gfx_draw_text_centered(L.card, "内存不足，词库加载失败", 15, UI->danger);
    } else if (g_view_cnt <= 0) {
        gfx_draw_text_centered(L.card, g_wrong_only ? "当前学段暂无错题，继续加油！" : "当前单元暂无单词，可在后台添加词库", 15, UI->muted);
    } else if (g_list_open) {
        render_en_list(&L);
    } else if (g_mode == 0) {
        render_en_learn(&L, g_view[g_pos]);
    } else {
        render_en_quiz(&L, g_view[g_pos]);
    }

    if (g_list_open) {
        int mp = (g_view_cnt + 5) / 6; if (mp < 1) mp = 1;
        char pg[32]; snprintf(pg, sizeof(pg), "第 %d / %d 页", g_list_page + 1, mp);
        ui_btn(L.bot4[0], "上一页", UI_BTN_GHOST, 0, 14);
        ui_btn(L.bot4[1], pg, UI_BTN_QUIET, 0, 13);
        ui_btn(L.bot4[2], "下一页", UI_BTN_GHOST, 0, 14);
        ui_btn(L.bot4[3], "返回学习", UI_BTN_PRIMARY, 0, 14);
    } else if (g_mode == 0) {
        ui_btn(L.bot5[0], "上一词", UI_BTN_GHOST, 0, 13);
        ui_btn(L.bot5[1], "朗读单词", UI_BTN_PRIMARY, 0, 13);
        ui_btn(L.bot5[2], "慢读例句", UI_BTN_QUIET, 0, 13);
        ui_btn(L.bot5[3], g_card_view == 1 ? "遮罩背诵" : "拓展详情", UI_BTN_QUIET, 0, 13);
        ui_btn(L.bot5[4], "下一词", UI_BTN_GHOST, 0, 13);
    } else {
        ui_btn(L.bot4[0], "朗读单词", UI_BTN_GHOST, 0, 14);
        ui_btn(L.bot4[1], g_mode == 1 ? (g_quiz_rev ? "切英选汉" : "切汉选英") : "朗读例句", UI_BTN_QUIET, 0, 13);
        int cur = (g_view_cnt > 0 && g_stars) ? g_view[g_pos] : 0;
        ui_btn(L.bot4[2], (g_view_cnt > 0 && g_stars && g_stars[cur] >= 3) ? "[已掌握]" : "标为掌握", UI_BTN_QUIET, 0, 13);
        ui_btn(L.bot4[3], "下一题", UI_BTN_PRIMARY, 0, 14);
    }
}
