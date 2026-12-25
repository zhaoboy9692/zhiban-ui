#include "sound_fx.h"
#include "apps.h"
#include "voice_hud.h"
#include "minimp3.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

static pthread_mutex_t g_sfx_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_sfx_busy = 0;
static volatile int g_sfx_playing_pcm = 0;
static volatile int g_sfx_abort = 0;
static volatile int g_sfx_failed = 0;
static volatile int g_sfx_pid = -1;
static uint64_t g_sfx_gen = 0;
static unsigned long g_tmp_seq = 0;

static unsigned long next_tmp_seq(void) {
    pthread_mutex_lock(&g_sfx_mu);
    unsigned long s = ++g_tmp_seq;
    pthread_mutex_unlock(&g_sfx_mu);
    return s;
}

int sound_fx_is_busy(void) {
    return g_sfx_busy;
}

int sound_fx_is_playing_pcm(void) {
    return g_sfx_playing_pcm;
}

int sound_fx_last_failed(void) {
    return g_sfx_failed;
}

void sound_fx_stop(void) {
    pthread_mutex_lock(&g_sfx_mu);
    if (!g_sfx_busy) {
        pthread_mutex_unlock(&g_sfx_mu);
        return;
    }
    g_sfx_abort = 1;
    int pid = g_sfx_pid;
    pthread_mutex_unlock(&g_sfx_mu);
    if (pid > 0) {
        kill((pid_t)pid, SIGTERM);
    }
}

static void play_pcm_buffer(const int16_t *pcm, int total_samples, int sr) {
    if (!pcm || total_samples <= 0) return;
    int pfd[2];
    if (pipe(pfd) != 0) return;

    pid_t pid = fork();
    if (pid == 0) {
        dup2(pfd[0], STDIN_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) {
            dup2(dn, STDOUT_FILENO);
            dup2(dn, STDERR_FILENO);
            close(dn);
        }
        char sr_str[16];
        snprintf(sr_str, sizeof(sr_str), "%d", sr);
        char *argv[] = {"mp_cli", "pcm", sr_str, NULL};
        execv("/var/upgrade/mp_cli", argv);
        _exit(127);
    } else if (pid > 0) {
        close(pfd[0]);
        const uint8_t *p = (const uint8_t *)pcm;
        int rem = total_samples * 2;
        while (rem > 0) {
            ssize_t w = write(pfd[1], p, (size_t)rem);
            if (w < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (w == 0) break;
            p += w;
            rem -= (int)w;
        }
        close(pfd[1]);
        waitpid(pid, NULL, 0);
    } else {
        close(pfd[0]);
        close(pfd[1]);
    }
}

static void *sfx_thread(void *arg) {
    SfxKind kind = (SfxKind)(intptr_t)arg;
    const int sr = 24000;
    int total_samples = 2400;
    if (kind == SFX_DING) total_samples = 5400;
    else if (kind == SFX_ALARM) total_samples = 14400;
    else if (kind == SFX_DICE) total_samples = 3600;
    else if (kind == SFX_KEY_CLICK) total_samples = 1080; /* 45ms @ 24kHz */

    int16_t *pcm = (int16_t *)malloc((size_t)total_samples * sizeof(int16_t));
    if (!pcm) {
        g_sfx_busy = 0;
        return NULL;
    }

    for (int i = 0; i < total_samples; i++) {
        float t = (float)i / (float)sr;
        float val = 0.0f;
        if (kind == SFX_MUYU) {
            float freq = 360.0f - 140.0f * (t / 0.10f);
            float env = expf(-t * 32.0f);
            val = (sinf(6.28318f * freq * t) + 0.35f * sinf(6.28318f * freq * 2.1f * t)) * env * 18000.0f;
        } else if (kind == SFX_DING) {
            float env = expf(-t * 14.0f);
            val = (0.7f * sinf(6.28318f * 880.0f * t) + 0.4f * sinf(6.28318f * 1320.0f * t)) * env * 15000.0f;
        } else if (kind == SFX_ALARM) {
            int seg = i / 2400;
            if (seg == 0 || seg == 2 || seg == 4) {
                float lt = (float)(i % 2400) / (float)sr;
                float env = expf(-lt * 10.0f);
                val = sinf(6.28318f * 1046.5f * lt) * env * 16000.0f;
            }
        } else if (kind == SFX_KEY_CLICK) {
            /* 清脆柔和的短「滴」按键音：2ms 快速起音防爆音 + 指数衰减 */
            float attack = (i < 48) ? ((float)i / 48.0f) : 1.0f;
            float env = attack * expf(-t * 55.0f);
            val = (0.65f * sinf(6.28318f * 1100.0f * t) +
                   0.35f * sinf(6.28318f * 1650.0f * t)) * env * 13000.0f;
        } else {
            float env = expf(-((float)(i % 900) / (float)sr) * 45.0f);
            float n = (float)((rand() & 255) - 128) / 128.0f;
            val = (0.6f * n + 0.4f * sinf(6.28318f * 620.0f * t)) * env * 12000.0f;
        }
        if (val > 30000.0f) val = 30000.0f;
        if (val < -30000.0f) val = -30000.0f;
        pcm[i] = (int16_t)val;
    }

    play_pcm_buffer(pcm, total_samples, sr);
    free(pcm);
    g_sfx_busy = 0;
    return NULL;
}

void sound_fx_play(SfxKind kind) {
    if (g_sfx_busy || fm_is_playing() || zen_is_playing() || voice_hud_is_session_busy()) {
        return;
    }
    g_sfx_abort = 0;
    g_sfx_busy = 1;
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, sfx_thread, (void *)(intptr_t)kind) != 0) {
        g_sfx_busy = 0;
    }
    pthread_attr_destroy(&attr);
}

typedef struct {
    char url[512];
    char fallback_url[512];
    char cache_path[256];
    uint64_t gen;
} Mp3UrlArg;

static int parse_url_simple(const char *url, char *host, size_t hlen,
                            char *port, size_t plen, char *path, size_t pathlen) {
    if (strncmp(url, "http://", 7) != 0) return -1;
    const char *p = url + 7;
    const char *slash = strchr(p, '/');
    const char *colon = strchr(p, ':');
    if (colon && (!slash || colon < slash)) {
        size_t hn = (size_t)(colon - p);
        if (hn >= hlen) hn = hlen - 1;
        memcpy(host, p, hn); host[hn] = '\0';
        size_t pn = slash ? (size_t)(slash - (colon + 1)) : strlen(colon + 1);
        if (pn >= plen) pn = plen - 1;
        memcpy(port, colon + 1, pn); port[pn] = '\0';
    } else {
        size_t hn = slash ? (size_t)(slash - p) : strlen(p);
        if (hn >= hlen) hn = hlen - 1;
        memcpy(host, p, hn); host[hn] = '\0';
        snprintf(port, plen, "80");
    }
    snprintf(path, pathlen, "%s", slash ? slash : "/");
    return 0;
}

static int sfx_aborted(int check_abort, uint64_t my_gen) {
    if (!check_abort) return 0;
    return g_sfx_abort || (my_gen != 0 && g_sfx_gen != my_gen);
}

static ssize_t recv_abortable(int sock, void *buf, size_t len, int check_abort, uint64_t my_gen, int timeout_ms) {
    int waited = 0;
    while (waited < timeout_ms) {
        if (sfx_aborted(check_abort, my_gen)) return -2;
        struct pollfd pfd = {sock, POLLIN, 0};
        int pr = poll(&pfd, 1, 100);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pr == 0) {
            waited += 100;
            continue;
        }
        ssize_t n = recv(sock, buf, len, 0);
        if (n < 0 && errno == EINTR) continue;
        return n;
    }
    return -1;
}

static size_t download_http_binary(const char *start_url, uint8_t *out, size_t max_bytes,
                                   int check_abort, uint64_t my_gen) {
    char cur[512];
    snprintf(cur, sizeof(cur), "%s", start_url);

    for (int hop = 0; hop < 3; hop++) {
        if (sfx_aborted(check_abort, my_gen)) return 0;
        char host[128], port[16], path[384];
        if (parse_url_simple(cur, host, sizeof(host), port, sizeof(port), path, sizeof(path)) != 0) return 0;

        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return 0;
        if (sfx_aborted(check_abort, my_gen)) { freeaddrinfo(res); return 0; }

        int sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (sock < 0) { freeaddrinfo(res); return 0; }

        struct timeval tv = {5, 0};
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        int flags = fcntl(sock, F_GETFL, 0);
        if (flags >= 0) fcntl(sock, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(sock, res->ai_addr, res->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS) {
            int waited = 0;
            rc = -1;
            while (waited < 2000) {
                if (sfx_aborted(check_abort, my_gen)) break;
                struct pollfd pfd = {sock, POLLOUT, 0};
                int pr = poll(&pfd, 1, 100);
                if (pr > 0) {
                    int so_err = 0; socklen_t sl = sizeof(so_err);
                    getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_err, &sl);
                    rc = so_err ? -1 : 0;
                    break;
                }
                if (pr < 0 && errno != EINTR) break;
                waited += 100;
            }
        }
        if (flags >= 0) fcntl(sock, F_SETFL, flags);
        freeaddrinfo(res);
        if (rc != 0 || sfx_aborted(check_abort, my_gen)) { close(sock); return 0; }

        char req[768];
        snprintf(req, sizeof(req),
                 "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: ZhibanTTS/3.0\r\nConnection: close\r\n\r\n",
                 path, host);
        if (send(sock, req, strlen(req), 0) <= 0) { close(sock); return 0; }

        uint8_t tmp[4096];
        size_t hdr_len = 0;
        char *body = NULL;
        while (hdr_len < sizeof(tmp) - 1) {
            ssize_t n = recv_abortable(sock, tmp + hdr_len, sizeof(tmp) - 1 - hdr_len,
                                       check_abort, my_gen, 5000);
            if (n <= 0) break;
            hdr_len += (size_t)n;
            tmp[hdr_len] = '\0';
            body = strstr((char *)tmp, "\r\n\r\n");
            if (body) { body += 4; break; }
        }
        if (!body || sfx_aborted(check_abort, my_gen)) { close(sock); return 0; }

        int code = 0;
        char *sp = strchr((char *)tmp, ' ');
        if (sp) code = atoi(sp + 1);
        if (code == 301 || code == 302 || code == 307 || code == 308) {
            char *loc = strstr((char *)tmp, "\nLocation:");
            if (!loc) loc = strstr((char *)tmp, "\nlocation:");
            if (loc) {
                loc += 10;
                while (*loc == ' ' || *loc == '\t') loc++;
                char *eol = strpbrk(loc, "\r\n");
                if (eol) {
                    size_t ln = (size_t)(eol - loc);
                    if (ln >= sizeof(cur)) ln = sizeof(cur) - 1;
                    memcpy(cur, loc, ln); cur[ln] = '\0';
                    close(sock);
                    continue;
                }
            }
        }
        if (code != 200) { close(sock); return 0; }

        size_t got = hdr_len - (size_t)(body - (char *)tmp);
        if (got > max_bytes) got = max_bytes;
        if (got > 0) memcpy(out, body, got);

        while (got < max_bytes) {
            ssize_t n = recv_abortable(sock, out + got, max_bytes - got,
                                       check_abort, my_gen, 5000);
            if (n == -2) { close(sock); return 0; }
            if (n <= 0) break;
            got += (size_t)n;
        }
        close(sock);
        return got;
    }
    return 0;
}

static void save_cache_atomic(const char *cache_path, const uint8_t *data, size_t len) {
    if (!cache_path || !cache_path[0] || !data || len < 512) return;
    mkdir("/mnt/udisk/tts_cache", 0755);
    char tmp_p[304];
    snprintf(tmp_p, sizeof(tmp_p), "%s.%lu.tmp", cache_path, next_tmp_seq());
    FILE *wf = fopen(tmp_p, "wb");
    if (!wf) return;
    int ok = (fwrite(data, 1, len, wf) == len && fflush(wf) == 0);
    if (fclose(wf) != 0) ok = 0;
    if (ok) rename(tmp_p, cache_path);
    else unlink(tmp_p);
}

static void *mp3_url_thread(void *arg) {
    Mp3UrlArg *ma = (Mp3UrlArg *)arg;
    uint64_t my_gen = ma->gen;
    const size_t MAX_MP3 = 256 * 1024;
    uint8_t *mp3 = (uint8_t *)malloc(MAX_MP3);
    int16_t *pcm = (int16_t *)malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t));
    if (!mp3 || !pcm) {
        free(mp3); free(pcm); free(ma);
        pthread_mutex_lock(&g_sfx_mu);
        if (g_sfx_gen == my_gen) g_sfx_busy = 0;
        pthread_mutex_unlock(&g_sfx_mu);
        return NULL;
    }

    size_t mp3_len = 0;
    if (ma->cache_path[0]) {
        FILE *f = fopen(ma->cache_path, "rb");
        if (f) {
            mp3_len = fread(mp3, 1, MAX_MP3, f);
            fclose(f);
        }
    }

    if (mp3_len < 512 && !sfx_aborted(1, my_gen)) {
        mp3_len = download_http_binary(ma->url, mp3, MAX_MP3, 1, my_gen);
        if (mp3_len < 512 && !sfx_aborted(1, my_gen) && ma->fallback_url[0]) {
            mp3_len = download_http_binary(ma->fallback_url, mp3, MAX_MP3, 1, my_gen);
        }
        if (mp3_len >= 512 && ma->cache_path[0]) {
            save_cache_atomic(ma->cache_path, mp3, mp3_len);
        }
    }

    if (mp3_len >= 256 && !sfx_aborted(1, my_gen)) {
        /* 关键抗卡顿优化：先在内存中全量解码为连续 PCM，释放 MP3 后再启动 mp_cli 连续大块写入，
           彻底消除播放中软件解码与界面重绘/网络IO争抢 CPU 导致的卡顿和断音。 */
        mp3dec_t dec;
        mp3dec_init(&dec);
        size_t off = 0;
        int out_hz = 24000;
        size_t pcm_cap = 96000; /* 初始 ~4秒 24kHz */
        size_t pcm_len = 0;
        const size_t PCM_MAX = 480000; /* 上限 20秒@24kHz (~960KB) */
        int16_t *pcm_all = (int16_t *)malloc(pcm_cap * sizeof(int16_t));

        while (pcm_all && off < mp3_len && !sfx_aborted(1, my_gen)) {
            mp3dec_frame_info_t info;
            int samples = mp3dec_decode_frame(&dec, mp3 + off, (int)(mp3_len - off), pcm, &info);
            if (info.frame_bytes <= 0) break;
            off += (size_t)info.frame_bytes;
            if (samples <= 0 || info.hz <= 0) continue;
            out_hz = info.hz;
            if (info.channels == 2) {
                for (int i = 0; i < samples; i++) {
                    pcm[i] = (int16_t)(((int)pcm[i * 2] + (int)pcm[i * 2 + 1]) >> 1);
                }
            }
            if (pcm_len + (size_t)samples > PCM_MAX) break;
            if (pcm_len + (size_t)samples > pcm_cap) {
                size_t nc = pcm_cap * 2;
                if (nc > PCM_MAX) nc = PCM_MAX;
                if (nc < pcm_len + (size_t)samples) nc = pcm_len + (size_t)samples;
                int16_t *nb = (int16_t *)realloc(pcm_all, nc * sizeof(int16_t));
                if (!nb) break;
                pcm_all = nb;
                pcm_cap = nc;
            }
            memcpy(pcm_all + pcm_len, pcm, (size_t)samples * sizeof(int16_t));
            pcm_len += (size_t)samples;
        }
        /* 先释放 MP3 与单帧缓冲，降低峰值内存占用 */
        free(mp3); mp3 = NULL;
        free(pcm); pcm = NULL;

        if (pcm_all && pcm_len > 0 && !sfx_aborted(1, my_gen)) {
            int pfd[2];
            if (pipe(pfd) == 0) {
                pid_t pid = fork();
                if (pid == 0) {
                    dup2(pfd[0], STDIN_FILENO);
                    close(pfd[0]); close(pfd[1]);
                    int dn = open("/dev/null", O_WRONLY);
                    if (dn >= 0) { dup2(dn, STDOUT_FILENO); dup2(dn, STDERR_FILENO); close(dn); }
                    char sr[16];
                    snprintf(sr, sizeof(sr), "%d", out_hz);
                    char *argv[] = {"mp_cli", "pcm", sr, NULL};
                    execv("/var/upgrade/mp_cli", argv);
                    _exit(127);
                } else if (pid > 0) {
                    close(pfd[0]);
                    pthread_mutex_lock(&g_sfx_mu);
                    if (g_sfx_gen == my_gen) {
                        g_sfx_pid = (int)pid;
                        g_sfx_playing_pcm = 1;
                    }
                    pthread_mutex_unlock(&g_sfx_mu);
                    const uint8_t *p = (const uint8_t *)pcm_all;
                    size_t rem = pcm_len * sizeof(int16_t);
                    while (rem > 0 && !sfx_aborted(1, my_gen)) {
                        size_t chunk = (rem > 16384) ? 16384 : rem;
                        ssize_t w = write(pfd[1], p, chunk);
                        if (w < 0 && errno == EINTR) continue;
                        if (w <= 0) break;
                        p += w;
                        rem -= (size_t)w;
                    }
                    close(pfd[1]);
                    if (sfx_aborted(1, my_gen)) kill(pid, SIGTERM);
                    waitpid(pid, NULL, 0);
                    pthread_mutex_lock(&g_sfx_mu);
                    if (g_sfx_gen == my_gen) {
                        g_sfx_pid = -1;
                        g_sfx_playing_pcm = 0;
                    }
                    pthread_mutex_unlock(&g_sfx_mu);
                } else {
                    close(pfd[0]); close(pfd[1]);
                    if (!sfx_aborted(1, my_gen)) g_sfx_failed = 1;
                }
            } else if (!sfx_aborted(1, my_gen)) {
                g_sfx_failed = 1;
            }
        } else if (!sfx_aborted(1, my_gen)) {
            g_sfx_failed = 1;
        }
        free(pcm_all);
    } else if (!sfx_aborted(1, my_gen)) {
        g_sfx_failed = 1;
    }

    free(mp3);
    free(pcm);
    free(ma);
    pthread_mutex_lock(&g_sfx_mu);
    if (g_sfx_gen == my_gen) {
        g_sfx_playing_pcm = 0;
        g_sfx_abort = 0;
        g_sfx_busy = 0;
    }
    pthread_mutex_unlock(&g_sfx_mu);
    return NULL;
}

void sound_fx_play_mp3_url_fb(const char *url, const char *fallback_url, const char *cache_path) {
    if (!url || !url[0] || voice_hud_is_session_busy()) return;
    if (g_sfx_busy) {
        sound_fx_stop();
        for (int i = 0; i < 25 && g_sfx_busy; i++) usleep(10000);
    }
    fm_pause_if_playing();
    zen_pause_if_playing();

    Mp3UrlArg *ma = (Mp3UrlArg *)calloc(1, sizeof(Mp3UrlArg));
    if (!ma) return;
    snprintf(ma->url, sizeof(ma->url), "%s", url);
    if (fallback_url && fallback_url[0]) {
        snprintf(ma->fallback_url, sizeof(ma->fallback_url), "%s", fallback_url);
    }
    if (cache_path && cache_path[0]) {
        snprintf(ma->cache_path, sizeof(ma->cache_path), "%s", cache_path);
    }

    pthread_mutex_lock(&g_sfx_mu);
    uint64_t gen = ++g_sfx_gen;
    ma->gen = gen;
    g_sfx_abort = 0;
    g_sfx_failed = 0;
    g_sfx_busy = 1;
    pthread_mutex_unlock(&g_sfx_mu);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, mp3_url_thread, ma) != 0) {
        free(ma);
        pthread_mutex_lock(&g_sfx_mu);
        if (g_sfx_gen == gen) {
            g_sfx_failed = 1;
            g_sfx_busy = 0;
        }
        pthread_mutex_unlock(&g_sfx_mu);
    }
    pthread_attr_destroy(&attr);
}

void sound_fx_play_mp3_url(const char *url, const char *cache_path) {
    sound_fx_play_mp3_url_fb(url, NULL, cache_path);
}

/* 只下载不播放：为电子书朗读预取下一句音频，命中缓存时直接返回 */
static void *fetch_only_thread(void *arg) {
    Mp3UrlArg *ma = (Mp3UrlArg *)arg;
    const size_t MAX_MP3 = 256 * 1024;
    uint8_t *buf = (uint8_t *)malloc(MAX_MP3);
    if (!buf) {
        free(ma);
        return NULL;
    }

    size_t got = 0;
    if (ma->cache_path[0]) {
        FILE *f = fopen(ma->cache_path, "rb");
        if (f) {
            got = fread(buf, 1, MAX_MP3, f);
            fclose(f);
        }
    }
    if (got < 512) {
        got = download_http_binary(ma->url, buf, MAX_MP3, 0, 0);
        if (got >= 512 && ma->cache_path[0]) {
            save_cache_atomic(ma->cache_path, buf, got);
        }
    }
    free(buf);
    free(ma);
    return NULL;
}

int sound_fx_fetch_mp3(const char *url, const char *cache_path) {
    if (!url || !url[0] || !cache_path || !cache_path[0]) return 0;
    Mp3UrlArg *ma = (Mp3UrlArg *)calloc(1, sizeof(Mp3UrlArg));
    if (!ma) return 0;
    snprintf(ma->url, sizeof(ma->url), "%s", url);
    snprintf(ma->cache_path, sizeof(ma->cache_path), "%s", cache_path);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, fetch_only_thread, ma) != 0) {
        free(ma);
        pthread_attr_destroy(&attr);
        return 0;
    }
    pthread_attr_destroy(&attr);
    return 1;
}
