#include "apps.h"
#include "sound_fx.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CL_DATA_PATH "/mnt/udisk/k12_classical_full.txt"
#define CL_PROG_PATH "/mnt/udisk/k12_cl_progress.txt"
#define MAX_CL_LESSONS 96
#define MAX_CL_KPS     10

typedef struct {
    char kind[24];    /* 实词/虚词/通假字/词类活用/古今异义/特殊句式/主旨赏析 */
    char term[64];    /* 考点词条（扩容至 64B 避免《项脊轩志》等长词条截断乱码） */
    char detail[260]; /* 详细解析 */
    char quiz_q[140]; /* 随堂考题 */
    char quiz_a[112]; /* 标准答案 */
} ClKP;

typedef struct {
    int stage;             /* 1=小学 2=初中 3=高中 */
    int order;             /* 篇目顺序 */
    char title[56];
    char author[48];
    char bg[240];          /* 出处与创作背景 */
    char original[1400];   /* 完整原文 */
    char translation[1400];/* 完整译文 */
    int kp_cnt;
    ClKP kps[MAX_CL_KPS];
} ClLesson;

static ClLesson *g_lessons = NULL;
static int g_lesson_cnt = 0;
static int g_cl_cap = 0;
static int g_cl_loaded = 0;
static uint8_t *g_mastered = NULL;

static int g_stage = 1;       /* 1=小学 2=初中 3=高中 */
static int g_tab = 0;         /* 0=原文通读 1=译文赏析 2=知识点详拆 3=考点闯关 */
static int g_dir_open = 0;    /* 1=篇目目录列表 */
static int g_dir_page = 0;

static int g_view[MAX_CL_LESSONS];
static int g_view_cnt = 0;
static int g_pos = 0;         /* 当前在 g_view 中的篇目索引 */

/* 原文/译文自动分页缓存 */
#define MAX_TEXT_PGS 16
static int g_orig_offs[MAX_TEXT_PGS], g_orig_pg_cnt = 1, g_orig_pg = 0;
static int g_tr_offs[MAX_TEXT_PGS], g_tr_pg_cnt = 1, g_tr_pg = 0;
static int g_paginated_lesson = -1;

/* 知识点详拆状态 */
static int g_kp_idx = 0;
static int g_kp_scroll = 0;
static int g_kp_show_ans = 0;

/* 考点闯关测验状态 */
static int g_quiz_scope_lesson = 0; /* 0=本学段综合 1=仅本篇 */
static int g_q_valid = 0;
static int g_q_opt_cnt = 0;
static int g_q_lesson[4], g_q_kp[4];
static int g_q_ok = 0, g_q_pick = -1;
static int g_q_streak = 0, g_q_right = 0, g_q_total = 0;
static char g_studio_url[160] = "";
static int g_cl_spoke = 0;

static unsigned int cl_hash(const char *s) {
    unsigned int h = 2166136261u;
    for (; s && *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
    return h;
}

static void cl_load_studio(void) {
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

static void cl_speak(const char *text, int max_bytes) {
    if (!text || !text[0]) return;
    sound_fx_stop();
    /* 截取前 max_bytes 内完整的 UTF-8 字符，避免长篇整段超 TTS 上限 */
    char clipped[256];
    const char *p = text, *end = text + strlen(text);
    size_t lim = (size_t)(max_bytes < (int)sizeof(clipped) - 4 ? max_bytes : (int)sizeof(clipped) - 4);
    while (p < end) {
        const char *prev = p;
        utf8_next(&p, end);
        if ((size_t)(p - text) > lim) { p = prev; break; }
    }
    size_t clen = (size_t)(p - text);
    memcpy(clipped, text, clen);
    clipped[clen] = '\0';

    static const char hex[] = "0123456789ABCDEF";
    char enc[768], url[900], fb_url[900], cache[160];
    size_t j = 0;
    const char *cp = clipped, *cend = clipped + clen;
    while (cp < cend) {
        const char *cur = cp;
        utf8_next(&cp, cend);
        size_t n = (size_t)(cp - cur);
        size_t need = 0;
        for (size_t k = 0; k < n; k++) {
            unsigned char c = (unsigned char)cur[k];
            need += (isalnum(c) || c == '-' || c == '_' || c == '.') ? 1 : 3;
        }
        if (j + need >= sizeof(enc)) break;
        for (size_t k = 0; k < n; k++) {
            unsigned char c = (unsigned char)cur[k];
            if (isalnum(c) || c == '-' || c == '_' || c == '.') enc[j++] = (char)c;
            else { enc[j++] = '%'; enc[j++] = hex[(c >> 4) & 0xF]; enc[j++] = hex[c & 0xF]; }
        }
    }
    enc[j] = '\0';
    unsigned int h = cl_hash(clipped);
    snprintf(fb_url, sizeof(fb_url), "http://dict.youdao.com/dictvoice?audio=%s&le=zh", enc);
    if (g_studio_url[0]) {
        snprintf(url, sizeof(url), "%s/api/tts?text=%s&lang=zh&rate=slow", g_studio_url, enc);
        snprintf(cache, sizeof(cache), "/mnt/udisk/tts_cache/cl_s_%08x.mp3", h);
        g_cl_spoke = 1;
        sound_fx_play_mp3_url_fb(url, fb_url, cache);
    } else {
        snprintf(cache, sizeof(cache), "/mnt/udisk/tts_cache/cly_%08x.mp3", h);
        g_cl_spoke = 1;
        sound_fx_play_mp3_url(fb_url, cache);
    }
}

static void cl_unescape(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 1 < cap; i++) {
        if (src[i] == '\\' && src[i + 1] == 'n') { dst[j++] = '\n'; i++; }
        else dst[j++] = src[i];
    }
    dst[j] = '\0';
}

static int cl_split(char *line, char *f[], int maxf) {
    int n = 0; char *p = line;
    while (n < maxf) {
        f[n++] = p;
        char *b = strchr(p, '|');
        if (!b) break;
        *b = '\0'; p = b + 1;
    }
    return n;
}

static void cl_utf8_trunc(char *dst, size_t cap, const char *src, int max_chars) {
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

static void cl_save_prog(void) {
    if (!g_lessons || !g_mastered) return;
    FILE *f = fopen(CL_PROG_PATH ".tmp", "w");
    if (!f) return;
    for (int i = 0; i < g_lesson_cnt; i++) {
        if (g_mastered[i]) fprintf(f, "%d|%s|1\n", g_lessons[i].stage, g_lessons[i].title);
    }
    fclose(f);
    rename(CL_PROG_PATH ".tmp", CL_PROG_PATH);
}

static void cl_load_prog(void) {
    if (!g_lessons || !g_mastered || g_cl_cap <= 0) return;
    memset(g_mastered, 0, (size_t)g_cl_cap);
    FILE *f = fopen(CL_PROG_PATH, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n"); if (nl) *nl = '\0';
        char *fld[3];
        if (cl_split(line, fld, 3) < 3) continue;
        int stg = atoi(fld[0]);
        for (int i = 0; i < g_lesson_cnt; i++) {
            if (g_lessons[i].stage == stg && strcmp(g_lessons[i].title, fld[1]) == 0) {
                g_mastered[i] = 1; break;
            }
        }
    }
    fclose(f);
}

static void cl_free_storage(void) {
    free(g_lessons); g_lessons = NULL;
    free(g_mastered); g_mastered = NULL;
    g_lesson_cnt = 0;
    g_cl_cap = 0;
    g_view_cnt = 0;
    g_cl_loaded = 0;
    g_paginated_lesson = -1;
}

static FILE *cl_open_data_file(void) {
    FILE *fp = fopen(CL_DATA_PATH, "r");
#ifdef ZB_PREVIEW
    if (!fp) fp = fopen("../zhiban-studio/data/k12_classical_full_default.txt", "r");
#endif
    return fp;
}

static void cl_load_lessons(void) {
    /* 统计文件实际篇目数，按需分配内存（56MB RAM 下避免开机固定预占 843KB） */
    int need = 0;
    FILE *fp = cl_open_data_file();
    if (fp) {
        char line[3200];
        while (fgets(line, sizeof(line), fp) && need < MAX_CL_LESSONS) {
            if (strncmp(line, "LESSON|", 7) == 0) need++;
        }
        fclose(fp);
    }
    if (need < 1) need = 1;
    if (need > MAX_CL_LESSONS) need = MAX_CL_LESSONS;

    if (!g_lessons || !g_mastered || g_cl_cap < need) {
        cl_free_storage();
        g_lessons = (ClLesson *)calloc((size_t)need, sizeof(ClLesson));
        g_mastered = (uint8_t *)calloc((size_t)need, 1);
        if (!g_lessons || !g_mastered) {
            cl_free_storage();
            return;
        }
        g_cl_cap = need;
    }

    g_lesson_cnt = 0;
    fp = cl_open_data_file();
    if (fp) {
        char line[3200];
        ClLesson *cur = NULL;
        while (fgets(line, sizeof(line), fp)) {
            char *nl = strpbrk(line, "\r\n"); if (nl) *nl = '\0';
            if (!line[0] || line[0] == '#') continue;
            char *f[8];
            int n = cl_split(line, f, 8);
            if (strcmp(f[0], "LESSON") == 0 && n >= 8 && g_lesson_cnt < g_cl_cap) {
                cur = &g_lessons[g_lesson_cnt++];
                memset(cur, 0, sizeof(*cur));
                cur->stage = atoi(f[1]); if (cur->stage < 1 || cur->stage > 3) cur->stage = 1;
                cur->order = atoi(f[2]);
                snprintf(cur->title, sizeof(cur->title), "%s", f[3]);
                snprintf(cur->author, sizeof(cur->author), "%s", f[4]);
                cl_unescape(f[5], cur->bg, sizeof(cur->bg));
                cl_unescape(f[6], cur->original, sizeof(cur->original));
                cl_unescape(f[7], cur->translation, sizeof(cur->translation));
            } else if (strcmp(f[0], "KP") == 0 && cur && cur->kp_cnt < MAX_CL_KPS && n >= 6) {
                ClKP *kp = &cur->kps[cur->kp_cnt++];
                memset(kp, 0, sizeof(*kp));
                snprintf(kp->kind, sizeof(kp->kind), "%s", f[1]);
                snprintf(kp->term, sizeof(kp->term), "%s", f[2]);
                cl_unescape(f[3], kp->detail, sizeof(kp->detail));
                snprintf(kp->quiz_q, sizeof(kp->quiz_q), "%s", f[4]);
                snprintf(kp->quiz_a, sizeof(kp->quiz_a), "%s", f[5]);
            }
        }
        fclose(fp);
    }
    if (g_lesson_cnt == 0 && g_cl_cap >= 1) {
        ClLesson *l = &g_lessons[g_lesson_cnt++];
        l->stage = 1; l->order = 1;
        snprintf(l->title, sizeof(l->title), "司马光");
        snprintf(l->author, sizeof(l->author), "《宋史》·三年级上");
        snprintf(l->bg, sizeof(l->bg), "小学统编教材第一篇文言文。");
        snprintf(l->original, sizeof(l->original), "群儿戏于庭，一儿登瓮，足跌没水中。众皆弃去，光持石击瓮破之，水迸，儿得活。");
        snprintf(l->translation, sizeof(l->translation), "一群孩子在庭院玩耍，一人爬缸失足落水，众人吓跑，司马光砸缸救人。");
        l->kp_cnt = 1;
        snprintf(l->kps[0].kind, sizeof(l->kps[0].kind), "古今异义");
        snprintf(l->kps[0].term, sizeof(l->kps[0].term), "弃去");
        snprintf(l->kps[0].detail, sizeof(l->kps[0].detail), "「去」在古文中意为「离开」，不同于现代汉语「前往」。");
        snprintf(l->kps[0].quiz_q, sizeof(l->kps[0].quiz_q), "「众皆弃去」中「去」的意思是？");
        snprintf(l->kps[0].quiz_a, sizeof(l->kps[0].quiz_a), "离开、跑开");
    }
    g_paginated_lesson = -1;
    g_orig_pg_cnt = 1; g_orig_offs[0] = 0; g_orig_pg = 0;
    g_tr_pg_cnt = 1;   g_tr_offs[0] = 0;   g_tr_pg = 0;
    g_cl_loaded = 1;
    cl_load_prog();
}

static int cl_paginate_buf(const char *text, Rect area, int px, int spacing, int *offs, int max_pgs) {
    int len = (int)strlen(text);
    if (len <= 0) { offs[0] = 0; return 1; }
    /* 使用实际缩放后的字符宽估算安全分页，再交由 gfx_draw_text_page 渲染 */
    int scaled = (px <= 17) ? (px + 5) : (px <= 20 ? px + 4 : px * 6 / 5);
    int line_h = scaled + spacing;
    int max_lines = area.h / line_h;
    if (max_lines < 1) max_lines = 1;
    int cnt = 0, off = 0;
    while (off < len && cnt < max_pgs) {
        offs[cnt++] = off;
        const char *p = text + off, *end = text + len;
        int line = 0, cx = 0;
        while (p < end && line < max_lines) {
            const char *cur = p;
            uint32_t cp = utf8_next(&p, end);
            if (!cp) break;
            if (cp == '\r') continue;
            if (cp == '\n') { line++; cx = 0; continue; }
            int adv = (cp < 0x80) ? (scaled / 2 + 1) : scaled;
            if (cx + adv > area.w && cx > 0) {
                p = cur; line++; cx = 0; continue;
            }
            cx += adv;
        }
        int next = (int)(p - text);
        if (next <= off) next = off + 1;
        off = next;
    }
    return cnt > 0 ? cnt : 1;
}

static void cl_ensure_paginated(int li, Rect orig_box, Rect tr_box) {
    if (g_paginated_lesson == li) return;
    g_paginated_lesson = li;
    g_orig_pg = 0; g_tr_pg = 0;
    const ClLesson *L = &g_lessons[li];
    g_orig_pg_cnt = cl_paginate_buf(L->original, orig_box, 16, 8, g_orig_offs, MAX_TEXT_PGS);
    g_tr_pg_cnt   = cl_paginate_buf(L->translation, tr_box, 14, 6, g_tr_offs, MAX_TEXT_PGS);
}

static void cl_build_quiz(void) {
    g_q_pick = -1;
    g_q_valid = 0;
    g_q_opt_cnt = 0;
    if (g_view_cnt <= 0 || !g_lessons) return;
    int pool_l[180], pool_k[180], pn = 0;
    if (g_quiz_scope_lesson) {
        int li = g_view[g_pos];
        for (int k = 0; k < g_lessons[li].kp_cnt && pn < 180; k++) {
            if (g_lessons[li].kps[k].quiz_q[0] && g_lessons[li].kps[k].quiz_a[0]) {
                pool_l[pn] = li; pool_k[pn] = k; pn++;
            }
        }
    }
    if (pn < 4) {
        for (int vi = 0; vi < g_view_cnt && pn < 180; vi++) {
            int li = g_view[vi];
            for (int k = 0; k < g_lessons[li].kp_cnt && pn < 180; k++) {
                if (g_lessons[li].kps[k].quiz_q[0] && g_lessons[li].kps[k].quiz_a[0]) {
                    /* 避免与本篇已加入项重复 */
                    int dup = 0;
                    for (int x = 0; x < pn; x++) {
                        if (pool_l[x] == li && pool_k[x] == k) { dup = 1; break; }
                    }
                    if (!dup) { pool_l[pn] = li; pool_k[pn] = k; pn++; }
                }
            }
        }
    }
    if (pn <= 0) return;

    int target = rand() % pn;
    if (g_quiz_scope_lesson) {
        int cur_l = g_view[g_pos];
        int sub_idx[16], sn = 0;
        for (int i = 0; i < pn && sn < 16; i++) if (pool_l[i] == cur_l) sub_idx[sn++] = i;
        if (sn > 0) target = sub_idx[rand() % sn];
    }

    /* 收集严格不重复答案的干扰项，若唯一项 < 4 则缩减选项数，杜绝重复按钮与越界 */
    int chosen[4];
    int n_chosen = 0;
    chosen[n_chosen++] = target;
    for (int s = 1; s < 4 && n_chosen < pn; s++) {
        int cand = -1;
        for (int t = 0; t < 64; t++) {
            int r = rand() % pn;
            int dup = 0;
            for (int j = 0; j < n_chosen; j++) {
                if (chosen[j] == r ||
                    strcmp(g_lessons[pool_l[chosen[j]]].kps[pool_k[chosen[j]]].quiz_a,
                           g_lessons[pool_l[r]].kps[pool_k[r]].quiz_a) == 0) {
                    dup = 1; break;
                }
            }
            if (!dup) { cand = r; break; }
        }
        if (cand < 0) {
            for (int r = 0; r < pn; r++) {
                int dup = 0;
                for (int j = 0; j < n_chosen; j++) {
                    if (chosen[j] == r ||
                        strcmp(g_lessons[pool_l[chosen[j]]].kps[pool_k[chosen[j]]].quiz_a,
                               g_lessons[pool_l[r]].kps[pool_k[r]].quiz_a) == 0) {
                        dup = 1; break;
                    }
                }
                if (!dup) { cand = r; break; }
            }
        }
        if (cand >= 0) chosen[n_chosen++] = cand;
        else break;
    }

    /* 随机打乱选项位置并记录正确答案下标 */
    for (int i = n_chosen - 1; i > 0; i--) {
        int j = rand() % (i + 1);
        int tmp = chosen[i]; chosen[i] = chosen[j]; chosen[j] = tmp;
    }
    g_q_opt_cnt = n_chosen;
    g_q_ok = 0;
    for (int i = 0; i < n_chosen; i++) {
        g_q_lesson[i] = pool_l[chosen[i]];
        g_q_kp[i] = pool_k[chosen[i]];
        if (chosen[i] == target) g_q_ok = i;
    }
    g_q_valid = 1;
}

static void cl_rebuild_view(void) {
    g_view_cnt = 0;
    g_orig_pg = 0; g_tr_pg = 0;
    g_orig_pg_cnt = 1; g_orig_offs[0] = 0;
    g_tr_pg_cnt = 1;   g_tr_offs[0] = 0;
    g_paginated_lesson = -1;
    if (!g_lessons || !g_mastered) {
        g_q_valid = 0; g_q_opt_cnt = 0;
        return;
    }
    for (int i = 0; i < g_lesson_cnt; i++) {
        if (g_lessons[i].stage == g_stage) g_view[g_view_cnt++] = i;
    }
    if (g_pos >= g_view_cnt) g_pos = 0;
    g_dir_page = g_pos / 6;
    g_kp_idx = 0; g_kp_scroll = 0; g_kp_show_ans = 0;
    cl_build_quiz();
}

static void cl_ensure_loaded(void) {
    if (g_cl_loaded && g_lessons && g_mastered) return;
    cl_load_studio();
    cl_load_lessons();
    cl_rebuild_view();
}

typedef struct {
    Rect seg_stage;
    Rect btn_dir;
    Rect btn_prog;
    Rect seg_tab;
    Rect card;
    Rect orig_box;
    Rect tr_box;
    Rect dir_cells[6];
    Rect kp_rows[5];
    Rect kp_detail_box;
    Rect kp_ans_btn;
    Rect opts[4];
    Rect bot4[4];
} ClLayout;

static void get_cl_layout(ClLayout *L) {
    int w = gfx_width(), h = gfx_height();
    int y1 = TOPBAR_H + 6;
    L->seg_stage = (Rect){18, y1, 246, 40};
    L->btn_dir   = (Rect){274, y1, 316, 40};
    L->btn_prog  = (Rect){600, y1, w - 618, 40};

    int y2 = y1 + 46;
    L->seg_tab = (Rect){18, y2, w - 36, 38};
    int cy = y2 + 44;
    L->card = (Rect){18, cy, w - 36, h - cy - 64};

    L->orig_box = (Rect){L->card.x + 20, L->card.y + 48, L->card.w - 40, L->card.h - 58};
    L->tr_box   = (Rect){L->card.x + 20, L->card.y + 72, L->card.w - 40, L->card.h - 82};

    int cw = (L->card.w - 42) / 2, ch = (L->card.h - 44) / 3;
    for (int i = 0; i < 6; i++) {
        L->dir_cells[i] = (Rect){L->card.x + 14 + (i % 2) * (cw + 14),
                                 L->card.y + 12 + (i / 2) * (ch + 10), cw, ch};
    }

    /* 知识点左右分栏：左列 5 条列表，右列详拆卡片 */
    int lx = L->card.x + 12, lw = 248, rh = (L->card.h - 24 - 24) / 5;
    for (int i = 0; i < 5; i++) {
        L->kp_rows[i] = (Rect){lx, L->card.y + 12 + i * (rh + 6), lw, rh};
    }
    L->kp_detail_box = (Rect){lx + lw + 12, L->card.y + 12, L->card.w - lw - 36, L->card.h - 24};
    L->kp_ans_btn    = (Rect){L->kp_detail_box.x + L->kp_detail_box.w - 118,
                              L->kp_detail_box.y + L->kp_detail_box.h - 40, 108, 34};

    int ow = (L->card.w - 44) / 2, oh = 54, oy = L->card.y + L->card.h - 122;
    L->opts[0] = (Rect){L->card.x + 16, oy, ow, oh};
    L->opts[1] = (Rect){L->card.x + 28 + ow, oy, ow, oh};
    L->opts[2] = (Rect){L->card.x + 16, oy + oh + 8, ow, oh};
    L->opts[3] = (Rect){L->card.x + 28 + ow, oy + oh + 8, ow, oh};

    int by = h - 56, bw4 = (w - 36 - 36) / 4;
    for (int i = 0; i < 4; i++) L->bot4[i] = (Rect){18 + i * (bw4 + 12), by, bw4, 46};
}

static void cl_select_lesson(int new_pos) {
    if (g_view_cnt <= 0) return;
    classical_study_stop_audio();
    g_pos = (new_pos + g_view_cnt) % g_view_cnt;
    g_dir_page = g_pos / 6;
    g_orig_pg = 0; g_tr_pg = 0;
    g_orig_pg_cnt = 1; g_orig_offs[0] = 0;
    g_tr_pg_cnt = 1;   g_tr_offs[0] = 0;
    g_kp_idx = 0; g_kp_scroll = 0; g_kp_show_ans = 0;
    g_paginated_lesson = -1;
    cl_build_quiz();
}

void classical_study_init(void) {
    /* 首次进入时按需分配，开机不预占 843KB RAM */
    cl_load_studio();
}
void classical_study_reload(void) {
    cl_load_studio();
    cl_load_lessons();
    cl_rebuild_view();
}
void classical_study_stop_audio(void) { if (g_cl_spoke) { g_cl_spoke = 0; sound_fx_stop(); } }
void classical_study_tick(AppState *st) { (void)st; }
void classical_study_shutdown(void) {
    classical_study_stop_audio();
    cl_save_prog();
    cl_free_storage();
}

static int cl_seg_hit(Rect r, int n, int x, int y) {
    if (!rect_contains(r, x, y) || n <= 0) return -1;
    int i = (x - r.x) * n / r.w;
    return (i < 0) ? 0 : (i >= n ? n - 1 : i);
}

static void cl_page_step(int dir) {
    if (g_view_cnt <= 0 || !g_lessons) return;
    int li = g_view[g_pos];
    ClLayout L; get_cl_layout(&L);
    cl_ensure_paginated(li, L.orig_box, L.tr_box);
    if (g_tab == 0) {
        classical_study_stop_audio();
        if (dir > 0 && g_orig_pg + 1 < g_orig_pg_cnt) g_orig_pg++;
        else if (dir < 0 && g_orig_pg > 0) g_orig_pg--;
        else cl_select_lesson(g_pos + dir);
    } else if (g_tab == 1) {
        classical_study_stop_audio();
        if (dir > 0 && g_tr_pg + 1 < g_tr_pg_cnt) g_tr_pg++;
        else if (dir < 0 && g_tr_pg > 0) g_tr_pg--;
        else cl_select_lesson(g_pos + dir);
    } else if (g_tab == 2) {
        classical_study_stop_audio();
        int kc = g_lessons[li].kp_cnt;
        if (kc > 0) {
            g_kp_idx = (g_kp_idx + dir + kc) % kc;
            if (g_kp_idx < g_kp_scroll) g_kp_scroll = g_kp_idx;
            if (g_kp_idx >= g_kp_scroll + 5) g_kp_scroll = g_kp_idx - 4;
            g_kp_show_ans = 0;
        }
    } else {
        cl_build_quiz();
    }
}

void classical_study_handle_event(AppState *st, const TouchEvent *ev) {
    cl_ensure_loaded();
    if (ev->type == TOUCH_SWIPE_LEFT) {
        if (g_dir_open) { int mp = (g_view_cnt + 5) / 6; if (mp > 0) g_dir_page = (g_dir_page + 1) % mp; }
        else cl_page_step(1);
        st->need_redraw = 1; return;
    }
    if (ev->type == TOUCH_SWIPE_RIGHT) {
        if (g_dir_open) { int mp = (g_view_cnt + 5) / 6; if (mp > 0) g_dir_page = (g_dir_page + mp - 1) % mp; }
        else cl_page_step(-1);
        st->need_redraw = 1; return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) {
        if (st->screen != SCREEN_CLASSICAL_STUDY) classical_study_stop_audio();
        return;
    }
    if (!g_lessons || !g_mastered) return;

    ClLayout L; get_cl_layout(&L);
    int h = cl_seg_hit(L.seg_stage, 3, ev->x, ev->y);
    if (h >= 0) {
        if (g_stage != h + 1) { classical_study_stop_audio(); g_stage = h + 1; g_pos = 0; g_dir_open = 0; cl_rebuild_view(); }
        st->need_redraw = 1; return;
    }
    if (rect_contains(L.btn_dir, ev->x, ev->y)) {
        g_dir_open = !g_dir_open; g_dir_page = g_pos / 6; st->need_redraw = 1; return;
    }
    if (rect_contains(L.btn_prog, ev->x, ev->y) && g_view_cnt > 0) {
        int li = g_view[g_pos];
        g_mastered[li] ^= 1; cl_save_prog(); sound_fx_play(SFX_DING);
        st->need_redraw = 1; return;
    }
    h = cl_seg_hit(L.seg_tab, 4, ev->x, ev->y);
    if (h >= 0) {
        if (g_tab != h) classical_study_stop_audio();
        g_tab = h; g_dir_open = 0;
        if (g_tab == 3) cl_build_quiz();
        st->need_redraw = 1; return;
    }
    if (g_view_cnt <= 0) return;

    if (g_dir_open) {
        int mp = (g_view_cnt + 5) / 6;
        for (int i = 0; i < 6; i++) {
            int idx = g_dir_page * 6 + i;
            if (idx < g_view_cnt && rect_contains(L.dir_cells[i], ev->x, ev->y)) {
                cl_select_lesson(idx); g_dir_open = 0; st->need_redraw = 1; return;
            }
        }
        if (rect_contains(L.bot4[0], ev->x, ev->y) && mp > 0) g_dir_page = (g_dir_page + mp - 1) % mp;
        else if (rect_contains(L.bot4[2], ev->x, ev->y) && mp > 0) g_dir_page = (g_dir_page + 1) % mp;
        else if (rect_contains(L.bot4[3], ev->x, ev->y) || rect_contains(L.bot4[1], ev->x, ev->y)) g_dir_open = 0;
        st->need_redraw = 1; return;
    }

    int li = g_view[g_pos];
    const ClLesson *cur = &g_lessons[li];
    cl_ensure_paginated(li, L.orig_box, L.tr_box);
    if (g_orig_pg >= g_orig_pg_cnt) g_orig_pg = 0;
    if (g_tr_pg >= g_tr_pg_cnt) g_tr_pg = 0;

    if (g_tab == 0) {
        if (rect_contains(L.bot4[0], ev->x, ev->y)) cl_page_step(-1);
        else if (rect_contains(L.bot4[1], ev->x, ev->y)) cl_speak(cur->original + g_orig_offs[g_orig_pg], 220);
        else if (rect_contains(L.bot4[2], ev->x, ev->y)) { g_tab = 2; g_kp_idx = 0; g_kp_scroll = 0; }
        else if (rect_contains(L.bot4[3], ev->x, ev->y)) cl_page_step(1);
    } else if (g_tab == 1) {
        if (rect_contains(L.bot4[0], ev->x, ev->y)) cl_page_step(-1);
        else if (rect_contains(L.bot4[1], ev->x, ev->y)) cl_speak(cur->translation + g_tr_offs[g_tr_pg], 220);
        else if (rect_contains(L.bot4[2], ev->x, ev->y)) { g_tab = 2; g_kp_idx = 0; g_kp_scroll = 0; }
        else if (rect_contains(L.bot4[3], ev->x, ev->y)) cl_page_step(1);
    } else if (g_tab == 2) {
        for (int i = 0; i < 5; i++) {
            int ki = g_kp_scroll + i;
            if (ki < cur->kp_cnt && rect_contains(L.kp_rows[i], ev->x, ev->y)) {
                g_kp_idx = ki; g_kp_show_ans = 0; st->need_redraw = 1; return;
            }
        }
        if (rect_contains(L.kp_ans_btn, ev->x, ev->y) || rect_contains(L.bot4[2], ev->x, ev->y)) {
            g_kp_show_ans = !g_kp_show_ans;
        } else if (rect_contains(L.bot4[0], ev->x, ev->y)) cl_page_step(-1);
        else if (rect_contains(L.bot4[1], ev->x, ev->y) && cur->kp_cnt > 0) {
            cl_speak(cur->kps[g_kp_idx].detail, 240);
        } else if (rect_contains(L.bot4[3], ev->x, ev->y)) cl_page_step(1);
    } else {
        if (g_q_valid && g_q_opt_cnt > 0) {
            for (int i = 0; i < g_q_opt_cnt; i++) {
                if (rect_contains(L.opts[i], ev->x, ev->y)) {
                    if (g_q_pick < 0) {
                        g_q_pick = i; g_q_total++;
                        if (i == g_q_ok) { g_q_right++; g_q_streak++; study_log_add(2); sound_fx_play(SFX_DING); }
                        else { g_q_streak = 0; }
                    } else { cl_build_quiz(); }
                    st->need_redraw = 1; return;
                }
            }
        }
        if (rect_contains(L.bot4[0], ev->x, ev->y)) {
            if (g_q_valid && g_q_opt_cnt > 0) {
                const ClKP *qk = &g_lessons[g_q_lesson[g_q_ok]].kps[g_q_kp[g_q_ok]];
                cl_speak(qk->quiz_q, 200);
            }
        } else if (rect_contains(L.bot4[1], ev->x, ev->y)) {
            g_quiz_scope_lesson = !g_quiz_scope_lesson; cl_build_quiz();
        } else if (rect_contains(L.bot4[2], ev->x, ev->y)) {
            if (g_q_valid && g_q_opt_cnt > 0) {
                /* 直达该题对应的知识点详解！ */
                int tl = g_q_lesson[g_q_ok], tk = g_q_kp[g_q_ok];
                for (int vi = 0; vi < g_view_cnt; vi++) if (g_view[vi] == tl) { cl_select_lesson(vi); break; }
                g_tab = 2; g_kp_idx = tk; g_kp_scroll = (tk >= 5) ? tk - 4 : 0; g_kp_show_ans = 1;
            }
        } else if (rect_contains(L.bot4[3], ev->x, ev->y)) cl_build_quiz();
    }
    st->need_redraw = 1;
}

static void render_cl_dir(const ClLayout *L) {
    for (int i = 0; i < 6; i++) {
        int idx = g_dir_page * 6 + i;
        if (idx >= g_view_cnt) break;
        int li = g_view[idx];
        const ClLesson *ls = &g_lessons[li];
        Rect r = L->dir_cells[i];
        int active = (idx == g_pos);
        gfx_fill_round_rect(r.x, r.y, r.w, r.h, 12, active ? UI->accent_soft : UI->surface_alt);
        gfx_stroke_round_rect(r.x, r.y, r.w, r.h, 12, 1, active ? UI->accent : UI->hairline);

        char top[72], sub[72];
        snprintf(top, sizeof(top), "%d. 《%s》", idx + 1, ls->title);
        gfx_set_clip(r.x + 10, r.y + 4, r.w - 80, 26);
        gfx_draw_text_bold(r.x + 12, r.y + 8, top, 14, UI->ink);
        gfx_reset_clip();
        if (g_mastered[li]) gfx_draw_text(r.x + r.w - 68, r.y + 8, "[已学]", 12, UI->ok);
        snprintf(sub, sizeof(sub), "%s · %d条知识点", ls->author, ls->kp_cnt);
        cl_utf8_trunc(top, sizeof(top), sub, 19);
        gfx_set_clip(r.x + 10, r.y + 32, r.w - 20, r.h - 34);
        gfx_draw_text(r.x + 12, r.y + 36, top, 12, UI->muted);
        gfx_reset_clip();
    }
}

static int cl_utf8_chars(const char *s) {
    int n = 0;
    const char *p = s, *end = s + strlen(s);
    while (p < end) { utf8_next(&p, end); n++; }
    return n;
}

static void render_cl_kps(const ClLayout *L, const ClLesson *cur) {
    if (cur->kp_cnt <= 0) {
        gfx_draw_text_centered(L->card, "本篇暂无知识点，可在后台添加", 15, UI->muted);
        return;
    }
    if (g_kp_idx >= cur->kp_cnt) g_kp_idx = 0;
    for (int i = 0; i < 5; i++) {
        int ki = g_kp_scroll + i;
        if (ki >= cur->kp_cnt) break;
        const ClKP *kp = &cur->kps[ki];
        Rect r = L->kp_rows[i];
        int sel = (ki == g_kp_idx);
        gfx_fill_round_rect(r.x, r.y, r.w, r.h, 10, sel ? UI->accent : UI->surface_alt);
        if (!sel) gfx_stroke_round_rect(r.x, r.y, r.w, r.h, 10, 1, UI->hairline);

        /* 按 kind 长度动态截断词条并加 clip，彻底防止溢出撞入右侧面板 */
        int klen = cl_utf8_chars(kp->kind);
        int max_t = 10 - klen;
        if (max_t < 4) max_t = 4;
        if (max_t > 7) max_t = 7;
        char lbl[96], t_short[64];
        cl_utf8_trunc(t_short, sizeof(t_short), kp->term, max_t);
        snprintf(lbl, sizeof(lbl), "[%s] %s", kp->kind, t_short);
        gfx_set_clip(r.x + 6, r.y + 2, r.w - 12, r.h - 4);
        gfx_draw_text(r.x + 10, r.y + (r.h - 17) / 2, lbl, 12, sel ? UI->on_accent : UI->ink);
        gfx_reset_clip();
    }

    /* 右侧当前知识点详拆面板 */
    const ClKP *kp = &cur->kps[g_kp_idx];
    Rect d = L->kp_detail_box;
    gfx_fill_round_rect(d.x, d.y, d.w, d.h, 12, UI->surface_alt);
    gfx_stroke_round_rect(d.x, d.y, d.w, d.h, 12, 1, UI->hairline);

    ui_pill((Rect){d.x + 12, d.y + 10, 96, 26}, UI->accent_soft, UI->accent, kp->kind, 12);
    char cnt_s[24];
    snprintf(cnt_s, sizeof(cnt_s), "%d/%d", g_kp_idx + 1, cur->kp_cnt);
    int cnt_w = gfx_measure_text(cnt_s, 12);
    int cnt_x = d.x + d.w - cnt_w - 12;
    gfx_set_clip(d.x + 114, d.y + 6, cnt_x - (d.x + 120), 32);
    gfx_draw_text_bold(d.x + 118, d.y + 12, kp->term, 15, UI->ink);
    gfx_reset_clip();
    gfx_set_clip(d.x + 8, d.y + 6, d.w - 16, 32);
    gfx_draw_text(cnt_x, d.y + 13, cnt_s, 12, UI->muted);
    gfx_reset_clip();

    ui_hairline(d.x + 12, d.y + 44, d.w - 24);
    Rect db = {d.x + 14, d.y + 52, d.w - 28, d.h - 108};
    gfx_draw_text_page(db, kp->detail, (int)strlen(kp->detail), 0, 13, 5, UI->ink);

    /* 底部随堂小测区 */
    ui_hairline(d.x + 12, d.y + d.h - 50, d.w - 24);
    char qa[180];
    if (g_kp_show_ans) snprintf(qa, sizeof(qa), "答：%s", kp->quiz_a);
    else snprintf(qa, sizeof(qa), "问：%s", kp->quiz_q);
    Rect qb = {d.x + 14, d.y + d.h - 44, d.w - 140, 40};
    gfx_draw_text_page(qb, qa, (int)strlen(qa), 0, 12, 2, g_kp_show_ans ? UI->ok : UI->accent);
    ui_btn(L->kp_ans_btn, g_kp_show_ans ? "看题目" : "看答案", UI_BTN_PRIMARY, 0, 12);
}

static void render_cl_quiz(const ClLayout *L) {
    Rect c = L->card;
    if (!g_q_valid || g_q_opt_cnt <= 0) {
        gfx_draw_text_centered(c, "当前篇目/学段暂无考题，可切换范围或篇目", 15, UI->muted);
        return;
    }
    const ClLesson *ql = &g_lessons[g_q_lesson[g_q_ok]];
    const ClKP *qk = &ql->kps[g_q_kp[g_q_ok]];

    char hdr[112];
    snprintf(hdr, sizeof(hdr), "《%s》· [%s] · 连对 %d · 正确 %d/%d",
             ql->title, qk->kind, g_q_streak, g_q_right, g_q_total);
    gfx_set_clip(c.x + 12, c.y + 4, c.w - 24, 28);
    gfx_draw_text(c.x + 16, c.y + 8, hdr, 12, UI->accent);
    gfx_reset_clip();

    Rect qb = {c.x + 16, c.y + 34, c.w - 32, 70};
    gfx_draw_text_page(qb, qk->quiz_q, (int)strlen(qk->quiz_q), 0, 15, 4, UI->ink);

    for (int i = 0; i < g_q_opt_cnt; i++) {
        int kind = UI_BTN_QUIET;
        if (g_q_pick >= 0) {
            if (i == g_q_ok) kind = UI_BTN_PRIMARY;
            else if (i == g_q_pick) kind = UI_BTN_DANGER;
        }
        const ClKP *okp = &g_lessons[g_q_lesson[i]].kps[g_q_kp[i]];
        char lbl[96], sh[72];
        cl_utf8_trunc(sh, sizeof(sh), okp->quiz_a, 14);
        snprintf(lbl, sizeof(lbl), "%c. %s", 'A' + i, sh);
        ui_btn(L->opts[i], lbl, kind, 0, 13);
    }
}

void classical_study_render(AppState *st) {
    cl_ensure_loaded();
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "文言文学堂 · 原文与考点", 1);

    ClLayout L; get_cl_layout(&L);
    const char *stages[3] = {"小学", "初中", "高中"};
    ui_segmented(L.seg_stage, stages, 3, g_stage - 1, 13);

    int done_cnt = 0;
    if (g_mastered) {
        for (int i = 0; i < g_view_cnt; i++) if (g_mastered[g_view[i]]) done_cnt++;
    }

    char dbtn[80], pbtn[48];
    if (g_view_cnt > 0 && g_lessons && g_mastered) {
        const ClLesson *cur = &g_lessons[g_view[g_pos]];
        cl_ensure_paginated(g_view[g_pos], L.orig_box, L.tr_box);
        char ts[40]; cl_utf8_trunc(ts, sizeof(ts), cur->title, 9);
        if (g_dir_open) snprintf(dbtn, sizeof(dbtn), "关闭目录 (%d篇)", g_view_cnt);
        else snprintf(dbtn, sizeof(dbtn), "《%s》(%d/%d) v", ts, g_pos + 1, g_view_cnt);
        snprintf(pbtn, sizeof(pbtn), g_mastered[g_view[g_pos]] ? "[已背] (%d/%d)" : "标为已背 (%d/%d)", done_cnt, g_view_cnt);
    } else {
        snprintf(dbtn, sizeof(dbtn), "选篇目 (0篇)");
        snprintf(pbtn, sizeof(pbtn), "已学 0/0");
    }
    ui_btn(L.btn_dir, dbtn, g_dir_open ? UI_BTN_PRIMARY : UI_BTN_GHOST, 0, 13);
    ui_btn(L.btn_prog, pbtn, (g_view_cnt > 0 && g_mastered && g_mastered[g_view[g_pos]]) ? UI_BTN_PRIMARY : UI_BTN_QUIET, 0, 12);

    char t_kp[32];
    int kpc = (g_view_cnt > 0 && g_lessons) ? g_lessons[g_view[g_pos]].kp_cnt : 0;
    snprintf(t_kp, sizeof(t_kp), "知识点(%d)", kpc);
    const char *tabs[4] = {"原文通读", "译文赏析", t_kp, "考点闯关"};
    ui_segmented(L.seg_tab, tabs, 4, g_tab, 13);

    ui_card(L.card, 0);
    if (!g_lessons || !g_mastered) {
        gfx_draw_text_centered(L.card, "内存不足，文言文库加载失败", 15, UI->danger);
    } else if (g_view_cnt <= 0) {
        gfx_draw_text_centered(L.card, "当前学段暂无篇目，请在后台添加", 15, UI->muted);
    } else if (g_dir_open) {
        render_cl_dir(&L);
    } else {
        const ClLesson *cur = &g_lessons[g_view[g_pos]];
        if (g_tab == 0) {
            char meta[112];
            snprintf(meta, sizeof(meta), "《%s》 · %s", cur->title, cur->author);
            gfx_set_clip(L.card.x + 16, L.card.y + 6, L.card.w - 140, 30);
            gfx_draw_text_bold(L.card.x + 20, L.card.y + 10, meta, 15, UI->accent);
            gfx_reset_clip();
            char pg[36];
            snprintf(pg, sizeof(pg), "原文 %d/%d页", g_orig_pg + 1, g_orig_pg_cnt);
            int pgw = gfx_measure_text(pg, 12);
            gfx_draw_text(L.card.x + L.card.w - pgw - 16, L.card.y + 12, pg, 12, UI->muted);
            ui_hairline(L.card.x + 18, L.card.y + 40, L.card.w - 36);
            gfx_draw_text_page(L.orig_box, cur->original, (int)strlen(cur->original), g_orig_offs[g_orig_pg], 16, 8, UI->ink);
        } else if (g_tab == 1) {
            char bgb[260];
            snprintf(bgb, sizeof(bgb), "【出处背景】%s", cur->bg);
            Rect bg_r = {L.card.x + 20, L.card.y + 8, L.card.w - 134, 54};
            gfx_draw_text_page(bg_r, bgb, (int)strlen(bgb), 0, 12, 3, UI->accent);
            char pg[36];
            snprintf(pg, sizeof(pg), "译文 %d/%d页", g_tr_pg + 1, g_tr_pg_cnt);
            int pgw = gfx_measure_text(pg, 12);
            gfx_draw_text(L.card.x + L.card.w - pgw - 16, L.card.y + 10, pg, 12, UI->muted);
            ui_hairline(L.card.x + 18, L.card.y + 64, L.card.w - 36);
            gfx_draw_text_page(L.tr_box, cur->translation, (int)strlen(cur->translation), g_tr_offs[g_tr_pg], 14, 6, UI->ink_soft);
        } else if (g_tab == 2) {
            render_cl_kps(&L, cur);
        } else {
            render_cl_quiz(&L);
        }
    }

    if (g_dir_open) {
        int mp = (g_view_cnt + 5) / 6; if (mp < 1) mp = 1;
        char pg[32]; snprintf(pg, sizeof(pg), "目录 %d / %d", g_dir_page + 1, mp);
        ui_btn(L.bot4[0], "上一页", UI_BTN_GHOST, 0, 14);
        ui_btn(L.bot4[1], pg, UI_BTN_QUIET, 0, 13);
        ui_btn(L.bot4[2], "下一页", UI_BTN_GHOST, 0, 14);
        ui_btn(L.bot4[3], "返回阅读", UI_BTN_PRIMARY, 0, 14);
    } else if (g_tab == 0 || g_tab == 1) {
        int has_prev = (g_tab == 0) ? (g_orig_pg > 0) : (g_tr_pg > 0);
        int has_next = (g_tab == 0) ? (g_orig_pg + 1 < g_orig_pg_cnt) : (g_tr_pg + 1 < g_tr_pg_cnt);
        ui_btn(L.bot4[0], has_prev ? "上一页" : "上一篇", UI_BTN_GHOST, 0, 14);
        ui_btn(L.bot4[1], g_tab == 0 ? "朗读本页" : "朗读译文", UI_BTN_PRIMARY, 0, 14);
        ui_btn(L.bot4[2], "看知识点 >", UI_BTN_QUIET, 0, 14);
        ui_btn(L.bot4[3], has_next ? "下一页" : "下一篇", UI_BTN_GHOST, 0, 14);
    } else if (g_tab == 2) {
        ui_btn(L.bot4[0], "上一条考点", UI_BTN_GHOST, 0, 13);
        ui_btn(L.bot4[1], "朗读讲解", UI_BTN_PRIMARY, 0, 14);
        ui_btn(L.bot4[2], g_kp_show_ans ? "隐藏答案" : "自测看答案", UI_BTN_QUIET, 0, 13);
        ui_btn(L.bot4[3], "下一条考点", UI_BTN_GHOST, 0, 13);
    } else {
        ui_btn(L.bot4[0], "朗读题干", UI_BTN_GHOST, 0, 14);
        ui_btn(L.bot4[1], g_quiz_scope_lesson ? "范围:仅本篇" : "范围:全学段", UI_BTN_QUIET, 0, 13);
        ui_btn(L.bot4[2], "回看知识点", UI_BTN_QUIET, 0, 13);
        ui_btn(L.bot4[3], "下一题", UI_BTN_PRIMARY, 0, 14);
    }
}
