#include "apps.h"
#include "net_http.h"
#include "sound_fx.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STUDIO_CONF_PATH "/mnt/udisk/studio.conf"
#define REC_MAX_PCM_BYTES (16000 * 2 * 10)

typedef struct {
    int cat; /* 0=Daily, 1=Dining, 2=Travel, 3=Work */
    const char *zh;
    const char *en;
    const char *key;
} PhraseItem;

static const char *g_cats[4] = {"日常交流", "点餐购物", "出行问路", "学习办公"};

static const PhraseItem g_phrases[24] = {
    {0, "你好，很高兴认识你！", "Hello, nice to meet you!", "nice_meet"},
    {0, "你今天过得怎么样？", "How are you doing today?", "how_doing"},
    {0, "非常感谢你的帮助。", "Thank you very much for your help.", "thank_help"},
    {0, "没关系，不用客气。", "You are welcome, no problem.", "no_problem"},
    {0, "请问现在几点了？", "Excuse me, what time is it now?", "what_time"},
    {0, "请再说一遍好吗？", "Could you please say that again?", "say_again"},

    {1, "请问你们这里有什么特色菜？", "What are your house specials here?", "house_special"},
    {1, "我想点一份这个，少辣谢谢。", "I would like to order this, less spicy please.", "less_spicy"},
    {1, "你好，可以帮我结账吗？", "Excuse me, may I have the bill please?", "bill_please"},
    {1, "这个多少钱？可以便宜一点吗？", "How much is this? Could it be cheaper?", "how_much"},
    {1, "请问有热茶或冰水吗？", "Do you have hot tea or ice water?", "tea_water"},
    {1, "可以帮我打包带走吗？", "Could you pack this to go please?", "to_go"},

    {2, "请问最近的地铁站怎么走？", "Excuse me, how do I get to the nearest subway?", "nearest_subway"},
    {2, "去火车站大概需要多长时间？", "How long does it take to reach the train station?", "train_time"},
    {2, "请在这附近停车就可以了。", "Please drop me off right around here.", "drop_here"},
    {2, "请问登机口是在哪一个方向？", "Which way is the boarding gate please?", "boarding_gate"},
    {2, "我在找这家酒店，能指一下路吗？", "I am looking for this hotel, can you show me?", "find_hotel"},
    {2, "我迷路了，需要一点帮助。", "I am lost and need a little help.", "i_am_lost"},

    {3, "我们十点钟开始开会吧。", "Let us start the meeting at ten o'clock.", "start_meeting"},
    {3, "这个问题我们需要再确认一下。", "We need to double check this issue.", "double_check"},
    {3, "请把文件发到我的邮箱。", "Please send the document to my email.", "send_email"},
    {3, "你的英语说得非常流利！", "Your English is really fluent!", "fluent_en"},
    {3, "今天的工作进度非常顺利。", "Today's work progress is going very smoothly.", "work_smooth"},
    {3, "祝你周末愉快，回见！", "Have a wonderful weekend, see you soon!", "good_weekend"}
};

/* Tabs: 0=Realtime Voice Translate, 1=Phrasebook, 2=Keyboard Lookup */
static int g_tab = 0;
static int g_cat = 0;
static int g_phrase_idx = 0;

/* Shared Studio endpoint & realtime voice translator state */
static char g_studio_url[128] = "";
static int g_dir_idx = 0;
static const char *g_dir_codes[4]  = {"auto", "zh2en", "en2zh", "zh2ja"};
static const char *g_dir_labels[4] = {"中<->英 自动", "中 -> 英", "英 -> 中", "中 <-> 日"};

enum { TR_IDLE = 0, TR_RECORDING = 1, TR_UPLOADING = 2 };
static volatile int g_tr_state = TR_IDLE;
static volatile int g_rec_stop_req = 0;
static volatile int g_rec_cancel = 0;
static volatile int g_rec_level = 0;
static volatile int g_rec_ms = 0;
static volatile pid_t g_cap_pid = -1;

static char g_rt_orig[384] = "";
static char g_rt_trans[384] = "";
static char g_rt_status[160] = "点击下方「开始说话」，说完自动或手动结束并同声传译";
static char g_last_tts_url[256] = "";
static uint64_t g_last_rt_anim_ms = 0;

/* Online keyboard lookup state */
static char g_input[48] = "serendipity";
static char g_result[256] = "n. 意外发现美好事物的运气，机缘巧合";
static char g_status[96] = "输入英文单词/短语后点击「翻译」即可查词朗读";
static volatile int g_querying = 0;
static int g_dirty = 0;
static pthread_mutex_t g_tlock = PTHREAD_MUTEX_INITIALIZER;

static const char *g_quick_words[6] = {"hello", "coffee", "weather", "robot", "tomorrow", "music"};
static const char *g_kb_rows[3] = {
    "QWERTYUIOP",
    "ASDFGHJKL",
    "ZXCVBNM"
};

static uint64_t tr_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static void load_studio_url(void) {
    FILE *f = fopen(STUDIO_CONF_PATH, "r");
    if (!f) return;
    char line[192];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "STUDIO_URL=", 11) == 0) {
            char *v = line + 11;
            char *nl = strpbrk(v, "\r\n \t");
            if (nl) *nl = '\0';
            if (strncmp(v, "http://", 7) == 0) {
                size_t l = strlen(v);
                while (l > 0 && v[l - 1] == '/') v[--l] = '\0';
                pthread_mutex_lock(&g_tlock);
                snprintf(g_studio_url, sizeof(g_studio_url), "%s", v);
                pthread_mutex_unlock(&g_tlock);
            }
        }
    }
    fclose(f);
}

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
            if (*p == 'n') { if (j + 1 < cap) out[j++] = ' '; }
            else if (*p == 'r' || *p == 't') { if (j + 1 < cap) out[j++] = ' '; }
            else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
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
    return 1;
}

static int json_get_ok(const char *json) {
    const char *p = strstr(json, "\"ok\"");
    if (!p) return 0;
    p += 4;
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    return strncmp(p, "true", 4) == 0;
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

/* ================== Real-Time Mic Capture + Studio Translation ================== */
static void *rec_translate_thread(void *arg) {
    int dir_idx = *(int *)arg;
    free(arg);
    const char *dir_code = g_dir_codes[(dir_idx >= 0 && dir_idx < 4) ? dir_idx : 0];

    int pfd[2];
    if (pipe(pfd) != 0) {
        pthread_mutex_lock(&g_tlock);
        snprintf(g_rt_status, sizeof(g_rt_status), "创建录音管道失败");
        g_tr_state = TR_IDLE;
        g_dirty = 1;
        pthread_mutex_unlock(&g_tlock);
        return NULL;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        pthread_mutex_lock(&g_tlock);
        snprintf(g_rt_status, sizeof(g_rt_status), "启动麦克风录音进程失败");
        g_tr_state = TR_IDLE;
        g_dirty = 1;
        pthread_mutex_unlock(&g_tlock);
        return NULL;
    }
    if (pid == 0) {
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        char *argv[] = {"mp_cli", "cap", "16000", "10", NULL};
        execv("/var/upgrade/mp_cli", argv);
        _exit(127);
    }

    close(pfd[1]);
    g_cap_pid = pid;

    uint8_t *pcm_buf = (uint8_t *)malloc(REC_MAX_PCM_BYTES);
    size_t pcm_len = 0;
    if (!pcm_buf) {
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(pfd[0]);
        g_cap_pid = -1;
        g_tr_state = TR_IDLE;
        g_dirty = 1;
        return NULL;
    }

    int flags = fcntl(pfd[0], F_GETFL, 0);
    fcntl(pfd[0], F_SETFL, flags | O_NONBLOCK);

    uint64_t t_start = tr_now_ms();
    int speech_started = 0;
    int speech_frames = 0;
    int silence_frames = 0;
    int frames_seen = 0;

    while (!g_rec_stop_req && !g_rec_cancel && pcm_len + 960 <= REC_MAX_PCM_BYTES) {
        struct pollfd fds = {pfd[0], POLLIN, 0};
        int pr = poll(&fds, 1, 60);
        if (pr < 0 && errno != EINTR) break;
        if (pr == 0) continue;

        ssize_t r = read(pfd[0], pcm_buf + pcm_len, REC_MAX_PCM_BYTES - pcm_len);
        if (r == 0) break;
        if (r < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            break;
        }

        size_t old_len = pcm_len;
        pcm_len += (size_t)r;
        g_rec_ms = (int)(tr_now_ms() - t_start);

        /* Compute loudness on latest slice (in 960-byte / 30ms steps) */
        for (size_t off = (old_len / 960) * 960; off + 960 <= pcm_len; off += 960) {
            const int16_t *sp = (const int16_t *)(pcm_buf + off);
            double sum = 0.0;
            for (int i = 0; i < 480; i++) {
                double v = (double)sp[i];
                sum += v * v;
            }
            double rms = sqrt(sum / 480.0);
            int lvl = (int)((rms / 3500.0) * 100.0);
            if (lvl > 100) lvl = 100;
            g_rec_level = lvl;

            frames_seen++;
            /* Ignore initial 250ms hardware pop (~8 frames) */
            if (frames_seen > 8) {
                if (rms > 360.0) {
                    speech_started = 1;
                    speech_frames++;
                    silence_frames = 0;
                } else if (speech_started) {
                    silence_frames++;
                    if (silence_frames >= 48 && speech_frames >= 6) {
                        g_rec_stop_req = 1;
                        break;
                    }
                }
            }
        }
    }

    /* Stop capture subprocess cleanly */
    close(pfd[0]);
    kill(pid, SIGTERM);
    for (int w = 0; w < 6; w++) {
        if (waitpid(pid, NULL, WNOHANG) > 0) {
            pid = -1;
            break;
        }
        usleep(50000);
    }
    if (pid > 0) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
    g_cap_pid = -1;
    g_rec_level = 0;

    if (g_rec_cancel || pcm_len < 6400) {
        free(pcm_buf);
        pthread_mutex_lock(&g_tlock);
        if (!g_rec_cancel) {
            snprintf(g_rt_status, sizeof(g_rt_status), "说话时间太短，请靠近顶部麦克风再说一遍");
        }
        g_tr_state = TR_IDLE;
        g_dirty = 1;
        pthread_mutex_unlock(&g_tlock);
        return NULL;
    }

    char base_url[128];
    pthread_mutex_lock(&g_tlock);
    snprintf(base_url, sizeof(base_url), "%s", g_studio_url);
    snprintf(g_rt_status, sizeof(g_rt_status), "正在上传语音并同声传译...");
    g_tr_state = TR_UPLOADING;
    g_dirty = 1;
    pthread_mutex_unlock(&g_tlock);

    if (!base_url[0]) {
        free(pcm_buf);
        pthread_mutex_lock(&g_tlock);
        snprintf(g_rt_status, sizeof(g_rt_status), "未找到 /mnt/udisk/studio.conf，请先启动电脑 Studio");
        g_tr_state = TR_IDLE;
        g_dirty = 1;
        pthread_mutex_unlock(&g_tlock);
        return NULL;
    }

    char url[256];
    snprintf(url, sizeof(url), "%s/api/translate_audio?dir=%s", base_url, dir_code);
    char resp[8192];
    int code = http_post_raw(url, "application/octet-stream", pcm_buf, pcm_len, resp, sizeof(resp));
    free(pcm_buf);

    char tts_to_play[256] = "";
    pthread_mutex_lock(&g_tlock);
    if (code == 200 && json_get_ok(resp)) {
        json_get_string(resp, "original", g_rt_orig, sizeof(g_rt_orig));
        json_get_string(resp, "translated", g_rt_trans, sizeof(g_rt_trans));
        json_get_string(resp, "tts_url", g_last_tts_url, sizeof(g_last_tts_url));
        snprintf(tts_to_play, sizeof(tts_to_play), "%s", g_last_tts_url);
        snprintf(g_rt_status, sizeof(g_rt_status), "同声传译完成，正在播报译文");
    } else if (code == 200) {
        char err[160];
        json_get_string(resp, "error", err, sizeof(err));
        snprintf(g_rt_status, sizeof(g_rt_status), "%s", err[0] ? err : "实时翻译未返回有效结果");
    } else {
        snprintf(g_rt_status, sizeof(g_rt_status), "无法连接电脑 Studio (%d)，请确认 3001 服务开启", code);
    }
    g_tr_state = TR_IDLE;
    g_dirty = 1;
    pthread_mutex_unlock(&g_tlock);

    if (tts_to_play[0]) {
        sound_fx_play_mp3_url(tts_to_play, NULL);
    }
    return NULL;
}

static void start_realtime_translate(void) {
    if (g_tr_state != TR_IDLE) return;
    if (!g_studio_url[0]) load_studio_url();

    fm_pause_if_playing();
    zen_pause_if_playing();

    pthread_mutex_lock(&g_tlock);
    g_rec_stop_req = 0;
    g_rec_cancel = 0;
    g_rec_level = 0;
    g_rec_ms = 0;
    g_tr_state = TR_RECORDING;
    snprintf(g_rt_status, sizeof(g_rt_status), "正在聆听中... 请说中文、英文或日语（停顿自动翻译）");
    g_dirty = 1;
    pthread_mutex_unlock(&g_tlock);

    int *arg = (int *)malloc(sizeof(int));
    if (!arg) { g_tr_state = TR_IDLE; return; }
    *arg = g_dir_idx;

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, rec_translate_thread, arg) != 0) {
        free(arg);
        g_tr_state = TR_IDLE;
    }
    pthread_attr_destroy(&attr);
}

static void stop_realtime_capture(int cancel) {
    if (g_tr_state == TR_RECORDING) {
        if (cancel) g_rec_cancel = 1;
        g_rec_stop_req = 1;
        if (cancel && g_cap_pid > 0) {
            kill(g_cap_pid, SIGTERM);
        }
    }
}

/* ================== Tab 2: Online Word / Sentence Lookup ================== */
static void *lookup_thread(void *arg) {
    char *q = (char *)arg;
    char s_url[128];
    pthread_mutex_lock(&g_tlock);
    snprintf(s_url, sizeof(s_url), "%s", g_studio_url);
    pthread_mutex_unlock(&g_tlock);

    char parsed[256] = "";
    char tts_url[256] = "";
    int used_studio = 0;

    if (s_url[0]) {
        char req_url[256], esc_q[128], jbody[256], resp[4096];
        size_t ej = 0;
        for (size_t i = 0; q[i] && ej + 2 < sizeof(esc_q); i++) {
            if (q[i] == '"' || q[i] == '\\') esc_q[ej++] = '\\';
            esc_q[ej++] = q[i];
        }
        esc_q[ej] = '\0';
        snprintf(req_url, sizeof(req_url), "%s/api/translate_text", s_url);
        snprintf(jbody, sizeof(jbody), "{\"text\":\"%s\",\"dir\":\"auto\"}", esc_q);
        int sc = http_post(req_url, NULL, jbody, resp, sizeof(resp));
        if (sc == 200 && json_get_ok(resp)) {
            json_get_string(resp, "translated", parsed, sizeof(parsed));
            json_get_string(resp, "tts_url", tts_url, sizeof(tts_url));
            used_studio = 1;
        }
    }

    int code = 200;
    if (!parsed[0]) {
        char enc[192], url[320], resp[2048];
        url_encode(q, enc, sizeof(enc));
        snprintf(url, sizeof(url), "http://dict.youdao.com/suggest?num=2&doctype=json&q=%s", enc);
        code = http_get(url, resp, sizeof(resp));
        if (code == 200) {
            const char *p = strstr(resp, "\"explain\":\"");
            if (p) {
                p += 11;
                const char *e = strchr(p, '"');
                if (e && e > p) {
                    size_t n = (size_t)(e - p);
                    if (n >= sizeof(parsed)) n = sizeof(parsed) - 1;
                    memcpy(parsed, p, n);
                    parsed[n] = '\0';
                }
            }
        }
    }

    pthread_mutex_lock(&g_tlock);
    if (parsed[0]) {
        snprintf(g_result, sizeof(g_result), "%s", parsed);
        if (tts_url[0]) snprintf(g_last_tts_url, sizeof(g_last_tts_url), "%s", tts_url);
        snprintf(g_status, sizeof(g_status), used_studio ? "Studio 翻译成功，可点击「朗读」" : "有道在线翻译成功，可点击「朗读」");
    } else if (code == 200) {
        snprintf(g_result, sizeof(g_result), "未找到匹配释义，可直接点击「朗读」测试发音");
        snprintf(g_status, sizeof(g_status), "无匹配词条: %s", q);
    } else {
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
    for (int i = 0; i < 24; i++) {
        if (g_phrases[i].cat == cat) {
            if (seen == nth) return i;
            seen++;
        }
    }
    return 0;
}

void translate_init(void) { load_studio_url(); }
void translate_reload(void) { load_studio_url(); }
void translate_shutdown(void) { stop_realtime_capture(1); }

void translate_tick(AppState *st) {
    if (g_dirty) {
        g_dirty = 0;
        st->need_redraw = 1;
    }
    if (g_tr_state == TR_RECORDING && st->now_ms - g_last_rt_anim_ms >= 140) {
        g_last_rt_anim_ms = st->now_ms;
        st->need_redraw = 1;
    }
}

void translate_handle_event(AppState *st, const TouchEvent *ev) {
    if (g_tab == 1) {
        if (ev->type == TOUCH_SWIPE_LEFT) { g_phrase_idx = (g_phrase_idx + 1) % 6; st->need_redraw = 1; return; }
        if (ev->type == TOUCH_SWIPE_RIGHT) { g_phrase_idx = (g_phrase_idx + 5) % 6; st->need_redraw = 1; return; }
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) {
        stop_realtime_capture(1);
        return;
    }

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 10;
    int tw = (w - 40 - 24) / 3;
    Rect t0 = {20, y, tw, 48};
    Rect t1 = {20 + tw + 12, y, tw, 48};
    Rect t2 = {20 + (tw + 12) * 2, y, tw, 48};
    if (rect_contains(t0, ev->x, ev->y)) { g_tab = 0; st->need_redraw = 1; return; }
    if (rect_contains(t1, ev->x, ev->y)) { stop_realtime_capture(1); g_tab = 1; st->need_redraw = 1; return; }
    if (rect_contains(t2, ev->x, ev->y)) { stop_realtime_capture(1); g_tab = 2; st->need_redraw = 1; return; }

    if (g_tab == 0) {
        int dy = y + 58;
        int dw = (w - 40 - 30) / 4;
        for (int i = 0; i < 4; i++) {
            Rect db = {20 + i * (dw + 10), dy, dw, 44};
            if (rect_contains(db, ev->x, ev->y) && g_tr_state == TR_IDLE) {
                g_dir_idx = i;
                st->need_redraw = 1;
                return;
            }
        }

        int by = h - 68;
        Rect b_main   = {20, by, 410, 56};
        Rect b_replay = {444, by, 186, 56};
        Rect b_clear  = {644, by, 136, 56};

        if (rect_contains(b_main, ev->x, ev->y)) {
            if (g_tr_state == TR_IDLE) {
                start_realtime_translate();
            } else if (g_tr_state == TR_RECORDING) {
                stop_realtime_capture(0);
            }
            st->need_redraw = 1;
            return;
        }
        if (rect_contains(b_replay, ev->x, ev->y) && g_tr_state == TR_IDLE) {
            char url[256] = "", trans_cp[384] = "";
            pthread_mutex_lock(&g_tlock);
            snprintf(url, sizeof(url), "%s", g_last_tts_url);
            snprintf(trans_cp, sizeof(trans_cp), "%s", g_rt_trans);
            pthread_mutex_unlock(&g_tlock);
            if (url[0]) {
                sound_fx_play_mp3_url(url, NULL);
            } else if (trans_cp[0]) {
                speak_tts(trans_cp, g_dir_idx == 2 ? 1 : 0, NULL);
            }
            st->need_redraw = 1;
            return;
        }
        if (rect_contains(b_clear, ev->x, ev->y)) {
            stop_realtime_capture(1);
            pthread_mutex_lock(&g_tlock);
            g_rt_orig[0] = '\0';
            g_rt_trans[0] = '\0';
            g_last_tts_url[0] = '\0';
            snprintf(g_rt_status, sizeof(g_rt_status), "点击下方「开始说话」，说完自动或手动结束并同声传译");
            pthread_mutex_unlock(&g_tlock);
            st->need_redraw = 1;
            return;
        }
        return;
    }

    if (g_tab == 1) {
        int cy = y + 60;
        int cw = (w - 40 - 36) / 4;
        for (int i = 0; i < 4; i++) {
            Rect cb = {20 + i * (cw + 12), cy, cw, 50};
            if (rect_contains(cb, ev->x, ev->y)) {
                g_cat = i;
                g_phrase_idx = 0;
                st->need_redraw = 1;
                return;
            }
        }
        int pi = phrase_index_in_cat(g_cat, g_phrase_idx);
        PhraseItem item = g_phrases[pi];

        int by = h - 70;
        int bw = (w - 40 - 36) / 4;
        Rect btns[4];
        for (int i = 0; i < 4; i++) btns[i] = (Rect){20 + i * (bw + 12), by, bw, 56};

        if (rect_contains(btns[0], ev->x, ev->y)) {
            g_phrase_idx = (g_phrase_idx + 5) % 6;
            st->need_redraw = 1;
        } else if (rect_contains(btns[1], ev->x, ev->y)) {
            speak_tts(item.en, 0, item.key);
            st->need_redraw = 1;
        } else if (rect_contains(btns[2], ev->x, ev->y)) {
            speak_tts(item.zh, 1, item.key);
            st->need_redraw = 1;
        } else if (rect_contains(btns[3], ev->x, ev->y)) {
            g_phrase_idx = (g_phrase_idx + 1) % 6;
            st->need_redraw = 1;
        }
    } else {
        int ry = y + 58;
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
    int tw = (w - 40 - 24) / 3;
    Rect t0 = {20, y, tw, 48};
    Rect t2 = {20 + (tw + 12) * 2, y, tw, 48};
    const char *ttabs[3] = {"语音翻译", "口语手册", "键盘查词"};
    ui_segmented((Rect){t0.x, t0.y, t2.x + t2.w - t0.x, t0.h}, ttabs, 3, g_tab, 17);

    if (g_tab == 0) {
        int dy = y + 58;
        int dw = (w - 40 - 30) / 4;
        for (int i = 0; i < 4; i++) {
            Rect db = {20 + i * (dw + 10), dy, dw, 44};
            ui_btn(db, g_dir_labels[i], g_dir_idx == i ? UI_BTN_PRIMARY : UI_BTN_QUIET, 0, 16);
        }

        char orig[384], trans[384], stat[160];
        int tr_st, lvl, rec_ms;
        pthread_mutex_lock(&g_tlock);
        snprintf(orig, sizeof(orig), "%s", g_rt_orig);
        snprintf(trans, sizeof(trans), "%s", g_rt_trans);
        snprintf(stat, sizeof(stat), "%s", g_rt_status);
        tr_st = g_tr_state;
        lvl = g_rec_level;
        rec_ms = g_rec_ms;
        pthread_mutex_unlock(&g_tlock);

        int box_y = dy + 54;
        int avail_h = (h - 76) - box_y;
        int box_h = (avail_h - 10) / 2;
        Rect orig_box  = {20, box_y, w - 40, box_h};
        Rect trans_box = {20, box_y + box_h + 10, w - 40, box_h};

        ui_card(orig_box, 0);
        if (tr_st == TR_RECORDING) gfx_stroke_round_rect(orig_box.x, orig_box.y, orig_box.w, orig_box.h, UI_R_CARD, 2, COL_ROSE);
        gfx_draw_text(orig_box.x + 16, orig_box.y + 8, "原文 · 麦克风实时识别", 13, UI->muted);

        if (tr_st == TR_RECORDING) {
            char rec_s[64];
            snprintf(rec_s, sizeof(rec_s), "正在收音 %.1f 秒 (停顿 1.4 秒自动翻译)", rec_ms / 1000.0);
            gfx_draw_text(orig_box.x + 16, orig_box.y + 34, rec_s, 21, COL_TEXT);
            /* Live audio level meter bar */
            int mw = orig_box.w - 32;
            gfx_fill_round_rect(orig_box.x + 16, orig_box.y + 68, mw, 12, 6, UI->surface_alt);
            int fw = (mw * (lvl > 5 ? lvl : 5)) / 100;
            gfx_fill_round_rect(orig_box.x + 16, orig_box.y + 68, fw, 12, 6,
                                lvl > 45 ? COL_ROSE : UI->accent);
        } else if (orig[0]) {
            Rect oa = {orig_box.x + 16, orig_box.y + 30, orig_box.w - 32, orig_box.h - 34};
            gfx_set_clip(oa.x, oa.y, oa.w, oa.h);
            gfx_draw_text_page(oa, orig, (int)strlen(orig), 0, 22, 4, COL_TEXT);
            gfx_reset_clip();
        } else {
            gfx_set_clip(orig_box.x + 16, orig_box.y + 30, orig_box.w - 32, orig_box.h - 34);
            gfx_draw_text(orig_box.x + 16, orig_box.y + 42, "点击下方「开始说话」后直接开口...", 20, COL_MUTED);
            gfx_reset_clip();
        }

        ui_card(trans_box, 0);
        gfx_draw_text(trans_box.x + 16, trans_box.y + 8, "译文 · 可朗读", 13, UI->muted);
        if (trans[0]) {
            Rect ta = {trans_box.x + 16, trans_box.y + 30, trans_box.w - 32, trans_box.h - 34};
            gfx_set_clip(ta.x, ta.y, ta.w, ta.h);
            gfx_draw_text_page(ta, trans, (int)strlen(trans), 0, 22, 4, COL_AMBER);
            gfx_reset_clip();
        } else {
            Rect sa = {trans_box.x + 16, trans_box.y + 32, trans_box.w - 32, trans_box.h - 36};
            gfx_set_clip(sa.x, sa.y, sa.w, sa.h);
            gfx_draw_text_page(sa, stat, (int)strlen(stat), 0, 18, 4, COL_MUTED);
            gfx_reset_clip();
        }

        int by = h - 68;
        Rect b_main   = {20, by, 410, 56};
        Rect b_replay = {444, by, 186, 56};
        Rect b_clear  = {644, by, 136, 56};

        uint16_t main_col = COL_EMERALD;
        const char *main_lbl = "点击开始说话翻译";
        if (tr_st == TR_RECORDING) {
            main_col = COL_ROSE;
            main_lbl = "说完点此立即翻译";
        } else if (tr_st == TR_UPLOADING) {
            main_col = COL_AMBER;
            main_lbl = "正在同声传译...";
        }
        (void)main_col;
        ui_btn(b_main, main_lbl, tr_st == TR_RECORDING ? UI_BTN_DANGER : UI_BTN_PRIMARY, 0, 18);
        ui_btn(b_replay, "重播译文", UI_BTN_GHOST, 0, 17);
        ui_btn(b_clear, "清空", UI_BTN_GHOST, 0, 17);
        return;
    }

    if (g_tab == 1) {
        int cy = y + 60;
        int cw = (w - 40 - 36) / 4;
        for (int i = 0; i < 4; i++) {
            Rect cb = {20 + i * (cw + 12), cy, cw, 50};
            ui_btn(cb, g_cats[i], g_cat == i ? UI_BTN_PRIMARY : UI_BTN_QUIET, 0, 17);
        }

        int pi = phrase_index_in_cat(g_cat, g_phrase_idx);
        PhraseItem item = g_phrases[pi];

        int card_y = cy + 62;
        int card_h = (h - 82 - card_y) / 2 - 6;
        Rect zh_box = {20, card_y, w - 40, card_h};
        Rect en_box = {20, card_y + card_h + 10, w - 40, card_h};

        ui_card(zh_box, 0);
        char idx_s[32];
        snprintf(idx_s, sizeof(idx_s), "中文 %d/6", g_phrase_idx + 1);
        gfx_draw_text(zh_box.x + 18, zh_box.y + 8, idx_s, 13, UI->muted);
        Rect za = {zh_box.x + 18, zh_box.y + 30, zh_box.w - 36, zh_box.h - 34};
        gfx_set_clip(za.x, za.y, za.w, za.h);
        gfx_draw_text_page(za, item.zh, (int)strlen(item.zh), 0, 22, 4, UI->ink);
        gfx_reset_clip();

        ui_card(en_box, 0);
        gfx_draw_text(en_box.x + 18, en_box.y + 8, "ENGLISH", 12, UI->muted);
        Rect ea = {en_box.x + 18, en_box.y + 30, en_box.w - 36, en_box.h - 34};
        gfx_set_clip(ea.x, ea.y, ea.w, ea.h);
        gfx_draw_text_page(ea, item.en, (int)strlen(item.en), 0, 19, 4, UI->ink);
        gfx_reset_clip();

        int by = h - 70;
        int bw = (w - 40 - 36) / 4;
        const char *bl[4] = {"上一句", "朗读英文", "朗读中文", "下一句"};
        const int bk[4] = {UI_BTN_GHOST, UI_BTN_QUIET, UI_BTN_GHOST, UI_BTN_GHOST};
        for (int i = 0; i < 4; i++) {
            Rect r = {20 + i * (bw + 12), by, bw, 56};
            ui_btn(r, bl[i], bk[i], 0, 17);
        }
    } else {
        int ry = y + 58;
        Rect inp = {20, ry, w - 314, 50};
        ui_card(inp, 0);
        gfx_stroke_round_rect(inp.x, inp.y, inp.w, inp.h, UI_R_CARD, 2, UI->accent);
        gfx_set_clip(inp.x + 12, inp.y, inp.w - 24, inp.h);
        gfx_draw_text(inp.x + 16, inp.y + 13, g_input[0] ? g_input : "点下方键盘输入英文…", 21,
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
