#include "apps.h"
#include "sound_fx.h"
#include "storybook_data.h"
#include "voice_hud.h"
#include "stb_image.h"

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SB_CONF_PATH "/mnt/udisk/storybooks.txt"
#define SB_IMG_DIR   "/mnt/udisk/storybooks/img"
#define SB_IMG_W     332
#define SB_IMG_H     268

static pthread_mutex_t g_sb_lock = PTHREAD_MUTEX_INITIALIZER;
static StoryBook g_books[MAX_STORY_BOOKS];
static int g_book_cnt = 0;

static int g_tab = 0;          /* 0=英语绘本 1=睡前故事 */
static int g_grade_filter = 0; /* 0=全部1-3年级, 1/2/3=对应年级 */
static int g_view[MAX_STORY_BOOKS];
static int g_view_cnt = 0;
static int g_book_pos = 0;
static int g_page_idx = 0;

static int g_slow_mode = 1;     /* 小学1-3年级默认慢速清晰朗读 */
static int g_bilingual = 1;     /* 显示中文译文并双语伴读 */
static int g_night_dim = 0;     /* 睡前柔光护眼 */
static int g_saved_bri = -1;
static int g_timer_idx = 0;     /* 0=关, 1=10分, 2=15分, 3=30分 */
static const int g_timer_mins[4] = {0, 10, 15, 30};
static uint64_t g_timer_end_ms = 0;

/* 图片/矢量插画缓存 */
static uint16_t *g_pic_buf = NULL;
static char g_pic_loaded[128] = "";
static int g_cached_scene = -1;

/* 朗读后台线程状态 */
static volatile int g_play_state = 0; /* 0=停 1=读 2=暂停 */
static volatile int g_play_gen = 0;
static volatile int g_play_dirty = 0;
static volatile int g_play_book_pos = 0;
static volatile int g_play_page_idx = 0;
static volatile int g_play_part = 0;  /* 0=英文 1=中文 */
static volatile int g_single_check = 0;
static char g_play_msg[64] = "";
static char g_sb_studio[160] = "";

static void sb_set_msg(const char *msg) {
    pthread_mutex_lock(&g_sb_lock);
    snprintf(g_play_msg, sizeof(g_play_msg), "%s", msg ? msg : "");
    pthread_mutex_unlock(&g_sb_lock);
}

static unsigned int sb_hash(const char *s) {
    unsigned int h = 2166136261u;
    for (; s && *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
    return h;
}

static void sb_load_studio(void) {
    g_sb_studio[0] = '\0';
    FILE *f = fopen("/mnt/udisk/studio.conf", "r");
    if (!f) return;
    char line[192];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "STUDIO_URL=", 11) != 0) continue;
        char *v = line + 11;
        char *nl = strpbrk(v, "\r\n \t");
        if (nl) *nl = '\0';
        if (strncmp(v, "http://", 7) == 0) {
            size_t l = strlen(v);
            while (l > 0 && v[l - 1] == '/') v[--l] = '\0';
            snprintf(g_sb_studio, sizeof(g_sb_studio), "%s", v);
        }
    }
    fclose(f);
}

static int sb_split(char *line, char *f[], int maxf) {
    int n = 0;
    char *p = line;
    while (n < maxf) {
        f[n++] = p;
        char *bar = strchr(p, '|');
        if (!bar) break;
        *bar = '\0';
        p = bar + 1;
    }
    return n;
}

static void sb_load_books(void) {
    pthread_mutex_lock(&g_sb_lock);
    g_book_cnt = 0;
    FILE *fp = fopen(SB_CONF_PATH, "r");
    if (fp) {
        char line[768];
        StoryBook *cur = NULL;
        while (fgets(line, sizeof(line), fp)) {
            char *nl = strpbrk(line, "\r\n"); if (nl) *nl = '\0';
            if (!line[0] || line[0] == '#') continue;
            char *f[8];
            int n = sb_split(line, f, 8);
            if (strcmp(f[0], "BOOK") == 0 && n >= 4 && g_book_cnt < MAX_STORY_BOOKS) {
                cur = &g_books[g_book_cnt++];
                memset(cur, 0, sizeof(*cur));
                cur->kind = (strcmp(f[1], "bedtime") == 0 || atoi(f[1]) == 1) ? 1 : 0;
                cur->grade = atoi(f[2]);
                if (cur->grade < 1 || cur->grade > 3) cur->grade = 1;
                snprintf(cur->title, sizeof(cur->title), "%s", f[3]);
                if (n >= 5) snprintf(cur->cn_title, sizeof(cur->cn_title), "%s", f[4]);
            } else if (strcmp(f[0], "PAGE") == 0 && cur && cur->page_cnt < MAX_STORY_PAGES && n >= 3) {
                StoryPage *pg = &cur->pages[cur->page_cnt++];
                memset(pg, 0, sizeof(*pg));
                pg->scene_id = atoi(f[1]) % 10;
                if (pg->scene_id < 0) pg->scene_id = 0;
                snprintf(pg->en_text, sizeof(pg->en_text), "%s", f[2]);
                if (n >= 4) snprintf(pg->cn_text, sizeof(pg->cn_text), "%s", f[3]);
                if (n >= 5) snprintf(pg->vocab, sizeof(pg->vocab), "%s", f[4]);
                if (n >= 6) snprintf(pg->image_file, sizeof(pg->image_file), "%s", f[5]);
            }
        }
        fclose(fp);
    }
    /* Remove any book with 0 pages */
    int valid = 0;
    for (int i = 0; i < g_book_cnt; i++) {
        if (g_books[i].page_cnt > 0) {
            if (valid != i) g_books[valid] = g_books[i];
            valid++;
        }
    }
    g_book_cnt = valid;

    if (g_book_cnt == 0) {
        int def_n = (int)(sizeof(g_default_storybooks) / sizeof(g_default_storybooks[0]));
        for (int i = 0; i < def_n && i < MAX_STORY_BOOKS; i++) g_books[g_book_cnt++] = g_default_storybooks[i];
    }
    pthread_mutex_unlock(&g_sb_lock);
}

static void sb_rebuild_view(void) {
    pthread_mutex_lock(&g_sb_lock);
    g_view_cnt = 0;
    for (int i = 0; i < g_book_cnt; i++) {
        if (g_books[i].kind != g_tab) continue;
        if (g_grade_filter > 0 && g_books[i].grade != g_grade_filter) continue;
        g_view[g_view_cnt++] = i;
    }
    if (g_view_cnt == 0) {
        for (int i = 0; i < g_book_cnt; i++) {
            if (g_books[i].kind == g_tab) g_view[g_view_cnt++] = i;
        }
    }
    if (g_book_pos >= g_view_cnt) g_book_pos = 0;
    g_page_idx = 0;
    pthread_mutex_unlock(&g_sb_lock);
}

static void sb_urlenc(const char *src, char *dst, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    if (!cap) return;
    size_t j = 0;
    const char *p = src ? src : "";
    const char *end = p + strlen(p);
    while (p < end) {
        const char *cur = p;
        utf8_next(&p, end);
        size_t clen = (size_t)(p - cur);
        size_t need = 0;
        for (size_t k = 0; k < clen; k++) {
            unsigned char c = (unsigned char)cur[k];
            need += (isalnum(c) || c == '-' || c == '_' || c == '.') ? 1 : 3;
        }
        if (j + need >= cap) break;
        for (size_t k = 0; k < clen; k++) {
            unsigned char c = (unsigned char)cur[k];
            if (isalnum(c) || c == '-' || c == '_' || c == '.') dst[j++] = (char)c;
            else { dst[j++] = '%'; dst[j++] = hex[(c >> 4) & 0xF]; dst[j++] = hex[c & 0xF]; }
        }
    }
    dst[j] = '\0';
}

static void sb_make_tts(const char *text, int is_zh, int slow, int bedtime,
                        char *url, size_t ucap, char *fb_url, size_t fbcap,
                        char *cache, size_t ccap) {
    char enc[384], sb_cache[160], sb_slow_cache[160], yd_url[512];
    sb_urlenc(text, enc, sizeof(enc));
    unsigned int h = sb_hash(text);
    const char *rate = bedtime ? "bedtime" : (slow ? "slow" : "normal");
    snprintf(sb_cache, sizeof(sb_cache), "/mnt/udisk/tts_cache/sb_%c%c_%08x.mp3",
             is_zh ? 'z' : 'e', rate[0], h);
    snprintf(sb_slow_cache, sizeof(sb_slow_cache), "/mnt/udisk/tts_cache/sb_%cs_%08x.mp3",
             is_zh ? 'z' : 'e', h);
    if (is_zh) {
        snprintf(yd_url, sizeof(yd_url), "http://dict.youdao.com/dictvoice?audio=%s&le=zh", enc);
    } else {
        snprintf(yd_url, sizeof(yd_url), "http://dict.youdao.com/dictvoice?audio=%s&type=2", enc);
    }
    if (fb_url && fbcap > 0) fb_url[0] = '\0';

    if (g_sb_studio[0]) {
        snprintf(url, ucap, "%s/api/tts?text=%s&lang=%s&rate=%s",
                 g_sb_studio, enc, is_zh ? "zh" : "en", rate);
        if (fb_url && fbcap > 0) snprintf(fb_url, fbcap, "%s", yd_url);
        snprintf(cache, ccap, "%s", sb_cache);
    } else if (access(sb_cache, R_OK) == 0) {
        snprintf(url, ucap, "http://127.0.0.1/");
        snprintf(cache, ccap, "%s", sb_cache);
    } else if (!bedtime && !slow && access(sb_slow_cache, R_OK) == 0) {
        /* 离线中速模式缺少 sb_en_/sb_zn_ 缓存时，自动回退本地已预置的 sb_es_/sb_zs_ 慢速缓存 */
        snprintf(url, ucap, "http://127.0.0.1/");
        snprintf(cache, ccap, "%s", sb_slow_cache);
    } else if (is_zh) {
        snprintf(url, ucap, "%s", yd_url);
        snprintf(cache, ccap, "/mnt/udisk/tts_cache/sby_z_%08x.mp3", h);
    } else {
        snprintf(url, ucap, "%s", yd_url);
        snprintf(cache, ccap, "/mnt/udisk/tts_cache/sby_e_%08x.mp3", h);
    }
}

/* 返回: 1=播完 0=被中止/语音打断 2=已暂停 -1=下载或解码失败 */
static int sb_play_one(int gen, const char *text, int is_zh, int slow, int bedtime,
                       const char *next_url, const char *next_cache) {
    if (!text || !text[0]) return 1;
    char url[512], fb_url[512], cache[160];
    sb_make_tts(text, is_zh, slow, bedtime, url, sizeof(url), fb_url, sizeof(fb_url), cache, sizeof(cache));
    for (int i = 0; i < 30; i++) {
        if (g_play_gen != gen || voice_hud_is_session_busy()) return 0;
        if (g_play_state == 2) return 2;
        if (!sound_fx_is_busy()) break;
        usleep(100000);
    }
    if (g_play_gen != gen || voice_hud_is_session_busy()) return 0;
    if (g_play_state == 2) return 2;
    sound_fx_play_mp3_url_fb(url, fb_url[0] ? fb_url : NULL, cache);
    int saw = 0, prefetched = 0;
    for (int i = 0; i < 600; i++) {
        usleep(80000);
        if (g_play_gen != gen || voice_hud_is_session_busy()) return 0;
        if (g_play_state == 2) return 2;
        if (!prefetched && next_url && next_url[0] && sound_fx_is_playing_pcm()) {
            /* 已有本地缓存或本地回环占位 URL 时跳过预取，避免白占 256KB 峰值内存 */
            if (strncmp(next_url, "http://127.0.0.1/", 17) != 0 &&
                (!next_cache || !next_cache[0] || access(next_cache, R_OK) != 0)) {
                sound_fx_fetch_mp3(next_url, next_cache);
            }
            prefetched = 1;
        }
        if (sound_fx_is_busy()) saw = 1;
        else if (saw) {
            if (sound_fx_last_failed()) return -1;
            usleep(bedtime ? 380000 : 180000);
            if (g_play_gen != gen || voice_hud_is_session_busy()) return 0;
            if (g_play_state == 2) return 2;
            return 1;
        } else {
            if (sound_fx_last_failed()) return -1;
            if (i >= 35) return -1;
        }
    }
    return 1;
}

static void *sb_worker(void *arg) {
    int gen = (int)(intptr_t)arg;
    int bpos = g_play_book_pos;
    int pidx = g_play_page_idx;
    int part = 0, failed = 0, finished = 0;

    while (g_play_gen == gen) {
        if (g_play_state == 2) { usleep(120000); continue; }
        if (g_play_state != 1) break;

        /* 锁内安全拷贝单页及下一页文本到本地缓冲，杜绝切书/重载竞态越界 */
        char cur_en[200] = "", cur_cn[200] = "", next_en[200] = "";
        int cur_page_cnt = 0, vcnt = 0, tab = 0, bilingual = 0, slow = 1;
        int has_next_en = 0, ok = 0;

        pthread_mutex_lock(&g_sb_lock);
        vcnt = g_view_cnt;
        tab = g_tab;
        bilingual = g_bilingual;
        slow = g_slow_mode;
        if (vcnt > 0 && bpos >= 0 && bpos < vcnt) {
            int bi = g_view[bpos];
            if (bi >= 0 && bi < g_book_cnt) {
                const StoryBook *bk = &g_books[bi];
                cur_page_cnt = bk->page_cnt;
                if (pidx >= 0 && pidx < cur_page_cnt) {
                    snprintf(cur_en, sizeof(cur_en), "%s", bk->pages[pidx].en_text);
                    snprintf(cur_cn, sizeof(cur_cn), "%s", bk->pages[pidx].cn_text);
                    if (pidx + 1 < cur_page_cnt) {
                        snprintf(next_en, sizeof(next_en), "%s", bk->pages[pidx + 1].en_text);
                        has_next_en = 1;
                    }
                    ok = 1;
                } else {
                    ok = 2; /* 超出本册页数 */
                }
            }
        }
        pthread_mutex_unlock(&g_sb_lock);

        if (ok == 0) break;
        if (ok == 2) {
            /* 睡前模式自动续播下一篇故事，绘本模式读完本册停止 */
            if (tab == 1 && vcnt > 1) {
                bpos = (bpos + 1) % vcnt;
                pidx = 0; part = 0;
                g_play_book_pos = bpos;
                g_play_page_idx = pidx;
                g_play_part = part;
                g_play_dirty = 1;
                usleep(600000);
                continue;
            }
            finished = 1;
            break;
        }

        if (part == 1 && (!bilingual || !cur_cn[0])) part = 0;
        g_play_book_pos = bpos;
        g_play_page_idx = pidx;
        g_play_part = part;
        g_play_dirty = 1;

        int bed = (tab == 1), rc = 0;
        char pu[512] = "", pfb[512] = "", pc[160] = "";
        if (part == 0) {
            if (bilingual && cur_cn[0])
                sb_make_tts(cur_cn, 1, slow, bed, pu, sizeof(pu), pfb, sizeof(pfb), pc, sizeof(pc));
            else if (has_next_en)
                sb_make_tts(next_en, 0, slow, bed, pu, sizeof(pu), pfb, sizeof(pfb), pc, sizeof(pc));
            rc = sb_play_one(gen, cur_en, 0, slow, bed, pu, pc);
            if (rc == 2) continue;
            if (rc == -1) { failed = 1; break; }
            if (rc != 1) break;
            if (bilingual && cur_cn[0]) part = 1;
            else { pidx++; part = 0; }
        } else {
            if (has_next_en)
                sb_make_tts(next_en, 0, slow, bed, pu, sizeof(pu), pfb, sizeof(pfb), pc, sizeof(pc));
            rc = sb_play_one(gen, cur_cn, 1, slow, bed, pu, pc);
            if (rc == 2) continue;
            if (rc == -1) { failed = 1; break; }
            if (rc != 1) break;
            pidx++; part = 0;
        }
    }
    if (g_play_gen == gen) {
        g_play_state = 0;
        if (failed) sb_set_msg("朗读失败:未连Studio或无缓存");
        else if (finished) sb_set_msg(g_tab == 1 ? "晚安好梦" : "本册朗读完毕");
        g_play_dirty = 1;
    }
    return NULL;
}

static int sb_draw_custom_img(Rect box, const char *img_name) {
    if (!img_name || !img_name[0]) return 0;
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", SB_IMG_DIR, img_name);
    if (!g_pic_buf) {
        g_pic_buf = (uint16_t *)malloc(SB_IMG_W * SB_IMG_H * sizeof(uint16_t));
        if (!g_pic_buf) return 0;
    }
    if (strcmp(g_pic_loaded, path) != 0) {
        int iw = 0, ih = 0, ch = 0;
        uint8_t *rgb = stbi_load(path, &iw, &ih, &ch, 3);
        if (!rgb || iw <= 0 || ih <= 0) return 0;
        memset(g_pic_buf, 0, SB_IMG_W * SB_IMG_H * 2);
        float sx = (float)SB_IMG_W / (float)iw, sy = (float)SB_IMG_H / (float)ih;
        float sc = sx > sy ? sx : sy; /* cover crop */
        int sw = (int)(SB_IMG_W / sc), sh = (int)(SB_IMG_H / sc);
        int ox = (iw - sw) / 2, oy = (ih - sh) / 2;
        for (int dy = 0; dy < SB_IMG_H; dy++) {
            int syi = oy + (dy * sh) / SB_IMG_H;
            if (syi < 0) syi = 0; if (syi >= ih) syi = ih - 1;
            const uint8_t *srow = rgb + syi * iw * 3;
            uint16_t *drow = g_pic_buf + dy * SB_IMG_W;
            for (int dx = 0; dx < SB_IMG_W; dx++) {
                int sxi = ox + (dx * sw) / SB_IMG_W;
                if (sxi < 0) sxi = 0; if (sxi >= iw) sxi = iw - 1;
                const uint8_t *p = srow + sxi * 3;
                drow[dx] = rgb565(p[0], p[1], p[2]);
            }
        }
        stbi_image_free(rgb);
        snprintf(g_pic_loaded, sizeof(g_pic_loaded), "%s", path);
    }
    gfx_blit_rgb565(box.x, box.y, box.w, box.h, g_pic_buf, SB_IMG_W, SB_IMG_H);
    return 1;
}

static void draw_cloud(int cx, int cy, int r, uint16_t col) {
    gfx_fill_circle(cx - r, cy + 4, r * 3 / 4, col);
    gfx_fill_circle(cx, cy, r, col);
    gfx_fill_circle(cx + r, cy + 4, r * 3 / 4, col);
    gfx_fill_round_rect(cx - r - 6, cy + 4, r * 2 + 12, r * 3 / 4, 6, col);
}

static void draw_star_dot(int x, int y, int sz, uint16_t col) {
    gfx_draw_line(x - sz, y, x + sz, y, 1, col);
    gfx_draw_line(x, y - sz, x, y + sz, 1, col);
    gfx_fill_circle(x, y, 1, col);
}

static void sb_draw_scene(Rect r, int sid) {
    int x = r.x, y = r.y, w = r.w, h = r.h;
    gfx_set_clip(x, y, w, h);
    if (sid == 0) { /* 晴朗草地与小白兔 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(120, 198, 248), rgb565(214, 240, 255));
        gfx_fill_circle(x + w - 58, y + 48, 28, rgb565(255, 214, 88));
        draw_cloud(x + 86, y + 54, 18, rgb565(255, 255, 255));
        gfx_fill_circle(x + w / 3, y + h + 40, 150, rgb565(122, 196, 108));
        gfx_fill_circle(x + w * 4 / 5, y + h + 55, 160, rgb565(98, 178, 92));
        /* Cute white bunny */
        int bx = x + w / 2, by = y + h - 78;
        gfx_fill_round_rect(bx - 16, by - 46, 12, 34, 6, rgb565(252, 252, 252));
        gfx_fill_round_rect(bx + 6, by - 46, 12, 34, 6, rgb565(252, 252, 252));
        gfx_fill_round_rect(bx - 13, by - 40, 6, 22, 3, rgb565(250, 182, 196));
        gfx_fill_round_rect(bx + 9, by - 40, 6, 22, 3, rgb565(250, 182, 196));
        gfx_fill_circle(bx, by, 24, rgb565(252, 252, 252));
        gfx_fill_circle(bx, by + 34, 28, rgb565(248, 248, 248));
        gfx_fill_circle(bx - 8, by - 3, 3, rgb565(45, 45, 55));
        gfx_fill_circle(bx + 8, by - 3, 3, rgb565(45, 45, 55));
        gfx_fill_circle(bx, by + 5, 3, rgb565(245, 145, 165));
        /* Carrot */
        gfx_fill_round_rect(bx + 44, by + 32, 32, 14, 7, rgb565(246, 132, 42));
        gfx_fill_circle(bx + 78, by + 39, 7, rgb565(78, 168, 72));
    } else if (sid == 1) { /* 开心小农场与红谷仓 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(255, 206, 134), rgb565(255, 242, 202));
        gfx_fill_circle(x + 68, y + 54, 26, rgb565(255, 178, 62));
        gfx_fill_rect(x, y + h - 78, w, 78, rgb565(132, 194, 96));
        int hx = x + w / 2 - 46, hy = y + h - 146;
        gfx_fill_round_rect(hx, hy + 24, 92, 68, 6, rgb565(210, 68, 62));
        gfx_draw_line(hx - 10, hy + 28, hx + 46, hy - 14, 7, rgb565(168, 48, 44));
        gfx_draw_line(hx + 46, hy - 14, hx + 102, hy + 28, 7, rgb565(168, 48, 44));
        gfx_fill_round_rect(hx + 30, hy + 52, 32, 40, 4, rgb565(248, 240, 224));
        /* Little yellow chick */
        gfx_fill_circle(x + w - 72, y + h - 42, 18, rgb565(255, 220, 72));
        gfx_fill_circle(x + w - 65, y + h - 46, 2, rgb565(40, 40, 40));
        gfx_fill_circle(x + w - 53, y + h - 41, 4, rgb565(242, 128, 40));
    } else if (sid == 2) { /* 公园红风筝 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(102, 184, 246), rgb565(198, 234, 255));
        draw_cloud(x + 76, y + 48, 18, rgb565(255, 255, 255));
        draw_cloud(x + w - 76, y + 72, 16, rgb565(255, 255, 255));
        gfx_fill_rect(x, y + h - 66, w, 66, rgb565(104, 186, 102));
        int kx = x + w / 2 + 24, ky = y + 84;
        gfx_draw_line(kx, ky + 30, x + 78, y + h - 42, 2, rgb565(255, 255, 255));
        for (int d = -26; d <= 26; d++) {
            int hw = 26 - abs(d);
            gfx_draw_line(kx - hw, ky + d, kx + hw, ky + d, 2, (d < 0) ? rgb565(238, 74, 74) : rgb565(252, 178, 52));
        }
        gfx_fill_circle(x + 62, y + h - 88, 28, rgb565(64, 148, 72));
        gfx_fill_rect(x + 56, y + h - 64, 12, 26, rgb565(132, 92, 62));
    } else if (sid == 3) { /* 小熊温暖面包店 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(252, 232, 198), rgb565(242, 206, 160));
        gfx_fill_rect(x, y + h - 76, w, 76, rgb565(186, 126, 76));
        int bx = x + w / 2 - 42, by = y + h - 122;
        gfx_fill_circle(bx - 22, by - 22, 12, rgb565(152, 98, 58));
        gfx_fill_circle(bx + 22, by - 22, 12, rgb565(152, 98, 58));
        gfx_fill_circle(bx, by, 30, rgb565(168, 110, 66));
        gfx_fill_circle(bx, by + 8, 14, rgb565(236, 198, 152));
        gfx_fill_circle(bx - 10, by - 6, 3, rgb565(40, 30, 20));
        gfx_fill_circle(bx + 10, by - 6, 3, rgb565(40, 30, 20));
        gfx_fill_circle(bx, by + 3, 4, rgb565(68, 42, 26));
        /* Warm pies on counter */
        gfx_fill_round_rect(x + w - 124, y + h - 102, 78, 28, 12, rgb565(234, 154, 62));
        gfx_fill_round_rect(x + w - 116, y + h - 112, 62, 14, 7, rgb565(248, 202, 118));
    } else {
    if (sid == 4) { /* 星空火箭之旅 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(16, 22, 54), rgb565(42, 34, 96));
        static const int sx[8] = {36, 92, 160, 240, 290, 62, 198, 276};
        static const int sy[8] = {34, 72, 28, 52, 88, 162, 180, 142};
        for (int i = 0; i < 8; i++) draw_star_dot(x + sx[i], y + sy[i], (i % 2) ? 5 : 3, rgb565(255, 242, 178));
        gfx_fill_circle(x + 76, y + 114, 24, rgb565(242, 174, 88));
        gfx_stroke_round_rect(x + 42, y + 108, 68, 12, 6, 2, rgb565(250, 220, 152));
        /* Rocket */
        int rx = x + w / 2 + 28, ry = y + h / 2 - 10;
        gfx_fill_round_rect(rx - 18, ry - 38, 36, 72, 16, rgb565(238, 244, 252));
        gfx_fill_circle(rx, ry - 8, 10, rgb565(72, 168, 242));
        gfx_fill_round_rect(rx - 14, ry + 34, 28, 18, 6, rgb565(246, 120, 48));
    } else if (sid == 5) { /* 蔚蓝大海与小帆船/鲸鱼 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(64, 152, 224), rgb565(174, 222, 248));
        gfx_fill_circle(x + w - 58, y + 48, 22, rgb565(255, 228, 118));
        gfx_fill_rect(x, y + h - 84, w, 84, rgb565(34, 104, 178));
        /* Sailboat */
        int bx = x + 110, by = y + h - 94;
        gfx_fill_round_rect(bx - 36, by, 72, 20, 8, rgb565(212, 84, 62));
        gfx_draw_line(bx, by, bx, by - 64, 3, rgb565(255, 255, 255));
        for (int dy = 0; dy < 54; dy++) gfx_draw_line(bx + 2, by - 62 + dy, bx + 2 + dy * 2 / 3, by - 62 + dy, 1, rgb565(252, 252, 252));
        /* Baby whale */
        gfx_fill_round_rect(x + w - 118, y + h - 54, 78, 32, 16, rgb565(76, 158, 228));
        gfx_fill_circle(x + w - 98, y + h - 42, 3, rgb565(255, 255, 255));
    } else if (sid == 6) { /* 月亮船的晚安曲 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(16, 24, 58), rgb565(38, 46, 98));
        for (int i = 0; i < 9; i++) draw_star_dot(x + 28 + i * 34, y + 26 + ((i * 37) % 90), 4, rgb565(255, 236, 158));
        int mx = x + w / 2, my = y + h / 2 + 8;
        gfx_fill_circle(mx, my, 46, rgb565(252, 214, 102));
        gfx_fill_circle(mx + 18, my - 16, 40, rgb565(26, 34, 76));
        draw_cloud(x + 88, y + h - 46, 22, rgb565(64, 78, 132));
        draw_cloud(x + w - 86, y + h - 38, 24, rgb565(56, 70, 122));
    } else if (sid == 7) { /* 爱数星星的小猫头鹰 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(18, 28, 52), rgb565(32, 54, 78));
        gfx_fill_circle(x + 64, y + 54, 28, rgb565(250, 236, 182));
        draw_star_dot(x + 150, y + 36, 4, rgb565(255, 240, 172));
        draw_star_dot(x + 258, y + 48, 5, rgb565(255, 240, 172));
        gfx_draw_line(x + 120, y + h - 54, x + w, y + h - 72, 8, rgb565(92, 64, 44));
        /* Cute owl */
        int ox = x + w / 2 + 24, oy = y + h - 102;
        gfx_fill_round_rect(ox - 28, oy - 28, 56, 68, 24, rgb565(146, 102, 68));
        gfx_fill_circle(ox, oy + 14, 18, rgb565(214, 182, 144));
        gfx_fill_circle(ox - 11, oy - 8, 10, rgb565(255, 248, 224));
        gfx_fill_circle(ox + 11, oy - 8, 10, rgb565(255, 248, 224));
        gfx_fill_circle(ox - 11, oy - 8, 4, rgb565(30, 30, 40));
        gfx_fill_circle(ox + 11, oy - 8, 4, rgb565(30, 30, 40));
        gfx_fill_circle(ox, oy + 1, 4, rgb565(242, 168, 52));
    } else if (sid == 8) { /* 云朵枕头天空 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(68, 72, 138), rgb565(152, 128, 186));
        draw_star_dot(x + 56, y + 40, 4, rgb565(255, 242, 186));
        draw_star_dot(x + 266, y + 44, 5, rgb565(255, 242, 186));
        gfx_fill_circle(x + w / 2, y + 58, 22, rgb565(252, 224, 136));
        draw_cloud(x + 92, y + h - 88, 28, rgb565(246, 242, 255));
        draw_cloud(x + w - 96, y + h - 76, 30, rgb565(238, 232, 252));
        draw_cloud(x + w / 2, y + h - 52, 32, rgb565(255, 250, 255));
    } else { /* 萤火虫与梦乡小火车 */
        gfx_fill_round_rect_grad(x, y, w, h, 14, rgb565(14, 24, 46), rgb565(26, 48, 68));
        gfx_fill_rect(x, y + h - 62, w, 62, rgb565(24, 58, 48));
        /* Glowing fireflies */
        gfx_fill_circle(x + 64, y + 66, 7, rgb565(255, 232, 108));
        gfx_fill_circle(x + 146, y + 44, 6, rgb565(255, 232, 108));
        gfx_fill_circle(x + 258, y + 72, 8, rgb565(255, 232, 108));
        /* Cozy train */
        int tx = x + 64, ty = y + h - 104;
        gfx_fill_round_rect(tx, ty, 198, 46, 10, rgb565(162, 86, 56));
        for (int i = 0; i < 4; i++) gfx_fill_round_rect(tx + 16 + i * 44, ty + 10, 28, 20, 4, rgb565(255, 226, 128));
        for (int i = 0; i < 4; i++) gfx_fill_circle(tx + 28 + i * 46, ty + 48, 10, rgb565(46, 46, 56));
    }
    }
    gfx_reset_clip();
}

typedef struct {
    Rect seg_tab;
    Rect btn_sub1;
    Rect btn_sub2;
    Rect btn_book;
    Rect stage;
    Rect pic_box;
    Rect txt_box;
    Rect bot[5];
} SbLayout;

static void get_sb_layout(SbLayout *L) {
    int w = gfx_width(), h = gfx_height();
    int y1 = TOPBAR_H + 6;
    L->seg_tab  = (Rect){18, y1, 276, 42};
    L->btn_sub1 = (Rect){304, y1, 152, 42};
    L->btn_sub2 = (Rect){466, y1, 134, 42};
    L->btn_book = (Rect){610, y1, w - 628, 42};

    L->stage   = (Rect){18, y1 + 50, w - 36, h - (y1 + 50) - 66};
    L->pic_box = (Rect){L->stage.x + 12, L->stage.y + 12, SB_IMG_W, L->stage.h - 24};
    L->txt_box = (Rect){L->pic_box.x + L->pic_box.w + 16, L->stage.y + 12,
                        L->stage.w - L->pic_box.w - 40, L->stage.h - 24};

    int by = h - 58;
    int bw = (w - 36 - 40) / 5;
    for (int i = 0; i < 5; i++) L->bot[i] = (Rect){18 + i * (bw + 10), by, bw, 48};
}

void storybook_stop_audio(void) {
    g_single_check = 0;
    if (g_play_state == 0) {
        sb_set_msg("");
        return;
    }
    g_play_gen++;
    g_play_state = 0;
    sb_set_msg("");
    sound_fx_stop();
    g_play_dirty = 1;
}

int storybook_is_playing(void) {
    return (g_play_state == 1);
}

static void sb_start_play(void) {
    if (g_view_cnt <= 0) return;
    g_single_check = 0;
    sb_load_studio();
    g_play_gen++;
    g_play_book_pos = g_book_pos;
    g_play_page_idx = g_page_idx;
    g_play_state = 1;
    sb_set_msg(g_tab == 1 ? "柔声伴读中" : "绘本朗读中");
    g_play_dirty = 1;
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, sb_worker, (void *)(intptr_t)g_play_gen) != 0) g_play_state = 0;
    pthread_attr_destroy(&attr);
}

static void sb_restore_dim(AppState *st) {
    if (g_night_dim && g_saved_bri > 0) {
        if (st) app_set_brightness(st, g_saved_bri);
        g_night_dim = 0;
        g_saved_bri = -1;
    }
}

void storybook_on_leave(AppState *st) {
    storybook_stop_audio();
    sb_restore_dim(st);
}

void storybook_init(void) { sb_load_studio(); sb_load_books(); sb_rebuild_view(); }
void storybook_reload(void) { storybook_stop_audio(); g_pic_loaded[0] = '\0'; g_cached_scene = -1; sb_load_studio(); sb_load_books(); sb_rebuild_view(); }
void storybook_shutdown(void) { storybook_stop_audio(); g_cached_scene = -1; free(g_pic_buf); g_pic_buf = NULL; }

void storybook_tick(AppState *st) {
    if (g_single_check && !sound_fx_is_busy()) {
        g_single_check = 0;
        if (sound_fx_last_failed()) {
            sb_set_msg("朗读失败:未连Studio或无缓存");
        } else {
            sb_set_msg("");
        }
        st->need_redraw = 1;
    }
    if (g_play_dirty) {
        g_play_dirty = 0;
        if (g_play_state == 1) {
            g_book_pos = g_play_book_pos;
            g_page_idx = g_play_page_idx;
        }
        st->need_redraw = 1;
    }
    if (g_timer_idx > 0 && g_timer_end_ms > 0) {
        static uint64_t last_t = 0;
        if (st->now_ms >= g_timer_end_ms) {
            g_timer_idx = 0; g_timer_end_ms = 0;
            storybook_stop_audio();
            /* 定时息屏前仅恢复 st->brightness，不写 sysfs 避免息屏前亮屏爆闪 */
            if (g_night_dim && g_saved_bri > 0) {
                st->brightness = g_saved_bri;
                g_night_dim = 0;
                g_saved_bri = -1;
            }
            app_enter_sleep(st);
        } else if (st->now_ms - last_t >= 5000) {
            last_t = st->now_ms;
            st->need_redraw = 1;
        }
    }
}

static void sb_turn_page(int dir) {
    if (g_view_cnt <= 0) return;
    const StoryBook *bk = &g_books[g_view[g_book_pos]];
    int was_playing = (g_play_state == 1);
    storybook_stop_audio();
    int next = g_page_idx + dir;
    if (next < 0) {
        g_book_pos = (g_book_pos - 1 + g_view_cnt) % g_view_cnt;
        g_page_idx = g_books[g_view[g_book_pos]].page_cnt - 1;
    } else if (next >= bk->page_cnt) {
        g_book_pos = (g_book_pos + 1) % g_view_cnt;
        g_page_idx = 0;
    } else {
        g_page_idx = next;
    }
    if (was_playing) sb_start_play();
}

void storybook_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type == TOUCH_SWIPE_LEFT) { sb_turn_page(1); st->need_redraw = 1; return; }
    if (ev->type == TOUCH_SWIPE_RIGHT) { sb_turn_page(-1); st->need_redraw = 1; return; }
    if (ev->type != TOUCH_TAP) return;
    int prev_bri = st->brightness;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) {
        if (st->screen != SCREEN_STORYBOOK) {
            storybook_on_leave(st);
        } else if (g_night_dim && st->brightness != prev_bri) {
            /* 点顶栏太阳手动调亮度时取消柔光标志，避免离页误还原回旧亮度 */
            g_night_dim = 0;
            g_saved_bri = -1;
        }
        return;
    }

    SbLayout L;
    get_sb_layout(&L);

    if (rect_contains(L.seg_tab, ev->x, ev->y)) {
        int nt = (ev->x < L.seg_tab.x + L.seg_tab.w / 2) ? 0 : 1;
        if (nt != g_tab) {
            storybook_stop_audio();
            g_tab = nt;
            if (g_tab == 0) sb_restore_dim(st);
            sb_rebuild_view();
        }
        st->need_redraw = 1; return;
    }

    if (rect_contains(L.btn_sub1, ev->x, ev->y)) {
        if (g_tab == 0) {
            storybook_stop_audio();
            g_grade_filter = (g_grade_filter + 1) % 4;
            sb_rebuild_view();
        } else {
            g_timer_idx = (g_timer_idx + 1) % 4;
            g_timer_end_ms = g_timer_idx ? (st->now_ms + (uint64_t)g_timer_mins[g_timer_idx] * 60000ULL) : 0;
        }
        st->need_redraw = 1; return;
    }

    if (rect_contains(L.btn_sub2, ev->x, ev->y)) {
        if (g_tab == 0 && g_view_cnt > 0) {
            /* 单页慢速跟读本页英文 */
            storybook_stop_audio();
            sb_load_studio();
            const StoryBook *bk = &g_books[g_view[g_book_pos]];
            int pidx = (g_page_idx < bk->page_cnt) ? g_page_idx : 0;
            char u[512], fbu[512], c[160];
            sb_make_tts(bk->pages[pidx].en_text, 0, 1, 0, u, sizeof(u), fbu, sizeof(fbu), c, sizeof(c));
            sound_fx_play_mp3_url_fb(u, fbu[0] ? fbu : NULL, c);
            g_single_check = 1;
            sb_set_msg("单页慢读中");
        } else if (g_tab == 1) {
            if (!g_night_dim) { g_saved_bri = st->brightness; app_set_brightness(st, 120); g_night_dim = 1; }
            else { sb_restore_dim(st); }
        }
        st->need_redraw = 1; return;
    }

    if (rect_contains(L.btn_book, ev->x, ev->y) && g_view_cnt > 0) {
        storybook_stop_audio();
        g_book_pos = (g_book_pos + 1) % g_view_cnt;
        g_page_idx = 0;
        st->need_redraw = 1; return;
    }

    if (rect_contains(L.bot[0], ev->x, ev->y)) { sb_turn_page(-1); }
    else if (rect_contains(L.bot[1], ev->x, ev->y) || rect_contains(L.pic_box, ev->x, ev->y)) {
        if (g_play_state == 1) { g_play_state = 2; sound_fx_stop(); sb_set_msg("已暂停"); }
        else if (g_play_state == 2) { g_play_state = 1; sb_set_msg("继续朗读"); }
        else { sb_start_play(); }
    } else if (rect_contains(L.bot[2], ev->x, ev->y)) { g_slow_mode = !g_slow_mode; }
    else if (rect_contains(L.bot[3], ev->x, ev->y)) { g_bilingual = !g_bilingual; }
    else if (rect_contains(L.bot[4], ev->x, ev->y)) { sb_turn_page(1); }
    st->need_redraw = 1;
}

void storybook_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, g_tab == 1 ? "绘本故事 · 晚安伴读" : "绘本故事 · 英语绘本", 1);

    SbLayout L;
    get_sb_layout(&L);

    const char *tabs[2] = {"英语绘本", "睡前故事"};
    ui_segmented(L.seg_tab, tabs, 2, g_tab, 15);

    if (g_tab == 0) {
        static const char *g_lbls[4] = {"1-3年级", "仅1年级", "仅2年级", "仅3年级"};
        ui_btn(L.btn_sub1, g_lbls[g_grade_filter], UI_BTN_GHOST, 0, 14);
        ui_btn(L.btn_sub2, "复读本页", UI_BTN_QUIET, 0, 14);
    } else {
        char tlbl[32];
        if (g_timer_idx == 0) snprintf(tlbl, sizeof(tlbl), "睡眠定时:关");
        else {
            uint64_t rem = (g_timer_end_ms > st->now_ms) ? (g_timer_end_ms - st->now_ms) / 1000 : 0;
            snprintf(tlbl, sizeof(tlbl), "息屏 %02u:%02u", (unsigned)(rem / 60), (unsigned)(rem % 60));
        }
        ui_btn(L.btn_sub1, tlbl, g_timer_idx ? UI_BTN_PRIMARY : UI_BTN_GHOST, 0, 13);
        ui_btn(L.btn_sub2, g_night_dim ? "柔光护眼 开" : "柔光护眼",
               g_night_dim ? UI_BTN_PRIMARY : UI_BTN_QUIET, 0, 13);
    }
    char bbtn[32];
    snprintf(bbtn, sizeof(bbtn), "换书 (%d/%d)", g_view_cnt ? g_book_pos + 1 : 0, g_view_cnt);
    ui_btn(L.btn_book, bbtn, UI_BTN_GHOST, 0, 14);

    int bed = (g_tab == 1);
    if (bed) {
        gfx_fill_round_rect(L.stage.x, L.stage.y, L.stage.w, L.stage.h, UI_R_CARD, rgb565(20, 28, 52));
        gfx_stroke_round_rect(L.stage.x, L.stage.y, L.stage.w, L.stage.h, UI_R_CARD, 1, rgb565(56, 72, 118));
    } else {
        ui_card(L.stage, 0);
    }

    if (g_view_cnt > 0) {
        const StoryBook *bk = &g_books[g_view[g_book_pos]];
        int pidx = (g_page_idx < bk->page_cnt) ? g_page_idx : 0;
        const StoryPage *pg = &bk->pages[pidx];

        if (!sb_draw_custom_img(L.pic_box, pg->image_file)) {
            if (!g_pic_buf) g_pic_buf = (uint16_t *)malloc(SB_IMG_W * SB_IMG_H * sizeof(uint16_t));
            if (g_pic_buf && g_cached_scene == pg->scene_id && !g_pic_loaded[0] &&
                L.pic_box.w == SB_IMG_W && L.pic_box.h == SB_IMG_H) {
                gfx_blit_rgb565(L.pic_box.x, L.pic_box.y, SB_IMG_W, SB_IMG_H, g_pic_buf, SB_IMG_W, SB_IMG_H);
            } else {
                sb_draw_scene(L.pic_box, pg->scene_id);
                if (g_pic_buf && L.pic_box.w == SB_IMG_W && L.pic_box.h == SB_IMG_H) {
                    const uint16_t *sh = gfx_shadow_buf();
                    int sw = gfx_width();
                    for (int dy = 0; dy < SB_IMG_H; dy++) {
                        memcpy(g_pic_buf + dy * SB_IMG_W, sh + (L.pic_box.y + dy) * sw + L.pic_box.x, SB_IMG_W * 2);
                    }
                    g_pic_loaded[0] = '\0';
                    g_cached_scene = pg->scene_id;
                }
            }
        } else {
            g_cached_scene = -1;
        }
        gfx_stroke_round_rect(L.pic_box.x, L.pic_box.y, L.pic_box.w, L.pic_box.h, 14, 1,
                              bed ? rgb565(74, 92, 142) : UI->hairline);

        /* 页码与年级徽章 */
        char pbadge[48];
        snprintf(pbadge, sizeof(pbadge), "%d年级 · 第 %d/%d 页", bk->grade, pidx + 1, bk->page_cnt);
        Rect pb = {L.pic_box.x + 10, L.pic_box.y + L.pic_box.h - 32, 178, 24};
        gfx_fill_round_rect_alpha(pb.x, pb.y, pb.w, pb.h, 12, rgb565(12, 18, 32), 185);
        gfx_draw_text_centered(pb, pbadge, 12, rgb565(250, 246, 232));

        uint16_t c_title = bed ? rgb565(248, 212, 114) : UI->accent;
        uint16_t c_main  = bed ? rgb565(246, 240, 224) : UI->ink;
        uint16_t c_sub   = bed ? rgb565(184, 198, 228) : UI->ink_soft;
        uint16_t c_muted = bed ? rgb565(146, 166, 204) : UI->muted;

        /* 长英文书名自适应降字号 + 裁剪保护，防止超出 txt_box.w */
        int t_px = 17;
        if (gfx_measure_text(bk->title, t_px) > L.txt_box.w) t_px = 14;
        if (gfx_measure_text(bk->title, t_px) > L.txt_box.w) t_px = 12;
        gfx_set_clip(L.txt_box.x, L.txt_box.y, L.txt_box.w, 28);
        gfx_draw_text_bold(L.txt_box.x, L.txt_box.y + 2, bk->title, t_px, c_title);
        if (bk->cn_title[0]) {
            gfx_set_clip(L.txt_box.x, L.txt_box.y + 26, L.txt_box.w, 24);
            gfx_draw_text(L.txt_box.x, L.txt_box.y + 28, bk->cn_title, 12, c_muted);
        }
        gfx_reset_clip();

        Rect enb = {L.txt_box.x, L.txt_box.y + 54, L.txt_box.w, g_bilingual ? 104 : 162};
        gfx_draw_text_page(enb, pg->en_text, (int)strlen(pg->en_text), 0, 17, 6, c_main);

        if (g_bilingual && pg->cn_text[0]) {
            Rect cnb = {L.txt_box.x, L.txt_box.y + 160, L.txt_box.w, 66};
            gfx_draw_text_page(cnb, pg->cn_text, (int)strlen(pg->cn_text), 0, 13, 4, c_sub);
        }

        char msg_copy[64];
        pthread_mutex_lock(&g_sb_lock);
        snprintf(msg_copy, sizeof(msg_copy), "%s", g_play_msg);
        pthread_mutex_unlock(&g_sb_lock);

        char foot[128];
        uint16_t c_foot = c_title;
        if (g_play_state == 1) {
            snprintf(foot, sizeof(foot), "[朗读] %s (%s)", msg_copy, g_play_part ? "中文伴读" : "英文朗读");
        } else if (g_play_state == 2) {
            snprintf(foot, sizeof(foot), "[暂停] %s (%s)", msg_copy[0] ? msg_copy : "已暂停", g_play_part ? "中文伴读" : "英文朗读");
        } else if (msg_copy[0]) {
            snprintf(foot, sizeof(foot), "%s", msg_copy);
            if (strncmp(msg_copy, "朗读失败", 12) == 0) c_foot = rgb565(228, 86, 72);
        } else if (pg->vocab[0]) {
            snprintf(foot, sizeof(foot), "词卡: %s", pg->vocab);
        } else {
            snprintf(foot, sizeof(foot), "点画面或「朗读」开始伴读");
        }
        gfx_set_clip(L.txt_box.x, L.txt_box.y + L.txt_box.h - 26, L.txt_box.w, 26);
        gfx_draw_text(L.txt_box.x, L.txt_box.y + L.txt_box.h - 24, foot, 12, c_foot);
        gfx_reset_clip();
    }

    ui_btn(L.bot[0], "上一页", UI_BTN_GHOST, 0, 14);
    ui_btn(L.bot[1], g_play_state == 1 ? "暂停朗读" : (g_play_state == 2 ? "继续朗读" : "开始朗读"),
           UI_BTN_PRIMARY, 0, 14);
    ui_btn(L.bot[2], g_slow_mode ? "语速:慢" : "语速:中", UI_BTN_QUIET, 0, 14);
    ui_btn(L.bot[3], g_bilingual ? "双语:开" : "纯英文", UI_BTN_QUIET, 0, 14);
    ui_btn(L.bot[4], "下一页", UI_BTN_GHOST, 0, 14);
}
