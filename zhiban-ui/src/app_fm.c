#include "apps.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#define MAX_STATIONS     128
#define RING_CAP         (256 * 1024)
#define PREBUF_BYTES     (16 * 1024)
#define LOW_WATER_BYTES  (4 * 1024)
#define REBUF_BYTES      (16 * 1024)
#define DEC_BUF_CAP      (16 * 1024)
#define FM_RECONNECT_MAX 8
#define FM_ROW_STEP      66
#define FM_ROW_H         58

typedef struct {
    char name[48];
    char genre[32];
    char url[256];
} FmStation;

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t head;
    size_t tail;
    size_t used;
    int eof;
    pthread_mutex_t mu;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;
} FmRingBuf;

static FmStation g_stations[MAX_STATIONS];
static int g_station_count = 0;
static int g_selected = 0;
static int g_scroll_y = 0;

/* 地区筛选视图：g_view[] 保存通过筛选的电台下标 */
#define FM_REGION_COUNT 11
static const char *g_regions[FM_REGION_COUNT] = {
    "全部", "高速精选", "戏曲·评书", "华北", "华东", "华南", "华中", "西南", "西北", "东北", "海外"
};
static int g_region = 0;
static int g_view[MAX_STATIONS];
static int g_view_count = 0;

static void get_region_bar(Rect *bar, Rect *left_btn, Rect *right_btn);
static void get_fm_rects(Rect *list_box, Rect *player_box,
                         Rect *btn_prev, Rect *btn_play, Rect *btn_next,
                         Rect *btn_voldown, Rect *btn_volup);

static void rebuild_view(void) {
    g_view_count = 0;
    for (int i = 0; i < g_station_count; i++) {
        if (g_region <= 0) {
            g_view[g_view_count++] = i;
            continue;
        }
        const char *rg = g_regions[g_region];
        if (strncmp(g_stations[i].genre, rg, strlen(rg)) == 0) {
            g_view[g_view_count++] = i;
        }
    }
    if (g_selected >= g_view_count) g_selected = g_view_count > 0 ? g_view_count - 1 : 0;
    if (g_selected < 0) g_selected = 0;
    g_scroll_y = 0;
}

static const FmStation *cur_station(void) {
    if (g_view_count <= 0) return NULL;
    int idx = g_selected;
    if (idx < 0) idx = 0;
    if (idx >= g_view_count) idx = g_view_count - 1;
    return &g_stations[g_view[idx]];
}

/* 9 个地区标签在放大字号后塞不进一行，改成一行「左右切换 + 当前地区」的步进器：
   可点区域更大，也不会出现文字溢出胶囊的情况。 */
static void get_region_bar(Rect *bar, Rect *left_btn, Rect *right_btn) {
    Rect list_box, player_box, b_prev, b_play, b_next, b_vd, b_vu;
    get_fm_rects(&list_box, &player_box, &b_prev, &b_play, &b_next, &b_vd, &b_vu);
    *bar = (Rect){list_box.x + 10, list_box.y + 6, list_box.w - 20, 46};
    *left_btn = (Rect){bar->x, bar->y, 56, bar->h};
    *right_btn = (Rect){bar->x + bar->w - 56, bar->y, 56, bar->h};
}
static int g_dragging = 0;
static int g_drag_start_y = 0;
static int g_drag_start_scroll = 0;
static int g_drag_moved = 0;
static volatile int g_playing = 0;
static int g_sys_vol = 28; /* 0..40 */

static pthread_mutex_t g_fm_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_dec_th;
static int g_dec_th_valid = 0;
static volatile int g_stop_req = 0;
static int g_session_seq = 0;

static pid_t g_pcm_pid = -1;
static int g_pcm_fd = -1;

typedef struct {
    int seq;
    char url[256];
    char name[48];
    volatile int stop;
    int http_sock; /* 仅由 fm_reader_thread 唯一负责 close()，外部只调 shutdown() */
    pthread_mutex_t sock_mu;
    FmRingBuf ring;
    uint8_t *ring_mem;
    pthread_mutex_t ref_mu;
    int refcnt;
} FmSession;

static FmSession *g_cur_sess = NULL;

static void fm_session_unref(FmSession *s) {
    if (!s) return;
    pthread_mutex_lock(&s->ref_mu);
    int left = --s->refcnt;
    pthread_mutex_unlock(&s->ref_mu);
    if (left == 0) {
        pthread_cond_destroy(&s->ring.not_empty);
        pthread_cond_destroy(&s->ring.not_full);
        pthread_mutex_destroy(&s->ring.mu);
        pthread_mutex_destroy(&s->sock_mu);
        pthread_mutex_destroy(&s->ref_mu);
        free(s->ring_mem);
        free(s);
    }
}

static void fm_session_abort(FmSession *s) {
    if (!s) return;
    s->stop = 1;
    pthread_mutex_lock(&s->ring.mu);
    s->ring.eof = 1;
    pthread_cond_broadcast(&s->ring.not_empty);
    pthread_cond_broadcast(&s->ring.not_full);
    pthread_mutex_unlock(&s->ring.mu);

    pthread_mutex_lock(&s->sock_mu);
    if (s->http_sock >= 0) {
        shutdown(s->http_sock, SHUT_RDWR);
    }
    pthread_mutex_unlock(&s->sock_mu);
}

static char g_status_line[128] = "点击「播放」收听在线电台";
static char g_sub_info[128] = "HTTP/1.1 分块直连 · 多节点自动容灾重连";
static int g_stream_ok = 0;
static volatile int g_rx_kbps = 0;
static int g_eq_bars[12] = {10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10};
static volatile int g_audio_level = 0;
static uint64_t g_last_eq_ms = 0;

static uint64_t fm_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static void append_stations_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[320];
    while (fgets(line, sizeof(line), f) && g_station_count < MAX_STATIONS) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        if (line[0] == '\0' || line[0] == '#') continue;
        char *sep = strchr(line, '|');
        if (!sep) continue;
        *sep = '\0';
        FmStation s;
        memset(&s, 0, sizeof(s));
        snprintf(s.name, sizeof(s.name), "%s", line);
        snprintf(s.genre, sizeof(s.genre), "自定义电台");
        snprintf(s.url, sizeof(s.url), "%s", sep + 1);
        g_stations[g_station_count++] = s;
    }
    fclose(f);
}

static void load_stations(void) {
    g_station_count = 0;
    /* Load custom user stations FIRST so they appear at the top of Page 1 */
    append_stations_file("/mnt/udisk/fm_stations.txt");
    append_stations_file("/mnt/card/fm_stations.txt");

    const FmStation presets[] = {
        /* ===== 高速精选（本机实测 17~74 KB/s 秒开不卡顿） ===== */
        {"AsiaFM 亚洲热歌台",    "高速精选·华语流行", "http://hot.asiafm.net:8000/asiafm"},
        {"AsiaFM 亚洲经典台",    "高速精选·经典老歌", "http://goldfm.cn:8000/goldfm"},
        {"AsiaFM 亚洲粤语台",    "高速精选·粤语金曲", "http://yyt.asiafm.net:8000/asiafm"},
        {"AsiaFM 亚洲天空台",    "高速精选·潮流音乐", "http://funradio.cn:8000/funradio"},
        {"AsiaFM HD 音乐台",     "高速精选·高清音乐", "http://asiafm.hk:8000/asiahd"},
        {"南方之音 FM89.3",      "高速精选·国粤金曲", "http://43.254.16.40:8000/KS.FM89.3"},
        {"宝岛联播网 FM98.5",    "高速精选·华语流行", "http://125.227.87.206:8000/FM98.5"},
        {"古典音乐台 FM97.7",    "高速精选·古典纯音", "http://59.120.88.155:8000/live.mp3"},
        {"文翼复兴 咖啡电台",    "高速精选·治愈轻音", "http://72.62.196.139/listen/wenyi-fuxing/radio.mp3"},
        {"城市广播 台南知音",    "高速精选·华语音乐", "http://fm971.cityfm.tw:8080/971.mp3"},
        {"金声广播电台",         "高速精选·综合流行", "http://60.249.186.105:9000/;"},
        {"嘉义之音 FM91.3",      "高速精选·乡音老歌", "http://test.taiwan-radio.tw:8000/CY.FM91.3"},
        /* ===== 戏曲 · 评书 · 经典怀旧 ===== */
        {"南方之音 国粤金曲",    "戏曲·评书·怀旧老歌", "http://43.254.16.40:8000/KS.FM89.3"},
        {"AsiaFM 经典怀旧台",    "戏曲·评书·老歌金曲", "http://goldfm.cn:8000/goldfm"},
        {"上海戏剧曲艺 FM97.2",   "戏曲·评书·越剧沪剧", "http://lhttp.qtfm.cn/live/269/64k.mp3"},
        {"湖北经典音乐 FM103.8",  "戏曲·评书·经典怀旧", "http://lhttp.qtfm.cn/live/1296/64k.mp3"},
        {"济南故事广播 FM97.6",   "戏曲·评书·评书相声", "http://lhttp.qtfm.cn/live/1672/64k.mp3"},
        {"山西故事广播 FM90.4",   "戏曲·评书·评书故事", "http://lhttp.qingting.fm/live/5022511/64k.mp3"},
        {"广州金曲音乐 FM102.7",  "戏曲·评书·怀旧金曲", "http://lhttp.qingting.fm/live/20192/64k.mp3"},
        {"沈阳经典音乐 FM100.8",  "戏曲·评书·老歌怀旧", "http://lhttp.qingting.fm/live/5022520/64k.mp3"},
        {"上海经典音乐 FM94.7",   "戏曲·评书·舒缓名曲", "http://lhttp.qingting.fm/live/267/64k.mp3"},
        {"广东珠江经济台 FM97.4", "戏曲·评书·民生粤语", "http://lhttp.qtfm.cn/live/1259/64k.mp3"},
        {"广州经济交通 FM106.1",  "戏曲·评书·民生资讯", "http://lhttp.qtfm.cn/live/4955/64k.mp3"},
        {"北京新闻广播 FM100.6",  "戏曲·评书·早晚新闻", "http://lhttp-hw.qtfm.cn/live/339/64k.mp3"},
        {"上海新闻广播 FM93.4",   "戏曲·评书·民生新闻", "http://lhttp-hw.qtfm.cn/live/270/64k.mp3"},
        /* ===== 华北 ===== */
        {"北京新闻广播 FM100.6",  "华北·新闻",  "http://lhttp.qingting.fm/live/339/64k.mp3"},
        {"北京交通广播 FM103.9",  "华北·交通",  "http://lhttp.qingting.fm/live/336/64k.mp3"},
        {"北京文艺广播 FM87.6",   "华北·文艺",  "http://lhttp.qingting.fm/live/333/64k.mp3"},
        {"北京音乐广播 FM97.4",   "华北·音乐",  "http://lhttp.qingting.fm/live/332/64k.mp3"},
        {"天津新闻广播 FM97.2",   "华北·新闻",  "http://lhttp-hw.qtfm.cn/live/5022134/64k.mp3"},
        {"石家庄综合广播 FM88.2", "华北·综合",  "http://lhttp.qingting.fm/live/1652/64k.mp3"},
        {"石家庄音乐广播 FM106.7","华北·音乐",  "http://lhttp.qingting.fm/live/1654/64k.mp3"},
        {"太原音乐广播 FM104.4",  "华北·音乐",  "http://lhttp.qingting.fm/live/1185/64k.mp3"},
        {"山西故事广播 FM90.4",   "华北·故事",  "http://lhttp.qingting.fm/live/5022511/64k.mp3"},
        /* ===== 华东 ===== */
        {"上海动感101 FM101.7",   "华东·流行",  "http://lhttp.qingting.fm/live/274/64k.mp3"},
        {"上海新闻广播 FM93.4",   "华东·新闻",  "http://lhttp.qingting.fm/live/270/64k.mp3"},
        {"上海东广新闻资讯",      "华东·资讯",  "http://lhttp.qingting.fm/live/275/64k.mp3"},
        {"上海交通广播 FM105.7",  "华东·交通",  "http://lhttp-hw.qtfm.cn/live/266/64k.mp3"},
        {"上海第一财经 FM90.9",   "华东·财经",  "http://lhttp-hw.qtfm.cn/live/276/64k.mp3"},
        {"上海经典音乐 FM94.7",   "华东·古典",  "http://lhttp.qingting.fm/live/267/64k.mp3"},
        {"上海音乐广播 FM101.7",  "华东·音乐",  "http://lhttp.qingting.fm/live/273/64k.mp3"},
        {"上海戏剧曲艺 FM97.2",   "华东·戏曲",  "http://lhttp-hw.qtfm.cn/live/269/64k.mp3"},
        {"上海浦东新娱乐 FM100.1","华东·娱乐",  "http://lhttp.qingting.fm/live/5022341/64k.mp3"},
        {"杭州西湖之声 FM105.4",  "华东·音乐",  "http://lhttp.qtfm.cn/live/1163/64k.mp3"},
        {"山东综合广播 FM95.0",   "华东·综合",  "http://lhttp.qtfm.cn/live/20234/64k.mp3"},
        {"济南音乐广播 FM88.7",   "华东·音乐",  "http://lhttp.qtfm.cn/live/1671/64k.mp3"},
        {"济南故事广播 FM97.6",   "华东·故事",  "http://lhttp.qtfm.cn/live/1672/64k.mp3"},
        {"烟台经典音乐 FM94.8",   "华东·古典",  "http://lhttp.qingting.fm/live/20500097/64k.mp3"},
        {"厦门综合广播 FM99.6",   "华东·综合",  "http://lhttp.qingting.fm/live/1737/64k.mp3"},
        {"厦门经济交通 FM102.9", "华东·交通",  "http://lhttp.qingting.fm/live/1738/64k.mp3"},
        {"江西新闻广播 FM104.4", "华东·新闻",  "http://lhttp.qingting.fm/live/1809/64k.mp3"},
        {"江西文艺音乐 FM105.2", "华东·文艺",  "http://lhttp.qingting.fm/live/1802/64k.mp3"},
        /* ===== 华南 ===== */
        {"广东珠江经济台 FM97.4", "华南·经济",  "http://lhttp.qtfm.cn/live/1259/64k.mp3"},
        {"广东音乐之声 FM99.3",   "华南·音乐",  "http://lhttp.qtfm.cn/live/1260/64k.mp3"},
        {"广东南粤之声 FM105.7",  "华南·综合",  "http://lhttp.qtfm.cn/live/470/64k.mp3"},
        {"广州金曲音乐 FM102.7",  "华南·金曲",  "http://lhttp.qingting.fm/live/20192/64k.mp3"},
        {"广州经济交通 FM106.1",  "华南·交通",  "http://lhttp.qingting.fm/live/4955/64k.mp3"},
        {"深圳新闻广播 FM89.8",   "华南·新闻",  "http://lhttp.qingting.fm/live/1270/64k.mp3"},
        {"深圳交通广播 FM106.2",  "华南·交通",  "http://lhttp.qingting.fm/live/1272/64k.mp3"},
        {"深圳生活广播 FM94.2",   "华南·生活",  "http://lhttp.qingting.fm/live/1273/64k.mp3"},
        {"深圳综艺广播 FM91.8",   "华南·综艺",  "http://lhttp.qingting.fm/live/1271/64k.mp3"},
        {"海南新闻广播 FM88.6",   "华南·新闻",  "http://lhttp.qingting.fm/live/1861/64k.mp3"},
        {"海南国际旅游岛之声",    "华南·旅游",  "http://lhttp.qingting.fm/live/1862/64k.mp3"},
        {"海南音乐广播 FM94.5",   "华南·音乐",  "http://lhttp.qingting.fm/live/4878/64k.mp3"},
        {"广西交通广播 FM100.3",  "华南·交通",  "http://lhttp-hw.qtfm.cn/live/1758/64k.mp3"},
        /* ===== 华中 ===== */
        {"郑州新闻广播 FM98.6",   "华中·新闻",  "http://lhttp.qingting.fm/live/1220/64k.mp3"},
        {"郑州交通广播 FM91.2",   "华中·交通",  "http://lhttp.qingting.fm/live/1211/64k.mp3"},
        {"郑州音乐广播 FM94.4",   "华中·音乐",  "http://lhttp.qingting.fm/live/4921/64k.mp3"},
        {"河南星河音乐广播",      "华中·音乐",  "http://lhttp.qingting.fm/live/20210755/64k.mp3"},
        {"湖北经典音乐 FM103.8",  "华中·古典",  "http://lhttp-hw.qtfm.cn/live/1296/64k.mp3"},
        {"长沙新闻广播 FM105.0",  "华中·新闻",  "http://lhttp.qtfm.cn/live/4877/64k.mp3"},
        {"长沙交通广播 FM90.5",   "华中·交通",  "http://lhttp.qingting.fm/live/3967/64k.mp3"},
        {"长沙城市之音 FM101.7",  "华中·音乐",  "http://lhttp.qingting.fm/live/4237/64k.mp3"},
        {"长沙BIG RADIO FM97.5",  "华中·潮流",  "http://lhttp.qingting.fm/live/20847/64k.mp3"},
        /* ===== 西南 ===== */
        {"四川综合广播 FM98.1",   "西南·新闻",  "http://lhttp.qingting.fm/live/4906/64k.mp3"},
        {"四川交通广播 FM101.7",  "西南·交通",  "http://lhttp.qtfm.cn/live/4886/64k.mp3"},
        {"重庆都市广播 FM93.8",   "西南·都市",  "http://lhttp.qtfm.cn/live/1502/64k.mp3"},
        {"贵州交通广播 FM95.2",   "西南·交通",  "http://lhttp.qingting.fm/live/20057/64k.mp3"},
        {"云南新闻广播 FM105.8",  "西南·新闻",  "http://lhttp.qtfm.cn/live/1926/64k.mp3"},
        {"CRI 劲曲调频 HIT FM",   "西南·欧美",  "http://lhttp.qingting.fm/live/15318703/64k.mp3"},
        /* ===== 西北 ===== */
        {"陕西新闻广播 FM106.6",  "西北·新闻",  "http://lhttp.qtfm.cn/live/1600/64k.mp3"},
        {"陕西经济896汽车调频",   "西北·交通",  "http://lhttp.qtfm.cn/live/1603/64k.mp3"},
        {"甘肃交通广播 FM103.5",  "西北·交通",  "http://lhttp.qingting.fm/live/3939/64k.mp3"},
        {"新疆文化旅游广播 FM92.9","西北·文旅", "http://lhttp.qtfm.cn/live/1909/64k.mp3"},
        /* ===== 东北 ===== */
        {"辽宁都市广播 FM102.9",  "东北·都市",  "http://lhttp.qingting.fm/live/1099/64k.mp3"},
        {"辽宁生活广播 FM107.9",  "东北·生活",  "http://lhttp.qingting.fm/live/1102/64k.mp3"},
        {"沈阳经典音乐 FM100.8",  "东北·古典",  "http://lhttp.qingting.fm/live/5022520/64k.mp3"},
        {"黑龙江生活广播 FM104.5","东北·生活",  "http://lhttp.qtfm.cn/live/4970/64k.mp3"},
        {"吉林旅游广播 FM103.3",  "东北·旅游",  "http://lhttp.qtfm.cn/live/20487/64k.mp3"},
        /* ===== 港澳台 & 轻音乐（实测直连可达） ===== */
        {"宝岛联播网 FM98.5",   "海外·华语流行", "http://125.227.87.206:8000/FM98.5"},
        {"南方之音 FM89.3",     "海外·国粤金曲", "http://43.254.16.40:8000/KS.FM89.3"},
        {"古典音乐台 FM97.7",   "海外·古典纯音", "http://59.120.88.155:8000/live.mp3"},
        {"文翼复兴 咖啡电台",   "海外·治愈轻音", "http://72.62.196.139/listen/wenyi-fuxing/radio.mp3"},
        {"金声广播电台",        "海外·综合流行", "http://60.249.186.105:9000/;"},
        {"D-100 香港电台",      "海外·粤语谈话", "http://59.152.232.107:8000/Channel1-128MP3"},
        {"本地提示音 (离线)",   "全部·离线测试", "file:///var/upgrade/use_limit_exhausted.mp3"}
    };
    int n = (int)(sizeof(presets) / sizeof(presets[0]));
    for (int i = 0; i < n && g_station_count < MAX_STATIONS; i++) {
        g_stations[g_station_count++] = presets[i];
    }
    rebuild_view();
}

void fm_reload(void) {
    if (g_playing) return;
    load_stations();
    if (g_selected >= g_view_count) g_selected = 0;
}

static void *fm_vol_worker(void *arg) {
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
        pthread_create(&th, &attr, fm_vol_worker, (void *)(intptr_t)target_vol);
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

static void ring_push(FmSession *s, const uint8_t *data, size_t len) {
    FmRingBuf *rb = &s->ring;
    size_t off = 0;
    pthread_mutex_lock(&rb->mu);
    while (off < len && !s->stop) {
        while (rb->used == rb->cap && !s->stop) {
            pthread_cond_wait(&rb->not_full, &rb->mu);
        }
        if (s->stop) break;
        size_t avail = rb->cap - rb->used;
        size_t take = len - off;
        if (take > avail) take = avail;
        size_t first = rb->cap - rb->tail;
        if (first > take) first = take;
        memcpy(rb->buf + rb->tail, data + off, first);
        if (take > first) {
            memcpy(rb->buf, data + off + first, take - first);
        }
        rb->tail = (rb->tail + take) % rb->cap;
        rb->used += take;
        off += take;
        pthread_cond_signal(&rb->not_empty);
    }
    pthread_mutex_unlock(&rb->mu);
}

static size_t ring_pop(FmSession *s, uint8_t *out, size_t max_len, int wait_min_bytes, int *is_eof, size_t *rem_after) {
    FmRingBuf *rb = &s->ring;
    pthread_mutex_lock(&rb->mu);
    while (rb->used < (size_t)wait_min_bytes && !rb->eof && !s->stop) {
        if (rb->used > 0 && wait_min_bytes <= 1) break;
        pthread_cond_wait(&rb->not_empty, &rb->mu);
    }
    if (s->stop) {
        if (is_eof) *is_eof = 1;
        if (rem_after) *rem_after = rb->used;
        pthread_mutex_unlock(&rb->mu);
        return 0;
    }
    size_t take = rb->used;
    if (take > max_len) take = max_len;
    if (take > 0) {
        size_t first = rb->cap - rb->head;
        if (first > take) first = take;
        memcpy(out, rb->buf + rb->head, first);
        if (take > first) {
            memcpy(out + first, rb->buf, take - first);
        }
        rb->head = (rb->head + take) % rb->cap;
        rb->used -= take;
        pthread_cond_signal(&rb->not_full);
    }
    if (is_eof) *is_eof = rb->eof && (rb->used == 0);
    if (rem_after) *rem_after = rb->used;
    pthread_mutex_unlock(&rb->mu);
    return take;
}

static size_t ring_try_pop(FmSession *s, uint8_t *out, size_t max_len, int *is_eof, size_t *rem_after) {
    FmRingBuf *rb = &s->ring;
    pthread_mutex_lock(&rb->mu);
    size_t take = rb->used;
    if (take > max_len) take = max_len;
    if (take > 0) {
        size_t first = rb->cap - rb->head;
        if (first > take) first = take;
        memcpy(out, rb->buf + rb->head, first);
        if (take > first) memcpy(out + first, rb->buf, take - first);
        rb->head = (rb->head + take) % rb->cap;
        rb->used -= take;
        pthread_cond_signal(&rb->not_full);
    }
    if (is_eof) *is_eof = rb->eof && (rb->used == 0);
    if (rem_after) *rem_after = rb->used;
    pthread_mutex_unlock(&rb->mu);
    return take;
}

static size_t ring_used_now(FmSession *s, int *eof_out) {
    FmRingBuf *rb = &s->ring;
    pthread_mutex_lock(&rb->mu);
    size_t u = rb->used;
    if (eof_out) *eof_out = rb->eof;
    pthread_mutex_unlock(&rb->mu);
    return u;
}

static void ring_mark_eof(FmSession *s) {
    FmRingBuf *rb = &s->ring;
    pthread_mutex_lock(&rb->mu);
    rb->eof = 1;
    pthread_cond_broadcast(&rb->not_empty);
    pthread_cond_broadcast(&rb->not_full);
    pthread_mutex_unlock(&rb->mu);
}

static int parse_http_url(const char *url, char *host, size_t hlen,
                          char *port, size_t plen, char *path, size_t pathlen) {
    if (strncmp(url, "http://", 7) != 0) return -1;
    const char *p = url + 7;
    const char *slash = strchr(p, '/');
    const char *colon = strchr(p, ':');
    if (colon && (!slash || colon < slash)) {
        size_t hn = (size_t)(colon - p);
        if (hn >= hlen) hn = hlen - 1;
        memcpy(host, p, hn);
        host[hn] = '\0';
        size_t pn = slash ? (size_t)(slash - (colon + 1)) : strlen(colon + 1);
        if (pn >= plen) pn = plen - 1;
        memcpy(port, colon + 1, pn);
        port[pn] = '\0';
    } else {
        size_t hn = slash ? (size_t)(slash - p) : strlen(p);
        if (hn >= hlen) hn = hlen - 1;
        memcpy(host, p, hn);
        host[hn] = '\0';
        snprintf(port, plen, "80");
    }
    snprintf(path, pathlen, "%s", slash ? slash : "/");
    return 0;
}

typedef struct {
    int is_chunked;
    int state;      /* 0=size line, 1=payload, 2=trailing CRLF, 3=done */
    size_t rem;
    char line[48];
    int line_len;
} FmChunker;

static void chunker_init(FmChunker *c, int is_chunked) {
    memset(c, 0, sizeof(*c));
    c->is_chunked = is_chunked;
}

static int chunker_feed(FmSession *s, FmChunker *c, const uint8_t *data, size_t len) {
    if (!c->is_chunked) {
        if (len > 0) ring_push(s, data, len);
        return 0;
    }
    size_t i = 0;
    while (i < len && !s->stop) {
        if (c->state == 0) {
            uint8_t b = data[i++];
            if (b == '\n') {
                c->line[c->line_len] = '\0';
                char *endp = NULL;
                unsigned long sz = strtoul(c->line, &endp, 16);
                c->line_len = 0;
                if (endp == c->line) continue; /* skip stray empty line */
                if (sz == 0) { c->state = 3; return 1; }
                c->rem = (size_t)sz;
                c->state = 1;
            } else if (b != '\r' && c->line_len < (int)sizeof(c->line) - 1) {
                c->line[c->line_len++] = (char)b;
            }
        } else if (c->state == 1) {
            size_t take = len - i;
            if (take > c->rem) take = c->rem;
            if (take > 0) ring_push(s, data + i, take);
            i += take;
            c->rem -= take;
            if (c->rem == 0) c->state = 2;
        } else if (c->state == 2) {
            uint8_t b = data[i++];
            if (b == '\n') c->state = 0;
        } else {
            return 1;
        }
    }
    return (c->state == 3) ? 1 : 0;
}

static const char *fm_find_header(const char *hdr, const char *name) {
    size_t nlen = strlen(name);
    const char *p = hdr;
    while (*p) {
        if ((p == hdr || p[-1] == '\n') && strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
            p += nlen + 1;
            while (*p == ' ' || *p == '\t') p++;
            return p;
        }
        p++;
    }
    return NULL;
}

static void build_mirror_url(const char *orig, int attempt, char *out, size_t cap) {
    static const char *mirrors[3] = {"lhttp.qtfm.cn", "lhttp.qingting.fm", "lhttp-hw.qtfm.cn"};
    const char *path = NULL;
    if (strncmp(orig, "http://lhttp-hw.qtfm.cn/", 24) == 0) path = orig + 23;
    else if (strncmp(orig, "http://lhttp.qingting.fm/", 25) == 0) path = orig + 24;
    else if (strncmp(orig, "http://lhttp.qtfm.cn/", 21) == 0) path = orig + 20;
    if (path) {
        const char *m = mirrors[attempt % 3];
        char pbuf[200];
        snprintf(pbuf, sizeof(pbuf), "%s", path);
        /* 蜻蜓 64k 节点易限速卡顿，重试时自动降级到 24k.mp3（仅需 3KB/s） */
        if (attempt >= 1) {
            char *k64 = strstr(pbuf, "/64k.mp3");
            if (k64) memcpy(k64, "/24k.mp3", 8);
        }
        snprintf(out, cap, "http://%s%s", m, pbuf);
    } else {
        snprintf(out, cap, "%s", orig);
    }
}

static int connect_http_stream(FmSession *s, const char *start_url, uint8_t *initial_buf, int initial_cap,
                               int *initial_len, int *out_chunked, int silent_err) {
    char cur_url[512];
    snprintf(cur_url, sizeof(cur_url), "%s", start_url);
    if (out_chunked) *out_chunked = 0;

    for (int hop = 0; hop < 5; hop++) {
        if (s->stop) return -1;
        char host[128], port[16], path[384];
        if (parse_http_url(cur_url, host, sizeof(host), port, sizeof(port), path, sizeof(path)) != 0) {
            if (!silent_err) {
                pthread_mutex_lock(&g_fm_lock);
                if (s->seq == g_session_seq) snprintf(g_status_line, sizeof(g_status_line), "仅支持 HTTP / file:// MP3");
                pthread_mutex_unlock(&g_fm_lock);
            }
            return -1;
        }

        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host, port, &hints, &res) != 0 || !res) {
            if (!silent_err && !s->stop) {
                pthread_mutex_lock(&g_fm_lock);
                if (s->seq == g_session_seq) snprintf(g_status_line, sizeof(g_status_line), "DNS 解析失败: %s", host);
                pthread_mutex_unlock(&g_fm_lock);
            }
            return -1;
        }
        if (s->stop) { freeaddrinfo(res); return -1; }

        int sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (sock < 0) {
            freeaddrinfo(res);
            return -1;
        }

        int rcvbuf = 131072, one = 1;
        setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
        setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
        setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        struct timeval tv = {4, 0};
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        int flags = fcntl(sock, F_GETFL, 0);
        fcntl(sock, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(sock, res->ai_addr, res->ai_addrlen);
        if (rc < 0 && errno == EINPROGRESS) {
            for (int w = 0; w < 22 && !s->stop; w++) {
                struct pollfd pfd = {sock, POLLOUT, 0};
                int pr = poll(&pfd, 1, 200);
                if (pr > 0) {
                    int err = 0;
                    socklen_t el = sizeof(err);
                    getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &el);
                    rc = (err == 0) ? 0 : -1;
                    break;
                }
                if (pr < 0 && errno != EINTR) { rc = -1; break; }
            }
        }
        freeaddrinfo(res);

        if (rc != 0 || s->stop) {
            close(sock);
            if (!silent_err && !s->stop) {
                pthread_mutex_lock(&g_fm_lock);
                if (s->seq == g_session_seq) {
                    snprintf(g_status_line, sizeof(g_status_line), "无法连接服务器 %s", host);
                }
                pthread_mutex_unlock(&g_fm_lock);
            }
            return -1;
        }

        fcntl(sock, F_SETFL, flags);

        char req[640];
        snprintf(req, sizeof(req),
                 "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0\r\n"
                 "Accept: */*\r\nIcy-MetaData: 0\r\nConnection: close\r\n\r\n",
                 path, host);
        if (send(sock, req, strlen(req), 0) <= 0) {
            close(sock);
            return -1;
        }

        char hdr[2048];
        int hlen = 0;
        char *body_start = NULL;
        while (hlen < (int)sizeof(hdr) - 1 && !s->stop) {
            ssize_t n = recv(sock, hdr + hlen, (size_t)(sizeof(hdr) - 1 - hlen), 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            hlen += (int)n;
            hdr[hlen] = '\0';
            body_start = strstr(hdr, "\r\n\r\n");
            if (body_start) {
                body_start += 4;
                break;
            }
        }

        if (!body_start || s->stop) {
            close(sock);
            if (!silent_err && !s->stop) {
                pthread_mutex_lock(&g_fm_lock);
                if (s->seq == g_session_seq) {
                    snprintf(g_status_line, sizeof(g_status_line), "服务器无有效响应");
                }
                pthread_mutex_unlock(&g_fm_lock);
            }
            return -1;
        }

        int status_code = 0;
        char *sp = strchr(hdr, ' ');
        if (sp) status_code = atoi(sp + 1);

        if (status_code == 301 || status_code == 302 || status_code == 307 || status_code == 308) {
            const char *loc = fm_find_header(hdr, "Location");
            if (loc) {
                const char *eol = strpbrk(loc, "\r\n");
                if (eol) {
                    char next_url[512];
                    size_t ln = (size_t)(eol - loc);
                    if (ln >= sizeof(next_url)) ln = sizeof(next_url) - 1;
                    memcpy(next_url, loc, ln);
                    next_url[ln] = '\0';
                    if (next_url[0] == '/') {
                        snprintf(cur_url, sizeof(cur_url), "http://%s:%s%s", host, port, next_url);
                    } else {
                        snprintf(cur_url, sizeof(cur_url), "%s", next_url);
                    }
                    close(sock);
                    continue;
                }
            }
        }

        if (status_code != 200) {
            close(sock);
            if (!silent_err && !s->stop) {
                pthread_mutex_lock(&g_fm_lock);
                if (s->seq == g_session_seq) {
                    snprintf(g_status_line, sizeof(g_status_line), "电台 HTTP 错误: %d", status_code);
                }
                pthread_mutex_unlock(&g_fm_lock);
            }
            return -1;
        }

        const char *te = fm_find_header(hdr, "Transfer-Encoding");
        if (te && out_chunked) {
            const char *eol = strpbrk(te, "\r\n");
            size_t tlen = eol ? (size_t)(eol - te) : strlen(te);
            char tbuf[64];
            if (tlen >= sizeof(tbuf)) tlen = sizeof(tbuf) - 1;
            memcpy(tbuf, te, tlen);
            tbuf[tlen] = '\0';
            if (strstr(tbuf, "chunked") || strstr(tbuf, "Chunked")) *out_chunked = 1;
        }

        int leftover = hlen - (int)(body_start - hdr);
        if (leftover > initial_cap) leftover = initial_cap;
        if (leftover > 0) memcpy(initial_buf, body_start, (size_t)leftover);
        *initial_len = leftover;
        return sock;
    }
    return -1;
}

static int spawn_pcm_sink(int sample_rate) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(pipefd[0], STDIN_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        char sr_str[16];
        snprintf(sr_str, sizeof(sr_str), "%d", sample_rate);
        char *argv[] = {"mp_cli", "pcm", sr_str, NULL};
        execv("/var/upgrade/mp_cli", argv);
        _exit(127);
    }

    close(pipefd[0]);
    {
        int fl = fcntl(pipefd[1], F_GETFL, 0);
        if (fl >= 0) fcntl(pipefd[1], F_SETFL, fl | O_NONBLOCK);
    }
    pthread_mutex_lock(&g_fm_lock);
    g_pcm_pid = pid;
    g_pcm_fd = pipefd[1];
    pthread_mutex_unlock(&g_fm_lock);
    return 0;
}

static void signal_pcm_sink(void) {
    pthread_mutex_lock(&g_fm_lock);
    pid_t pid = g_pcm_pid;
    pthread_mutex_unlock(&g_fm_lock);
    if (pid > 0) kill(pid, SIGTERM);
}

static void close_pcm_sink(void) {
    pid_t pid;
    int fd;
    pthread_mutex_lock(&g_fm_lock);
    pid = g_pcm_pid;
    fd = g_pcm_fd;
    g_pcm_pid = -1;
    g_pcm_fd = -1;
    pthread_mutex_unlock(&g_fm_lock);

    if (fd >= 0) close(fd);
    if (pid > 0) {
        kill(pid, SIGTERM);
        for (int i = 0; i < 6; i++) {
            int st = 0;
            if (waitpid(pid, &st, WNOHANG) > 0) return;
            usleep(50000);
        }
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
}

static int write_all_pcm(FmSession *s, const int16_t *pcm, int samples) {
    pthread_mutex_lock(&g_fm_lock);
    int fd = g_pcm_fd;
    pthread_mutex_unlock(&g_fm_lock);
    if (fd < 0) return -1;

    const uint8_t *p = (const uint8_t *)pcm;
    int rem = samples * 2;
    while (rem > 0 && !s->stop && !g_stop_req) {
        struct pollfd pfd = {fd, POLLOUT, 0};
        int pr = poll(&pfd, 1, 60);
        if (pr == 0) continue;
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
        ssize_t n = write(fd, p, (size_t)rem);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        p += n;
        rem -= (int)n;
    }
    return rem == 0 ? 0 : -1;
}

static void *fm_reader_thread(void *arg) {
    FmSession *s = (FmSession *)arg;
    int is_file = (strncmp(s->url, "file://", 7) == 0);
    uint8_t io_buf[4096];

    if (is_file) {
        FILE *fp = fopen(s->url + 7, "rb");
        if (!fp) {
            pthread_mutex_lock(&g_fm_lock);
            if (s->seq == g_session_seq) snprintf(g_status_line, sizeof(g_status_line), "无法打开本地音频");
            pthread_mutex_unlock(&g_fm_lock);
            ring_mark_eof(s);
            fm_session_unref(s);
            return NULL;
        }
        g_rx_kbps = 64;
        while (!s->stop) {
            size_t n = fread(io_buf, 1, sizeof(io_buf), fp);
            if (n > 0) {
                ring_push(s, io_buf, n);
            } else {
                fseek(fp, 0, SEEK_SET);
                usleep(40000);
            }
        }
        fclose(fp);
        ring_mark_eof(s);
        fm_session_unref(s);
        return NULL;
    }

    int attempt = 0;
    int fails = 0;
    while (!s->stop && fails < FM_RECONNECT_MAX) {
        char try_url[320];
        build_mirror_url(s->url, attempt++, try_url, sizeof(try_url));
        if (fails > 0) {
            pthread_mutex_lock(&g_fm_lock);
            if (s->seq == g_session_seq) {
                snprintf(g_status_line, sizeof(g_status_line),
                         "网络波动，自动重连节点 (%d/%d)...", fails, FM_RECONNECT_MAX);
            }
            pthread_mutex_unlock(&g_fm_lock);
        }

        int init_len = 0, is_chunked = 0;
        int sock = connect_http_stream(s, try_url, io_buf, sizeof(io_buf), &init_len,
                                       &is_chunked, (fails + 1 < FM_RECONNECT_MAX));
        if (sock < 0) {
            fails++;
            for (int w = 0; w < 10 && !s->stop; w++) usleep(60000);
            continue;
        }

        pthread_mutex_lock(&s->sock_mu);
        if (s->stop) {
            pthread_mutex_unlock(&s->sock_mu);
            close(sock);
            break;
        }
        s->http_sock = sock;
        pthread_mutex_unlock(&s->sock_mu);

        FmChunker ck;
        chunker_init(&ck, is_chunked);
        uint64_t win_start = fm_now_ms();
        size_t win_bytes = 0, conn_bytes = 0;
        int done_stream = 0;

        if (init_len > 0) {
            win_bytes += (size_t)init_len;
            conn_bytes += (size_t)init_len;
            done_stream = chunker_feed(s, &ck, io_buf, (size_t)init_len);
        }

        while (!s->stop && !done_stream) {
            ssize_t r = recv(sock, io_buf, sizeof(io_buf), 0);
            if (r > 0) {
                win_bytes += (size_t)r;
                conn_bytes += (size_t)r;
                if (conn_bytes >= 16384 && fails > 0) fails = 0;
                uint64_t now = fm_now_ms();
                if (now - win_start >= 1000) {
                    if (s->seq == g_session_seq) {
                        g_rx_kbps = (int)((win_bytes * 1000ULL) / ((now - win_start) * 1024ULL));
                    }
                    win_start = now;
                    win_bytes = 0;
                }
                done_stream = chunker_feed(s, &ck, io_buf, (size_t)r);
            } else if (r < 0 && errno == EINTR) {
                continue;
            } else {
                break;
            }
        }

        /* fm_reader_thread 是 sock 的唯一关闭者：先清指针再单次 close(sock) */
        pthread_mutex_lock(&s->sock_mu);
        if (s->http_sock == sock) s->http_sock = -1;
        pthread_mutex_unlock(&s->sock_mu);
        close(sock);

        if (s->stop) break;
        if (conn_bytes < 16384) fails++;
        for (int w = 0; w < 6 && !s->stop; w++) usleep(60000);
    }

    ring_mark_eof(s);
    fm_session_unref(s);
    return NULL;
}

static void *fm_decode_thread(void *arg) {
    FmSession *s = (FmSession *)arg;
    int is_file = (strncmp(s->url, "file://", 7) == 0);

    uint8_t *dec_buf = (uint8_t *)malloc(DEC_BUF_CAP);
    int16_t *pcm = (int16_t *)malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t));
    if (!dec_buf || !pcm) {
        free(dec_buf); free(pcm);
        fm_session_abort(s);
        fm_session_unref(s);
        g_playing = 0;
        return NULL;
    }

    g_rx_kbps = 0;

    /* 启动分离的 reader 线程，避免切台/停播时主线程阻塞在同步 DNS getaddrinfo 上 */
    pthread_mutex_lock(&s->ref_mu);
    s->refcnt++;
    pthread_mutex_unlock(&s->ref_mu);

    pthread_t reader_th;
    pthread_attr_t rattr;
    pthread_attr_init(&rattr);
    pthread_attr_setdetachstate(&rattr, PTHREAD_CREATE_DETACHED);
    int reader_ok = (pthread_create(&reader_th, &rattr, fm_reader_thread, s) == 0);
    pthread_attr_destroy(&rattr);
    if (!reader_ok) {
        fm_session_unref(s); /* 归还给 reader 的那份引用 */
        free(dec_buf); free(pcm);
        fm_session_unref(s);
        g_playing = 0;
        return NULL;
    }

    /* Pre-buffer 16KB before opening audio_service */
    size_t target_prebuf = is_file ? 2048 : PREBUF_BYTES;
    while (!s->stop && !g_stop_req) {
        int eof = 0;
        size_t u = ring_used_now(s, &eof);
        if (u >= target_prebuf || eof) break;
        int pct = (int)((u * 100) / target_prebuf);
        if (pct > 99) pct = 99;
        pthread_mutex_lock(&g_fm_lock);
        if (s->seq == g_session_seq) {
            snprintf(g_status_line, sizeof(g_status_line), "正在预缓冲 %d%% (%u/%u KB)",
                     pct, (unsigned)(u / 1024), (unsigned)(target_prebuf / 1024));
        }
        pthread_mutex_unlock(&g_fm_lock);
        usleep(45000);
    }

    mp3dec_t mp3d;
    mp3dec_init(&mp3d);
    int valid = 0;
    int sink_started = 0;
    int sink_hz = 0;
    int pending_hz = 0;
    int hz_confirm = 0;
    uint64_t total_samples = 0;
    size_t ring_left = 0;
    int last_sec = -1;

    while (!s->stop && !g_stop_req) {
        if (valid < DEC_BUF_CAP / 2) {
            int eof = 0;
            size_t got = ring_try_pop(s, dec_buf + valid, (size_t)(DEC_BUF_CAP - valid), &eof, &ring_left);
            valid += (int)got;

            if (valid < 2048) {
                if (!is_file && sink_started && !eof && ring_left < LOW_WATER_BYTES) {
                    pthread_mutex_lock(&g_fm_lock);
                    if (s->seq == g_session_seq) {
                        g_stream_ok = 0;
                        g_audio_level = 0;
                        snprintf(g_status_line, sizeof(g_status_line), "网络波动，正在补缓冲...");
                    }
                    pthread_mutex_unlock(&g_fm_lock);
                    for (int w = 0; w < 120 && !s->stop && !g_stop_req; w++) {
                        int e2 = 0;
                        size_t u2 = ring_used_now(s, &e2);
                        if (u2 >= REBUF_BYTES || e2) break;
                        pthread_mutex_lock(&g_fm_lock);
                        if (s->seq == g_session_seq) {
                            snprintf(g_status_line, sizeof(g_status_line),
                                     "网络缓冲中 %u/%u KB...", (unsigned)(u2 / 1024),
                                     (unsigned)(REBUF_BYTES / 1024));
                        }
                        pthread_mutex_unlock(&g_fm_lock);
                        usleep(50000);
                    }
                }
                if (valid == 0 && eof) break;
                if (!eof && valid < 2048) {
                    size_t got2 = ring_pop(s, dec_buf + valid, (size_t)(DEC_BUF_CAP - valid), 1, &eof, &ring_left);
                    valid += (int)got2;
                    if (valid == 0 && eof) break;
                }
                if (sink_started && valid >= 2048) {
                    pthread_mutex_lock(&g_fm_lock);
                    if (s->seq == g_session_seq && sink_hz > 0 && !g_stream_ok) {
                        g_stream_ok = 1;
                        snprintf(g_status_line, sizeof(g_status_line), "正在流畅播放 · %dHz", sink_hz);
                    }
                    pthread_mutex_unlock(&g_fm_lock);
                }
            }
        }
        if (valid <= 0) break;

        mp3dec_frame_info_t info;
        int samples = mp3dec_decode_frame(&mp3d, dec_buf, valid, pcm, &info);
        if (info.frame_bytes > 0) {
            valid -= info.frame_bytes;
            if (valid > 0) memmove(dec_buf, dec_buf + info.frame_bytes, (size_t)valid);
        } else {
            int eof = 0;
            size_t got = ring_pop(s, dec_buf + valid, (size_t)(DEC_BUF_CAP - valid), 1, &eof, &ring_left);
            valid += (int)got;
            if (got == 0 && valid >= DEC_BUF_CAP) {
                memmove(dec_buf, dec_buf + 2048, (size_t)(valid - 2048));
                valid -= 2048;
            } else if (got == 0 && eof) {
                break;
            }
            continue;
        }

        if (samples > 0 && info.hz >= 8000 && info.hz <= 48000) {
            if (!sink_started) {
                if (info.hz != pending_hz) {
                    pending_hz = info.hz;
                    hz_confirm = 1;
                    continue;
                }
                if (++hz_confirm < 2) continue;
                if (spawn_pcm_sink(info.hz) != 0) {
                    pthread_mutex_lock(&g_fm_lock);
                    if (s->seq == g_session_seq) snprintf(g_status_line, sizeof(g_status_line), "音频服务打开失败");
                    pthread_mutex_unlock(&g_fm_lock);
                    break;
                }
                sink_started = 1;
                sink_hz = info.hz;
                pthread_mutex_lock(&g_fm_lock);
                if (s->seq == g_session_seq) {
                    g_stream_ok = 1;
                    snprintf(g_status_line, sizeof(g_status_line), "正在流畅播放 · %dHz %dkbps",
                             info.hz, info.bitrate_kbps);
                }
                pthread_mutex_unlock(&g_fm_lock);
            } else if (info.hz != sink_hz) {
                /* Skip occasional corrupted false-sync frame after reconnect */
                continue;
            }

            if (info.channels == 2) {
                for (int i = 0; i < samples; i++) {
                    pcm[i] = (int16_t)(((int)pcm[i * 2] + (int)pcm[i * 2 + 1]) >> 1);
                }
            }

            int peak = 0;
            for (int i = 0; i < samples; i += 8) {
                int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
                if (v > peak) peak = v;
            }
            int lvl = (peak * 100) / 20000;
            if (lvl > 95) lvl = 95;
            g_audio_level = lvl;

            if (write_all_pcm(s, pcm, samples) != 0) break;

            total_samples += (uint64_t)samples;
            if (sink_hz > 0) {
                int sec = (int)(total_samples / (uint64_t)sink_hz);
                if (sec != last_sec) {
                    last_sec = sec;
                    int e2 = 0;
                    size_t kb = ring_used_now(s, &e2) / 1024;
                    pthread_mutex_lock(&g_fm_lock);
                    if (s->seq == g_session_seq) {
                        snprintf(g_sub_info, sizeof(g_sub_info),
                                 "网速 %d KB/s · 缓冲 %u KB · %02d:%02d",
                                 g_rx_kbps, (unsigned)kb, sec / 60, sec % 60);
                    }
                    pthread_mutex_unlock(&g_fm_lock);
                }
            }
        }
    }

    /* 通知 reader 结束（仅 shutdown socket，不 close，也不 join 等 DNS） */
    fm_session_abort(s);
    close_pcm_sink();
    g_audio_level = 0;

    pthread_mutex_lock(&g_fm_lock);
    if (s->seq == g_session_seq && g_playing) {
        if (!sink_started && strncmp(g_status_line, "正在预缓冲", 15) == 0) {
            snprintf(g_status_line, sizeof(g_status_line), "连接失败，请切换其它电台");
        } else if (sink_started) {
            snprintf(g_status_line, sizeof(g_status_line), "连接断开或播放结束");
        }
        g_playing = 0;
        g_stream_ok = 0;
    }
    pthread_mutex_unlock(&g_fm_lock);

    free(dec_buf);
    free(pcm);
    fm_session_unref(s);
    return NULL;
}

static void stop_stream(void) {
    g_stop_req = 1;
    FmSession *old = NULL;
    pthread_mutex_lock(&g_fm_lock);
    old = g_cur_sess;
    g_cur_sess = NULL;
    pthread_mutex_unlock(&g_fm_lock);

    if (old) {
        fm_session_abort(old);
    }
    /* 先发 SIGTERM 唤醒可能写管道的解码线程，等解码线程退出后再回收 pcm sink */
    signal_pcm_sink();

    if (g_dec_th_valid) {
        pthread_join(g_dec_th, NULL);
        g_dec_th_valid = 0;
    }
    close_pcm_sink();
    if (old) fm_session_unref(old);

    g_playing = 0;
    g_stream_ok = 0;
    g_audio_level = 0;
}

static void get_fm_rects(Rect *list_box, Rect *player_box,
                         Rect *btn_prev, Rect *btn_play, Rect *btn_next,
                         Rect *btn_voldown, Rect *btn_volup) {
    int w = gfx_width();
    int h = gfx_height();
    *list_box   = (Rect){16, TOPBAR_H + 12, 342, h - TOPBAR_H - 26};
    *player_box = (Rect){372, TOPBAR_H + 12, w - 388, h - TOPBAR_H - 26};

    int px = player_box->x, py = player_box->y, pw = player_box->w, ph = player_box->h;
    int by = py + ph - 72;
    int bw = 114;
    int gap = 14;
    int cx = px + pw / 2;
    *btn_prev = (Rect){cx - bw / 2 - gap - bw, by, bw, 58};
    *btn_play = (Rect){cx - bw / 2, by, bw, 58};
    *btn_next = (Rect){cx + bw / 2 + gap, by, bw, 58};

    *btn_voldown = (Rect){px + 18, by - 64, 112, 52};
    *btn_volup   = (Rect){px + pw - 130, by - 64, 112, 52};
}

static int fm_max_scroll(int view_h) {
    int total = g_view_count * FM_ROW_STEP;
    return (total > view_h) ? (total - view_h) : 0;
}

static int fm_clamp_scroll(int y, int view_h) {
    int mx = fm_max_scroll(view_h);
    if (y < 0) return 0;
    if (y > mx) return mx;
    return y;
}

static void sync_list_scroll_to_selected(void) {
    Rect list_box, player_box, b_prev, b_play, b_next, b_vd, b_vu;
    get_fm_rects(&list_box, &player_box, &b_prev, &b_play, &b_next, &b_vd, &b_vu);
    int view_h = list_box.h - 70;
    int row_top = g_selected * FM_ROW_STEP;
    int row_bot = row_top + FM_ROW_H;
    if (row_top < g_scroll_y) g_scroll_y = row_top;
    if (row_bot > g_scroll_y + view_h) g_scroll_y = row_bot - view_h;
    g_scroll_y = fm_clamp_scroll(g_scroll_y, view_h);
}

static void start_stream_current(void) {
    const FmStation *cs = cur_station();
    if (!cs) return;
    zen_pause_if_playing();
    stop_stream();
    sync_list_scroll_to_selected();

    FmSession *s = (FmSession *)calloc(1, sizeof(FmSession));
    if (!s) return;
    s->ring_mem = (uint8_t *)malloc(RING_CAP);
    if (!s->ring_mem) { free(s); return; }
    s->ring.buf = s->ring_mem;
    s->ring.cap = RING_CAP;
    pthread_mutex_init(&s->ring.mu, NULL);
    pthread_cond_init(&s->ring.not_empty, NULL);
    pthread_cond_init(&s->ring.not_full, NULL);
    pthread_mutex_init(&s->sock_mu, NULL);
    pthread_mutex_init(&s->ref_mu, NULL);
    s->http_sock = -1;
    s->refcnt = 2; /* 1 for g_cur_sess, 1 for fm_decode_thread */

    g_stop_req = 0;
    g_playing = 1;
    pthread_mutex_lock(&g_fm_lock);
    g_session_seq++;
    s->seq = g_session_seq;
    snprintf(s->url, sizeof(s->url), "%s", cs->url);
    snprintf(s->name, sizeof(s->name), "%s", cs->name);
    g_cur_sess = s;
    snprintf(g_status_line, sizeof(g_status_line), "正在连接 %s ...", s->name);
    snprintf(g_sub_info, sizeof(g_sub_info), "%s", cs->genre);
    g_stream_ok = 0;
    pthread_mutex_unlock(&g_fm_lock);

    if (pthread_create(&g_dec_th, NULL, fm_decode_thread, s) == 0) {
        g_dec_th_valid = 1;
    } else {
        pthread_mutex_lock(&g_fm_lock);
        g_cur_sess = NULL;
        pthread_mutex_unlock(&g_fm_lock);
        fm_session_unref(s);
        fm_session_unref(s);
        g_playing = 0;
    }
}

void fm_init(void) {
    load_stations();
    query_or_set_vol(0, 0);
}

void fm_shutdown(void) {
    stop_stream();
}

int fm_is_playing(void) {
    return g_playing;
}

void fm_pause_if_playing(void) {
    if (g_playing) {
        stop_stream();
        pthread_mutex_lock(&g_fm_lock);
        snprintf(g_status_line, sizeof(g_status_line), "已暂停");
        snprintf(g_sub_info, sizeof(g_sub_info), "语音或切换已自动暂停");
        pthread_mutex_unlock(&g_fm_lock);
    }
}

void fm_get_status(char *name_out, size_t ncap, char *status_out, size_t scap, int *playing_out) {
    const FmStation *cs = cur_station();
    if (name_out && ncap > 0) snprintf(name_out, ncap, "%s", cs ? cs->name : "");
    pthread_mutex_lock(&g_fm_lock);
    if (status_out && scap > 0) {
        if (g_playing && g_sub_info[0])
            snprintf(status_out, scap, "%s (%s)", g_status_line, g_sub_info);
        else
            snprintf(status_out, scap, "%s", g_status_line);
    }
    if (playing_out) *playing_out = g_playing ? 1 : 0;
    pthread_mutex_unlock(&g_fm_lock);
}

void fm_remote_ctl(const char *action) {
    if (!action) return;
    if (strcmp(action, "play") == 0) {
        start_stream_current();
    } else if (strcmp(action, "stop") == 0 || strcmp(action, "pause") == 0) {
        fm_pause_if_playing();
    } else if (strcmp(action, "next") == 0 && g_view_count > 0) {
        g_selected = (g_selected + 1) % g_view_count;
        start_stream_current();
    } else if (strcmp(action, "prev") == 0 && g_view_count > 0) {
        g_selected = (g_selected - 1 + g_view_count) % g_view_count;
        start_stream_current();
    }
}

void fm_handle_event(AppState *st, const TouchEvent *ev) {
    Rect list_box, player_box, b_prev, b_play, b_next, b_vd, b_vu;
    get_fm_rects(&list_box, &player_box, &b_prev, &b_play, &b_next, &b_vd, &b_vu);
    int view_y = list_box.y + 60;
    int view_h = list_box.h - 70;

    if (ev->type == TOUCH_DOWN) {
        g_dragging = 0;
        g_drag_moved = 0;
        if (rect_contains(list_box, ev->x, ev->y) && ev->y >= view_y) {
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
            g_scroll_y = fm_clamp_scroll(g_drag_start_scroll - dy, view_h);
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
            g_scroll_y = fm_clamp_scroll(g_scroll_y + 90, view_h);
            g_dragging = 0;
            g_drag_moved = 0;
            st->need_redraw = 1;
        }
        return;
    }
    if (ev->type == TOUCH_SWIPE_DOWN) {
        if (rect_contains(list_box, ev->start_x, ev->start_y)) {
            g_scroll_y = fm_clamp_scroll(g_scroll_y - 90, view_h);
            g_dragging = 0;
            g_drag_moved = 0;
            st->need_redraw = 1;
        }
        return;
    }

    if (ev->type != TOUCH_TAP) return;
    int moved = g_drag_moved;
    g_dragging = 0;
    g_drag_moved = 0;

    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    Rect rbar, rleft, rright;
    get_region_bar(&rbar, &rleft, &rright);
    if (rect_contains(rleft, ev->x, ev->y) || rect_contains(rright, ev->x, ev->y)) {
        int step = rect_contains(rleft, ev->x, ev->y) ? -1 : 1;
        g_region = (g_region + step + FM_REGION_COUNT) % FM_REGION_COUNT;
        int keep = g_selected;
        rebuild_view();
        g_selected = (keep < g_view_count) ? keep : 0;
        sync_list_scroll_to_selected();
        st->need_redraw = 1;
        return;
    }

    if (rect_contains(list_box, ev->x, ev->y)) {
        if (!moved && ev->y >= view_y && ev->y < view_y + view_h) {
            int offset = ev->y - view_y + g_scroll_y;
            int idx = offset / FM_ROW_STEP;
            int in_row = offset % FM_ROW_STEP;
            if (idx >= 0 && idx < g_view_count && in_row <= FM_ROW_H + 4) {
                g_selected = idx;
                start_stream_current();
                st->need_redraw = 1;
            }
        }
        return;
    }

    if (rect_contains(b_play, ev->x, ev->y)) {
        if (g_playing) {
            stop_stream();
            pthread_mutex_lock(&g_fm_lock);
            snprintf(g_status_line, sizeof(g_status_line), "已暂停");
            snprintf(g_sub_info, sizeof(g_sub_info), "点击「播放」继续收听");
            pthread_mutex_unlock(&g_fm_lock);
        } else {
            start_stream_current();
        }
        st->need_redraw = 1;
    } else if (rect_contains(b_prev, ev->x, ev->y)) {
        if (g_view_count > 0) {
            g_selected = (g_selected - 1 + g_view_count) % g_view_count;
            start_stream_current();
        }
        st->need_redraw = 1;
    } else if (rect_contains(b_next, ev->x, ev->y)) {
        if (g_view_count > 0) {
            g_selected = (g_selected + 1) % g_view_count;
            start_stream_current();
        }
        st->need_redraw = 1;
    } else if (rect_contains(b_vd, ev->x, ev->y)) {
        query_or_set_vol(1, g_sys_vol - 4);
        st->need_redraw = 1;
    } else if (rect_contains(b_vu, ev->x, ev->y)) {
        query_or_set_vol(1, g_sys_vol + 4);
        st->need_redraw = 1;
    }
}

void fm_tick(AppState *st) {
    /* 380ms 刷新一次频谱，显著减轻 900MHz 单核软渲染对 MP3 解码与 WiFi 吞吐的争抢 */
    if (st->now_ms - g_last_eq_ms >= 380) {
        g_last_eq_ms = st->now_ms;
        if (g_playing) {
            int base = g_audio_level > 12 ? g_audio_level : 18;
            for (int i = 0; i < 12; i++) {
                int v = base / 2 + (rand() % (base / 2 + 16));
                if (v > 95) v = 95;
                if (v < 8) v = 8;
                g_eq_bars[i] = v;
            }
            st->need_redraw = 1;
        }
    }
}

void fm_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "网络电台", 1);

    Rect list_box, player_box, b_prev, b_play, b_next, b_vd, b_vu;
    get_fm_rects(&list_box, &player_box, &b_prev, &b_play, &b_next, &b_vd, &b_vu);

    int view_y = list_box.y + 60;
    int view_h = list_box.h - 70;
    g_scroll_y = fm_clamp_scroll(g_scroll_y, view_h);

    Rect rbar, rleft, rright;
    get_region_bar(&rbar, &rleft, &rright);
    gfx_fill_round_rect(rbar.x, rbar.y, rbar.w, rbar.h, 14, UI->surface);
    gfx_stroke_round_rect(rbar.x, rbar.y, rbar.w, rbar.h, 14, 1, UI->hairline);
    for (int k = 0; k < 2; k++) {
        Rect rb = (k == 0) ? rleft : rright;
        int cx = rb.x + rb.w / 2, cy = rb.y + rb.h / 2;
        int dir = (k == 0) ? 1 : -1;
        gfx_draw_line(cx + dir * 7, cy - 10, cx - dir * 7, cy, 2, UI->ink_soft);
        gfx_draw_line(cx - dir * 7, cy, cx + dir * 7, cy + 10, 2, UI->ink_soft);
    }
    char rname[48];
    snprintf(rname, sizeof(rname), "地区 · %s", g_regions[g_region]);
    gfx_draw_text_centered((Rect){rleft.x + rleft.w, rbar.y, rright.x - rleft.x - rleft.w, rbar.h},
                           rname, 20, UI->ink);

    gfx_set_clip(list_box.x, view_y, list_box.w - 12, view_h);
    for (int idx = 0; idx < g_view_count; idx++) {
        int ry = view_y + idx * FM_ROW_STEP - g_scroll_y;
        if (ry + FM_ROW_H < view_y || ry > view_y + view_h) continue;
        const FmStation *stn = &g_stations[g_view[idx]];
        if (idx == g_selected) {
            Rect row = {list_box.x, ry, list_box.w - 16, FM_ROW_H};
            gfx_fill_round_rect(row.x, row.y, row.w, row.h, UI_R_CTRL, UI->surface);
            gfx_stroke_round_rect(row.x, row.y, row.w, row.h, UI_R_CTRL, 1, UI->hairline);
            gfx_fill_round_rect(row.x, row.y + 12, 3, row.h - 24, 2, UI->accent);
        } else if (idx > 0) {
            ui_hairline(list_box.x + 6, ry - 4, list_box.w - 30);
        }
        gfx_draw_text(list_box.x + 16, ry + 8, stn->name, 18, idx == g_selected ? UI->ink : UI->ink_soft);
        gfx_draw_text(list_box.x + 16, ry + 33, stn->genre, 12, UI->muted);
    }
    gfx_reset_clip();

    /* Vertical scrollbar */
    int max_sc = fm_max_scroll(view_h);
    if (max_sc > 0) {
        int sx = list_box.x + list_box.w - 11;
        int sy = view_y + 4;
        int sh = view_h - 8;
        gfx_fill_round_rect(sx, sy, 4, sh, 2, UI->hairline);
        int total_h = g_view_count * FM_ROW_STEP;
        int th = (sh * view_h) / total_h;
        if (th < 28) th = 28;
        if (th > sh) th = sh;
        int ty = sy + ((sh - th) * g_scroll_y) / max_sc;
        gfx_fill_round_rect(sx, ty, 4, th, 2, UI->ink_soft);
    }

    ui_card(player_box, 0);
    const FmStation *cs = cur_station();

    char status_copy[128], sub_copy[128];
    int ok_copy = 0;
    pthread_mutex_lock(&g_fm_lock);
    snprintf(status_copy, sizeof(status_copy), "%s", g_status_line);
    snprintf(sub_copy, sizeof(sub_copy), "%s", g_sub_info);
    ok_copy = g_stream_ok;
    pthread_mutex_unlock(&g_fm_lock);

    gfx_set_clip(player_box.x + 18, player_box.y + 12, player_box.w - 36, 122);
    if (cs) {
        gfx_draw_text_bold(player_box.x + 22, player_box.y + 18, cs->name, 22, UI->ink);
        gfx_draw_text(player_box.x + 22, player_box.y + 52, cs->genre, 14, UI->muted);
    } else {
        gfx_draw_text_bold(player_box.x + 22, player_box.y + 18, "该地区暂无电台", 22, UI->ink);
    }
    gfx_draw_text(player_box.x + 22, player_box.y + 84, status_copy, 15,
                  ok_copy ? UI->ok : UI->accent);
    gfx_draw_text(player_box.x + 22, player_box.y + 108, sub_copy, 13, UI->muted);
    gfx_reset_clip();

    /* 频谱：只画柱与基线，不再套一层深色底 */
    int eq_x = player_box.x + 22;
    int eq_y = player_box.y + 136;
    int eq_w = player_box.w - 44;
    int eq_h = b_vd.y - eq_y - 16;
    if (eq_h > 28) {
        int bar_w = (eq_w - 20) / 12;
        gfx_draw_line(eq_x, eq_y + eq_h - 2, eq_x + eq_w, eq_y + eq_h - 2, 1, UI->hairline);
        for (int i = 0; i < 12; i++) {
            int bh = g_playing ? (g_eq_bars[i] * (eq_h - 10)) / 100 : 4;
            if (bh < 4) bh = 4;
            int bx = eq_x + i * bar_w;
            int by = eq_y + eq_h - 4 - bh;
            gfx_fill_round_rect(bx, by, bar_w - 6, bh, 2, UI->ink_soft);
        }
    }

    ui_btn(b_vd, "音量 －", UI_BTN_GHOST, 0, 15);
    char vol_str[32];
    int pct = (g_sys_vol * 100) / 40;
    snprintf(vol_str, sizeof(vol_str), "%d%%", pct);
    Rect vol_lbl = {b_vd.x + b_vd.w + 8, b_vd.y, b_vu.x - (b_vd.x + b_vd.w + 16), b_vd.h};
    gfx_draw_text_centered(vol_lbl, vol_str, 16, UI->ink_soft);
    ui_btn(b_vu, "音量 ＋", UI_BTN_GHOST, 0, 15);

    ui_btn(b_prev, "上一台", UI_BTN_GHOST, 0, 17);

    ui_btn(b_play, g_playing ? "暂停" : "播放", UI_BTN_PRIMARY, 0, 19);

    ui_btn(b_next, "下一台", UI_BTN_GHOST, 0, 17);
}
