#include "apps.h"
#include "sound_fx.h"
#include "voice_hud.h"

#include <dirent.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int gfx_scale_font_px(int px);

#define MAX_BOOKS 16
#define MAX_PAGES 512
#define BOOK_MAX_BYTES (512 * 1024)

typedef struct {
    char title[64];
    char path[256];
    const char *builtin_text;
} BookEntry;

static const char *s_sample_book_1 =
    "智伴 1X 开源桌面指南\n\n"
    "欢迎使用智伴 1X 自定义触控桌面！这台机器搭载了 Actions 四核 ARM Cortex-A5 处理器，"
    "配备 480×800 电容触摸屏、三轴重力传感器、双麦克风阵列与 4000mAh 电池。\n\n"
    "【如何使用电子书】\n"
    "1. 在屏幕左侧点击，或向右滑动，可以翻到上一页。\n"
    "2. 在屏幕右侧点击，或向左滑动，可以翻到下一页。\n"
    "3. 点击底部工具栏的「字号」可切换 小 / 中 / 大 三档字体。\n"
    "4. 点击「主题」可切换 护眼纸色 / 日间白 / 夜间暗色 模式。\n"
    "5. 点击「换书」可在内置示例与 U 盘目录的图书间切换。\n\n"
    "【如何放入自己的电子书】\n"
    "只需将 UTF-8 编码的 .txt 文本文件放到机器人的 /mnt/udisk/books/ 目录下，"
    "重新打开电子书界面即可自动扫描并阅读。/mnt/udisk 拥有约 55MB 可用空间，"
    "足够存放数十部中文长篇小说。\n\n"
    "【后续扩展方向】\n"
    "还可以结合小智 AI 语音助手，实现“用语音搜书并投屏阅读”、“朗读当前段落”等更有趣的玩法。";

static const char *s_sample_book_2 =
    "《小王子》节选（圣埃克苏佩里）\n\n"
    "我曾认真地思考过丛林中的历险，然后用彩色铅笔画出了我的第一幅画。"
    "我把这幅杰作拿给大人们看，问他们我的画是不是让他们感到害怕。\n\n"
    "他们回答说：“一顶帽子有什么好怕的？”\n\n"
    "我画的根本不是帽子，而是一条正在消化一头大象的蟒蛇。"
    "于是我把蟒蛇肚子里的东西也画了出来，好让大人们能看明白。大人们总是需要别人给他们解释。\n\n"
    "所有的大人都曾经是小孩，虽然只有少数人记得这一点。\n\n"
    "如果你对大人们说：“我看到一幢用玫瑰色的砖盖起来的房子，它的窗户上有天竺葵，屋顶上还有鸽子……”"
    "他们怎么也想象不出这种房子有多么好。必须对他们说：“我看见了一幢价值十万法郎的房子。”"
    "那么他们就会惊叫道：“多么漂亮的房子啊！”\n\n"
    "“看吧，”狐狸说，“正是你为你的玫瑰花费的时间，才使你的玫瑰变得如此重要。”\n"
    "人们已经忘记了这个道理，但是你不应该忘记。你对你驯服了的东西永远负有责任。你要对你的玫瑰负责。";

static BookEntry g_books[MAX_BOOKS];
static int g_book_count = 0;
static int g_book_idx = 0;

static char *g_text = NULL;
static int g_text_len = 0;
static int g_text_owned = 0;

static int g_page_offsets[MAX_PAGES];
static int g_page_count = 1;
static int g_cur_page = 0;

static int g_font_idx = 1; /* 0=26, 1=30, 2=36 */
static const int g_font_sizes[3] = {26, 30, 36};
static int g_theme = 0; /* 0=sepia, 1=day, 2=night */

static int g_layout_w = 0;
static int g_layout_h = 0;
static int g_layout_aw = 0;
static int g_layout_ah = 0;
static int g_layout_font = -1;

void ebook_tts_stop(void);

static void free_current_text(void) {
    if (g_text && g_text_owned) {
        free(g_text);
    }
    g_text = NULL;
    g_text_len = 0;
    g_text_owned = 0;
}

static void scan_books(void) {
    g_book_count = 0;

    /* 扫描用户图书，为内置 2 本示例书预留空间并过滤 macOS ._* 隐藏文件 */
    const char *dirs[3] = {"/mnt/udisk/books", "/mnt/card/books", "/mnt/card"};
    int max_user = MAX_BOOKS - 2;
    for (int di = 0; di < 3; di++) {
        DIR *d = opendir(dirs[di]);
        if (!d) continue;
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && g_book_count < max_user) {
            if (ent->d_name[0] == '.') continue;
            size_t n = strlen(ent->d_name);
            if (n > 4 && strcasecmp(ent->d_name + n - 4, ".txt") == 0) {
                snprintf(g_books[g_book_count].title, 64, "%.*s", (int)(n - 4 > 60 ? 60 : n - 4), ent->d_name);
                snprintf(g_books[g_book_count].path, 256, "%s/%s", dirs[di], ent->d_name);
                g_books[g_book_count].builtin_text = NULL;
                g_book_count++;
            }
        }
        closedir(d);
    }

    if (g_book_count < MAX_BOOKS) {
        snprintf(g_books[g_book_count].title, 64, "智伴1X改造手册");
        g_books[g_book_count].path[0] = '\0';
        g_books[g_book_count].builtin_text = s_sample_book_1;
        g_book_count++;
    }
    if (g_book_count < MAX_BOOKS) {
        snprintf(g_books[g_book_count].title, 64, "小王子 (节选)");
        g_books[g_book_count].path[0] = '\0';
        g_books[g_book_count].builtin_text = s_sample_book_2;
        g_book_count++;
    }
    if (g_book_idx >= g_book_count) g_book_idx = 0;
}

static size_t trim_utf8_tail(const char *buf, size_t len) {
    if (len == 0) return 0;
    size_t i = len;
    /* 回退末尾连续的 UTF-8 续字节 (10xxxxxx) */
    while (i > 0 && ((uint8_t)buf[i - 1] & 0xC0) == 0x80) i--;
    if (i == 0) return 0;
    uint8_t lead = (uint8_t)buf[i - 1];
    size_t expected = 1;
    if ((lead & 0x80) == 0) expected = 1;
    else if ((lead & 0xE0) == 0xC0) expected = 2;
    else if ((lead & 0xF0) == 0xE0) expected = 3;
    else if ((lead & 0xF8) == 0xF0) expected = 4;
    else return i - 1;
    if (len - (i - 1) < expected) return i - 1;
    return len;
}

static void load_book(int idx) {
    ebook_tts_stop();
    if (g_book_count <= 0) {
        free_current_text();
        g_text = (char *)"暂无可读图书";
        g_text_len = (int)strlen(g_text);
        g_text_owned = 0;
        g_cur_page = 0;
        g_layout_w = 0;
        return;
    }
    if (idx < 0 || idx >= g_book_count) idx = 0;
    g_book_idx = idx;
    free_current_text();
    g_cur_page = 0;
    g_layout_w = 0;

    const BookEntry *b = &g_books[idx];
    if (b->builtin_text) {
        g_text = (char *)b->builtin_text;
        g_text_len = (int)strlen(b->builtin_text);
        g_text_owned = 0;
        return;
    }

    FILE *f = fopen(b->path, "rb");
    if (!f) {
        g_text = (char *)"无法打开图书文件";
        g_text_len = (int)strlen(g_text);
        g_text_owned = 0;
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    int truncated = 0;
    if (sz <= 0) sz = 0;
    if (sz > BOOK_MAX_BYTES) { sz = BOOK_MAX_BYTES; truncated = 1; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        g_text = (char *)"内存不足，无法加载该图书文件";
        g_text_len = (int)strlen(g_text);
        g_text_owned = 0;
        return;
    }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (truncated) rd = trim_utf8_tail(buf, rd);
    buf[rd] = '\0';
    if (rd == 0) {
        free(buf);
        g_text = (char *)"图书文件为空";
        g_text_len = (int)strlen(g_text);
        g_text_owned = 0;
        return;
    }
    g_text = buf;
    g_text_len = (int)rd;
    g_text_owned = 1;
    /* Skip UTF-8 BOM */
    if (g_text_len >= 3 && (uint8_t)g_text[0] == 0xEF &&
        (uint8_t)g_text[1] == 0xBB && (uint8_t)g_text[2] == 0xBF) {
        memmove(g_text, g_text + 3, (size_t)(g_text_len - 2));
        g_text_len -= 3;
    }
}

void ebook_open_file(const char *path) {
    if (!path || !path[0]) return;
    scan_books();
    for (int i = 0; i < g_book_count; i++) {
        if (strcmp(g_books[i].path, path) == 0) {
            load_book(i);
            return;
        }
    }
    int slot = (g_book_count < MAX_BOOKS) ? g_book_count++ : (MAX_BOOKS - 1);
    const char *slash = strrchr(path, '/');
    snprintf(g_books[slot].title, 64, "%s", slash ? slash + 1 : path);
    snprintf(g_books[slot].path, 256, "%s", path);
    g_books[slot].builtin_text = NULL;
    load_book(slot);
}

static int measure_char_adv(const char *cur, const char *next, uint32_t cp, int px, int spx) {
    char buf[8];
    if (cp == '\t') {
        buf[0] = ' ';
        buf[1] = '\0';
    } else {
        size_t n = (size_t)(next - cur);
        if (n == 0 || n >= sizeof(buf)) return spx / 2;
        memcpy(buf, cur, n);
        buf[n] = '\0';
    }
    int w = gfx_measure_text(buf, px);
    return w > 0 ? w : (spx / 2);
}

static void paginate_if_needed(Rect area, int px, int spacing) {
    int w = gfx_width(), h = gfx_height();
    if (g_layout_w == w && g_layout_h == h &&
        g_layout_aw == area.w && g_layout_ah == area.h &&
        g_layout_font == px && g_page_count > 0) {
        return;
    }
    g_layout_w = w;
    g_layout_h = h;
    g_layout_aw = area.w;
    g_layout_ah = area.h;
    g_layout_font = px;
    g_page_count = 0;

    if (!g_text || g_text_len <= 0) {
        g_page_offsets[0] = 0;
        g_page_count = 1;
        g_cur_page = 0;
        return;
    }

    /* 使用 gfx_scale_font_px(px) 与 gfx_measure_text，确保分页测量与 gfx_draw_text_page 100% 同源 */
    int spx = gfx_scale_font_px(px);
    if (spx <= 0) spx = px;
    int line_h = spx + spacing;
    int offset = 0;
    while (offset < g_text_len && g_page_count < MAX_PAGES) {
        g_page_offsets[g_page_count++] = offset;
        const char *p = g_text + offset;
        const char *end = g_text + g_text_len;
        int cy = area.y;
        int cx = area.x;
        int max_x = area.x + area.w;
        int max_y = area.y + area.h;

        while (p < end) {
            if (cy + spx > max_y) break;
            const char *cur = p;
            uint32_t cp = utf8_next(&p, end);
            if (!cp) break;
            if (cp == '\r') continue;
            if (cp == '\n') {
                cx = area.x;
                cy += line_h;
                continue;
            }
            int adv = measure_char_adv(cur, p, cp, px, spx);
            if (cx + adv > max_x && cx > area.x) {
                p = cur;
                cx = area.x;
                cy += line_h;
                continue;
            }
            cx += adv;
        }
        int next_off = (int)(p - g_text);
        if (next_off <= offset) next_off = offset + 1;
        offset = next_off;
    }
    if (g_page_count == 0) {
        g_page_offsets[0] = 0;
        g_page_count = 1;
    }
    if (g_cur_page >= g_page_count) g_cur_page = g_page_count - 1;
}

/* ================== Auto reading (TTS) ================== */
#define TTS_OFF     0
#define TTS_READING 1
#define TTS_PAUSED  2
#define TTS_MAX_CHUNKS 96
#define TTS_MAX_CHARS  34

static volatile int g_tts_state = TTS_OFF;
static volatile int g_tts_gen = 0;
static volatile int g_tts_page = 0;
static volatile int g_tts_chunk = 0;
static volatile int g_tts_chunk_total = 0;
static volatile int g_tts_dirty = 0;
static volatile int g_tts_start_page = 0;
static char g_tts_msg[64] = "";
static uint64_t g_tts_ui_ms = 0;
static char g_tts_studio[160] = ""; /* 电脑端朗读服务，如 http://192.168.31.10:3001 */
static pthread_t g_tts_thread;
static int g_tts_thread_alive = 0;

static int tts_gen_ok(int gen) { return g_tts_gen == gen; }

static void tts_urlenc(const char *s, int len, char *dst, size_t cap);

/* 读取 /mnt/udisk/studio.conf 里的 STUDIO_URL，用作朗读引擎 */
static void tts_load_studio(void) {
    g_tts_studio[0] = '\0';
    FILE *f = fopen("/mnt/udisk/studio.conf", "r");
    if (!f) return;
    char line[192];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "STUDIO_URL=", 11) != 0) continue;
        char *v = line + 11;
        char *nl = strpbrk(v, "\r\n \t");
        if (nl) *nl = '\0';
        if (strncmp(v, "http://", 7) != 0) continue;
        size_t l = strlen(v);
        while (l > 0 && v[l - 1] == '/') v[--l] = '\0';
        snprintf(g_tts_studio, sizeof(g_tts_studio), "%s", v);
    }
    fclose(f);
}

/* 统一拼出朗读请求：优先电脑端合成（音质好、无生字限制），失败再走词典发音 */
static void tts_make_request(const char *text, int len, int *is_zh_out,
                             char *url, size_t urlcap,
                             char *cache, size_t cachecap) {
    char enc[360];
    int is_zh = 0;
    for (int i = 0; i < len; i++) {
        if ((unsigned char)text[i] >= 0xE0) { is_zh = 1; break; }
    }
    if (is_zh_out) *is_zh_out = is_zh;
    tts_urlenc(text, len, enc, sizeof(enc));

    int use_studio = 0;
    if (g_tts_studio[0]) {
        snprintf(url, urlcap, "%s/api/tts?text=%s&lang=%s",
                 g_tts_studio, enc, is_zh ? "zh" : "en");
        use_studio = 1;
    } else if (is_zh) {
        snprintf(url, urlcap, "http://dict.youdao.com/dictvoice?audio=%s&le=zh", enc);
    } else {
        snprintf(url, urlcap, "http://dict.youdao.com/dictvoice?audio=%s&type=2", enc);
    }

    unsigned int h = 2166136261u;
    for (int i = 0; i < len; i++) {
        h ^= (unsigned char)text[i];
        h *= 16777619u;
    }
    snprintf(cache, cachecap, "/mnt/udisk/tts_cache/eb_%c%08x.mp3",
             use_studio ? 's' : 'y', h);
}

typedef struct {
    char text[TTS_MAX_CHARS * 3 + 4];
    int gen;
} TtsPrefetchArg;

static void *tts_prefetch_thread(void *arg) {
    TtsPrefetchArg *pa = (TtsPrefetchArg *)arg;
    usleep(30000);
    if (tts_gen_ok(pa->gen)) {
        char url[480], cache[128];
        tts_make_request(pa->text, (int)strlen(pa->text), NULL, url, sizeof(url), cache, sizeof(cache));
        if (access(cache, R_OK) != 0) {
            sound_fx_fetch_mp3(url, cache);
        }
    }
    free(pa);
    return NULL;
}

/* 预取下一句，让用户基本感觉不到换句的空隙 */
static void tts_prefetch_next(int gen, const char *text, int len) {
    if (!text || len <= 0 || len > (int)sizeof(((TtsPrefetchArg *)0)->text) - 1) return;
    char url[480], cache[128];
    tts_make_request(text, len, NULL, url, sizeof(url), cache, sizeof(cache));
    if (access(cache, R_OK) == 0) return; /* 本地已缓存，跳过预取线程 */

    TtsPrefetchArg *pa = (TtsPrefetchArg *)calloc(1, sizeof(TtsPrefetchArg));
    if (!pa) return;
    memcpy(pa->text, text, (size_t)len);
    pa->text[len] = '\0';
    pa->gen = gen;

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, tts_prefetch_thread, pa) != 0) {
        free(pa);
    }
    pthread_attr_destroy(&attr);
}

static void tts_urlenc(const char *s, int len, char *dst, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    if (!cap) return;
    size_t j = 0;
    const char *p = s ? s : "";
    const char *end = p + (len > 0 ? len : 0);
    while (p < end) {
        const char *cur = p;
        utf8_next(&p, end);
        size_t clen = (size_t)(p - cur);
        size_t need = 0;
        for (size_t k = 0; k < clen; k++) {
            unsigned char c = (unsigned char)cur[k];
            need += ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') ? 1 : 3;
        }
        if (j + need >= cap) break;
        for (size_t k = 0; k < clen; k++) {
            unsigned char c = (unsigned char)cur[k];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                c == '-' || c == '_' || c == '.') {
                dst[j++] = (char)c;
            } else {
                dst[j++] = '%';
                dst[j++] = hex[(c >> 4) & 0xF];
                dst[j++] = hex[c & 0xF];
            }
        }
    }
    dst[j] = '\0';
}

/* Split one page into speakable sentences */
static int tts_chunks_for_page(int page, int *offs, int *lens, int max) {
    if (!g_text || g_text_len <= 0 || page < 0 || page >= g_page_count) return 0;
    int start = g_page_offsets[page];
    int end = (page + 1 < g_page_count) ? g_page_offsets[page + 1] : g_text_len;
    if (start < 0) start = 0;
    if (end > g_text_len) end = g_text_len;

    const char *p = g_text + start;
    const char *pend = g_text + end;
    int n = 0;
    while (p < pend && n < max) {
        while (p < pend && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++;
        if (p >= pend) break;
        const char *cs = p;
        int cps = 0;
        while (p < pend) {
            uint32_t cp = utf8_next(&p, pend);
            if (!cp) break;
            cps++;
            int hard = (cp == 0x3002 || cp == 0xFF01 || cp == 0xFF1F || cp == 0xFF1B ||
                        cp == '!' || cp == '?' || cp == ';' || cp == '.');
            int soft = (cp == '\n' || cp == '\r' || cp == 0xFF0C || cp == 0x3001);
            if (hard) break;
            if (soft && cps >= 12) break;
            if (cps >= TTS_MAX_CHARS) break;
        }
        const char *ce = p;
        while (ce > cs) {
            char c = ce[-1];
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') ce--;
            else break;
        }
        if (ce > cs && p > cs) {
            offs[n] = (int)(cs - g_text);
            lens[n] = (int)(ce - cs);
            n++;
        }
        if (p <= cs) p = cs + 1;
    }
    return n;
}

/* 返回: 1=播完 0=中止 2=已暂停 -1=网络/解码失败 */
static int tts_play_chunk(int gen, const char *text, int len) {
    char url[480], cache[128];
    tts_make_request(text, len, NULL, url, sizeof(url), cache, sizeof(cache));

    for (int i = 0; i < 80; i++) {
        if (!tts_gen_ok(gen) || voice_hud_is_session_busy()) return 0;
        if (g_tts_state == TTS_PAUSED) return 2;
        if (!sound_fx_is_busy()) break;
        usleep(40000);
    }
    if (!tts_gen_ok(gen) || voice_hud_is_session_busy()) return 0;
    if (g_tts_state == TTS_PAUSED) return 2;

    sound_fx_play_mp3_url(url, cache);

    int saw_busy = 0;
    for (int i = 0; i < 1200; i++) {
        usleep(40000);
        if (!tts_gen_ok(gen) || voice_hud_is_session_busy()) return 0;
        if (g_tts_state == TTS_PAUSED) return 2;
        if (sound_fx_is_busy()) {
            saw_busy = 1;
        } else if (saw_busy) {
            if (sound_fx_last_failed()) return -1;
            usleep(80000);
            if (!tts_gen_ok(gen) || voice_hud_is_session_busy()) return 0;
            if (g_tts_state == TTS_PAUSED) return 2;
            return 1;
        } else {
            if (sound_fx_last_failed()) return -1;
            if (i >= 65) return -1; /* ~2.6s 无响应判下载失败 */
        }
    }
    return 1;
}

static void *tts_worker(void *arg) {
    int gen = (int)(intptr_t)arg;
    int page = g_tts_start_page;
    int offs[TTS_MAX_CHUNKS], lens[TTS_MAX_CHUNKS];
    int total = tts_chunks_for_page(page, offs, lens, TTS_MAX_CHUNKS);
    int idx = 0;
    int fail_streak = 0;
    int aborted_by_net = 0;

    while (tts_gen_ok(gen)) {
        if (g_tts_state == TTS_PAUSED) {
            usleep(40000);
            continue;
        }
        if (g_tts_state != TTS_READING) break;
        if (idx >= total) {
            if (page + 1 >= g_page_count) break; /* finished the whole book */
            page++;
            g_tts_page = page;
            total = tts_chunks_for_page(page, offs, lens, TTS_MAX_CHUNKS);
            idx = 0;
            g_tts_dirty = 1;
            continue;
        }
        g_tts_chunk = idx;
        g_tts_chunk_total = total;
        g_tts_dirty = 1;
        if (lens[idx] <= 0) { idx++; continue; }
        if (idx + 1 < total) {
            tts_prefetch_next(gen, g_text + offs[idx + 1], lens[idx + 1]);
        } else if (page + 1 < g_page_count) {
            int noffs[1], nlens[1];
            if (tts_chunks_for_page(page + 1, noffs, nlens, 1) == 1) {
                tts_prefetch_next(gen, g_text + noffs[0], nlens[0]);
            }
        }
        int rc = tts_play_chunk(gen, g_text + offs[idx], lens[idx]);
        if (rc == 2) continue; /* 暂停后停留在当前句，恢复后重读 */
        if (rc == 0) break;
        if (rc == -1) {
            fail_streak++;
            if (fail_streak >= 2) {
                aborted_by_net = 1;
                break;
            }
        } else {
            fail_streak = 0;
        }
        idx++;
    }

    if (tts_gen_ok(gen)) {
        g_tts_state = TTS_OFF;
        g_tts_chunk = 0;
        g_tts_chunk_total = 0;
        if (aborted_by_net) snprintf(g_tts_msg, sizeof(g_tts_msg), "请检查网络或配置 Studio");
        else snprintf(g_tts_msg, sizeof(g_tts_msg), "朗读结束");
        g_tts_dirty = 1;
    }
    return NULL;
}

static void ebook_tts_start(void) {
    if (!g_text || g_text_len <= 0) return;
    ebook_tts_stop();
    tts_load_studio();
    g_tts_gen++;
    g_tts_start_page = g_cur_page;
    g_tts_page = g_cur_page;
    g_tts_chunk = 0;
    g_tts_chunk_total = 0;
    g_tts_state = TTS_READING;
    snprintf(g_tts_msg, sizeof(g_tts_msg), "朗读中");
    g_tts_dirty = 1;

    if (pthread_create(&g_tts_thread, NULL, tts_worker, (void *)(intptr_t)g_tts_gen) == 0) {
        g_tts_thread_alive = 1;
    } else {
        g_tts_state = TTS_OFF;
        snprintf(g_tts_msg, sizeof(g_tts_msg), "朗读启动失败");
    }
}

void ebook_tts_stop(void) {
    g_tts_gen++;
    g_tts_state = TTS_OFF;
    sound_fx_stop();
    if (g_tts_thread_alive) {
        pthread_join(g_tts_thread, NULL);
        g_tts_thread_alive = 0;
    }
    g_tts_chunk = 0;
    g_tts_chunk_total = 0;
    g_tts_msg[0] = '\0';
    g_tts_dirty = 1;
}

static void ebook_tts_toggle(void) {
    if (g_tts_state == TTS_READING) {
        g_tts_state = TTS_PAUSED;
        sound_fx_stop();
        snprintf(g_tts_msg, sizeof(g_tts_msg), "已暂停");
        g_tts_dirty = 1;
    } else if (g_tts_state == TTS_PAUSED) {
        g_tts_state = TTS_READING;
        snprintf(g_tts_msg, sizeof(g_tts_msg), "朗读中");
        g_tts_dirty = 1;
    } else {
        ebook_tts_start();
    }
}

static void get_rects(Rect *text_area, Rect *btn_prev, Rect *btn_tts, Rect *btn_font,
                      Rect *btn_theme, Rect *btn_book, Rect *btn_next) {
    int w = gfx_width(), h = gfx_height();
    /* 底部留足 24px 给页码/朗读状态条，彻底杜绝与正文和底部按钮重叠 */
    *text_area = (Rect){18, TOPBAR_H + 10, w - 36, h - TOPBAR_H - 104};
    int y = h - 60;
    int gap = 10;
    int bw = (w - 28 - gap * 5) / 6;
    int bh = 52;
    *btn_prev  = (Rect){14, y, bw, bh};
    *btn_tts   = (Rect){14 + (bw + gap) * 1, y, bw, bh};
    *btn_font  = (Rect){14 + (bw + gap) * 2, y, bw, bh};
    *btn_theme = (Rect){14 + (bw + gap) * 3, y, bw, bh};
    *btn_book  = (Rect){14 + (bw + gap) * 4, y, bw, bh};
    *btn_next  = (Rect){14 + (bw + gap) * 5, y, bw, bh};
}

void ebook_init(void) {
    scan_books();
    load_book(0);
}

void ebook_reload(void) {
    char prev_path[256] = "";
    if (g_book_count > 0 && g_book_idx >= 0 && g_book_idx < g_book_count) {
        snprintf(prev_path, sizeof(prev_path), "%s", g_books[g_book_idx].path);
    }
    scan_books();
    int found = 0;
    if (prev_path[0]) {
        for (int i = 0; i < g_book_count; i++) {
            if (strcmp(g_books[i].path, prev_path) == 0) { found = i; break; }
        }
    }
    load_book(found);
}

void ebook_shutdown(void) {
    ebook_tts_stop();
    free_current_text();
}

void ebook_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type == TOUCH_SWIPE_LEFT) {
        ebook_tts_stop();
        if (g_cur_page + 1 < g_page_count) {
            g_cur_page++;
            st->need_redraw = 1;
        }
        return;
    }
    if (ev->type == TOUCH_SWIPE_RIGHT) {
        ebook_tts_stop();
        if (g_cur_page > 0) {
            g_cur_page--;
            st->need_redraw = 1;
        }
        return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) {
        if (st->screen == SCREEN_HOME) ebook_tts_stop();
        return;
    }

    Rect text_area, b_prev, b_tts, b_font, b_theme, b_book, b_next;
    get_rects(&text_area, &b_prev, &b_tts, &b_font, &b_theme, &b_book, &b_next);

    if (rect_contains(b_prev, ev->x, ev->y)) {
        ebook_tts_stop();
        if (g_cur_page > 0) g_cur_page--;
        st->need_redraw = 1;
    } else if (rect_contains(b_next, ev->x, ev->y)) {
        ebook_tts_stop();
        if (g_cur_page + 1 < g_page_count) g_cur_page++;
        st->need_redraw = 1;
    } else if (rect_contains(b_tts, ev->x, ev->y)) {
        ebook_tts_toggle();
        st->need_redraw = 1;
    } else if (rect_contains(b_font, ev->x, ev->y)) {
        ebook_tts_stop();
        g_font_idx = (g_font_idx + 1) % 3;
        g_layout_w = 0;
        st->need_redraw = 1;
    } else if (rect_contains(b_theme, ev->x, ev->y)) {
        g_theme = (g_theme + 1) % 3;
        st->need_redraw = 1;
    } else if (rect_contains(b_book, ev->x, ev->y)) {
        ebook_tts_stop();
        scan_books();
        if (g_book_count > 0) load_book((g_book_idx + 1) % g_book_count);
        st->need_redraw = 1;
    } else if (rect_contains(text_area, ev->x, ev->y)) {
        ebook_tts_stop();
        if (ev->x < gfx_width() / 2) {
            if (g_cur_page > 0) g_cur_page--;
        } else {
            if (g_cur_page + 1 < g_page_count) g_cur_page++;
        }
        st->need_redraw = 1;
    }
}

void ebook_tick(AppState *st) {
    if (g_tts_dirty) {
        g_tts_dirty = 0;
        st->need_redraw = 1;
    }
    if (g_tts_state == TTS_READING && g_tts_page != g_cur_page) {
        if (g_tts_page >= 0 && g_tts_page < g_page_count) {
            g_cur_page = g_tts_page;
            st->need_redraw = 1;
        }
    }
    if (g_tts_state != TTS_OFF && st->now_ms - g_tts_ui_ms >= 900) {
        g_tts_ui_ms = st->now_ms;
        st->need_redraw = 1;
    }
}

void ebook_render(AppState *st) {
    uint16_t bg, fg, bar_bg;
    if (g_theme == 0) {
        bg = UI->bg_top;
        fg = UI->ink;
        bar_bg = bg;
    } else if (g_theme == 1) {
        bg = rgb565(252, 251, 248);
        fg = UI->ink;
        bar_bg = bg;
    } else {
        bg = rgb565(20, 22, 26);
        fg = rgb565(226, 224, 218);
        bar_bg = bg;
    }

    gfx_clear(bg);
    char title[80];
    snprintf(title, sizeof(title), "电子书 · %s",
             (g_book_count > 0 && g_book_idx < g_book_count) ? g_books[g_book_idx].title : "暂无图书");
    app_draw_topbar(st, title, 1);

    Rect text_area, b_prev, b_tts, b_font, b_theme, b_book, b_next;
    get_rects(&text_area, &b_prev, &b_tts, &b_font, &b_theme, &b_book, &b_next);

    int px = g_font_sizes[g_font_idx];
    int spacing = 10;
    paginate_if_needed(text_area, px, spacing);

    int start_off = g_page_offsets[g_cur_page];
    gfx_draw_text_page(text_area, g_text, g_text_len, start_off, px, spacing, fg);

    /* Footer bar */
    int w = gfx_width(), h = gfx_height();
    gfx_fill_rect(0, h - 62, w, 62, bar_bg);
    if (g_theme != 2) ui_hairline(0, h - 62, w);

    uint16_t hint_col = (g_theme == 2) ? rgb565(150, 146, 138) : UI->muted;
    int status_y = h - 90;
    char page_str[32];
    snprintf(page_str, sizeof(page_str), "%d / %d 页", g_cur_page + 1, g_page_count);
    gfx_draw_text(text_area.x, status_y, page_str, 13, hint_col);

    if (g_tts_state == TTS_READING) {
        char rb[64];
        snprintf(rb, sizeof(rb), "朗读中 %d/%d", g_tts_chunk + 1,
                 g_tts_chunk_total > 0 ? g_tts_chunk_total : 1);
        int tw = gfx_measure_text(rb, 13);
        gfx_draw_text(text_area.x + text_area.w - tw, status_y, rb, 13,
                      (g_theme == 2) ? COL_CYAN : rgb565(37, 99, 235));
    } else if (g_tts_msg[0]) {
        int tw = gfx_measure_text(g_tts_msg, 13);
        int mx = text_area.x + text_area.w - tw;
        if (mx < text_area.x + 140) mx = text_area.x + 140;
        gfx_set_clip(text_area.x + 140, status_y - 2, text_area.w - 140, 24);
        gfx_draw_text(mx, status_y, g_tts_msg, 13, hint_col);
        gfx_reset_clip();
    }

    const char *font_labels[3] = {"字:小", "字:中", "字:大"};
    const char *theme_labels[3] = {"护眼", "日间", "夜间"};

    ui_btn(b_prev, "上一页", UI_BTN_GHOST, 0, 17);

    const char *tts_label = "朗读";
    int tts_kind = UI_BTN_GHOST;
    if (g_tts_state == TTS_READING) { tts_label = "暂停"; tts_kind = UI_BTN_PRIMARY; }
    else if (g_tts_state == TTS_PAUSED) { tts_label = "继续"; tts_kind = UI_BTN_PRIMARY; }
    ui_btn(b_tts, tts_label, tts_kind, 0, 17);

    ui_btn(b_font, font_labels[g_font_idx], UI_BTN_GHOST, 0, 17);

    ui_btn(b_theme, theme_labels[g_theme], UI_BTN_GHOST, 0, 17);

    ui_btn(b_book, "换书", UI_BTN_GHOST, 0, 17);

    ui_btn(b_next, "下一页", UI_BTN_GHOST, 0, 17);
}
