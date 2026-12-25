#include "apps.h"
#include "minimp3.h"
#include "net_http.h"
#include "voice_hud.h"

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
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_SONGS      512
#define MAX_LRC        256
#define VIS_BANDS      20
#define VIS_WAVE_PTS   64
#define LIST_ROW_STEP  62
#define LIST_ROW_H     54
#define STUDIO_CONF    "/mnt/udisk/studio.conf"

typedef struct {
    char title[96];
    char path[320];
    int  has_lrc;
    dev_t dev;
    ino_t ino;
} SongItem;

typedef struct {
    int  time_ms;
    char text[96];
} LrcLine;

/* Tabs: 0=Music Player, 1=Song Playlist, 2=White Noise */
static int g_tab = 0;

/* White noise state */
static int g_noise_idx = 0;
static const char *g_noise_names[5] = {"细雨绵绵", "海浪涛声", "温暖篝火", "柔和粉噪", "山间溪流"};
static int g_timer_opts[4] = {0, 15, 30, 60};
static int g_timer_idx = 0;

/* Music playlist & lyrics state */
static SongItem g_songs[MAX_SONGS];
static int g_song_count = 0;
static int g_song_idx = 0;
static int g_play_mode = 0; /* 0=loop all, 1=loop one, 2=shuffle */
static int g_vis_mode = 0;  /* 0=Vinyl+LRC, 1=Spectrum+LRC, 2=Waveform+LRC, 3=Full LRC */
static int g_sys_vol = 28;  /* 0..40 */

static LrcLine g_lrc[MAX_LRC];
static int g_lrc_count = 0;
static int g_cur_lrc = 0;
static int g_cur_play_ms = 0;
static int g_total_play_ms = 0;
static int g_song_bitrate = 0;
static int g_song_hz = 0;

/* Online lyrics fetcher state */
static char g_studio_url[128] = "";
static char g_lrc_status[96] = "";
static volatile int g_lrc_fetching = 0;
static volatile int g_lrc_req_seq = 0;
static volatile int g_lrc_dirty = 0;

/* Playlist vertical drag-scroll state */
static int g_scroll_y = 0;
static int g_dragging = 0;
static int g_drag_start_y = 0;
static int g_drag_start_scroll = 0;
static int g_drag_moved = 0;

/* Live visualizer telemetry */
static int g_vis_bands[VIS_BANDS];
static int g_vis_peaks[VIS_BANDS];
static int8_t g_vis_wave[VIS_WAVE_PTS];
static int g_vis_energy = 0;
static int g_vinyl_angle = 0;
static int g_play_worker_mode = 1; /* 0=white noise, 1=music */

/* Ambient fullscreen mode: hides every control 5s after the last touch */
#define FS_DELAY_MS 5000
static int g_fs = 0;
static uint64_t g_last_touch_ms = 0;
static uint64_t g_fs_enter_ms = 0;

/* Playback thread & sink */
static volatile int g_zen_playing = 0;
static volatile int g_zen_stop = 0;
static pthread_t g_zen_th;
static int g_zen_th_valid = 0;
static pid_t g_zen_pid = -1;
static int g_zen_fd = -1;
static uint64_t g_stop_at_ms = 0;
static pthread_mutex_t g_zlock = PTHREAD_MUTEX_INITIALIZER;

static void url_encode_q(const char *src, char *dst, size_t cap) {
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

static void load_studio_url(void) {
    FILE *f = fopen(STUDIO_CONF, "r");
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
                pthread_mutex_lock(&g_zlock);
                snprintf(g_studio_url, sizeof(g_studio_url), "%s", v);
                pthread_mutex_unlock(&g_zlock);
            }
        }
    }
    fclose(f);
}

static void *zen_vol_worker(void *arg) {
    int target = (int)(intptr_t)arg;
    pid_t pid = fork();
    if (pid == 0) {
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, STDOUT_FILENO); dup2(dn, STDERR_FILENO); close(dn); }
        char vs[16];
        snprintf(vs, sizeof(vs), "%d", target);
        execl("/var/upgrade/mp_cli", "mp_cli", "vol", vs, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, NULL, 0);
    return NULL;
}

static int query_or_set_vol(int set_new, int target_vol) {
    if (set_new) {
        if (target_vol < 0) target_vol = 0;
        if (target_vol > 40) target_vol = 40;
        g_sys_vol = target_vol;
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_create(&th, &attr, zen_vol_worker, (void *)(intptr_t)target_vol);
        pthread_attr_destroy(&attr);
        return g_sys_vol;
    }
    FILE *fp = popen("/var/upgrade/mp_cli vol", "r");
    if (!fp) return g_sys_vol;
    char buf[64] = {0};
    if (fgets(buf, sizeof(buf), fp)) {
        char *p = strstr(buf, "VOL:");
        if (p) {
            int v = atoi(p + 4);
            if (v >= 0 && v <= 40) g_sys_vol = v;
        }
    }
    pclose(fp);
    return g_sys_vol;
}

static void make_lrc_path(const char *mp3_path, char *out, size_t cap) {
    snprintf(out, cap, "%s", mp3_path);
    size_t n = strlen(out);
    if (n > 4 && strcasecmp(out + n - 4, ".mp3") == 0) {
        snprintf(out + n - 4, cap - (n - 4), ".lrc");
    } else if (n + 5 < cap) {
        snprintf(out + n, cap - n, ".lrc");
    }
}

typedef struct {
    SongItem *items;
    int count;
    dev_t seen_dir_dev[64];
    ino_t seen_dir_ino[64];
    int seen_dir_cnt;
} ScanCtx;

static int song_exists(const ScanCtx *ctx, const char *path, dev_t dev, ino_t ino) {
    for (int i = 0; i < ctx->count; i++) {
        if (strcasecmp(ctx->items[i].path, path) == 0) return 1;
        if (ino != 0 && ctx->items[i].ino == ino && ctx->items[i].dev == dev) return 1;
    }
    return 0;
}

static int dir_already_seen(ScanCtx *ctx, dev_t dev, ino_t ino) {
    if (ino == 0) return 0;
    for (int i = 0; i < ctx->seen_dir_cnt; i++) {
        if (ctx->seen_dir_ino[i] == ino && ctx->seen_dir_dev[i] == dev) return 1;
    }
    if (ctx->seen_dir_cnt < 64) {
        ctx->seen_dir_dev[ctx->seen_dir_cnt] = dev;
        ctx->seen_dir_ino[ctx->seen_dir_cnt] = ino;
        ctx->seen_dir_cnt++;
    }
    return 0;
}

static void copy_utf8_stem(char *dst, size_t cap, const char *name, size_t stem_len) {
    size_t n = stem_len < cap - 1 ? stem_len : cap - 1;
    while (n > 0 && (((unsigned char)name[n] & 0xC0) == 0x80)) n--;
    if (n == 0 && stem_len > 0) n = stem_len < cap - 1 ? stem_len : cap - 1;
    memcpy(dst, name, n);
    dst[n] = '\0';
}

static int skip_scan_dir(const char *name) {
    return name[0] == '.' ||
           strcasecmp(name, "Android") == 0 ||
           strcasecmp(name, "LOST.DIR") == 0 ||
           strcasecmp(name, "MISC") == 0 ||
           strcasecmp(name, "System Volume Information") == 0 ||
           strcasecmp(name, "tts_cache") == 0 ||
           strcasecmp(name, "videochat") == 0 ||
           strcasecmp(name, "wechat") == 0;
}

static void scan_dir_mp3(ScanCtx *ctx, const char *dir, int depth) {
    if (depth < 0 || ctx->count >= MAX_SONGS) return;
    struct stat dst;
    if (stat(dir, &dst) != 0 || !S_ISDIR(dst.st_mode)) return;
    if (dir_already_seen(ctx, dst.st_dev, dst.st_ino)) return;

    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && ctx->count < MAX_SONGS) {
        const char *nm = ent->d_name;
        if (nm[0] == '.') continue; /* skip ., .., and macOS ._* AppleDouble files */
        char full[320];
        int fl = snprintf(full, sizeof(full), "%s/%s", dir, nm);
        if (fl <= 0 || fl >= (int)sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth > 0 && !skip_scan_dir(nm)) scan_dir_mp3(ctx, full, depth - 1);
            continue;
        }
        if (!S_ISREG(st.st_mode) || st.st_size < 256) continue;
        size_t n = strlen(nm);
        if (n > 4 && strcasecmp(nm + n - 4, ".mp3") == 0) {
            if (song_exists(ctx, full, st.st_dev, st.st_ino)) continue;
            SongItem *s = &ctx->items[ctx->count++];
            copy_utf8_stem(s->title, sizeof(s->title), nm, n - 4);
            snprintf(s->path, sizeof(s->path), "%s", full);
            s->dev = st.st_dev;
            s->ino = st.st_ino;
            char lrc_p[320];
            make_lrc_path(full, lrc_p, sizeof(lrc_p));
            s->has_lrc = (access(lrc_p, R_OK) == 0) ? 1 : 0;
        }
    }
    closedir(d);
}

static const char *strip_num_prefix(const char *s) {
    if (!s) return "";
    const char *p = s;
    if (*p >= '0' && *p <= '9') {
        while (*p >= '0' && *p <= '9') p++;
        if ((*p == '-' || *p == '_' || *p == '.') && p[1] != '\0') {
            p++;
            while (*p == ' ') p++;
            return p;
        }
    }
    return s;
}

static int cmp_song(const void *a, const void *b) {
    const SongItem *sa = (const SongItem *)a;
    const SongItem *sb = (const SongItem *)b;
    const char *pa = sa->title;
    const char *pb = sb->title;
    while (*pa && *pb) {
        if (*pa >= '0' && *pa <= '9' && *pb >= '0' && *pb <= '9') {
            unsigned long na = 0, nb = 0;
            while (*pa >= '0' && *pa <= '9') { na = na * 10 + (unsigned long)(*pa - '0'); pa++; }
            while (*pb >= '0' && *pb <= '9') { nb = nb * 10 + (unsigned long)(*pb - '0'); pb++; }
            if (na != nb) return (na < nb) ? -1 : 1;
        } else {
            unsigned char ca = (unsigned char)*pa;
            unsigned char cb = (unsigned char)*pb;
            if (ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
            if (cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
            if (ca != cb) return (ca < cb) ? -1 : 1;
            pa++;
            pb++;
        }
    }
    if (*pa != *pb) return (*pa == '\0') ? -1 : 1;
    return strcasecmp(sa->path, sb->path);
}

static void ensure_tf_mounted_quick(void) {
#ifndef ZB_PREVIEW
    if (access("/dev/mmcblk0p1", F_OK) != 0 && access("/dev/mmcblk0", F_OK) != 0) return;
    FILE *mf = fopen("/proc/mounts", "r");
    int mounted = 0;
    if (mf) {
        char line[256];
        while (fgets(line, sizeof(line), mf)) {
            if (strstr(line, " /mnt/card ")) { mounted = 1; break; }
        }
        fclose(mf);
    }
    if (!mounted) {
        system("mkdir -p /mnt/card 2>/dev/null; "
               "for dev in /dev/mmcblk0p1 /dev/mmcblk0 /dev/mmcblk1p1; do "
               "  [ -b \"$dev\" ] && (mount -t vfat -o iocharset=utf8 \"$dev\" /mnt/card 2>/dev/null || mount \"$dev\" /mnt/card 2>/dev/null) && break; "
               "done");
    }
#endif
}

static void scan_songs(void) {
    ensure_tf_mounted_quick();
    char prev_path[320] = "";
    pthread_mutex_lock(&g_zlock);
    if (g_song_idx >= 0 && g_song_idx < g_song_count) {
        snprintf(prev_path, sizeof(prev_path), "%s", g_songs[g_song_idx].path);
    }
    pthread_mutex_unlock(&g_zlock);

    SongItem *tmp = (SongItem *)calloc(MAX_SONGS, sizeof(SongItem));
    if (!tmp) return;
    ScanCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.items = tmp;

    const char *dirs[5] = {"/mnt/card/Music", "/mnt/card/music", "/mnt/udisk/music", "/mnt/card", "/mnt/udisk"};
    for (int di = 0; di < 5; di++) {
        scan_dir_mp3(&ctx, dirs[di], di < 3 ? 3 : 2);
    }
    if (ctx.count > 1) {
        qsort(ctx.items, (size_t)ctx.count, sizeof(SongItem), cmp_song);
    }
    if (ctx.count == 0) {
        snprintf(ctx.items[0].title, sizeof(ctx.items[0].title), "内置示例音频 (请上传 MP3)");
        snprintf(ctx.items[0].path, sizeof(ctx.items[0].path), "/var/upgrade/use_limit_exhausted.mp3");
        ctx.items[0].has_lrc = 0;
        ctx.count = 1;
    }

    int new_idx = 0;
    if (prev_path[0]) {
        for (int i = 0; i < ctx.count; i++) {
            if (strcasecmp(ctx.items[i].path, prev_path) == 0) {
                new_idx = i;
                break;
            }
        }
    }

    pthread_mutex_lock(&g_zlock);
    memcpy(g_songs, ctx.items, (size_t)ctx.count * sizeof(SongItem));
    g_song_count = ctx.count;
    g_song_idx = (new_idx >= 0 && new_idx < g_song_count) ? new_idx : 0;
    pthread_mutex_unlock(&g_zlock);

    fprintf(stderr, "Music: scanned %d songs (first=%s)\n",
            ctx.count, ctx.count > 0 ? ctx.items[0].path : "none");
    free(tmp);
}

static int cmp_lrc(const void *a, const void *b) {
    const LrcLine *la = (const LrcLine *)a;
    const LrcLine *lb = (const LrcLine *)b;
    return (la->time_ms > lb->time_ms) - (la->time_ms < lb->time_ms);
}

static void load_lrc_for_song(const char *mp3_path) {
    char lrc_path[320];
    make_lrc_path(mp3_path, lrc_path, sizeof(lrc_path));

    pthread_mutex_lock(&g_zlock);
    g_lrc_count = 0;
    g_cur_lrc = 0;
    g_lrc_status[0] = '\0';
    pthread_mutex_unlock(&g_zlock);

    FILE *f = fopen(lrc_path, "r");
    if (!f) return;

    LrcLine *temp = (LrcLine *)calloc(MAX_LRC, sizeof(LrcLine));
    if (!temp) {
        fclose(f);
        return;
    }
    int count = 0;
    char line[320];
    while (fgets(line, sizeof(line), f) && count < MAX_LRC) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        /* Parse all [mm:ss.xx] tags at start of line */
        int times[8];
        int nt = 0;
        char *p = line;
        while (*p == '[') {
            int mm = 0, ss = 0, sub = 0;
            char *rb = strchr(p, ']');
            if (!rb) break;
            if (sscanf(p + 1, "%d:%d.%d", &mm, &ss, &sub) == 3) {
                int ms = mm * 60000 + ss * 1000 + (sub >= 100 ? sub : sub * 10);
                if (nt < 8) times[nt++] = ms;
            } else if (sscanf(p + 1, "%d:%d", &mm, &ss) == 2) {
                int ms = mm * 60000 + ss * 1000;
                if (nt < 8) times[nt++] = ms;
            } else {
                nt = 0;
                break;
            }
            p = rb + 1;
        }
        while (*p == ' ' || *p == '\t') p++;
        if (nt > 0 && *p != '\0') {
            for (int i = 0; i < nt && count < MAX_LRC; i++) {
                temp[count].time_ms = times[i];
                snprintf(temp[count].text, sizeof(temp[count].text), "%s", p);
                count++;
            }
        }
    }
    fclose(f);

    if (count > 1) qsort(temp, (size_t)count, sizeof(LrcLine), cmp_lrc);

    pthread_mutex_lock(&g_zlock);
    memcpy(g_lrc, temp, (size_t)count * sizeof(LrcLine));
    g_lrc_count = count;
    g_cur_lrc = 0;
    if (count > 0) snprintf(g_lrc_status, sizeof(g_lrc_status), "已加载同步歌词 (%d 句)", count);
    pthread_mutex_unlock(&g_zlock);
    free(temp);
}

typedef struct {
    int  seq;
    int  song_idx;
    char title[96];
    char mp3_path[320];
} LrcReq;

static void *lrc_fetch_thread(void *arg) {
    LrcReq *req = (LrcReq *)arg;
    char studio[128];
    pthread_mutex_lock(&g_zlock);
    snprintf(studio, sizeof(studio), "%s", g_studio_url);
    pthread_mutex_unlock(&g_zlock);

    if (!studio[0]) {
        load_studio_url();
        pthread_mutex_lock(&g_zlock);
        snprintf(studio, sizeof(studio), "%s", g_studio_url);
        pthread_mutex_unlock(&g_zlock);
    }

    if (!studio[0]) {
        pthread_mutex_lock(&g_zlock);
        if (req->seq == g_lrc_req_seq) {
            g_lrc_status[0] = '\0';
            g_lrc_dirty = 1;
        }
        g_lrc_fetching = 0;
        pthread_mutex_unlock(&g_zlock);
        free(req);
        return NULL;
    }

    char qenc[192], url[384];
    url_encode_q(req->title, qenc, sizeof(qenc));
    snprintf(url, sizeof(url), "%s/api/lyrics?q=%s", studio, qenc);

    char *lrc_buf = (char *)malloc(32768);
    if (!lrc_buf) {
        g_lrc_fetching = 0;
        free(req);
        return NULL;
    }
    int code = http_get(url, lrc_buf, 32768);

    if (req->seq == g_lrc_req_seq) {
        if (code == 200 && strstr(lrc_buf, "[0")) {
            char lrc_path[320];
            make_lrc_path(req->mp3_path, lrc_path, sizeof(lrc_path));
            FILE *wf = fopen(lrc_path, "w");
            if (wf) {
                fputs(lrc_buf, wf);
                fclose(wf);
            }
            load_lrc_for_song(req->mp3_path);
            pthread_mutex_lock(&g_zlock);
            for (int i = 0; i < g_song_count; i++) {
                if (strcasecmp(g_songs[i].path, req->mp3_path) == 0) {
                    g_songs[i].has_lrc = 1;
                    break;
                }
            }
            snprintf(g_lrc_status, sizeof(g_lrc_status), "已自动搜到并缓存同步歌词");
            g_lrc_dirty = 1;
            pthread_mutex_unlock(&g_zlock);
        } else {
            pthread_mutex_lock(&g_zlock);
            snprintf(g_lrc_status, sizeof(g_lrc_status),
                     code == 404 ? "暂未搜到该曲在线歌词 (可在电脑端上传 .lrc)"
                                 : "在线搜歌词超时 (%d)，点击右下「搜歌词」重试", code);
            g_lrc_dirty = 1;
            pthread_mutex_unlock(&g_zlock);
        }
    }

    free(lrc_buf);
    g_lrc_fetching = 0;
    free(req);
    return NULL;
}

static void start_lrc_fetch_for(int song_idx, int force) {
    char title_cp[96] = "", path_cp[320] = "";
    pthread_mutex_lock(&g_zlock);
    if (song_idx >= 0 && song_idx < g_song_count) {
        snprintf(title_cp, sizeof(title_cp), "%s", g_songs[song_idx].title);
        snprintf(path_cp, sizeof(path_cp), "%s", g_songs[song_idx].path);
    }
    pthread_mutex_unlock(&g_zlock);
    if (!path_cp[0] || strncmp(path_cp, "/var/upgrade/", 13) == 0) return;

    char lrc_path[320];
    make_lrc_path(path_cp, lrc_path, sizeof(lrc_path));
    if (!force && access(lrc_path, R_OK) == 0) return;

    LrcReq *req = (LrcReq *)malloc(sizeof(LrcReq));
    if (!req) return;

    pthread_mutex_lock(&g_zlock);
    g_lrc_req_seq++;
    req->seq = g_lrc_req_seq;
    req->song_idx = song_idx;
    snprintf(req->title, sizeof(req->title), "%s", title_cp);
    snprintf(req->mp3_path, sizeof(req->mp3_path), "%s", path_cp);
    snprintf(g_lrc_status, sizeof(g_lrc_status), "正在全网匹配《%s》歌词...", title_cp);
    g_lrc_fetching = 1;
    g_lrc_dirty = 1;
    pthread_mutex_unlock(&g_zlock);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, lrc_fetch_thread, req) != 0) {
        free(req);
        g_lrc_fetching = 0;
    }
    pthread_attr_destroy(&attr);
}

/* ================== Fast Real-Time Spectrum & Waveform Analysis ================== */
static void analyze_pcm_frame(const int16_t *pcm, int samples, int hz) {
    if (!pcm || samples < 64 || hz <= 0) return;
    static const float freqs[VIS_BANDS] = {
        90.0f, 135.0f, 190.0f, 260.0f, 350.0f,
        460.0f, 600.0f, 780.0f, 1000.0f, 1280.0f,
        1600.0f, 2000.0f, 2500.0f, 3100.0f, 3800.0f,
        4600.0f, 5500.0f, 6500.0f, 7600.0f, 9000.0f
    };

    int step = samples / 24;
    if (step < 1) step = 1;
    float dt = (float)step / (float)hz;

    double rms_sum = 0.0;
    int8_t wave_local[VIS_WAVE_PTS];
    for (int w = 0; w < VIS_WAVE_PTS; w++) {
        int idx = (w * samples) / VIS_WAVE_PTS;
        int v = (pcm[idx] * 48) / 22000;
        if (v > 48) v = 48;
        if (v < -48) v = -48;
        wave_local[w] = (int8_t)v;
        double dv = (double)pcm[idx];
        rms_sum += dv * dv;
    }
    int energy = (int)((sqrt(rms_sum / VIS_WAVE_PTS) * 100.0) / 9000.0);
    if (energy > 100) energy = 100;

    int bands_local[VIS_BANDS];
    for (int b = 0; b < VIS_BANDS; b++) {
        float w = 6.2831853f * freqs[b] * dt;
        float coeff = 2.0f * cosf(w);
        float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
        for (int n = 0; n < 24 && n * step < samples; n++) {
            float x = (float)pcm[n * step] * (1.0f / 32768.0f);
            s0 = x + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        float power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
        if (power < 0.0f) power = 0.0f;
        float mag = sqrtf(power) * (b < 5 ? 16.0f : (b < 13 ? 21.0f : 26.0f));
        int pct = (int)(mag + energy * 0.18f);
        if (pct > 100) pct = 100;
        if (pct < 4) pct = 4;
        bands_local[b] = pct;
    }

    pthread_mutex_lock(&g_zlock);
    memcpy(g_vis_wave, wave_local, sizeof(wave_local));
    g_vis_energy = (g_vis_energy * 2 + energy * 3) / 5;
    for (int b = 0; b < VIS_BANDS; b++) {
        int cur = g_vis_bands[b];
        int tgt = bands_local[b];
        int nv = (tgt > cur) ? ((cur + tgt * 2) / 3) : ((cur * 3 + tgt) / 4);
        g_vis_bands[b] = nv;
        if (nv >= g_vis_peaks[b]) g_vis_peaks[b] = nv;
        else if (g_vis_peaks[b] > nv + 2) g_vis_peaks[b] -= 2;
    }
    g_vinyl_angle = (g_vinyl_angle + 4) % 360;
    pthread_mutex_unlock(&g_zlock);
}

/* ================== Audio Output Sink (mp_cli pcm) ================== */
static int zen_spawn_sink(int hz) {
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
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
        char sr[16];
        snprintf(sr, sizeof(sr), "%d", hz);
        char *argv[] = {"mp_cli", "pcm", sr, NULL};
        execv("/var/upgrade/mp_cli", argv);
        _exit(127);
    }
    close(pfd[0]);
    if (pid < 0) { close(pfd[1]); return -1; }
    {
        int fl = fcntl(pfd[1], F_GETFL, 0);
        if (fl >= 0) fcntl(pfd[1], F_SETFL, fl | O_NONBLOCK);
    }
    pthread_mutex_lock(&g_zlock);
    g_zen_pid = pid;
    g_zen_fd = pfd[1];
    pthread_mutex_unlock(&g_zlock);
    return 0;
}

static void zen_signal_sink(void) {
    pthread_mutex_lock(&g_zlock);
    pid_t pid = g_zen_pid;
    pthread_mutex_unlock(&g_zlock);
    if (pid > 0) kill(pid, SIGTERM);
}

static void zen_close_sink(void) {
    pthread_mutex_lock(&g_zlock);
    pid_t pid = g_zen_pid;
    int fd = g_zen_fd;
    g_zen_pid = -1;
    g_zen_fd = -1;
    pthread_mutex_unlock(&g_zlock);
    if (fd >= 0) close(fd);
    if (pid > 0) {
        kill(pid, SIGTERM);
        for (int i = 0; i < 6; i++) {
            if (waitpid(pid, NULL, WNOHANG) > 0) return;
            usleep(50000);
        }
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
}

static int zen_write_pcm(const int16_t *pcm, int samples) {
    pthread_mutex_lock(&g_zlock);
    int fd = g_zen_fd;
    pthread_mutex_unlock(&g_zlock);
    if (fd < 0) return -1;
    const uint8_t *p = (const uint8_t *)pcm;
    int rem = samples * 2;
    while (rem > 0 && !g_zen_stop) {
        struct pollfd pfd = {fd, POLLOUT, 0};
        int pr = poll(&pfd, 1, 60);
        if (pr == 0) continue;
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
        ssize_t n = write(fd, p, (size_t)rem);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (n <= 0) return -1;
        p += n;
        rem -= (int)n;
    }
    return rem == 0 ? 0 : -1;
}

static void *zen_worker(void *arg) {
    int mode = (int)(intptr_t)arg; /* 0=white noise, 1=local mp3 */
    if (mode == 0) {
        if (zen_spawn_sink(24000) == 0) {
            int16_t buf[960];
            float b0 = 0, b1 = 0, b2 = 0, lp = 0;
            uint32_t rng = 123456789u;
            uint64_t sample_idx = 0;
            int ntype = g_noise_idx;
            while (!g_zen_stop) {
                for (int i = 0; i < 960; i++) {
                    rng = rng * 1664525u + 1013904223u;
                    float white = ((float)(int32_t)rng) / 2147483648.0f;
                    b0 = 0.997f * b0 + white * 0.029f;
                    b1 = 0.985f * b1 + white * 0.032f;
                    b2 = 0.950f * b2 + white * 0.048f;
                    float pink = (b0 + b1 + b2 + white * 0.06f) * 2.2f;
                    float out = pink;
                    if (ntype == 0) {
                        lp = lp * 0.65f + white * 0.35f;
                        out = pink * 0.6f + lp * 0.55f;
                    } else if (ntype == 1) {
                        float wave = 0.45f + 0.55f * (0.5f + 0.5f * sinf((float)sample_idx * 0.000045f));
                        out = pink * wave * 1.15f;
                    } else if (ntype == 2) {
                        float crackle = ((rng & 0x3FFF) == 0) ? 0.9f : 0.0f;
                        out = pink * 0.7f + crackle;
                    } else if (ntype == 4) {
                        float mod = 0.7f + 0.3f * sinf((float)sample_idx * 0.0004f);
                        out = (pink * 0.6f + white * 0.25f) * mod;
                    }
                    int s = (int)(out * 9000.0f);
                    if (s > 28000) s = 28000;
                    if (s < -28000) s = -28000;
                    buf[i] = (int16_t)s;
                    sample_idx++;
                }
                if (zen_write_pcm(buf, 960) != 0) break;
            }
        }
        zen_close_sink();
    } else {
        uint8_t *mbuf = (uint8_t *)malloc(32768);
        int16_t *pcm = (int16_t *)malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t));
        int sink_ok = 0, sink_hz = 0;
        int consec_fail = 0;

        while (!g_zen_stop && mbuf && pcm) {
            int cur_idx = 0;
            int cnt_now = 0;
            char path[320] = "";
            pthread_mutex_lock(&g_zlock);
            cnt_now = g_song_count;
            if (cnt_now > 0) {
                if (g_song_idx < 0 || g_song_idx >= cnt_now) g_song_idx = 0;
                cur_idx = g_song_idx;
                snprintf(path, sizeof(path), "%s", g_songs[cur_idx].path);
            }
            pthread_mutex_unlock(&g_zlock);
            if (cnt_now <= 0 || !path[0]) break;

            load_lrc_for_song(path);
            if (g_lrc_count == 0) start_lrc_fetch_for(cur_idx, 0);

            struct stat fst;
            unsigned long file_bytes = (stat(path, &fst) == 0) ? (unsigned long)fst.st_size : 0UL;

            FILE *fp = fopen(path, "rb");
            if (!fp) {
                consec_fail++;
                pthread_mutex_lock(&g_zlock);
                cnt_now = g_song_count;
                if (consec_fail >= cnt_now || cnt_now <= 1) {
                    pthread_mutex_unlock(&g_zlock);
                    break;
                }
                g_song_idx = (g_song_idx + 1) % cnt_now;
                pthread_mutex_unlock(&g_zlock);
                usleep(100000);
                continue;
            }

            /* Skip leading ID3v2 tag(s) (often 300KB-1MB with embedded album art) */
            unsigned long id3_skip = 0;
            for (int t = 0; t < 4; t++) {
                uint8_t hdr[10];
                if (fread(hdr, 1, 10, fp) != 10 || memcmp(hdr, "ID3", 3) != 0) {
                    fseek(fp, (long)id3_skip, SEEK_SET);
                    break;
                }
                unsigned long sz = ((unsigned long)(hdr[6] & 0x7F) << 21) |
                                   ((unsigned long)(hdr[7] & 0x7F) << 14) |
                                   ((unsigned long)(hdr[8] & 0x7F) << 7) |
                                   (unsigned long)(hdr[9] & 0x7F);
                unsigned long step = 10UL + sz + ((hdr[5] & 0x10) ? 10UL : 0UL);
                if (file_bytes > 0 && id3_skip + step >= file_bytes) {
                    fseek(fp, (long)id3_skip, SEEK_SET);
                    break;
                }
                id3_skip += step;
                if (fseek(fp, (long)id3_skip, SEEK_SET) != 0) break;
            }
            if (file_bytes > id3_skip) file_bytes -= id3_skip;

            mp3dec_t dec;
            mp3dec_init(&dec);
            int valid = 0, hz = 0, decoded_any = 0;
            uint64_t tot = 0;
            g_cur_play_ms = 0;
            g_total_play_ms = 0;
            g_song_bitrate = 0;
            g_song_hz = 0;

            while (!g_zen_stop) {
                if (valid < 16384) {
                    size_t r = fread(mbuf + valid, 1, (size_t)(32768 - valid), fp);
                    valid += (int)r;
                    if (r == 0 && valid == 0) break; /* Song finished -> advance track */
                }
                if (valid == 0) break;
                mp3dec_frame_info_t info;
                int samps = mp3dec_decode_frame(&dec, mbuf, valid, pcm, &info);
                if (info.frame_bytes > 0) {
                    valid -= info.frame_bytes;
                    if (valid > 0) memmove(mbuf, mbuf + info.frame_bytes, (size_t)valid);
                } else {
                    if (feof(fp)) break;
                    if (valid > 1024) {
                        memmove(mbuf, mbuf + 512, (size_t)(valid - 512));
                        valid -= 512;
                    }
                    continue;
                }
                if (samps > 0 && info.hz > 0) {
                    if (!sink_ok || sink_hz != info.hz) {
                        if (sink_ok) zen_close_sink();
                        if (zen_spawn_sink(info.hz) != 0) { g_zen_stop = 1; break; }
                        sink_ok = 1;
                        sink_hz = info.hz;
                    }
                    hz = info.hz;
                    g_song_hz = info.hz;
                    decoded_any = 1;
                    consec_fail = 0;
                    if (g_song_bitrate == 0 && info.bitrate_kbps > 0 && file_bytes > 0) {
                        g_song_bitrate = info.bitrate_kbps;
                        g_total_play_ms = (int)(((uint64_t)file_bytes * 8ULL) / (uint64_t)info.bitrate_kbps);
                    }
                    if (info.channels == 2) {
                        for (int i = 0; i < samps; i++) {
                            pcm[i] = (int16_t)(((int)pcm[2 * i] + (int)pcm[2 * i + 1]) >> 1);
                        }
                    }
                    analyze_pcm_frame(pcm, samps, hz);
                    if (zen_write_pcm(pcm, samps) != 0) { g_zen_stop = 1; break; }
                    tot += (uint64_t)samps;
                    g_cur_play_ms = (int)((tot * 1000ULL) / (uint64_t)hz);

                    pthread_mutex_lock(&g_zlock);
                    while (g_cur_lrc + 1 < g_lrc_count && g_lrc[g_cur_lrc + 1].time_ms <= g_cur_play_ms) {
                        g_cur_lrc++;
                    }
                    pthread_mutex_unlock(&g_zlock);
                }
            }
            fclose(fp);
            if (g_zen_stop) break;

            if (!decoded_any) {
                consec_fail++;
                pthread_mutex_lock(&g_zlock);
                int cnt2 = g_song_count;
                if (consec_fail >= cnt2 || cnt2 <= 1) {
                    snprintf(g_lrc_status, sizeof(g_lrc_status), "该音频文件无法解码，请检查格式");
                    g_lrc_dirty = 1;
                    pthread_mutex_unlock(&g_zlock);
                    break;
                }
                g_song_idx = (g_song_idx + 1) % cnt2;
                g_lrc_dirty = 1;
                pthread_mutex_unlock(&g_zlock);
                usleep(120000);
                continue;
            }

            /* Advance according to g_play_mode */
            pthread_mutex_lock(&g_zlock);
            int cnt3 = g_song_count;
            if (g_play_mode == 1 || cnt3 <= 1) {
                pthread_mutex_unlock(&g_zlock);
                usleep(120000);
            } else if (g_play_mode == 2) {
                int nxt = rand() % cnt3;
                if (nxt == g_song_idx) nxt = (nxt + 1) % cnt3;
                g_song_idx = nxt;
                pthread_mutex_unlock(&g_zlock);
            } else {
                g_song_idx = (g_song_idx + 1) % cnt3;
                pthread_mutex_unlock(&g_zlock);
            }
            g_lrc_dirty = 1;
        }
        free(mbuf);
        free(pcm);
        zen_close_sink();
    }
    g_zen_playing = 0;
    return NULL;
}

static void zen_stop_all(void) {
    g_zen_stop = 1;
    /* 先通知子进程退出并等工作线程 join 完成，再关 fd，彻底消除写 fd 竞态 */
    zen_signal_sink();
    if (g_zen_th_valid) {
        pthread_join(g_zen_th, NULL);
        g_zen_th_valid = 0;
    }
    zen_close_sink();
    g_zen_playing = 0;
    pthread_mutex_lock(&g_zlock);
    memset(g_vis_bands, 0, sizeof(g_vis_bands));
    memset(g_vis_peaks, 0, sizeof(g_vis_peaks));
    memset(g_vis_wave, 0, sizeof(g_vis_wave));
    g_vis_energy = 0;
    pthread_mutex_unlock(&g_zlock);
}

static void zen_start(int mode, uint64_t now_ms) {
    fm_pause_if_playing();
    zen_stop_all();
    g_play_worker_mode = mode;
    g_zen_stop = 0;
    g_zen_playing = 1;
    g_cur_play_ms = 0;
    int mins = g_timer_opts[g_timer_idx];
    g_stop_at_ms = (mode == 0 && mins > 0) ? (now_ms + (uint64_t)mins * 60000ULL) : 0;
    if (pthread_create(&g_zen_th, NULL, zen_worker, (void *)(intptr_t)mode) == 0) {
        g_zen_th_valid = 1;
    } else {
        g_zen_playing = 0;
    }
}

void zen_init(void) {
    load_studio_url();
    scan_songs();
    query_or_set_vol(0, 0);
    if (g_song_count > 0) load_lrc_for_song(g_songs[g_song_idx].path);
}

void zen_reload(void) {
    load_studio_url();
    query_or_set_vol(0, 0);
    if (!g_zen_playing) {
        scan_songs();
        if (g_song_count > 0) {
            load_lrc_for_song(g_songs[g_song_idx].path);
            if (g_lrc_count == 0) start_lrc_fetch_for(g_song_idx, 0);
        }
    }
}

void zen_shutdown(void) { zen_stop_all(); }
int zen_is_playing(void) { return g_zen_playing; }
void zen_pause_if_playing(void) { if (g_zen_playing) zen_stop_all(); }

void zen_play_file(const char *path) {
    if (!path || !path[0]) return;
    /* 先停播再重扫，彻底消除后台 zen_worker 切歌 % g_song_count 除零或越界竞态 */
    zen_stop_all();
    scan_songs();
    pthread_mutex_lock(&g_zlock);
    int found = -1;
    for (int i = 0; i < g_song_count; i++) {
        if (strcasecmp(g_songs[i].path, path) == 0) { found = i; break; }
    }
    if (found < 0) {
        found = (g_song_count < MAX_SONGS) ? g_song_count++ : (MAX_SONGS - 1);
        const char *slash = strrchr(path, '/');
        const char *base = slash ? slash + 1 : path;
        size_t blen = strlen(base);
        if (blen > 4 && strcasecmp(base + blen - 4, ".mp3") == 0) blen -= 4;
        copy_utf8_stem(g_songs[found].title, sizeof(g_songs[found].title), base, blen);
        snprintf(g_songs[found].path, sizeof(g_songs[found].path), "%s", path);
        struct stat st;
        if (stat(path, &st) == 0) { g_songs[found].dev = st.st_dev; g_songs[found].ino = st.st_ino; }
        else { g_songs[found].dev = 0; g_songs[found].ino = 0; }
        char lrc_p[320];
        make_lrc_path(path, lrc_p, sizeof(lrc_p));
        g_songs[found].has_lrc = (access(lrc_p, R_OK) == 0) ? 1 : 0;
    }
    g_song_idx = found;
    pthread_mutex_unlock(&g_zlock);
    g_tab = 0;
    g_fs = 0;
    g_last_touch_ms = 0;
    zen_start(1, 0);
}

/* ================== Playlist Scroll Helpers ================== */
static int list_max_scroll(int view_h) {
    int total = g_song_count * LIST_ROW_STEP;
    return total > view_h ? (total - view_h) : 0;
}

static int list_clamp_scroll(int y, int view_h) {
    int mx = list_max_scroll(view_h);
    if (y < 0) return 0;
    if (y > mx) return mx;
    return y;
}

void zen_handle_event(AppState *st, const TouchEvent *ev) {
    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 10;

    g_last_touch_ms = st->now_ms;
    if (g_fs) {
        /* First touch after entering ambient mode only brings the UI back */
        g_fs = 0;
        st->need_redraw = 1;
        return;
    }

    if (g_tab == 1) {
        Rect list_box = {20, y + 58, w - 40, h - (y + 58) - 16};
        int view_h = list_box.h - 16;

        if (ev->type == TOUCH_DOWN) {
            g_dragging = 0;
            g_drag_moved = 0;
            if (rect_contains(list_box, ev->x, ev->y)) {
                g_dragging = 1;
                g_drag_start_y = ev->y;
                g_drag_start_scroll = g_scroll_y;
            }
            return;
        }
        if (ev->type == TOUCH_MOVE) {
            if (g_dragging) {
                int dy = ev->y - g_drag_start_y;
                if (abs(dy) > 10) g_drag_moved = 1;
                g_scroll_y = list_clamp_scroll(g_drag_start_scroll - dy, view_h);
                st->need_redraw = 1;
            }
            return;
        }
        if (ev->type == TOUCH_UP) {
            g_dragging = 0;
            return;
        }
        if (ev->type == TOUCH_SWIPE_UP) {
            if (rect_contains(list_box, ev->start_x, ev->start_y)) {
                g_scroll_y = list_clamp_scroll(g_scroll_y + 90, view_h);
                g_dragging = 0;
                g_drag_moved = 0;
                st->need_redraw = 1;
            }
            return;
        }
        if (ev->type == TOUCH_SWIPE_DOWN) {
            if (rect_contains(list_box, ev->start_x, ev->start_y)) {
                g_scroll_y = list_clamp_scroll(g_scroll_y - 90, view_h);
                g_dragging = 0;
                g_drag_moved = 0;
                st->need_redraw = 1;
            }
            return;
        }
    } else if (g_tab == 0) {
        if (ev->type == TOUCH_SWIPE_LEFT) {
            pthread_mutex_lock(&g_zlock);
            if (g_song_count > 0) g_song_idx = (g_song_idx + 1) % g_song_count;
            pthread_mutex_unlock(&g_zlock);
            zen_start(1, st->now_ms);
            st->need_redraw = 1;
            return;
        }
        if (ev->type == TOUCH_SWIPE_RIGHT) {
            pthread_mutex_lock(&g_zlock);
            if (g_song_count > 0) g_song_idx = (g_song_idx - 1 + g_song_count) % g_song_count;
            pthread_mutex_unlock(&g_zlock);
            zen_start(1, st->now_ms);
            st->need_redraw = 1;
            return;
        }
    }

    if (ev->type != TOUCH_TAP) return;
    int moved = g_drag_moved;
    g_dragging = 0;
    g_drag_moved = 0;

    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    Rect t0 = {20, y, 176, 46};
    Rect t1 = {208, y, 176, 46};
    Rect t2 = {396, y, 190, 46};
    if (rect_contains(t0, ev->x, ev->y)) {
        g_tab = 0;
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(t1, ev->x, ev->y)) {
        g_tab = 1;
        if (!g_zen_playing) scan_songs();
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(t2, ev->x, ev->y)) {
        g_tab = 2;
        st->need_redraw = 1;
        return;
    }

    Rect b_vis_top = {w - 20 - 180, y, 180, 46};

    if (g_tab == 0) {
        if (rect_contains(b_vis_top, ev->x, ev->y)) {
            g_vis_mode = (g_vis_mode + 1) % 4;
            st->need_redraw = 1;
            return;
        }
        Rect stage = {20, 132, w - 40, 232};
        if (rect_contains(stage, ev->x, ev->y)) {
            g_vis_mode = (g_vis_mode + 1) % 4;
            st->need_redraw = 1;
            return;
        }

        int by = h - 68;
        int widths[8] = {96, 96, 92, 128, 92, 96, 52, 52};
        Rect btns[8];
        int bx = 20;
        for (int i = 0; i < 8; i++) {
            btns[i] = (Rect){bx, by, widths[i], 56};
            bx += widths[i] + 8;
        }
        if (rect_contains(btns[0], ev->x, ev->y)) {
            g_vis_mode = (g_vis_mode + 1) % 4;
        } else if (rect_contains(btns[1], ev->x, ev->y)) {
            g_play_mode = (g_play_mode + 1) % 3;
        } else if (rect_contains(btns[2], ev->x, ev->y)) {
            pthread_mutex_lock(&g_zlock);
            if (g_song_count > 0) g_song_idx = (g_song_idx - 1 + g_song_count) % g_song_count;
            pthread_mutex_unlock(&g_zlock);
            zen_start(1, st->now_ms);
        } else if (rect_contains(btns[3], ev->x, ev->y)) {
            if (g_zen_playing && g_play_worker_mode == 1) zen_stop_all();
            else zen_start(1, st->now_ms);
        } else if (rect_contains(btns[4], ev->x, ev->y)) {
            pthread_mutex_lock(&g_zlock);
            if (g_song_count > 0) g_song_idx = (g_song_idx + 1) % g_song_count;
            pthread_mutex_unlock(&g_zlock);
            zen_start(1, st->now_ms);
        } else if (rect_contains(btns[5], ev->x, ev->y)) {
            start_lrc_fetch_for(g_song_idx, 1);
        } else if (rect_contains(btns[6], ev->x, ev->y)) {
            query_or_set_vol(1, g_sys_vol - 4);
        } else if (rect_contains(btns[7], ev->x, ev->y)) {
            query_or_set_vol(1, g_sys_vol + 4);
        }
        st->need_redraw = 1;
    } else if (g_tab == 1) {
        if (rect_contains(b_vis_top, ev->x, ev->y)) {
            if (g_zen_playing && g_play_worker_mode == 1) zen_stop_all();
            scan_songs();
            g_scroll_y = 0;
            st->need_redraw = 1;
            return;
        }
        Rect list_box = {20, y + 58, w - 40, h - (y + 58) - 16};
        int view_y = list_box.y + 8;
        int view_h = list_box.h - 16;
        if (!moved && rect_contains(list_box, ev->x, ev->y) && ev->y >= view_y && ev->y < view_y + view_h) {
            int off = ev->y - view_y + g_scroll_y;
            int idx = off / LIST_ROW_STEP;
            int in_row = off % LIST_ROW_STEP;
            if (idx >= 0 && idx < g_song_count && in_row <= LIST_ROW_H + 4) {
                g_song_idx = idx;
                g_tab = 0;
                zen_start(1, st->now_ms);
                st->need_redraw = 1;
            }
        }
    } else {
        for (int i = 0; i < 5; i++) {
            Rect nb = {24 + (i % 3) * 252, y + 66 + (i / 3) * 92, 236, 78};
            if (rect_contains(nb, ev->x, ev->y)) {
                g_noise_idx = i;
                zen_start(0, st->now_ms);
                st->need_redraw = 1;
                return;
            }
        }
        Rect b_tm = {24, h - 72, 220, 56};
        Rect b_go = {w - 244, h - 72, 220, 56};
        if (rect_contains(b_tm, ev->x, ev->y)) {
            g_timer_idx = (g_timer_idx + 1) % 4;
            if (g_zen_playing && g_play_worker_mode == 0) {
                int mins = g_timer_opts[g_timer_idx];
                g_stop_at_ms = mins > 0 ? (st->now_ms + (uint64_t)mins * 60000ULL) : 0;
            }
            st->need_redraw = 1;
        } else if (rect_contains(b_go, ev->x, ev->y)) {
            if (g_zen_playing && g_play_worker_mode == 0) zen_stop_all();
            else zen_start(0, st->now_ms);
            st->need_redraw = 1;
        }
    }
}

void zen_tick(AppState *st) {
    static uint64_t last_anim_ms = 0;
    if (g_lrc_dirty) {
        g_lrc_dirty = 0;
        st->need_redraw = 1;
    }
    if (g_zen_playing && g_play_worker_mode == 0 && g_stop_at_ms > 0 && st->now_ms >= g_stop_at_ms) {
        zen_stop_all();
        st->need_redraw = 1;
        return;
    }
    uint64_t interval = (g_tab == 0 && g_zen_playing) ? 65 : 400;
    if (g_zen_playing && st->now_ms - last_anim_ms >= interval) {
        last_anim_ms = st->now_ms;
        st->need_redraw = 1;
    }

    /* 仅音乐播放页在播放音乐时自动进黑胶全屏；白噪音模式或歌曲列表绝不进黑胶全屏 */
    if (g_last_touch_ms == 0) g_last_touch_ms = st->now_ms;
    if (!g_zen_playing || g_play_worker_mode != 1 || g_tab != 0) {
        if (g_fs) { g_fs = 0; st->need_redraw = 1; }
        g_last_touch_ms = st->now_ms;
        return;
    }
    if (!g_fs && st->now_ms - g_last_touch_ms >= FS_DELAY_MS && !voice_hud_is_session_busy()) {
        g_fs = 1;
        g_fs_enter_ms = st->now_ms;
        st->need_redraw = 1;
    }
}

/* ================== Visualizer Renderers ================== */
static void render_vinyl_and_lyrics(Rect stage, int angle, int energy,
                                    const int lrc_cnt, int cur_lrc,
                                    const char *prev_t, const char *cur_t, const char *next_t,
                                    const char *title, const char *sub_info) {
    int cx = stage.x + 132;
    int cy = stage.y + stage.h / 2 + 4;
    int halo = 84 + (energy * 10) / 100;

    if (g_zen_playing && g_play_worker_mode == 1) {
        gfx_stroke_circle(cx, cy, halo, 2, energy > 45 ? COL_CYAN : rgb565(30, 80, 120));
    }
    /* Vinyl outer disc + grooves */
    gfx_fill_circle(cx, cy, 80, rgb565(18, 22, 32));
    gfx_stroke_circle(cx, cy, 80, 2, rgb565(70, 82, 108));
    gfx_stroke_circle(cx, cy, 68, 1, rgb565(42, 50, 68));
    gfx_stroke_circle(cx, cy, 56, 1, rgb565(42, 50, 68));
    gfx_stroke_circle(cx, cy, 44, 1, rgb565(42, 50, 68));

    /* Rotating vinyl reflection spoke & marker */
    float rad = (float)angle * 0.01745329f;
    int sx0 = cx + (int)(cosf(rad) * 32.0f);
    int sy0 = cy + (int)(sinf(rad) * 32.0f);
    int sx1 = cx + (int)(cosf(rad) * 76.0f);
    int sy1 = cy + (int)(sinf(rad) * 76.0f);
    gfx_draw_line(sx0, sy0, sx1, sy1, 3, rgb565(72, 130, 180));
    int sx2 = cx - (int)(cosf(rad) * 58.0f);
    int sy2 = cy - (int)(sinf(rad) * 58.0f);
    gfx_fill_circle(sx2, sy2, 4, COL_CYAN);

    /* Center album label + spindle */
    gfx_fill_circle(cx, cy, 28, g_zen_playing ? COL_AMBER : COL_BLUE);
    gfx_stroke_circle(cx, cy, 28, 2, COL_TEXT);
    gfx_fill_circle(cx, cy, 7, rgb565(12, 18, 36));

    /* Tonearm */
    int pivot_x = cx + 82, pivot_y = stage.y + 18;
    int tip_x = g_zen_playing ? (cx + 46) : (cx + 96);
    int tip_y = g_zen_playing ? (cy - 10) : (cy - 22);
    gfx_fill_circle(pivot_x, pivot_y, 8, rgb565(148, 163, 184));
    gfx_draw_line(pivot_x, pivot_y, tip_x, tip_y, 3, rgb565(203, 213, 225));
    gfx_fill_circle(tip_x, tip_y, 4, COL_CYAN);

    /* Right side: Title + Meta + Synced 3-line Lyrics (全部加 clip 防超框) */
    int tx = stage.x + 258;
    int tw = stage.w - 274;
    gfx_set_clip(tx - 8, stage.y + 8, tw + 12, stage.h - 16);
    gfx_draw_text(tx, stage.y + 16, title, 26, COL_TEXT);
    gfx_draw_text(tx, stage.y + 48, sub_info, 16, COL_MUTED);

    if (lrc_cnt > 0) {
        if (prev_t[0]) gfx_draw_text(tx, stage.y + 84, prev_t, 18, COL_MUTED);
        gfx_fill_round_rect(tx - 8, stage.y + 114, tw + 8, 44, 10, UI->accent_soft);
        gfx_draw_text(tx, stage.y + 122, cur_t, 22, UI->accent);
        if (next_t[0]) gfx_draw_text(tx, stage.y + 168, next_t, 18, COL_MUTED);
        (void)cur_lrc;
    } else {
        gfx_draw_text(tx, stage.y + 106, cur_t[0] ? cur_t : "开心听儿歌 · 快乐陪伴", 20, COL_CYAN);
        gfx_draw_text(tx, stage.y + 144, "点击上方「歌曲列表」可选全部儿歌", 16, COL_MUTED);
    }
    gfx_reset_clip();
}

static void render_spectrum_and_lyrics(Rect stage, const int bands[VIS_BANDS], const int peaks[VIS_BANDS],
                                       const char *title, const char *cur_t, const char *next_t) {
    gfx_set_clip(stage.x + 14, stage.y + 6, stage.w - 28, 102);
    gfx_draw_text(stage.x + 18, stage.y + 12, title, 22, COL_TEXT);
    gfx_draw_text(stage.x + 18, stage.y + 44, cur_t[0] ? cur_t : "正在播放音乐 · 实时音频频谱", 22, COL_CYAN);
    if (next_t[0]) gfx_draw_text(stage.x + 18, stage.y + 76, next_t, 16, COL_MUTED);
    gfx_reset_clip();

    int gx = stage.x + 18;
    int gw = stage.w - 36;
    int base_y = stage.y + stage.h - 14;
    int max_h = stage.h - 110;
    int step = gw / VIS_BANDS;
    int bw = step - 6;
    if (bw < 10) bw = 10;

    for (int i = 0; i < VIS_BANDS; i++) {
        int val = bands[i];
        int pk = peaks[i];
        int bh = (val * max_h) / 100;
        if (bh < 4) bh = 4;
        int bx = gx + i * step;
        int by = base_y - bh;
        uint16_t top_c = (i < 6) ? COL_AMBER : ((i < 13) ? COL_EMERALD : COL_CYAN);
        uint16_t bot_c = (i < 6) ? COL_ROSE  : ((i < 13) ? COL_BLUE    : COL_PURPLE);
        gfx_fill_round_rect_grad(bx, by, bw, bh, 4, top_c, bot_c);

        int py = base_y - (pk * max_h) / 100 - 4;
        if (py < stage.y + 100) py = stage.y + 100;
        if (py < base_y - 6) gfx_fill_rect(bx, py, bw, 3, COL_TEXT);
    }
}

static void render_waveform_and_lyrics(Rect stage, const int8_t wave[VIS_WAVE_PTS],
                                       const char *title, const char *cur_t, const char *sub_info) {
    gfx_set_clip(stage.x + 14, stage.y + 6, stage.w - 28, 70);
    gfx_draw_text(stage.x + 18, stage.y + 12, title, 22, COL_TEXT);
    gfx_draw_text(stage.x + 18, stage.y + 42, sub_info, 16, COL_MUTED);
    gfx_reset_clip();

    int cy = stage.y + 132;
    gfx_draw_line(stage.x + 18, cy, stage.x + stage.w - 18, cy, 1, rgb565(45, 62, 92));

    int lx = stage.x + 22;
    int lw = stage.w - 44;
    for (int i = 0; i < VIS_WAVE_PTS - 1; i++) {
        int x0 = lx + (i * lw) / (VIS_WAVE_PTS - 1);
        int x1 = lx + ((i + 1) * lw) / (VIS_WAVE_PTS - 1);
        int y0 = cy - wave[i];
        int y1 = cy - wave[i + 1];
        gfx_draw_line(x0, y0 + 8, x1, y1 + 8, 2, COL_PURPLE);
        gfx_draw_line(x0, y0, x1, y1, 3, COL_CYAN);
    }
    gfx_set_clip(stage.x + 16, stage.y + stage.h - 48, stage.w - 32, 40);
    gfx_draw_text_centered((Rect){stage.x + 16, stage.y + stage.h - 46, stage.w - 32, 36},
                           cur_t[0] ? cur_t : "实时流光声波模式 (点舞台切换动效)", 20, COL_AMBER);
    gfx_reset_clip();
}

static void render_full_lyrics(Rect stage, int lrc_cnt, const char lrc_5[5][96], const int lrc_5_ok[5],
                               const int bands[VIS_BANDS], const char *title, const char *fallback) {
    gfx_set_clip(stage.x + 12, stage.y + 6, stage.w - 24, stage.h - 12);
    gfx_draw_text_centered((Rect){stage.x + 12, stage.y + 8, stage.w - 24, 30}, title, 20, COL_AMBER);
    if (lrc_cnt > 0) {
        int y_slots[5] = {46, 78, 114, 158, 190};
        for (int idx = 0; idx < 5; idx++) {
            if (!lrc_5_ok[idx]) continue;
            int off = idx - 2;
            if (off == 0) {
                gfx_fill_round_rect(stage.x + 28, stage.y + y_slots[idx] - 4,
                                    stage.w - 56, 38, 10, UI->accent_soft);
                gfx_draw_text_centered((Rect){stage.x + 28, stage.y + y_slots[idx] - 4, stage.w - 56, 38},
                                       lrc_5[idx], 23, UI->accent);
            } else {
                uint16_t c = (off == -1 || off == 1) ? COL_TEXT : COL_MUTED;
                gfx_draw_text_centered((Rect){stage.x + 24, stage.y + y_slots[idx], stage.w - 48, 28},
                                       lrc_5[idx], 18, c);
            }
        }
    } else {
        gfx_draw_text_centered((Rect){stage.x + 20, stage.y + 84, stage.w - 40, 40},
                               fallback[0] ? fallback : "开心听儿歌 · 快乐陪伴", 21, COL_CYAN);
        gfx_draw_text_centered((Rect){stage.x + 20, stage.y + 130, stage.w - 40, 32},
                               "左右切歌或点击上方「歌曲列表」选曲", 17, COL_MUTED);
    }
    gfx_reset_clip();
    /* Subtle bottom bass strip */
    int gw = stage.w - 40;
    int step = gw / VIS_BANDS;
    for (int i = 0; i < VIS_BANDS; i++) {
        int bh = (bands[i] * 14) / 100 + 2;
        gfx_fill_rect(stage.x + 20 + i * step, stage.y + stage.h - 4 - bh, step - 6, bh, COL_EMERALD);
    }
}

/* ================== Ambient fullscreen mode ================== */
int zen_fullscreen_active(void) { return g_fs; }

void zen_exit_fullscreen(void) {
    g_fs = 0;
    g_last_touch_ms = 0;
}

static void fs_draw_disc(int cx, int cy, int r, int angle) {
    gfx_fill_circle(cx, cy, r + 10, rgb565(10, 13, 20));
    gfx_fill_circle(cx, cy, r, rgb565(22, 22, 28));
    for (int k = 1; k <= 6; k++) {
        int rr = r - k * 9;
        if (rr > r / 3 + 6) gfx_stroke_circle(cx, cy, rr, 1, rgb565(38, 38, 48));
    }
    double a = (double)angle * 3.14159265 / 180.0;
    int hx = cx + (int)(cos(a) * (double)r * 0.7);
    int hy = cy + (int)(sin(a) * (double)r * 0.7);
    gfx_fill_circle(hx, hy, 6, rgb565(110, 190, 255));
    gfx_fill_circle(cx, cy, r / 3, rgb565(32, 48, 80));
    gfx_stroke_circle(cx, cy, r / 3, 2, rgb565(96, 150, 220));
    gfx_fill_circle(cx, cy, 6, rgb565(8, 10, 16));
}

static void fs_draw_glow(int cx, int cy, int r, uint16_t color) {
    for (int k = 6; k >= 1; k--) {
        gfx_fill_circle(cx, cy, r + k * 14, color);
    }
}

static void zen_render_fullscreen(AppState *st) {
    int w = gfx_width(), h = gfx_height();

    gfx_clear(rgb565(4, 6, 12));

    char prev_t[96] = "", cur_t[96] = "", next_t[96] = "", lstat[96] = "";
    char lrc_5[5][96];
    int lrc_5_ok[5] = {0, 0, 0, 0, 0};
    char raw_title[96] = "";
    int bands[VIS_BANDS], peaks[VIS_BANDS];
    int8_t wave[VIS_WAVE_PTS];
    int lrc_cnt = 0, cur_lrc = 0, energy = 0, angle = 0;
    int cur_ms = 0, tot_ms = 0;

    pthread_mutex_lock(&g_zlock);
    lrc_cnt = g_lrc_count;
    cur_lrc = g_cur_lrc;
    if (lrc_cnt > 0 && cur_lrc >= 0 && cur_lrc < lrc_cnt) {
        if (cur_lrc > 0) snprintf(prev_t, sizeof(prev_t), "%s", g_lrc[cur_lrc - 1].text);
        snprintf(cur_t, sizeof(cur_t), "%s", g_lrc[cur_lrc].text);
        if (cur_lrc + 1 < lrc_cnt) snprintf(next_t, sizeof(next_t), "%s", g_lrc[cur_lrc + 1].text);
        for (int k = 0; k < 5; k++) {
            int li = cur_lrc - 2 + k;
            if (li >= 0 && li < lrc_cnt) {
                snprintf(lrc_5[k], sizeof(lrc_5[k]), "%s", g_lrc[li].text);
                lrc_5_ok[k] = 1;
            }
        }
    }
    if (g_song_idx >= 0 && g_song_idx < g_song_count) {
        snprintf(raw_title, sizeof(raw_title), "%s", g_songs[g_song_idx].title);
    }
    snprintf(lstat, sizeof(lstat), "%s", g_lrc_status);
    memcpy(bands, g_vis_bands, sizeof(bands));
    memcpy(peaks, g_vis_peaks, sizeof(peaks));
    memcpy(wave, g_vis_wave, sizeof(wave));
    energy = g_vis_energy;
    angle = g_vinyl_angle;
    cur_ms = g_cur_play_ms;
    tot_ms = g_total_play_ms;
    pthread_mutex_unlock(&g_zlock);

    const char *title = strip_num_prefix(raw_title);
    const char *line = cur_t[0] ? cur_t : (lstat[0] ? lstat : title);
    (void)energy;

    /* Dedicated dark-screen lyric palette (independent of light/dark UI theme) */
    const uint16_t fs_cur  = rgb565(250, 252, 255); /* bright white for active line */
    const uint16_t fs_near = rgb565(112, 126, 148); /* muted slate for prev/next line */
    const uint16_t fs_far  = rgb565(66, 76, 94);    /* dim slate for +/-2 lines */

    if (g_vis_mode == 1) {
        /* Full-width spectrum on the lower half */
        int bars = 34;
        int gap = 6;
        int bw = (w - 80 - gap * (bars - 1)) / bars;
        if (bw < 4) bw = 4;
        int base = h - 96;
        int maxh = 168;
        for (int i = 0; i < bars; i++) {
            int v = bands[i % VIS_BANDS];
            int bh = (v * maxh) / 100 + 3;
            int x = 40 + i * (bw + gap);
            uint16_t c = rgb565(30, 120 + (i * 4) % 100, 200 - (i * 3) % 120);
            gfx_fill_round_rect(x, base - bh, bw, bh, 3, c);
            int pk = (peaks[i % VIS_BANDS] * maxh) / 100;
            if (pk > 0) gfx_fill_round_rect(x, base - pk - 4, bw, 3, 1, rgb565(220, 240, 255));
        }
        gfx_set_clip(20, 84, w - 40, 96);
        gfx_draw_text_centered((Rect){20, 92, w - 40, 42}, line, 26, fs_cur);
        if (next_t[0]) gfx_draw_text_centered((Rect){20, 140, w - 40, 28}, next_t, 19, fs_near);
        gfx_reset_clip();
    } else if (g_vis_mode == 2) {
        /* Waveform ribbon across the screen */
        int mid = h / 2 + 40;
        int amp = 108;
        int step = 5;
        for (int x = 40; x < w - 40; x += step) {
            int idx = ((x - 40) / step) % VIS_WAVE_PTS;
            int v = (int)wave[idx];
            int len = (v * amp) / 128;
            if (len < 0) len = -len;
            uint16_t c = rgb565(80, 170, 240);
            gfx_fill_rect(x, mid - len, step - 2, len * 2 + 2, c);
        }
        gfx_set_clip(20, 92, w - 40, 96);
        gfx_draw_text_centered((Rect){20, 100, w - 40, 42}, line, 26, fs_cur);
        if (next_t[0]) gfx_draw_text_centered((Rect){20, 148, w - 40, 28}, next_t, 19, fs_near);
        gfx_reset_clip();
    } else if (g_vis_mode == 3) {
        /* Lyrics only */
        int cy = h / 2 - 40;
        gfx_set_clip(24, 60, w - 48, h - 100);
        for (int k = 0; k < 5; k++) {
            if (!lrc_5_ok[k]) continue;
            int yy = cy + (k - 2) * 48;
            int dist = k - 2;
            if (dist < 0) dist = -dist;
            if (dist == 0) {
                gfx_fill_round_rect(36, yy - 4, w - 72, 46, 12, rgb565(18, 30, 50));
                gfx_draw_text_centered((Rect){40, yy - 2, w - 80, 42}, lrc_5[k], 27, fs_cur);
            } else {
                gfx_draw_text_centered((Rect){24, yy + 4, w - 48, 32}, lrc_5[k],
                                       20, dist == 1 ? fs_near : fs_far);
            }
        }
        if (lrc_cnt == 0) gfx_draw_text_centered((Rect){20, cy, w - 40, 42}, line, 26, fs_cur);
        gfx_reset_clip();
    } else {
        /* Vinyl + rolling lyrics (严格 clip 防覆盖左侧唱片或溢出右屏) */
        fs_draw_glow(232, 268, 150, rgb565(10, 18, 34));
        fs_draw_disc(232, 268, 150, angle);
        int lx = 424;
        int lw = w - lx - 32;
        gfx_set_clip(lx - 8, 136, lw + 16, 180);
        gfx_draw_text_centered((Rect){lx, 144, lw, 30}, prev_t, 18, fs_near);
        gfx_fill_round_rect(lx - 8, 184, lw + 16, 62, 12, rgb565(18, 30, 50));
        if (gfx_measure_text(line, 22) <= lw - 8) {
            gfx_draw_text_centered((Rect){lx, 186, lw, 58}, line, 22, fs_cur);
        } else {
            gfx_draw_text_page((Rect){lx + 4, 190, lw - 8, 52}, line, (int)strlen(line), 0, 18, 4, fs_cur);
        }
        gfx_draw_text_centered((Rect){lx, 258, lw, 30}, next_t, 18, fs_near);
        gfx_reset_clip();
    }

    /* Title */
    gfx_set_clip(24, 12, w - 48, 40);
    gfx_draw_text_centered((Rect){24, 16, w - 48, 34}, title, 23, rgb565(210, 225, 245));
    gfx_reset_clip();

    /* Thin progress line, no numbers */
    int bar_x = 40, bar_w = w - 80, bar_y = h - 22;
    gfx_fill_round_rect(bar_x, bar_y, bar_w, 4, 2, rgb565(28, 36, 54));
    if (tot_ms > 0 && cur_ms > 0) {
        int fw = (int)(((long long)bar_w * cur_ms) / tot_ms);
        if (fw > bar_w) fw = bar_w;
        if (fw > 3) gfx_fill_round_rect(bar_x, bar_y, fw, 4, 2, rgb565(90, 180, 240));
    }

    /* Discoverability hint for the first few seconds only */
    if (st->now_ms - g_fs_enter_ms < 4000) {
        gfx_draw_text_centered((Rect){0, h - 56, w, 24}, "轻触屏幕恢复控制", 17, rgb565(140, 160, 190));
    }
}

void zen_render(AppState *st) {
    if (g_fs) {
        zen_render_fullscreen(st);
        return;
    }
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "音乐", 1);

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 10;
    Rect t0 = {20, y, 176, 46};
    Rect t1 = {208, y, 176, 46};
    Rect t2 = {396, y, 190, 46};
    gfx_fill_round_rect_alpha(t0.x, t0.y, t0.w, t0.h, 12, g_tab == 0 ? COL_BLUE : COL_CARD, 225);
    gfx_draw_text_centered(t0, "音乐播放", 20, COL_TEXT);
    gfx_fill_round_rect_alpha(t1.x, t1.y, t1.w, t1.h, 12, g_tab == 1 ? COL_BLUE : COL_CARD, 225);
    gfx_draw_text_centered(t1, "歌曲列表", 20, COL_TEXT);
    gfx_fill_round_rect_alpha(t2.x, t2.y, t2.w, t2.h, 12, g_tab == 2 ? COL_BLUE : COL_CARD, 225);
    gfx_draw_text_centered(t2, "助眠白噪音", 20, COL_TEXT);

    if (g_tab == 0) {
        static const char *vis_names[4] = {"黑胶唱片", "频谱律动", "流光声波", "纯享歌词"};
        Rect b_vis_top = {w - 20 - 180, y, 180, 46};
        ui_btn(b_vis_top, vis_names[g_vis_mode], UI_BTN_GHOST, 0, 16);

        Rect stage = {20, 132, w - 40, 232};
        ui_card(stage, 0);

        char prev_t[96] = "", cur_t[96] = "", next_t[96] = "", lstat[96] = "";
        char lrc_5[5][96];
        int lrc_5_ok[5] = {0, 0, 0, 0, 0};
        char raw_title[96] = "";
        int bands[VIS_BANDS], peaks[VIS_BANDS];
        int8_t wave[VIS_WAVE_PTS];
        int lrc_cnt = 0, cur_lrc = 0, energy = 0, angle = 0;
        int song_idx_cp = 0, song_cnt_cp = 0;

        pthread_mutex_lock(&g_zlock);
        lrc_cnt = g_lrc_count;
        cur_lrc = g_cur_lrc;
        if (lrc_cnt > 0 && cur_lrc >= 0 && cur_lrc < lrc_cnt) {
            if (cur_lrc > 0) snprintf(prev_t, sizeof(prev_t), "%s", g_lrc[cur_lrc - 1].text);
            snprintf(cur_t, sizeof(cur_t), "%s", g_lrc[cur_lrc].text);
            if (cur_lrc + 1 < lrc_cnt) snprintf(next_t, sizeof(next_t), "%s", g_lrc[cur_lrc + 1].text);
            for (int k = 0; k < 5; k++) {
                int li = cur_lrc - 2 + k;
                if (li >= 0 && li < lrc_cnt) {
                    snprintf(lrc_5[k], sizeof(lrc_5[k]), "%s", g_lrc[li].text);
                    lrc_5_ok[k] = 1;
                }
            }
        }
        song_cnt_cp = g_song_count;
        song_idx_cp = (g_song_idx >= 0 && g_song_idx < g_song_count) ? g_song_idx : 0;
        if (song_cnt_cp > 0) snprintf(raw_title, sizeof(raw_title), "%s", g_songs[song_idx_cp].title);
        snprintf(lstat, sizeof(lstat), "%s", g_lrc_status);
        memcpy(bands, g_vis_bands, sizeof(bands));
        memcpy(peaks, g_vis_peaks, sizeof(peaks));
        memcpy(wave, g_vis_wave, sizeof(wave));
        energy = g_vis_energy;
        angle = g_vinyl_angle;
        pthread_mutex_unlock(&g_zlock);

        char sub_info[96];
        if (g_song_hz > 0) {
            snprintf(sub_info, sizeof(sub_info), "%d/%d · %dHz %dkbps · 音量 %d%%",
                     song_idx_cp + 1, song_cnt_cp, g_song_hz, g_song_bitrate, (g_sys_vol * 100) / 40);
        } else {
            snprintf(sub_info, sizeof(sub_info), "%d/%d · %s · 音量 %d%%",
                     song_idx_cp + 1, song_cnt_cp,
                     lstat[0] ? lstat : "本地精选儿歌", (g_sys_vol * 100) / 40);
        }
        const char *title = strip_num_prefix(raw_title);
        const char *main_line = cur_t[0] ? cur_t : lstat;

        if (g_vis_mode == 0) {
            render_vinyl_and_lyrics(stage, angle, energy, lrc_cnt, cur_lrc,
                                    prev_t, main_line, next_t, title, sub_info);
        } else if (g_vis_mode == 1) {
            render_spectrum_and_lyrics(stage, bands, peaks, title, main_line, next_t);
        } else if (g_vis_mode == 2) {
            render_waveform_and_lyrics(stage, wave, title, main_line, sub_info);
        } else {
            render_full_lyrics(stage, lrc_cnt, lrc_5, lrc_5_ok, bands, title, lstat);
        }

        /* Progress Bar Row */
        int cur_s = g_cur_play_ms / 1000;
        int tot_s = g_total_play_ms / 1000;
        char cstr[16], tstr[16];
        snprintf(cstr, sizeof(cstr), "%02d:%02d", cur_s / 60, cur_s % 60);
        if (tot_s > 0) snprintf(tstr, sizeof(tstr), "%02d:%02d", tot_s / 60, tot_s % 60);
        else snprintf(tstr, sizeof(tstr), "--:--");

        gfx_draw_text(24, 376, cstr, 15, UI->muted);
        int bar_x = 96, bar_w = w - 192, bar_y = 382;
        gfx_fill_round_rect(bar_x, bar_y, bar_w, 6, 3, UI->surface_alt);
        if (g_total_play_ms > 0 && g_cur_play_ms > 0) {
            int fw = (int)(((long long)bar_w * g_cur_play_ms) / g_total_play_ms);
            if (fw > bar_w) fw = bar_w;
            if (fw > 4) gfx_fill_round_rect(bar_x, bar_y, fw, 6, 3, UI->accent);
            gfx_fill_circle(bar_x + fw, bar_y + 3, 6, UI->ink);
        }
        gfx_draw_text(w - 86, 376, tstr, 15, UI->muted);

        /* Bottom Controls */
        int by = h - 68;
        int widths[8] = {96, 96, 92, 128, 92, 96, 52, 52};
        const char *mode_lbls[3] = {"循环", "单曲", "随机"};
        const char *lbls[8] = {
            "动效", mode_lbls[g_play_mode], "上一首",
            (g_zen_playing && g_play_worker_mode == 1) ? "暂停" : "播放",
            "下一首", g_lrc_fetching ? "搜寻中" : "搜歌词", "音-", "音+"
        };
        int kinds[8] = {UI_BTN_GHOST, UI_BTN_GHOST, UI_BTN_QUIET, UI_BTN_PRIMARY,
                        UI_BTN_QUIET, UI_BTN_GHOST, UI_BTN_QUIET, UI_BTN_QUIET};
        int bx = 20;
        for (int i = 0; i < 8; i++) {
            Rect r = {bx, by, widths[i], 56};
            ui_btn(r, lbls[i], kinds[i], 0, 16);
            bx += widths[i] + 8;
        }
    } else if (g_tab == 1) {
        char ref_lbl[32];
        snprintf(ref_lbl, sizeof(ref_lbl), "刷新 (%d首)", g_song_count);
        Rect b_ref_top = {w - 20 - 180, y, 180, 46};
        ui_btn(b_ref_top, ref_lbl, UI_BTN_GHOST, 0, 16);

        Rect list_box = {20, y + 58, w - 40, h - (y + 58) - 16};
        int view_y = list_box.y + 8;
        int view_h = list_box.h - 16;
        g_scroll_y = list_clamp_scroll(g_scroll_y, view_h);

        ui_card(list_box, 0);
        gfx_set_clip(list_box.x + 8, view_y, list_box.w - 22, view_h);
        pthread_mutex_lock(&g_zlock);
        int scnt = g_song_count;
        int sidx = g_song_idx;
        pthread_mutex_unlock(&g_zlock);

        for (int i = 0; i < scnt; i++) {
            int ry = view_y + i * LIST_ROW_STEP - g_scroll_y;
            if (ry + LIST_ROW_H < view_y || ry > view_y + view_h) continue;
            char stitle[96] = "";
            int shas_lrc = 0;
            pthread_mutex_lock(&g_zlock);
            if (i < g_song_count) {
                snprintf(stitle, sizeof(stitle), "%s", g_songs[i].title);
                shas_lrc = g_songs[i].has_lrc;
            }
            pthread_mutex_unlock(&g_zlock);

            int sel = (i == sidx);
            uint16_t rc = sel ? UI->accent : UI->surface_alt;
            uint16_t tc = sel ? UI->on_accent : UI->ink;
            gfx_fill_round_rect(list_box.x + 12, ry, list_box.w - 34, LIST_ROW_H, 12, rc);
            if (!sel) gfx_stroke_round_rect(list_box.x + 12, ry, list_box.w - 34, LIST_ROW_H, 12, 1, UI->hairline);

            int clip_top = (ry > view_y) ? ry : view_y;
            int clip_bot = (ry + LIST_ROW_H < view_y + view_h) ? (ry + LIST_ROW_H) : (view_y + view_h);
            int name_w = shas_lrc ? (list_box.w - 144) : (list_box.w - 56);
            if (clip_bot > clip_top && name_w > 20) {
                gfx_set_clip(list_box.x + 20, clip_top, name_w, clip_bot - clip_top);
                char row_s[112];
                snprintf(row_s, sizeof(row_s), "%d. %s", i + 1, strip_num_prefix(stitle));
                gfx_draw_text(list_box.x + 24, ry + 15, row_s, 20, tc);
                gfx_set_clip(list_box.x + 8, view_y, list_box.w - 22, view_h);
            }

            if (shas_lrc) {
                Rect lb = {list_box.x + list_box.w - 108, ry + 11, 72, 32};
                gfx_fill_round_rect(lb.x, lb.y, lb.w, lb.h, 8, UI->ok);
                gfx_draw_text_centered(lb, "歌词", 16, UI->on_accent);
            }
        }
        gfx_reset_clip();

        int max_sc = list_max_scroll(view_h);
        if (max_sc > 0) {
            int sx = list_box.x + list_box.w - 11;
            int sy = view_y + 4, sh = view_h - 8;
            gfx_fill_round_rect(sx, sy, 5, sh, 2, UI->surface_alt);
            int th = (sh * view_h) / (g_song_count * LIST_ROW_STEP);
            if (th < 28) th = 28;
            if (th > sh) th = sh;
            int ty = sy + ((sh - th) * g_scroll_y) / max_sc;
            gfx_fill_round_rect(sx, ty, 5, th, 2, UI->accent);
        }
    } else {
        const uint16_t cols[5] = {COL_BLUE, COL_CYAN, COL_AMBER, COL_PURPLE, COL_EMERALD};
        for (int i = 0; i < 5; i++) {
            Rect nb = {24 + (i % 3) * 252, y + 66 + (i / 3) * 92, 236, 78};
            int active = (i == g_noise_idx);
            gfx_fill_round_rect_alpha(nb.x, nb.y, nb.w, nb.h, 16,
                                      active ? cols[i] : COL_CARD, active ? 235 : 200);
            gfx_draw_text_centered(nb, g_noise_names[i], 24, COL_TEXT);
        }

        const char *tlabels[4] = {"定时: 不限", "定时: 15分", "定时: 30分", "定时: 60分"};
        Rect b_tm = {24, h - 72, 220, 56};
        Rect b_go = {w - 244, h - 72, 220, 56};
        gfx_fill_round_rect_alpha(b_tm.x, b_tm.y, b_tm.w, b_tm.h, 14, COL_CARD, 225);
        gfx_draw_text_centered(b_tm, tlabels[g_timer_idx], 21, COL_TEXT);

        int wn_on = (g_zen_playing && g_play_worker_mode == 0);
        gfx_fill_round_rect(b_go.x, b_go.y, b_go.w, b_go.h, 14, wn_on ? COL_ROSE : COL_EMERALD);
        gfx_draw_text_centered(b_go, wn_on ? "停止播放" : "开始助眠", 22, rgb565(255, 255, 255));
    }
}

#ifdef ZB_PREVIEW
/* 仅桌面预览使用：伪造播放状态，便于在没有音频设备时检查全屏画面 */
void zb_preview_zen_tab(int tab) { g_tab = tab; }
void zb_preview_zen_state(int playing, int vis_mode, int fs) {
    g_zen_playing = playing;
    g_vis_mode = vis_mode;
    g_fs = fs;
    g_vis_energy = 62;
    g_vinyl_angle = 41;
    g_cur_play_ms = 92000;
    g_total_play_ms = 214000;
    for (int i = 0; i < VIS_BANDS; i++) {
        g_vis_bands[i] = 24 + ((i * 37) % 72);
        g_vis_peaks[i] = g_vis_bands[i] + 8;
    }
    for (int i = 0; i < VIS_WAVE_PTS; i++) {
        int v = (i * 29) % 100;
        g_vis_wave[i] = (int8_t)((v < 50) ? v - 50 : 50 - v);
    }
    g_lrc_count = 5;
    g_cur_lrc = 2;
    const char *lines[5] = {"夜色渐浓 街灯次第亮起", "风把落叶吹过旧台阶", "我听见远处传来汽笛", "像是有人在轻声告别", "把这一天慢慢收进口袋"};
    for (int i = 0; i < 5; i++) {
        g_lrc[i].time_ms = i * 12000;
        snprintf(g_lrc[i].text, sizeof(g_lrc[i].text), "%s", lines[i]);
    }
}
#endif
