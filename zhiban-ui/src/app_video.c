#include "apps.h"
#include "net_http.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg.h"

#define VID_MAX_W 480
#define VID_MAX_H 272
#define LEGACY_VID_W 320
#define LEGACY_VID_H 180
#define LEGACY_FRAME_BYTES (LEGACY_VID_W * LEGACY_VID_H * 2)
#define MAX_VIDEOS 48
#define AUD_RING_BYTES (96 * 1024)

typedef enum {
    VK_MPG = 0,
    VK_MP4_PENDING,
    VK_RGB565
} VideoKind;

typedef struct {
    char title[64];
    char path[320];     /* playable path (.mpg or .rgb565 or original .mp4) */
    char src_path[320]; /* original .mp4/.mpg path for matching & conversion */
    VideoKind kind;
    dev_t dev;
    ino_t ino;
} VideoItem;

static uint16_t g_frame[VID_MAX_W * VID_MAX_H];
static int g_vid_w = LEGACY_VID_W;
static int g_vid_h = LEGACY_VID_H;
static int g_frame_ready = 0;

static int g_mode = 0; /* 0=demo animation, 1=local file, 2=LAN TCP stream :9000 */
static int g_playing = 1;
static int g_fullscreen = 0;
static int g_tick_idx = 0;
static uint64_t g_last_frame_ms = 0;
static uint64_t g_last_dec_ms = 0;
static uint64_t g_fps_window_ms = 0;
static int g_fps_frames = 0;
static int g_fps_val = 0;

/* Local playlist */
static VideoItem g_videos[MAX_VIDEOS];
static int g_video_count = 0;
static int g_video_idx = 0;
static char g_vid_name[96] = "";
static char g_status_msg[160] = "";

/* Legacy .rgb565 state */
static FILE *g_vid_file = NULL;
static long g_vid_total_frames = 0;
static long g_vid_cur_frame = 0;

/* MPEG-1 + MP2 (pl_mpeg) state */
static plm_t *g_plm = NULL;
static double g_mpg_dur = 0.0;
static double g_mpg_time = 0.0;

/* Background MP4 -> MPG conversion state */
static volatile int g_converting = 0;
static volatile int g_conv_dirty = 0;
static char g_conv_src[320] = "";
static char g_conv_mpg_out[320] = "";
static char g_conv_err[160] = "";
static pthread_mutex_t g_conv_mu = PTHREAD_MUTEX_INITIALIZER;

/* Audio pipe -> mp_cli pcm */
static uint8_t *g_aud_ring = NULL;
static size_t g_aud_head = 0;
static size_t g_aud_tail = 0;
static size_t g_aud_used = 0;
static pthread_mutex_t g_aud_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_aud_cond = PTHREAD_COND_INITIALIZER;
static pthread_t g_aud_th;
static int g_aud_th_valid = 0;
static volatile int g_aud_stop = 0;
static volatile pid_t g_aud_pid = -1;
static int g_aud_fd = -1;
static int g_aud_sr = 0;

/* LAN TCP receiver (port 9000, raw 320x180 RGB565 frames) */
static int g_listen_fd = -1;
static int g_client_fd = -1;
static uint8_t g_net_buf[LEGACY_FRAME_BYTES];
static size_t g_net_filled = 0;
static int g_net_frames = 0;

static inline uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static void *aud_writer_thread(void *arg) {
    (void)arg;
    uint8_t chunk[2048];
    while (!g_aud_stop) {
        pthread_mutex_lock(&g_aud_mu);
        while (!g_aud_stop && g_aud_used == 0) {
            pthread_cond_wait(&g_aud_cond, &g_aud_mu);
        }
        if (g_aud_stop) {
            pthread_mutex_unlock(&g_aud_mu);
            break;
        }
        size_t take = g_aud_used;
        if (take > sizeof(chunk)) take = sizeof(chunk);
        size_t first = AUD_RING_BYTES - g_aud_tail;
        if (first > take) first = take;
        memcpy(chunk, g_aud_ring + g_aud_tail, first);
        if (take > first) {
            memcpy(chunk + first, g_aud_ring, take - first);
        }
        g_aud_tail = (g_aud_tail + take) % AUD_RING_BYTES;
        g_aud_used -= take;
        pthread_mutex_unlock(&g_aud_mu);

        size_t off = 0;
        while (off < take && !g_aud_stop && g_aud_fd >= 0) {
            struct pollfd pfd = {g_aud_fd, POLLOUT, 0};
            int pr = poll(&pfd, 1, 80);
            if (pr == 0) continue;
            if (pr < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
            ssize_t w = write(g_aud_fd, chunk + off, take - off);
            if (w > 0) off += (size_t)w;
            else if (w < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
            else break;
        }
    }
    return NULL;
}

static void stop_video_audio(void) {
    g_aud_stop = 1;
    pthread_mutex_lock(&g_aud_mu);
    pthread_cond_broadcast(&g_aud_cond);
    pthread_mutex_unlock(&g_aud_mu);

    /* 先停子进程再 join 写线程，最后关 fd，彻底消除写 fd 竞态与死等 */
    if (g_aud_pid > 0) {
        kill(g_aud_pid, SIGTERM);
    }
    if (g_aud_th_valid) {
        pthread_join(g_aud_th, NULL);
        g_aud_th_valid = 0;
    }
    if (g_aud_fd >= 0) {
        close(g_aud_fd);
        g_aud_fd = -1;
    }
    if (g_aud_pid > 0) {
        pid_t pid = g_aud_pid;
        int ws = 0;
        int reaped = 0;
        for (int i = 0; i < 8; i++) {
            if (waitpid(pid, &ws, WNOHANG) > 0) { reaped = 1; break; }
            usleep(50000);
        }
        if (!reaped) {
            kill(pid, SIGKILL);
            waitpid(pid, &ws, 0);
        }
        g_aud_pid = -1;
    }
    pthread_mutex_lock(&g_aud_mu);
    g_aud_head = g_aud_tail = g_aud_used = 0;
    pthread_mutex_unlock(&g_aud_mu);
    g_aud_sr = 0;
}

static void start_video_audio(int sr) {
    if (sr < 8000 || sr > 48000) return;
    if (g_aud_th_valid && g_aud_sr == sr) return;
    stop_video_audio();

    fm_pause_if_playing();
    zen_pause_if_playing();

    if (!g_aud_ring) {
        g_aud_ring = (uint8_t *)malloc(AUD_RING_BYTES);
        if (!g_aud_ring) return;
    }

    int pfd[2];
    if (pipe(pfd) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        close(pfd[1]);
        dup2(pfd[0], STDIN_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        close(pfd[0]);
        char srs[16];
        snprintf(srs, sizeof(srs), "%d", sr);
        execl("/var/upgrade/mp_cli", "mp_cli", "pcm", srs, (char *)NULL);
        _exit(127);
    }
    close(pfd[0]);
    if (pid < 0) {
        close(pfd[1]);
        return;
    }

    g_aud_pid = pid;
    g_aud_fd = pfd[1];
    {
        int fl = fcntl(g_aud_fd, F_GETFL, 0);
        if (fl >= 0) fcntl(g_aud_fd, F_SETFL, fl | O_NONBLOCK);
    }
    g_aud_sr = sr;
    g_aud_stop = 0;
    pthread_mutex_lock(&g_aud_mu);
    g_aud_head = g_aud_tail = g_aud_used = 0;
    pthread_mutex_unlock(&g_aud_mu);

    if (pthread_create(&g_aud_th, NULL, aud_writer_thread, NULL) == 0) {
        g_aud_th_valid = 1;
    } else {
        stop_video_audio();
    }
}

static void on_plm_audio(plm_t *plm, plm_samples_t *samples, void *user) {
    (void)plm;
    (void)user;
    if (!samples || !g_aud_ring || !g_aud_th_valid || !g_playing) return;

    int n = (int)samples->count;
    if (n <= 0 || n > PLM_AUDIO_SAMPLES_PER_FRAME) return;

    int16_t mono[PLM_AUDIO_SAMPLES_PER_FRAME];
    for (int i = 0; i < n; i++) {
        float l = samples->interleaved[i * 2];
        float r = samples->interleaved[i * 2 + 1];
        float m = (l + r) * 0.5f * 32767.0f;
        if (m > 32767.0f) m = 32767.0f;
        if (m < -32768.0f) m = -32768.0f;
        mono[i] = (int16_t)m;
    }

    size_t bytes = (size_t)n * 2;
    const uint8_t *src = (const uint8_t *)mono;

    pthread_mutex_lock(&g_aud_mu);
    size_t free_sp = AUD_RING_BYTES - g_aud_used;
    if (bytes <= free_sp) {
        size_t first = AUD_RING_BYTES - g_aud_head;
        if (first > bytes) first = bytes;
        memcpy(g_aud_ring + g_aud_head, src, first);
        if (bytes > first) {
            memcpy(g_aud_ring, src + first, bytes - first);
        }
        g_aud_head = (g_aud_head + bytes) % AUD_RING_BYTES;
        g_aud_used += bytes;
        pthread_cond_signal(&g_aud_cond);
    }
    pthread_mutex_unlock(&g_aud_mu);
}

static void on_plm_video(plm_t *plm, plm_frame_t *frame, void *user) {
    (void)plm;
    (void)user;
    if (!frame) return;

    int w = (int)frame->width;
    int h = (int)frame->height;
    if (w <= 0 || h <= 0 || w > VID_MAX_W || h > VID_MAX_H) return;

    const uint8_t *yp = frame->y.data;
    const uint8_t *cbp = frame->cb.data;
    const uint8_t *crp = frame->cr.data;
    int y_stride = (int)frame->y.width;
    int c_stride = (int)frame->cb.width;

    for (int y = 0; y < h; y++) {
        const uint8_t *yr = yp + y * y_stride;
        const uint8_t *cbr = cbp + (y >> 1) * c_stride;
        const uint8_t *crr = crp + (y >> 1) * c_stride;
        uint16_t *dst = g_frame + y * w;
        for (int x = 0; x < w; x += 2) {
            int cb = (int)cbr[x >> 1] - 128;
            int cr = (int)crr[x >> 1] - 128;
            int r_add = 409 * cr + 128;
            int g_add = -100 * cb - 208 * cr + 128;
            int b_add = 516 * cb + 128;

            int yy0 = 298 * ((int)yr[x] - 16);
            uint8_t r0 = clamp_u8((yy0 + r_add) >> 8);
            uint8_t g0 = clamp_u8((yy0 + g_add) >> 8);
            uint8_t b0 = clamp_u8((yy0 + b_add) >> 8);
            dst[x] = rgb565(r0, g0, b0);

            if (x + 1 < w) {
                int yy1 = 298 * ((int)yr[x + 1] - 16);
                uint8_t r1 = clamp_u8((yy1 + r_add) >> 8);
                uint8_t g1 = clamp_u8((yy1 + g_add) >> 8);
                uint8_t b1 = clamp_u8((yy1 + b_add) >> 8);
                dst[x + 1] = rgb565(r1, g1, b1);
            }
        }
    }

    g_vid_w = w;
    g_vid_h = h;
    g_frame_ready = 1;
    g_fps_frames++;
}

static void close_local_file(void) {
    stop_video_audio();
    if (g_plm) {
        plm_destroy(g_plm);
        g_plm = NULL;
    }
    if (g_vid_file) {
        fclose(g_vid_file);
        g_vid_file = NULL;
    }
    g_mpg_dur = 0.0;
    g_mpg_time = 0.0;
    g_vid_total_frames = 0;
    g_vid_cur_frame = 0;
    g_frame_ready = 0;
}

static int has_video_src(const char *path, dev_t dev, ino_t ino) {
    for (int i = 0; i < g_video_count; i++) {
        if (strcasecmp(g_videos[i].src_path, path) == 0 || strcasecmp(g_videos[i].path, path) == 0) {
            return 1;
        }
        if (ino != 0 && g_videos[i].ino == ino && g_videos[i].dev == dev) {
            return 1;
        }
    }
    return 0;
}

static void add_video_entry(const char *dir, const char *fname, VideoKind kind) {
    if (g_video_count >= MAX_VIDEOS) return;
    char full[320];
    snprintf(full, sizeof(full), "%s/%s", dir, fname);
    struct stat st_src;
    dev_t dev = 0;
    ino_t ino = 0;
    if (stat(full, &st_src) == 0) {
        if (!S_ISREG(st_src.st_mode)) return;
        dev = st_src.st_dev;
        ino = st_src.st_ino;
    }
    if (has_video_src(full, dev, ino)) return;

    const char *dot = strrchr(fname, '.');
    int stem_len = dot ? (int)(dot - fname) : (int)strlen(fname);
    if (stem_len <= 0) return;

    VideoItem it;
    memset(&it, 0, sizeof(it));
    snprintf(it.src_path, sizeof(it.src_path), "%s", full);
    it.dev = dev;
    it.ino = ino;

    if (kind == VK_MP4_PENDING) {
        /* Check if cached .zb_mpg/<stem>.mpg already exists */
        char cached[320];
        snprintf(cached, sizeof(cached), "%s/.zb_mpg/%.*s.mpg", dir, stem_len, fname);
        struct stat st;
        if (stat(cached, &st) == 0 && st.st_size > 1024) {
            it.kind = VK_MPG;
            snprintf(it.path, sizeof(it.path), "%s", cached);
            snprintf(it.title, sizeof(it.title), "%.*s", stem_len > 58 ? 58 : stem_len, fname);
        } else {
            it.kind = VK_MP4_PENDING;
            snprintf(it.path, sizeof(it.path), "%s", full);
            snprintf(it.title, sizeof(it.title), "%.*s", stem_len > 58 ? 58 : stem_len, fname);
        }
    } else {
        it.kind = kind;
        snprintf(it.path, sizeof(it.path), "%s", full);
        snprintf(it.title, sizeof(it.title), "%.*s", stem_len > 58 ? 58 : stem_len, fname);
    }

    g_videos[g_video_count++] = it;
}

static void scan_videos(void) {
    char prev_path[320] = "";
    if (g_video_idx >= 0 && g_video_idx < g_video_count) {
        snprintf(prev_path, sizeof(prev_path), "%s", g_videos[g_video_idx].src_path);
    }

    g_video_count = 0;
    const char *dirs[7] = {
        "/mnt/card/Movies", "/mnt/card/Videos", "/mnt/card/videos", "/mnt/card/DCIM",
        "/mnt/udisk/videos", "/mnt/card", "/mnt/udisk"
    };

    /* Pass 1: .mpg / .mpeg & .mp4/.mov/.mkv/.avi (with cached .zb_mpg preferred) */
    for (int di = 0; di < 7; di++) {
        DIR *d = opendir(dirs[di]);
        if (!d) continue;
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && g_video_count < MAX_VIDEOS) {
            if (ent->d_name[0] == '.') continue;
            const char *dot = strrchr(ent->d_name, '.');
            if (!dot) continue;
            if (strcasecmp(dot, ".mpg") == 0 || strcasecmp(dot, ".mpeg") == 0) {
                add_video_entry(dirs[di], ent->d_name, VK_MPG);
            } else if (strcasecmp(dot, ".mp4") == 0 || strcasecmp(dot, ".mov") == 0 ||
                       strcasecmp(dot, ".mkv") == 0 || strcasecmp(dot, ".avi") == 0) {
                add_video_entry(dirs[di], ent->d_name, VK_MP4_PENDING);
            }
        }
        closedir(d);
    }

    /* Pass 2: legacy .rgb565 */
    for (int di = 0; di < 7; di++) {
        DIR *d = opendir(dirs[di]);
        if (!d) continue;
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && g_video_count < MAX_VIDEOS) {
            if (ent->d_name[0] == '.') continue;
            const char *dot = strrchr(ent->d_name, '.');
            if (dot && strcasecmp(dot, ".rgb565") == 0) {
                add_video_entry(dirs[di], ent->d_name, VK_RGB565);
            }
        }
        closedir(d);
    }

    if (prev_path[0]) {
        for (int i = 0; i < g_video_count; i++) {
            if (strcmp(g_videos[i].src_path, prev_path) == 0) {
                g_video_idx = i;
                return;
            }
        }
    }
    if (g_video_idx >= g_video_count) g_video_idx = 0;
}

static void video_get_studio_url(char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    FILE *f = fopen("/mnt/udisk/studio.conf", "r");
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
                snprintf(out, cap, "%s", v);
            }
        }
    }
    fclose(f);
}

static int video_hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static size_t video_put_utf8(char *dst, size_t j, size_t cap, uint32_t cp) {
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
    }
    return j;
}

static int video_json_str(const char *json, const char *key, char *out, size_t cap) {
    if (!json || !key || !out || cap == 0) return -1;
    out[0] = '\0';
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p = strchr(p + strlen(pat), ':');
    if (!p) return -1;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return -1;
    p++;
    size_t j = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') { if (j + 1 < cap) out[j++] = ' '; }
            else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                int a = video_hex_val(p[1]), b = video_hex_val(p[2]),
                    c = video_hex_val(p[3]), d = video_hex_val(p[4]);
                if (a >= 0 && b >= 0 && c >= 0 && d >= 0) {
                    uint32_t cp = (uint32_t)((a << 12) | (b << 8) | (c << 4) | d);
                    j = video_put_utf8(out, j, cap, cp);
                    p += 4;
                }
            } else {
                if (j + 1 < cap) out[j++] = *p;
            }
        } else {
            if (j + 1 < cap) out[j++] = *p;
        }
        p++;
    }
    out[j] = '\0';
    return 0;
}

static void *convert_worker(void *arg) {
    char *src = (char *)arg;
    char studio[128];
    video_get_studio_url(studio, sizeof(studio));

    char mpg_out[320] = "";
    char err_s[160] = "";
    if (!studio[0]) {
        snprintf(err_s, sizeof(err_s), "未连接电脑端 Studio (3001)，无法自动转码 MP4");
    } else {
        char url[192], esc_src[448], body[512], resp[1024];
        size_t ej = 0;
        for (size_t i = 0; src[i] && ej + 2 < sizeof(esc_src); i++) {
            if (src[i] == '"' || src[i] == '\\') esc_src[ej++] = '\\';
            esc_src[ej++] = src[i];
        }
        esc_src[ej] = '\0';
        snprintf(url, sizeof(url), "%s/api/video/convert_remote", studio);
        snprintf(body, sizeof(body), "{\"path\":\"%s\"}", esc_src);
        int code = http_post(url, NULL, body, resp, sizeof(resp));
        if (code == 200 && (strstr(resp, "\"ok\":true") || strstr(resp, "\"ok\": true"))) {
            video_json_str(resp, "mpg_path", mpg_out, sizeof(mpg_out));
        } else {
            video_json_str(resp, "error", err_s, sizeof(err_s));
            if (!err_s[0]) snprintf(err_s, sizeof(err_s), "转码失败 (HTTP %d)", code);
        }
    }

    pthread_mutex_lock(&g_conv_mu);
    snprintf(g_conv_mpg_out, sizeof(g_conv_mpg_out), "%s", mpg_out);
    snprintf(g_conv_err, sizeof(g_conv_err), "%s", err_s);
    g_converting = 0;
    g_conv_dirty = 1;
    pthread_mutex_unlock(&g_conv_mu);
    free(src);
    return NULL;
}

static void start_convert_async(const char *src_path) {
    pthread_mutex_lock(&g_conv_mu);
    if (g_converting) {
        pthread_mutex_unlock(&g_conv_mu);
        return;
    }
    g_converting = 1;
    snprintf(g_conv_src, sizeof(g_conv_src), "%s", src_path);
    g_conv_mpg_out[0] = '\0';
    g_conv_err[0] = '\0';
    snprintf(g_status_msg, sizeof(g_status_msg), "正在通过电脑 Studio 转码有声视频，请稍候...");
    pthread_mutex_unlock(&g_conv_mu);

    char *copy = strdup(src_path);
    if (!copy) {
        g_converting = 0;
        return;
    }
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, convert_worker, copy) != 0) {
        free(copy);
        g_converting = 0;
    }
    pthread_attr_destroy(&attr);
}

static void open_video_index(int idx) {
    close_local_file();
    g_vid_name[0] = '\0';
    g_status_msg[0] = '\0';
    if (g_video_count <= 0) return;
    if (idx < 0 || idx >= g_video_count) idx = 0;
    g_video_idx = idx;

    VideoItem *it = &g_videos[idx];
    snprintf(g_vid_name, sizeof(g_vid_name), "%s", it->title);
    g_last_dec_ms = 0;

    if (it->kind == VK_MP4_PENDING) {
        /* Try auto-converting on background via Studio */
        start_convert_async(it->src_path);
        return;
    }

    if (it->kind == VK_MPG) {
        plm_t *plm = plm_create_with_filename(it->path);
        if (!plm) {
            snprintf(g_status_msg, sizeof(g_status_msg), "无法打开视频文件");
            return;
        }
        plm_set_loop(plm, 1);
        plm_set_video_decode_callback(plm, on_plm_video, NULL);
        plm_set_audio_decode_callback(plm, on_plm_audio, NULL);

        int sr = plm_get_samplerate(plm);
        if (sr >= 8000 && sr <= 48000 && g_playing) {
            plm_set_audio_enabled(plm, 1);
            start_video_audio(sr);
        } else {
            plm_set_audio_enabled(plm, 0);
        }

        g_plm = plm;
        g_mpg_dur = plm_get_duration(plm);
        g_mpg_time = 0.0;
        int w = plm_get_width(plm);
        int h = plm_get_height(plm);
        if (w > VID_MAX_W || h > VID_MAX_H) {
            plm_destroy(plm);
            g_plm = NULL;
            stop_video_audio();
            snprintf(g_status_msg, sizeof(g_status_msg),
                     "分辨率 %dx%d 超出 480x272，请在电脑 Studio 转码后播放", w, h);
            return;
        }
        if (w > 0 && h > 0) {
            g_vid_w = w;
            g_vid_h = h;
        }
        /* Decode initial frame immediately */
        plm_decode(plm, 0.05);
        return;
    }

    /* VK_RGB565 */
    FILE *f = fopen(it->path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        g_vid_file = f;
        g_vid_total_frames = sz / LEGACY_FRAME_BYTES;
        g_vid_cur_frame = 0;
        g_vid_w = LEGACY_VID_W;
        g_vid_h = LEGACY_VID_H;
        if (g_vid_total_frames > 0) {
            size_t rd = fread(g_frame, 1, LEGACY_FRAME_BYTES, g_vid_file);
            if (rd == LEGACY_FRAME_BYTES) {
                g_vid_cur_frame = 1;
                g_frame_ready = 1;
            }
        }
    }
}

static void ensure_tcp_server(void) {
    if (g_listen_fd >= 0) return;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9000);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 && listen(fd, 1) == 0) {
        g_listen_fd = fd;
    } else {
        close(fd);
    }
}

static void close_tcp_server(void) {
    if (g_client_fd >= 0) { close(g_client_fd); g_client_fd = -1; }
    if (g_listen_fd >= 0) { close(g_listen_fd); g_listen_fd = -1; }
    g_net_filled = 0;
}

void video_pause_if_playing(void) {
    g_fullscreen = 0;
    close_tcp_server();
    if (g_plm || g_aud_th_valid) {
        g_playing = 0;
        if (g_plm) plm_set_audio_enabled(g_plm, 0);
        stop_video_audio();
    }
}

void video_open_file(const char *path) {
    if (!path || !path[0]) return;
    close_tcp_server();
    scan_videos();
    int found = -1;
    for (int i = 0; i < g_video_count; i++) {
        if (strcmp(g_videos[i].src_path, path) == 0 || strcmp(g_videos[i].path, path) == 0) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        found = (g_video_count < MAX_VIDEOS) ? g_video_count++ : (MAX_VIDEOS - 1);
        const char *slash = strrchr(path, '/');
        const char *fn = slash ? slash + 1 : path;
        const char *dot = strrchr(fn, '.');
        int sl = dot ? (int)(dot - fn) : (int)strlen(fn);
        snprintf(g_videos[found].title, 64, "%.*s", sl > 58 ? 58 : sl, fn);
        snprintf(g_videos[found].path, 320, "%s", path);
        snprintf(g_videos[found].src_path, 320, "%s", path);
        if (dot && (strcasecmp(dot, ".mpg") == 0 || strcasecmp(dot, ".mpeg") == 0)) {
            g_videos[found].kind = VK_MPG;
        } else if (dot && strcasecmp(dot, ".rgb565") == 0) {
            g_videos[found].kind = VK_RGB565;
        } else {
            g_videos[found].kind = VK_MP4_PENDING;
        }
    }
    g_mode = 1;
    g_playing = 1;
    g_fullscreen = 0;
    open_video_index(found);
}

static void render_demo_frame(int t) {
    g_vid_w = LEGACY_VID_W;
    g_vid_h = LEGACY_VID_H;
    float ft = t * 0.08f;
    int bx = (int)(LEGACY_VID_W * 0.5f + cosf(ft * 0.9f) * 100.0f);
    int by = (int)(LEGACY_VID_H * 0.5f + sinf(ft * 1.3f) * 52.0f);
    for (int y = 0; y < LEGACY_VID_H; y++) {
        uint16_t *row = g_frame + y * LEGACY_VID_W;
        int dy = y - by;
        for (int x = 0; x < LEGACY_VID_W; x++) {
            int dx = x - bx;
            int d2 = dx * dx + dy * dy;
            if (d2 < 26 * 26) {
                uint8_t shade = (uint8_t)(255 - (d2 * 180) / (26 * 26));
                row[x] = rgb565(shade, (uint8_t)(shade * 0.85f), 60);
            } else {
                uint8_t r = (uint8_t)(40 + ((x + t * 3) & 63) * 2);
                uint8_t g = (uint8_t)(30 + (((y * 2) - t * 2) & 63) * 2);
                uint8_t b = (uint8_t)(90 + (((x ^ y) + t) & 63) * 2);
                row[x] = rgb565(r, g, b);
            }
        }
    }
    g_frame_ready = 1;
}

static void get_vid_rects(Rect *viewport, Rect *seek_bar, Rect btns[5]) {
    int w = gfx_width(), h = gfx_height();
    int foot_h = 90;
    int avail_h = h - TOPBAR_H - foot_h - 14;
    int avail_w = w - 32;
    int vw = avail_w;
    int vh = (vw * 9) / 16;
    if (vh > avail_h) {
        vh = avail_h;
        vw = (vh * 16) / 9;
    }
    *viewport = (Rect){(w - vw) / 2, TOPBAR_H + 8 + (avail_h - vh) / 2, vw, vh};
    *seek_bar = (Rect){92, h - 88, w - 184, 24};

    int y = h - 60;
    int bw[5] = {128, 144, 144, 132, 140};
    int bx = 32;
    for (int i = 0; i < 5; i++) {
        btns[i] = (Rect){bx, y, bw[i], 50};
        bx += bw[i] + 12;
    }
}

void video_init(void) {
    g_tick_idx = 0;
    scan_videos();
    if (g_video_count > 0) {
        g_mode = 1;
        /* Pick first already-decoded .mpg or .rgb565 at startup so boot never blocks on Studio */
        int pick = 0;
        for (int i = 0; i < g_video_count; i++) {
            if (g_videos[i].kind == VK_MPG || g_videos[i].kind == VK_RGB565) {
                pick = i;
                break;
            }
        }
        g_playing = 0; /* stay silent at cold boot until user enters SCREEN_VIDEO */
        open_video_index(pick);
    } else {
        render_demo_frame(0);
    }
}

void video_reload(void) {
    g_fullscreen = 0;
    scan_videos();
    if (g_video_count > 0 && g_mode != 2) {
        g_mode = 1;
        g_playing = 1;
        open_video_index(g_video_idx);
    }
}

void video_shutdown(void) {
    close_local_file();
    close_tcp_server();
    if (g_aud_ring) {
        free(g_aud_ring);
        g_aud_ring = NULL;
    }
}

void video_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type == TOUCH_SWIPE_LEFT && g_mode == 1 && g_video_count > 1) {
        g_playing = 1;
        open_video_index((g_video_idx + 1) % g_video_count);
        st->need_redraw = 1;
        return;
    }
    if (ev->type == TOUCH_SWIPE_RIGHT && g_mode == 1 && g_video_count > 1) {
        g_playing = 1;
        open_video_index((g_video_idx - 1 + g_video_count) % g_video_count);
        st->need_redraw = 1;
        return;
    }

    if (ev->type != TOUCH_TAP) return;
    if (g_fullscreen) {
        g_fullscreen = 0;
        st->need_redraw = 1;
        return;
    }
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) {
        video_pause_if_playing();
        return;
    }

    Rect vp, seek_bar, btns[5];
    get_vid_rects(&vp, &seek_bar, btns);

    if (g_mode == 1 && rect_contains(seek_bar, ev->x, ev->y)) {
        if (g_plm && g_mpg_dur > 0.1) {
            double t = ((double)(ev->x - seek_bar.x) / (double)seek_bar.w) * g_mpg_dur;
            if (t < 0.0) t = 0.0;
            if (t >= g_mpg_dur) t = g_mpg_dur - 0.1;
            plm_seek(g_plm, t, 0);
            g_mpg_time = plm_get_time(g_plm);
            g_last_dec_ms = st->now_ms;
            st->need_redraw = 1;
            return;
        }
        if (g_vid_file && g_vid_total_frames > 0) {
            long target = ((long)(ev->x - seek_bar.x) * g_vid_total_frames) / seek_bar.w;
            if (target < 0) target = 0;
            if (target >= g_vid_total_frames) target = g_vid_total_frames - 1;
            fseek(g_vid_file, target * LEGACY_FRAME_BYTES, SEEK_SET);
            g_vid_cur_frame = target;
            fread(g_frame, 1, LEGACY_FRAME_BYTES, g_vid_file);
            st->need_redraw = 1;
            return;
        }
    }

    if (rect_contains(btns[0], ev->x, ev->y)) {
        g_playing = !g_playing;
        if (g_playing) {
            if (g_mode == 1 && g_plm) {
                int sr = plm_get_samplerate(g_plm);
                if (sr >= 8000 && sr <= 48000) {
                    plm_set_audio_enabled(g_plm, 1);
                    start_video_audio(sr);
                }
            } else if (g_mode == 1 && !g_plm && g_video_count > 0 &&
                       g_videos[g_video_idx].kind == VK_MP4_PENDING) {
                start_convert_async(g_videos[g_video_idx].src_path);
            }
            g_last_dec_ms = st->now_ms;
        } else {
            if (g_plm) plm_set_audio_enabled(g_plm, 0);
            stop_video_audio();
        }
        st->need_redraw = 1;
    } else if (rect_contains(btns[1], ev->x, ev->y)) {
        g_mode = (g_mode + 1) % 3;
        if (g_mode == 1) {
            close_tcp_server();
            scan_videos();
            g_playing = 1;
            open_video_index(g_video_idx);
        } else if (g_mode == 2) {
            close_local_file();
            ensure_tcp_server();
            g_net_filled = 0;
            g_net_frames = 0;
            g_vid_w = LEGACY_VID_W;
            g_vid_h = LEGACY_VID_H;
        } else {
            close_local_file();
            close_tcp_server();
        }
        st->need_redraw = 1;
    } else if (rect_contains(btns[2], ev->x, ev->y)) {
        if (g_mode == 1 && g_video_count > 0) {
            g_playing = 1;
            open_video_index((g_video_idx + 1) % g_video_count);
        } else if (g_mode != 1) {
            g_mode = 1;
            close_tcp_server();
            scan_videos();
            g_playing = 1;
            open_video_index(g_video_idx);
        }
        st->need_redraw = 1;
    } else if (rect_contains(btns[3], ev->x, ev->y) || rect_contains(vp, ev->x, ev->y)) {
        if (g_frame_ready || g_mode == 0) {
            g_fullscreen = 1;
            st->need_redraw = 1;
        }
    } else if (rect_contains(btns[4], ev->x, ev->y)) {
        g_tick_idx = 0;
        if (g_mode == 1 && g_plm) {
            plm_seek(g_plm, 0.0, 0);
            g_mpg_time = 0.0;
            g_last_dec_ms = st->now_ms;
        } else if (g_mode == 1 && g_vid_file) {
            fseek(g_vid_file, 0, SEEK_SET);
            g_vid_cur_frame = 0;
        }
        st->need_redraw = 1;
    }
}

void video_tick(AppState *st) {
    /* Handle async MP4 conversion completion */
    int conv_done = 0;
    char out_mpg[320] = "", out_err[160] = "";
    pthread_mutex_lock(&g_conv_mu);
    if (g_conv_dirty) {
        g_conv_dirty = 0;
        conv_done = 1;
        snprintf(out_mpg, sizeof(out_mpg), "%s", g_conv_mpg_out);
        snprintf(out_err, sizeof(out_err), "%s", g_conv_err);
    }
    pthread_mutex_unlock(&g_conv_mu);

    if (conv_done) {
        if (out_mpg[0]) {
            scan_videos();
            if (g_video_idx >= 0 && g_video_idx < g_video_count) {
                g_playing = 1;
                open_video_index(g_video_idx);
            }
        } else {
            snprintf(g_status_msg, sizeof(g_status_msg), "%s",
                     out_err[0] ? out_err : "请先在电脑 Studio (3001) 点一键转换 TF 卡 MP4");
        }
        st->need_redraw = 1;
    }

    if (g_mode == 2) {
        ensure_tcp_server();
        if (g_listen_fd >= 0 && g_client_fd < 0) {
            int cfd = accept(g_listen_fd, NULL, NULL);
            if (cfd >= 0) {
                int fl = fcntl(cfd, F_GETFL, 0);
                fcntl(cfd, F_SETFL, fl | O_NONBLOCK);
                g_client_fd = cfd;
                g_net_filled = 0;
            }
        }
        if (g_client_fd >= 0 && g_playing) {
            for (int iter = 0; iter < 8; iter++) {
                ssize_t n = recv(g_client_fd, g_net_buf + g_net_filled,
                                 LEGACY_FRAME_BYTES - g_net_filled, 0);
                if (n > 0) {
                    g_net_filled += (size_t)n;
                    if (g_net_filled >= LEGACY_FRAME_BYTES) {
                        memcpy(g_frame, g_net_buf, LEGACY_FRAME_BYTES);
                        g_vid_w = LEGACY_VID_W;
                        g_vid_h = LEGACY_VID_H;
                        g_frame_ready = 1;
                        g_net_filled = 0;
                        g_net_frames++;
                        g_fps_frames++;
                        st->need_redraw = 1;
                    }
                } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                    close(g_client_fd);
                    g_client_fd = -1;
                    g_net_filled = 0;
                    st->need_redraw = 1;
                    break;
                } else {
                    break;
                }
            }
        }
    }

    if (g_playing && g_mode == 1 && g_plm) {
        if (g_last_dec_ms == 0) g_last_dec_ms = st->now_ms;
        uint64_t diff = st->now_ms - g_last_dec_ms;
        if (diff >= 30) {
            double dt = (double)diff / 1000.0;
            if (dt > 0.12) dt = 0.12;
            g_last_dec_ms = st->now_ms;
            plm_decode(g_plm, dt);
            g_mpg_time = plm_get_time(g_plm);
            st->need_redraw = 1;
        }
    } else if (g_playing && (g_mode == 0 || (g_mode == 1 && g_vid_file))) {
        uint64_t period = (g_mode == 1) ? 66 : 33;
        if (st->now_ms - g_last_frame_ms >= period) {
            g_last_frame_ms = st->now_ms;
            if (g_mode == 0) {
                render_demo_frame(g_tick_idx++);
                g_fps_frames++;
            } else if (g_mode == 1 && g_vid_file) {
                size_t rd = fread(g_frame, 1, LEGACY_FRAME_BYTES, g_vid_file);
                if (rd < LEGACY_FRAME_BYTES) {
                    fseek(g_vid_file, 0, SEEK_SET);
                    g_vid_cur_frame = 0;
                    fread(g_frame, 1, LEGACY_FRAME_BYTES, g_vid_file);
                } else {
                    g_vid_cur_frame++;
                }
                g_frame_ready = 1;
                g_fps_frames++;
            }
            st->need_redraw = 1;
        }
    }

    if (st->now_ms - g_fps_window_ms >= 1000) {
        g_fps_val = g_fps_frames;
        g_fps_frames = 0;
        g_fps_window_ms = st->now_ms;
        if (!g_fullscreen) st->need_redraw = 1;
    }
}

void video_render(AppState *st) {
    int w = gfx_width(), h = gfx_height();
    int show_frame = (g_mode == 0 || (g_mode == 1 && (g_plm || g_vid_file) && g_frame_ready) ||
                      (g_mode == 2 && g_net_frames > 0 && g_frame_ready));

    if (g_fullscreen) {
        gfx_clear(0);
        if (show_frame) {
            gfx_blit_rgb565(0, 0, w, h, g_frame, g_vid_w, g_vid_h);
        }
        return;
    }

    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "视频播放器", 1);

    Rect vp, seek_bar, btns[5];
    get_vid_rects(&vp, &seek_bar, btns);

    gfx_fill_round_rect(vp.x - 4, vp.y - 4, vp.w + 8, vp.h + 8, 12, UI->ink);

    if (show_frame) {
        gfx_blit_rgb565(vp.x, vp.y, vp.w, vp.h, g_frame, g_vid_w, g_vid_h);
    } else {
        gfx_fill_rect(vp.x, vp.y, vp.w, vp.h, rgb565(16, 17, 20));
        uint16_t on_dark = rgb565(246, 243, 238);
        gfx_set_clip(vp.x + 16, vp.y + 40, vp.w - 32, vp.h - 46);
        if (g_mode == 1 && g_video_count > 0) {
            gfx_draw_text_bold(vp.x + 20, vp.y + 48, g_vid_name, 20, on_dark);
            const char *m1 = g_status_msg[0] ? g_status_msg : "点「播放」通过电脑 Studio 转码有声视频";
            gfx_draw_text_page((Rect){vp.x + 20, vp.y + 88, vp.w - 40, 62},
                               m1, (int)strlen(m1), 0, 15, 4, rgb565(220, 215, 205));
            const char *m2 = "转码后缓存在 TF 卡 .zb_mpg，离线也可直接播放";
            gfx_draw_text_page((Rect){vp.x + 20, vp.y + 156, vp.w - 40, 56},
                               m2, (int)strlen(m2), 0, 13, 4, rgb565(155, 162, 175));
        } else if (g_mode == 1) {
            gfx_draw_text_bold(vp.x + 20, vp.y + 52, "未扫描到视频文件", 20, on_dark);
            const char *m3 = "请将 .mp4/.mpg 放入 TF 卡 Movies 目录，或在 Studio(3001) 上传";
            gfx_draw_text_page((Rect){vp.x + 20, vp.y + 92, vp.w - 40, 80},
                               m3, (int)strlen(m3), 0, 14, 4, rgb565(180, 176, 170));
        } else {
            char line[96];
            snprintf(line, sizeof(line), "等待推流：tcp %s:9000",
                     st->ip_addr[0] ? st->ip_addr : "设备IP");
            gfx_draw_text_bold(vp.x + 20, vp.y + 52, "已就绪，等待局域网投屏", 20, on_dark);
            gfx_draw_text_page((Rect){vp.x + 20, vp.y + 92, vp.w - 40, 60},
                               line, (int)strlen(line), 0, 14, 4, rgb565(180, 176, 170));
        }
        gfx_reset_clip();
    }

    /* Overlay HUD */
    char hud[128];
    if (g_mode == 0) {
        snprintf(hud, sizeof(hud), "演示动画 · 点画面全屏 | %d FPS", g_fps_val);
    } else if (g_mode == 1) {
        snprintf(hud, sizeof(hud), "%d/%d: %s%s | %d FPS",
                 g_video_count > 0 ? g_video_idx + 1 : 0, g_video_count,
                 g_vid_name[0] ? g_vid_name : "无",
                 g_plm ? " (有声)" : "", g_fps_val);
    } else {
        snprintf(hud, sizeof(hud), "推流 %s | 帧:%d | %d FPS",
                 g_client_fd >= 0 ? "已连接" : "监听9000", g_net_frames, g_fps_val);
    }
    gfx_fill_round_rect_alpha(vp.x + 8, vp.y + 8, vp.w - 16, 28, 14, rgb565(10, 12, 16), 150);
    gfx_set_clip(vp.x + 14, vp.y + 8, vp.w - 28, 28);
    gfx_draw_text(vp.x + 18, vp.y + 12, hud, 13, rgb565(246, 243, 238));
    gfx_reset_clip();

    /* Interactive Seek Bar (local mode) */
    if (g_mode == 1 && ((g_plm && g_mpg_dur > 0.1) || (g_vid_file && g_vid_total_frames > 0))) {
        int cur_s = 0, tot_s = 1;
        if (g_plm && g_mpg_dur > 0.1) {
            cur_s = (int)g_mpg_time;
            tot_s = (int)g_mpg_dur;
            if (tot_s < 1) tot_s = 1;
        } else {
            cur_s = (int)(g_vid_cur_frame / 15);
            tot_s = (int)(g_vid_total_frames / 15);
            if (tot_s < 1) tot_s = 1;
        }
        char cs[16], ts[16];
        snprintf(cs, sizeof(cs), "%02d:%02d", cur_s / 60, cur_s % 60);
        snprintf(ts, sizeof(ts), "%02d:%02d", tot_s / 60, tot_s % 60);
        gfx_draw_text(22, seek_bar.y + 2, cs, 14, UI->muted);
        gfx_fill_round_rect(seek_bar.x, seek_bar.y + 8, seek_bar.w, 6, 3, UI->surface_alt);
        int fw = (cur_s * seek_bar.w) / tot_s;
        if (fw > seek_bar.w) fw = seek_bar.w;
        if (fw < 0) fw = 0;
        if (fw > 4) gfx_fill_round_rect(seek_bar.x, seek_bar.y + 8, fw, 6, 3, UI->accent);
        gfx_fill_circle(seek_bar.x + fw, seek_bar.y + 11, 6, UI->ink);
        gfx_draw_text(w - 82, seek_bar.y + 2, ts, 14, UI->muted);
    }

    const char *mode_labels[3] = {"模式:演示", "模式:本地", "模式:推流"};
    ui_btn(btns[0], g_playing ? "暂停" : "播放", UI_BTN_PRIMARY, 0, 15);
    ui_btn(btns[1], mode_labels[g_mode], UI_BTN_QUIET, 0, 14);
    ui_btn(btns[2], (g_mode == 1) ? "下一部" : "切本地", UI_BTN_GHOST, 0, 14);
    ui_btn(btns[3], "全屏", UI_BTN_GHOST, 0, 15);
    ui_btn(btns[4], "重播", UI_BTN_GHOST, 0, 15);
}
