#include "apps.h"
#include "assets.h"
#include "kid_theme.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define WIFI_MAX_NETS   48
#define WIFI_PER_PAGE   4
#define WIFI_SSID_MAX   96
#define WIFI_PSK_MAX    128
#define PREWIFI_CONF    "/var/upgrade/prewifi.conf"

#define WIFI_PATH_PREFIX "PATH=/usr/sbin:/sbin:/usr/bin:/bin "

typedef struct {
    char ssid[WIFI_SSID_MAX];
    char bssid[24];
    int freq;
    int signal; /* dBm, e.g. -48 */
    int is_wpa; /* 1=encrypted, 0=open */
} WifiNet;

typedef struct {
    char ssid[WIFI_SSID_MAX];
    char psk[WIFI_PSK_MAX];
    int is_wpa;
} ConnectArgs;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static WifiNet g_nets[WIFI_MAX_NETS];
static int g_net_count = 0;
static int g_page = 0;

static char g_cur_ssid[WIFI_SSID_MAX] = {0};
static char g_cur_ssid_pub[WIFI_SSID_MAX] = {0};
static char g_cur_ip[32] = {0};
static char g_status_msg[96] = "点击「刷新扫描」搜索 2.4G Wi-Fi";
static int g_status_kind = 0; /* 0=normal, 1=ok, 2=err, 3=busy */
static int g_scanning = 0;
static int g_connecting = 0;
static int g_dirty = 0;
static int g_inited = 0;

/* 软键盘弹窗状态 */
static int g_kbd_open = 0;
static int g_kbd_mode = 0; /* 0=abc, 1=ABC, 2=符号 */
static int g_kbd_show_psk = 1; /* 默认明文显示，方便核对 */
static char g_target_ssid[WIFI_SSID_MAX] = {0};
static int g_target_wpa = 1;
static char g_psk_buf[WIFI_PSK_MAX] = {0};
static int g_psk_len = 0;
static char g_kbd_err[64] = {0};
static ScreenId g_return_screen = SCREEN_HOME;

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 解码 wpa_supplicant 的 \xHH UTF-8 转义（支持中文 Wi-Fi 名） */
static void decode_wpa_ssid(const char *src, char *dst, size_t dst_sz) {
    size_t j = 0;
    if (!src || dst_sz == 0) return;
    for (size_t i = 0; src[i] != '\0' && j + 1 < dst_sz; ) {
        if (src[i] == '\\' && src[i + 1] == 'x') {
            int h1 = hex_val(src[i + 2]);
            int h2 = (h1 >= 0) ? hex_val(src[i + 3]) : -1;
            if (h1 >= 0 && h2 >= 0) {
                unsigned char b = (unsigned char)((h1 << 4) | h2);
                if (b != '\0') dst[j++] = (char)b;
                i += 4;
                continue;
            }
        } else if (src[i] == '\\' && src[i + 1] != '\0') {
            char nc = src[i + 1];
            if (nc == '\\' || nc == '"' || nc == '\'') {
                dst[j++] = nc;
                i += 2;
                continue;
            } else if (nc == 't') {
                dst[j++] = ' ';
                i += 2;
                continue;
            }
        }
        if (src[i] == '\r' || src[i] == '\n') break;
        dst[j++] = src[i++];
    }
    dst[j] = '\0';
}

/* 安全 shell 单引号转义：' -> '\'' */
static void sh_single_quote(const char *src, char *dst, size_t dst_sz) {
    size_t j = 0;
    if (dst_sz < 3) {
        if (dst_sz > 0) dst[0] = '\0';
        return;
    }
    dst[j++] = '\'';
    for (size_t i = 0; src && src[i] != '\0'; i++) {
        if (src[i] == '\'') {
            if (j + 4 >= dst_sz) break;
            dst[j++] = '\'';
            dst[j++] = '\\';
            dst[j++] = '\'';
            dst[j++] = '\'';
        } else {
            if (j + 2 >= dst_sz) break;
            dst[j++] = src[i];
        }
    }
    if (j + 1 < dst_sz) dst[j++] = '\'';
    dst[j] = '\0';
}

/* 将 UTF-8 SSID 转为 wpa_cli 支持的纯十六进制字符串 */
static void ssid_to_hex(const char *src, char *dst, size_t dst_sz) {
    static const char hx[] = "0123456789abcdef";
    size_t j = 0;
    if (dst_sz == 0) return;
    for (size_t i = 0; src && src[i] != '\0' && j + 2 < dst_sz; i++) {
        unsigned char b = (unsigned char)src[i];
        dst[j++] = hx[(b >> 4) & 0x0F];
        dst[j++] = hx[b & 0x0F];
    }
    dst[j] = '\0';
}

/* 构造 wpa_cli 双引号字符串参数（转义 \ 和 "） */
static void wpa_escape_quoted(const char *src, char *dst, size_t dst_sz) {
    size_t j = 0;
    if (dst_sz < 3) {
        if (dst_sz > 0) dst[0] = '\0';
        return;
    }
    dst[j++] = '"';
    for (size_t i = 0; src && src[i] != '\0'; i++) {
        char c = src[i];
        if (c == '\\' || c == '"') {
            if (j + 3 >= dst_sz) break;
            dst[j++] = '\\';
            dst[j++] = c;
        } else {
            if (j + 2 >= dst_sz) break;
            dst[j++] = c;
        }
    }
    if (j + 1 < dst_sz) dst[j++] = '"';
    dst[j] = '\0';
}

static int is_hex64(const char *s) {
    if (!s) return 0;
    size_t n = strlen(s);
    if (n != 64) return 0;
    for (size_t i = 0; i < n; i++) {
        if (hex_val(s[i]) < 0) return 0;
    }
    return 1;
}

static int cmp_wifi_desc(const void *a, const void *b) {
    const WifiNet *na = (const WifiNet *)a;
    const WifiNet *nb = (const WifiNet *)b;
    if (na->signal != nb->signal) return nb->signal - na->signal;
    return strcmp(na->ssid, nb->ssid);
}

static void trim_crlf(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
}

static void query_current_status(char *ssid_out, size_t ssid_sz,
                                 char *ip_out, size_t ip_sz,
                                 int *completed_out) {
    char ssid[WIFI_SSID_MAX] = {0};
    char ip[32] = {0};
    int completed = 0;

    FILE *fp = popen(WIFI_PATH_PREFIX "wpa_cli -i wlan0 status 2>/dev/null", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            trim_crlf(line);
            if (strncmp(line, "wpa_state=COMPLETED", 19) == 0) {
                completed = 1;
            } else if (strncmp(line, "ssid=", 5) == 0) {
                decode_wpa_ssid(line + 5, ssid, sizeof(ssid));
            } else if (strncmp(line, "ip_address=", 11) == 0) {
                snprintf(ip, sizeof(ip), "%s", line + 11);
            }
        }
        pclose(fp);
    }

    if (ip[0] == '\0') {
        fp = popen(WIFI_PATH_PREFIX "ifconfig wlan0 2>/dev/null", "r");
        if (fp) {
            char line[256];
            while (fgets(line, sizeof(line), fp)) {
                const char *p = strstr(line, "inet addr:");
                if (p) {
                    p += 10;
                } else {
                    p = strstr(line, "inet ");
                    if (p && strstr(line, "inet6 ") != p) {
                        p += 5;
                        while (*p == ' ' || *p == '\t') p++;
                    } else {
                        p = NULL;
                    }
                }
                if (p) {
                    size_t k = 0;
                    while (p[k] && ((p[k] >= '0' && p[k] <= '9') || p[k] == '.') &&
                           k + 1 < sizeof(ip)) {
                        ip[k] = p[k];
                        k++;
                    }
                    ip[k] = '\0';
                    if (ip[0] != '\0') break;
                }
            }
            pclose(fp);
        }
    }

    if (ssid_out && ssid_sz > 0) snprintf(ssid_out, ssid_sz, "%s", completed ? ssid : "");
    if (ip_out && ip_sz > 0) snprintf(ip_out, ip_sz, "%s", ip);
    if (completed_out) *completed_out = completed;
}

static void save_prewifi_conf(const char *ssid, const char *psk) {
    char q_ssid[WIFI_SSID_MAX * 4 + 4];
    char q_psk[WIFI_PSK_MAX * 4 + 4];
    sh_single_quote(ssid ? ssid : "", q_ssid, sizeof(q_ssid));
    sh_single_quote(psk ? psk : "", q_psk, sizeof(q_psk));

    FILE *f = fopen(PREWIFI_CONF, "w");
    if (f) {
        fprintf(f, "PREWIFI_SSID=%s\nPREWIFI_PSK=%s\n", q_ssid, q_psk);
        fclose(f);
        chmod(PREWIFI_CONF, 0600);
        sync();
    }
}

static void set_status(const char *msg, int kind) {
    pthread_mutex_lock(&g_mu);
    snprintf(g_status_msg, sizeof(g_status_msg), "%s", msg ? msg : "");
    g_status_kind = kind;
    g_dirty = 1;
    pthread_mutex_unlock(&g_mu);
}

static void *status_only_worker(void *arg) {
    (void)arg;
    char ssid[WIFI_SSID_MAX] = {0};
    char ip[32] = {0};
    int comp = 0;
    query_current_status(ssid, sizeof(ssid), ip, sizeof(ip), &comp);
    pthread_mutex_lock(&g_mu);
    snprintf(g_cur_ssid, sizeof(g_cur_ssid), "%s", ssid);
    snprintf(g_cur_ip, sizeof(g_cur_ip), "%s", ip);
    g_dirty = 1;
    pthread_mutex_unlock(&g_mu);
    return NULL;
}

static void *scan_worker(void *arg) {
    (void)arg;
    char ssid[WIFI_SSID_MAX] = {0};
    char ip[32] = {0};
    int comp = 0;

    query_current_status(ssid, sizeof(ssid), ip, sizeof(ip), &comp);
    pthread_mutex_lock(&g_mu);
    snprintf(g_cur_ssid, sizeof(g_cur_ssid), "%s", ssid);
    snprintf(g_cur_ip, sizeof(g_cur_ip), "%s", ip);
    snprintf(g_status_msg, sizeof(g_status_msg), "正在扫描附近 Wi-Fi...");
    g_status_kind = 3;
    g_dirty = 1;
    pthread_mutex_unlock(&g_mu);

    (void)system(WIFI_PATH_PREFIX "wpa_cli -i wlan0 scan >/dev/null 2>&1");
    sleep(2);

    WifiNet *raw = (WifiNet *)calloc(128, sizeof(WifiNet));
    WifiNet *dedup = (WifiNet *)calloc(WIFI_MAX_NETS, sizeof(WifiNet));
    if (!raw || !dedup) {
        free(raw);
        free(dedup);
        pthread_mutex_lock(&g_mu);
        g_scanning = 0;
        snprintf(g_status_msg, sizeof(g_status_msg), "内存不足，扫描失败");
        g_status_kind = 2;
        g_dirty = 1;
        pthread_mutex_unlock(&g_mu);
        return NULL;
    }

    int raw_count = 0;
    FILE *fp = popen(WIFI_PATH_PREFIX "wpa_cli -i wlan0 scan_results 2>/dev/null", "r");
    if (fp) {
        char line[512];
        while (fgets(line, sizeof(line), fp) && raw_count < 128) {
            trim_crlf(line);
            if (strncmp(line, "bssid", 5) == 0) continue;

            char *p1 = strchr(line, '\t');
            if (!p1) continue;
            *p1++ = '\0';
            char *p2 = strchr(p1, '\t');
            if (!p2) continue;
            *p2++ = '\0';
            char *p3 = strchr(p2, '\t');
            if (!p3) continue;
            *p3++ = '\0';
            char *p4 = strchr(p3, '\t');
            if (!p4) continue;
            *p4++ = '\0';

            char dec_ssid[WIFI_SSID_MAX];
            decode_wpa_ssid(p4, dec_ssid, sizeof(dec_ssid));
            if (dec_ssid[0] == '\0') continue;

            WifiNet *n = &raw[raw_count++];
            memset(n, 0, sizeof(*n));
            snprintf(n->bssid, sizeof(n->bssid), "%s", line);
            n->freq = atoi(p1);
            n->signal = atoi(p2);
            n->is_wpa = (strstr(p3, "WPA") || strstr(p3, "WEP") ||
                         strstr(p3, "RSN") || strstr(p3, "SAE")) ? 1 : 0;
            snprintf(n->ssid, sizeof(n->ssid), "%s", dec_ssid);
        }
        pclose(fp);
    }

    if (raw_count > 1) {
        qsort(raw, (size_t)raw_count, sizeof(WifiNet), cmp_wifi_desc);
    }

    int dedup_count = 0;
    for (int i = 0; i < raw_count && dedup_count < WIFI_MAX_NETS; i++) {
        int dup = 0;
        for (int j = 0; j < dedup_count; j++) {
            if (strcmp(dedup[j].ssid, raw[i].ssid) == 0) {
                dup = 1;
                break;
            }
        }
        if (!dup) dedup[dedup_count++] = raw[i];
    }

    query_current_status(ssid, sizeof(ssid), ip, sizeof(ip), &comp);

    pthread_mutex_lock(&g_mu);
    memcpy(g_nets, dedup, (size_t)dedup_count * sizeof(WifiNet));
    g_net_count = dedup_count;
    int total_pages = (g_net_count > 0) ? ((g_net_count + WIFI_PER_PAGE - 1) / WIFI_PER_PAGE) : 1;
    if (g_page >= total_pages) g_page = 0;
    snprintf(g_cur_ssid, sizeof(g_cur_ssid), "%s", ssid);
    snprintf(g_cur_ip, sizeof(g_cur_ip), "%s", ip);
    if (dedup_count > 0) {
        snprintf(g_status_msg, sizeof(g_status_msg), "扫描完成，发现 %d 个热点", dedup_count);
        g_status_kind = 1;
    } else {
        snprintf(g_status_msg, sizeof(g_status_msg), "未扫到热点，请点刷新重试");
        g_status_kind = 2;
    }
    g_scanning = 0;
    g_dirty = 1;
    pthread_mutex_unlock(&g_mu);
    free(raw);
    free(dedup);
    return NULL;
}

static void start_scan_async(void) {
    pthread_mutex_lock(&g_mu);
    if (g_scanning || g_connecting) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    g_scanning = 1;
    snprintf(g_status_msg, sizeof(g_status_msg), "正在扫描附近 Wi-Fi...");
    g_status_kind = 3;
    g_dirty = 1;
    pthread_mutex_unlock(&g_mu);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, scan_worker, NULL) != 0) {
        pthread_mutex_lock(&g_mu);
        g_scanning = 0;
        snprintf(g_status_msg, sizeof(g_status_msg), "扫描线程启动失败");
        g_status_kind = 2;
        g_dirty = 1;
        pthread_mutex_unlock(&g_mu);
    }
    pthread_attr_destroy(&attr);
}

static void *connect_worker(void *arg) {
    ConnectArgs *ca = (ConnectArgs *)arg;
    char cmd[1024];
    char nid[32] = {0};

    set_status("正在连接 Wi-Fi...", 3);

    FILE *fp = popen(WIFI_PATH_PREFIX "wpa_cli -i wlan0 add_network 2>/dev/null", "r");
    if (fp) {
        char line[64];
        while (fgets(line, sizeof(line), fp)) {
            trim_crlf(line);
            if (line[0] >= '0' && line[0] <= '9') {
                snprintf(nid, sizeof(nid), "%s", line);
            }
        }
        pclose(fp);
    }

    if (nid[0] == '\0') {
        free(ca);
        pthread_mutex_lock(&g_mu);
        g_connecting = 0;
        snprintf(g_status_msg, sizeof(g_status_msg), "创建网络配置失败");
        g_status_kind = 2;
        g_dirty = 1;
        pthread_mutex_unlock(&g_mu);
        return NULL;
    }

    /* 使用 hex 编码写入 SSID，彻底避免中文、空格与引号转义问题 */
    char ssid_hex[WIFI_SSID_MAX * 2 + 4];
    ssid_to_hex(ca->ssid, ssid_hex, sizeof(ssid_hex));
    snprintf(cmd, sizeof(cmd),
             WIFI_PATH_PREFIX "wpa_cli -i wlan0 set_network %s ssid %s >/dev/null 2>&1",
             nid, ssid_hex);
    (void)system(cmd);

    if (ca->is_wpa && ca->psk[0] != '\0') {
        if (is_hex64(ca->psk)) {
            snprintf(cmd, sizeof(cmd),
                     WIFI_PATH_PREFIX "wpa_cli -i wlan0 set_network %s psk %s >/dev/null 2>&1",
                     nid, ca->psk);
        } else {
            char psk_wpa[WIFI_PSK_MAX * 2 + 4];
            char psk_sh[WIFI_PSK_MAX * 4 + 16];
            wpa_escape_quoted(ca->psk, psk_wpa, sizeof(psk_wpa));
            sh_single_quote(psk_wpa, psk_sh, sizeof(psk_sh));
            snprintf(cmd, sizeof(cmd),
                     WIFI_PATH_PREFIX "wpa_cli -i wlan0 set_network %s psk %s >/dev/null 2>&1",
                     nid, psk_sh);
        }
        (void)system(cmd);
    } else {
        snprintf(cmd, sizeof(cmd),
                 WIFI_PATH_PREFIX "wpa_cli -i wlan0 set_network %s key_mgmt NONE >/dev/null 2>&1",
                 nid);
        (void)system(cmd);
    }

    snprintf(cmd, sizeof(cmd),
             WIFI_PATH_PREFIX "wpa_cli -i wlan0 set_network %s scan_ssid 1 >/dev/null 2>&1; "
             WIFI_PATH_PREFIX "wpa_cli -i wlan0 enable_network %s >/dev/null 2>&1; "
             WIFI_PATH_PREFIX "wpa_cli -i wlan0 select_network %s >/dev/null 2>&1",
             nid, nid, nid);
    (void)system(cmd);

    int connected = 0;
    char cur_ssid[WIFI_SSID_MAX] = {0};
    char cur_ip[32] = {0};
    for (int i = 0; i < 15; i++) {
        sleep(1);
        int comp = 0;
        query_current_status(cur_ssid, sizeof(cur_ssid), cur_ip, sizeof(cur_ip), &comp);
        if (comp && strcmp(cur_ssid, ca->ssid) == 0) {
            connected = 1;
            break;
        }
    }

    if (connected) {
        /* 仅在 COMPLETED 校验通过后才持久化 prewifi.conf，防止错密码覆盖可用配置 */
        save_prewifi_conf(ca->ssid, ca->is_wpa ? ca->psk : "");
        set_status("已关联，正在获取 IP...", 3);
        (void)system(WIFI_PATH_PREFIX "udhcpc -i wlan0 -n -q -s /etc/udhcpc.script >/dev/null 2>&1");
        int comp = 0;
        for (int r = 0; r < 3; r++) {
            query_current_status(cur_ssid, sizeof(cur_ssid), cur_ip, sizeof(cur_ip), &comp);
            if (cur_ip[0] != '\0') break;
            if (r < 2) sleep(1);
        }
        (void)system(WIFI_PATH_PREFIX "wpa_cli -i wlan0 save_config >/dev/null 2>&1");

        pthread_mutex_lock(&g_mu);
        snprintf(g_cur_ssid, sizeof(g_cur_ssid), "%s", ca->ssid);
        snprintf(g_cur_ip, sizeof(g_cur_ip), "%s", cur_ip);
        if (cur_ip[0]) {
            snprintf(g_status_msg, sizeof(g_status_msg), "已连接");
        } else {
            snprintf(g_status_msg, sizeof(g_status_msg), "连接成功，等待 IP 分配");
        }
        g_status_kind = 1;
        g_connecting = 0;
        g_dirty = 1;
        pthread_mutex_unlock(&g_mu);

        /* 连网成功后立即补做时间同步与天气刷新 */
        app_sync_time_async();
        weather_refresh_if_needed();
    } else {
        snprintf(cmd, sizeof(cmd),
                 WIFI_PATH_PREFIX "wpa_cli -i wlan0 remove_network %s >/dev/null 2>&1", nid);
        (void)system(cmd);
        pthread_mutex_lock(&g_mu);
        g_connecting = 0;
        snprintf(g_status_msg, sizeof(g_status_msg), "连接超时，请检查密码或是否 2.4G");
        g_status_kind = 2;
        g_dirty = 1;
        pthread_mutex_unlock(&g_mu);
    }

    free(ca);
    return NULL;
}

static void start_connect_async(const char *ssid, const char *psk, int is_wpa) {
    pthread_mutex_lock(&g_mu);
    if (g_connecting) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    g_connecting = 1;
    snprintf(g_status_msg, sizeof(g_status_msg), "正在连接 %s...", ssid);
    g_status_kind = 3;
    g_dirty = 1;
    pthread_mutex_unlock(&g_mu);

    ConnectArgs *ca = (ConnectArgs *)calloc(1, sizeof(ConnectArgs));
    if (!ca) {
        pthread_mutex_lock(&g_mu);
        g_connecting = 0;
        snprintf(g_status_msg, sizeof(g_status_msg), "内存不足");
        g_status_kind = 2;
        g_dirty = 1;
        pthread_mutex_unlock(&g_mu);
        return;
    }
    snprintf(ca->ssid, sizeof(ca->ssid), "%s", ssid ? ssid : "");
    snprintf(ca->psk, sizeof(ca->psk), "%s", psk ? psk : "");
    ca->is_wpa = is_wpa;

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, connect_worker, ca) != 0) {
        free(ca);
        pthread_mutex_lock(&g_mu);
        g_connecting = 0;
        snprintf(g_status_msg, sizeof(g_status_msg), "连接线程启动失败");
        g_status_kind = 2;
        g_dirty = 1;
        pthread_mutex_unlock(&g_mu);
    }
    pthread_attr_destroy(&attr);
}

void wifi_app_init(void) {
    if (g_inited) return;
    g_inited = 1;

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    (void)pthread_create(&th, &attr, status_only_worker, NULL);
    pthread_attr_destroy(&attr);
}

void wifi_app_on_enter(AppState *st) {
    g_kbd_open = 0;
    g_kbd_err[0] = '\0';
    g_return_screen = (st && st->screen == SCREEN_SETTINGS) ? SCREEN_SETTINGS : SCREEN_HOME;
    if (st && st->ip_addr[0]) {
        pthread_mutex_lock(&g_mu);
        if (g_cur_ip[0] == '\0') {
            snprintf(g_cur_ip, sizeof(g_cur_ip), "%s", st->ip_addr);
        }
        if (g_cur_ssid[0] != '\0' &&
            (g_status_msg[0] == '\0' || strcmp(g_status_msg, "连接成功，等待 IP 分配") == 0)) {
            snprintf(g_status_msg, sizeof(g_status_msg), "已连接");
            g_status_kind = 1;
        }
        pthread_mutex_unlock(&g_mu);
    }
    start_scan_async();
    if (st) st->need_redraw = 1;
}

const char *wifi_app_current_ssid(void) {
    pthread_mutex_lock(&g_mu);
    snprintf(g_cur_ssid_pub, sizeof(g_cur_ssid_pub), "%s", g_cur_ssid);
    pthread_mutex_unlock(&g_mu);
    return g_cur_ssid_pub;
}

void wifi_app_tick(AppState *st) {
    int dirty = 0;
    char ip_copy[32] = {0};

    pthread_mutex_lock(&g_mu);
    if (g_dirty) {
        g_dirty = 0;
        dirty = 1;
        snprintf(ip_copy, sizeof(ip_copy), "%s", g_cur_ip);
    }
    pthread_mutex_unlock(&g_mu);

    if (dirty && st) {
        if (ip_copy[0]) {
            snprintf(st->ip_addr, sizeof(st->ip_addr), "%s", ip_copy);
        }
        st->need_redraw = 1;
    }
}

/* ================== 布局与辅助绘制 ================== */
static void get_list_rects(Rect *status_r, Rect rows[WIFI_PER_PAGE],
                           Rect *btn_prev, Rect *btn_page,
                           Rect *btn_next, Rect *btn_scan) {
    *status_r = (Rect){22, TOPBAR_H + 10, 756, 42};
    int ly = TOPBAR_H + 62;
    int rh = 58, rgap = 9;
    for (int i = 0; i < WIFI_PER_PAGE; i++) {
        rows[i] = (Rect){22, ly + i * (rh + rgap), 756, rh};
    }
    int by = 406, bh = 56;
    *btn_prev = (Rect){22, by, 160, bh};
    *btn_page = (Rect){196, by, 216, bh};
    *btn_next = (Rect){426, by, 160, bh};
    *btn_scan = (Rect){600, by, 178, bh};
}

typedef struct {
    Rect r;
    const char *label;
    int kind; /* 0=char, 1=shift/mode, 2=backspace, 3=space */
    char ch;
} KbdKey;

static int build_kbd_keys(int mode, KbdKey *keys, int max_keys) {
    int n = 0;
    const int x0 = 32, y0 = 126, kh = 56, gap_x = 6, gap_y = 8;
    const int total_w = 736;
    const int kw10 = (total_w - 9 * gap_x) / 10; /* 68px */

    const char *r1 = (mode == 2) ? "!@#$%^&*()" : "1234567890";
    const char *r2 = (mode == 0) ? "qwertyuiop" :
                     (mode == 1) ? "QWERTYUIOP" : "-_=+[]{}<>";
    const char *r3 = (mode == 0) ? "asdfghjkl." :
                     (mode == 1) ? "ASDFGHJKL." : ".,?/:;~|\\'";

    static char s_labels[32][2];
    int li = 0;

    for (int i = 0; i < 10 && n < max_keys; i++) {
        s_labels[li][0] = r1[i]; s_labels[li][1] = '\0';
        keys[n++] = (KbdKey){{x0 + i * (kw10 + gap_x), y0, kw10, kh}, s_labels[li++], 0, r1[i]};
    }
    for (int i = 0; i < 10 && n < max_keys; i++) {
        s_labels[li][0] = r2[i]; s_labels[li][1] = '\0';
        keys[n++] = (KbdKey){{x0 + i * (kw10 + gap_x), y0 + (kh + gap_y), kw10, kh}, s_labels[li++], 0, r2[i]};
    }
    for (int i = 0; i < 10 && n < max_keys; i++) {
        s_labels[li][0] = r3[i]; s_labels[li][1] = '\0';
        keys[n++] = (KbdKey){{x0 + i * (kw10 + gap_x), y0 + 2 * (kh + gap_y), kw10, kh}, s_labels[li++], 0, r3[i]};
    }

    int y4 = y0 + 3 * (kh + gap_y);
    if (mode == 0 || mode == 1) {
        int sw = 98;
        const char *m4 = (mode == 0) ? "zxcvbnm_-" : "ZXCVBNM_-";
        const char *shift_lbl = (mode == 0) ? "大写" : "小写";
        keys[n++] = (KbdKey){{x0, y4, sw, kh}, shift_lbl, 1, 0};
        int mx = x0 + sw + gap_x;
        int mw_total = total_w - 2 * sw - 2 * gap_x;
        int kw9 = (mw_total - 8 * gap_x) / 9;
        for (int i = 0; i < 9 && n < max_keys; i++) {
            s_labels[li][0] = m4[i]; s_labels[li][1] = '\0';
            keys[n++] = (KbdKey){{mx + i * (kw9 + gap_x), y4, kw9, kh}, s_labels[li++], 0, m4[i]};
        }
        keys[n++] = (KbdKey){{x0 + total_w - sw, y4, sw, kh}, "退格", 2, 0};
    } else {
        int sw = 104;
        int qw = 80;
        int spw = total_w - 2 * sw - 2 * qw - 4 * gap_x;
        keys[n++] = (KbdKey){{x0, y4, sw, kh}, "abc", 1, 0};
        int cx = x0 + sw + gap_x;
        keys[n++] = (KbdKey){{cx, y4, qw, kh}, "\"", 0, '"'};
        cx += qw + gap_x;
        keys[n++] = (KbdKey){{cx, y4, qw, kh}, "`", 0, '`'};
        cx += qw + gap_x;
        keys[n++] = (KbdKey){{cx, y4, spw, kh}, "空格", 3, ' '};
        keys[n++] = (KbdKey){{x0 + total_w - sw, y4, sw, kh}, "退格", 2, 0};
    }
    return n;
}

static void get_kbd_action_rects(Rect *btn_eye, Rect *btn_clear,
                                 Rect *btn_sym, Rect *btn_cancel, Rect *btn_ok) {
    *btn_eye    = (Rect){574, 62, 96, 48};
    *btn_clear  = (Rect){680, 62, 88, 48};
    *btn_sym    = (Rect){32, 392, 152, 58};
    *btn_cancel = (Rect){200, 392, 190, 58};
    *btn_ok     = (Rect){406, 392, 362, 58};
}

static void draw_signal_bars(int x, int y, int signal_dbm, int connected, const KidTheme *kt) {
    int level = 1;
    if (signal_dbm >= -55) level = 4;
    else if (signal_dbm >= -67) level = 3;
    else if (signal_dbm >= -78) level = 2;
    else level = 1;

    uint16_t active_col = connected ? kt->confirm :
                          (level >= 3 ? rgb565(46, 204, 132) : (level == 2 ? rgb565(255, 176, 48) : rgb565(242, 92, 108)));
    for (int i = 0; i < 4; i++) {
        int bh = 7 + i * 5;
        int bx = x + i * 7;
        int by = y + (22 - bh);
        gfx_fill_round_rect(bx, by, 5, bh, 2, (i < level) ? active_col : kt->card_border);
    }
}

static void render_kbd_modal(const AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    int w = gfx_width(), h = gfx_height();
    gfx_fill_rect_alpha(0, 0, w, h, rgb565(0, 0, 0), 130);

    Rect modal = {16, 12, 768, 456};
    gfx_fill_round_rect(modal.x, modal.y, modal.w, modal.h, 24, rgb565(255, 255, 255));
    gfx_stroke_round_rect(modal.x, modal.y, modal.w, modal.h, 24, 2, kt->accent);

    char title[128];
    snprintf(title, sizeof(title), "连接: %s", g_target_ssid);
    gfx_set_clip(32, 18, g_kbd_err[0] ? 440 : 720, 38);
    gfx_draw_text_bold(32, 24, title, 21, kt->title_ink);
    gfx_reset_clip();
    if (g_kbd_err[0]) {
        int ew = gfx_measure_text(g_kbd_err, 16);
        int ex = modal.x + modal.w - ew - 20;
        if (ex < 476) ex = 476;
        gfx_set_clip(476, 18, modal.x + modal.w - 492, 38);
        gfx_draw_text_bold(ex, 26, g_kbd_err, 16, rgb565(222, 62, 68));
        gfx_reset_clip();
    }

    /* 密码输入框 */
    Rect input_r = {32, 62, 532, 48};
    gfx_fill_round_rect(input_r.x, input_r.y, input_r.w, input_r.h, 16, kt->page_bg);
    gfx_stroke_round_rect(input_r.x, input_r.y, input_r.w, input_r.h, 16, 2, kt->accent);

    char disp[WIFI_PSK_MAX + 4];
    if (g_psk_len == 0) {
        gfx_draw_text(input_r.x + 14, input_r.y + 14, "请输入 Wi-Fi 密码（至少 8 位）", 17, kt->sub_ink);
    } else {
        if (g_kbd_show_psk) {
            snprintf(disp, sizeof(disp), "%s", g_psk_buf);
        } else {
            int k = 0;
            for (; k < g_psk_len && k < WIFI_PSK_MAX - 1; k++) disp[k] = '*';
            disp[k] = '\0';
        }
        const char *show_ptr = disp;
        while (*show_ptr && gfx_measure_text(show_ptr, 20) > input_r.w - 34) {
            show_ptr++;
        }
        gfx_draw_text_bold(input_r.x + 14, input_r.y + 13, show_ptr, 20, kt->title_ink);
        int cx = input_r.x + 16 + gfx_measure_text(show_ptr, 20);
        if (cx < input_r.x + input_r.w - 8) {
            gfx_fill_rect(cx, input_r.y + 11, 2, 26, kt->accent);
        }
    }

    Rect btn_eye, btn_clear, btn_sym, btn_cancel, btn_ok;
    get_kbd_action_rects(&btn_eye, &btn_clear, &btn_sym, &btn_cancel, &btn_ok);

    int tdown = 0, tx = 0, ty = 0;
    touch_get_state(&tdown, &tx, &ty);

    gfx_fill_round_rect(btn_eye.x, btn_eye.y, btn_eye.w, btn_eye.h, 16, kt->key_fn_bg);
    gfx_stroke_round_rect(btn_eye.x, btn_eye.y, btn_eye.w, btn_eye.h, 16, 1, kt->card_border);
    gfx_draw_text_centered(btn_eye, g_kbd_show_psk ? "隐藏" : "显示", 17, kt->title_ink);

    gfx_fill_round_rect(btn_clear.x, btn_clear.y, btn_clear.w, btn_clear.h, 16, rgb565(242, 244, 248));
    gfx_draw_text_centered(btn_clear, "清空", 17, kt->sub_ink);

    /* 键盘按键：白底彩边圆角键帽 */
    KbdKey keys[40];
    int nk = build_kbd_keys(g_kbd_mode, keys, 40);
    for (int i = 0; i < nk; i++) {
        int pr = tdown && rect_contains(keys[i].r, tx, ty);
        uint16_t bg = rgb565(255, 255, 255);
        uint16_t fg = kt->title_ink;
        if (keys[i].kind == 1) { bg = kt->key_fn_bg; fg = kt->accent; }
        else if (keys[i].kind == 2) { bg = rgb565(255, 236, 238); fg = rgb565(222, 68, 86); }
        if (pr) bg = kt->key_fn_bg;
        gfx_fill_round_rect(keys[i].r.x, keys[i].r.y + 2, keys[i].r.w, keys[i].r.h, 12, kt->card_shadow);
        gfx_fill_round_rect(keys[i].r.x, keys[i].r.y, keys[i].r.w, keys[i].r.h, 12, bg);
        gfx_stroke_round_rect(keys[i].r.x, keys[i].r.y, keys[i].r.w, keys[i].r.h, 12, 1, kt->card_border);
        int fpx = (keys[i].kind == 0) ? 21 : 17;
        gfx_draw_text_centered(keys[i].r, keys[i].label, fpx, fg);
    }

    const char *sym_lbl = (g_kbd_mode == 2) ? "abc" : "符号";
    gfx_fill_round_rect(btn_sym.x, btn_sym.y, btn_sym.w, btn_sym.h, 20, kt->key_fn_bg);
    gfx_stroke_round_rect(btn_sym.x, btn_sym.y, btn_sym.w, btn_sym.h, 20, 1, kt->card_border);
    gfx_draw_text_centered(btn_sym, sym_lbl, 19, kt->accent);

    gfx_fill_round_rect(btn_cancel.x, btn_cancel.y, btn_cancel.w, btn_cancel.h, 20, rgb565(238, 242, 246));
    gfx_draw_text_centered(btn_cancel, "取消", 19, kt->title_ink);

    gfx_fill_round_rect(btn_ok.x, btn_ok.y, btn_ok.w, btn_ok.h, 20, kt->accent);
    gfx_draw_text_centered(btn_ok, "连接并保存", 20, rgb565(255, 255, 255));
}

void wifi_app_render(AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    int w = gfx_width();

    /* 清新卡通底色 + 64px 统一白底彩边顶栏 */
    gfx_clear(kt->page_bg);
    gfx_fill_rect(0, 0, w, 66, rgb565(255, 255, 255));
    gfx_fill_rect(0, 65, w, 2, kt->topbar_line);

    Rect b_back = {16, 11, 108, 44};
    gfx_fill_round_rect(b_back.x, b_back.y, b_back.w, b_back.h, 22, kt->back_btn);
    gfx_draw_text_centered(b_back, "< 返回", 20, rgb565(255, 255, 255));

    int t_ic_x = 312;
    if (assets_draw_icon("ic_wifi.png", t_ic_x, 17, 32, 32) != 0) {
        gfx_fill_circle(t_ic_x + 16, 33, 14, kt->accent);
    }
    gfx_draw_text_bold(t_ic_x + 42, 18, "无线网络", 27, kt->title_ink);

    Rect r_bat = {w - 94, 15, 78, 36};
    gfx_fill_round_rect(r_bat.x, r_bat.y, r_bat.w, r_bat.h, 18, kt->key_fn_bg);
    char bat_s[16];
    int pct = st->battery_pct;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    snprintf(bat_s, sizeof(bat_s), "%d%%", pct);
    gfx_draw_text_centered(r_bat, bat_s, 15, pct <= 20 ? rgb565(222, 62, 62) : kt->title_ink);

    WifiNet snap[WIFI_MAX_NETS];
    int count = 0, scanning = 0, connecting = 0, status_kind = 0;
    char cur_ssid[WIFI_SSID_MAX], cur_ip[32], status_msg[96];

    pthread_mutex_lock(&g_mu);
    count = g_net_count;
    if (count > WIFI_MAX_NETS) count = WIFI_MAX_NETS;
    memcpy(snap, g_nets, (size_t)count * sizeof(WifiNet));
    snprintf(cur_ssid, sizeof(cur_ssid), "%s", g_cur_ssid);
    snprintf(cur_ip, sizeof(cur_ip), "%s", g_cur_ip);
    snprintf(status_msg, sizeof(status_msg), "%s", g_status_msg);
    status_kind = g_status_kind;
    scanning = g_scanning;
    connecting = g_connecting;
    pthread_mutex_unlock(&g_mu);

    if (cur_ip[0] == '\0' && st->ip_addr[0] != '\0') {
        snprintf(cur_ip, sizeof(cur_ip), "%s", st->ip_addr);
        pthread_mutex_lock(&g_mu);
        if (g_cur_ip[0] == '\0') {
            snprintf(g_cur_ip, sizeof(g_cur_ip), "%s", st->ip_addr);
        }
        if (g_cur_ssid[0] != '\0' && strcmp(g_status_msg, "连接成功，等待 IP 分配") == 0) {
            snprintf(g_status_msg, sizeof(g_status_msg), "已连接");
            g_status_kind = 1;
        }
        pthread_mutex_unlock(&g_mu);
    }
    if (cur_ip[0] != '\0' && cur_ssid[0] != '\0' &&
        strcmp(status_msg, "连接成功，等待 IP 分配") == 0) {
        snprintf(status_msg, sizeof(status_msg), "已连接");
        status_kind = 1;
    }

    Rect status_r, rows[WIFI_PER_PAGE], btn_prev, btn_page, btn_next, btn_scan;
    get_list_rects(&status_r, rows, &btn_prev, &btn_page, &btn_next, &btn_scan);

    /* 顶部状态胶囊条：左右独立 clip 防重叠 */
    gfx_fill_round_rect(status_r.x, status_r.y, status_r.w, status_r.h, 21, rgb565(255, 255, 255));
    gfx_stroke_round_rect(status_r.x, status_r.y, status_r.w, status_r.h, 21, 1, kt->card_border);
    char cur_line[160];
    snprintf(cur_line, sizeof(cur_line), "当前:%s  IP:%s (2.4G)",
             cur_ssid[0] ? cur_ssid : "未连接",
             cur_ip[0] ? cur_ip : "无");
    gfx_set_clip(status_r.x + 14, status_r.y + 2, 446, status_r.h - 4);
    gfx_draw_text(status_r.x + 16, status_r.y + 12, cur_line, 14, kt->title_ink);
    gfx_reset_clip();

    uint16_t scol = kt->sub_ink;
    if (status_kind == 1) scol = kt->confirm;
    else if (status_kind == 2) scol = rgb565(222, 68, 86);
    else if (status_kind == 3) scol = kt->accent;
    int max_sw = status_r.w - 480;
    int sw = gfx_measure_text(status_msg, 14);
    int sx = status_r.x + status_r.w - (sw > max_sw ? max_sw : sw) - 16;
    gfx_set_clip(status_r.x + 464, status_r.y + 2, max_sw + 4, status_r.h - 4);
    gfx_draw_text(sx, status_r.y + 12, status_msg, 14, scol);
    gfx_reset_clip();

    int total_pages = (count > 0) ? ((count + WIFI_PER_PAGE - 1) / WIFI_PER_PAGE) : 1;
    if (g_page >= total_pages) g_page = total_pages - 1;
    if (g_page < 0) g_page = 0;

    int tdown = 0, tx = 0, ty = 0;
    touch_get_state(&tdown, &tx, &ty);

    /* 列表区：每页 4 个圆润卡通卡片 */
    int base = g_page * WIFI_PER_PAGE;
    if (count == 0) {
        Rect empty_r = {22, TOPBAR_H + 76, 756, 232};
        gfx_fill_round_rect(empty_r.x, empty_r.y + 3, empty_r.w, empty_r.h, 24, kt->card_shadow);
        gfx_fill_round_rect(empty_r.x, empty_r.y, empty_r.w, empty_r.h, 24, rgb565(255, 255, 255));
        gfx_stroke_round_rect(empty_r.x, empty_r.y, empty_r.w, empty_r.h, 24, 2, kt->card_border);
        if (assets_draw_icon("ic_wifi.png", empty_r.x + (empty_r.w - 72) / 2, empty_r.y + 42, 72, 72) != 0) {
            gfx_fill_circle(empty_r.x + empty_r.w / 2, empty_r.y + 78, 34, kt->key_fn_bg);
        }
        const char *msg = scanning ? "正在扫描附近 2.4G Wi-Fi..." :
                          (connecting ? "正在连接 Wi-Fi..." : "未发现可用热点，请点击右下角「刷新扫描」");
        gfx_draw_text_centered((Rect){empty_r.x, empty_r.y + 138, empty_r.w, 40}, msg, 20, kt->sub_ink);
    } else {
        for (int i = 0; i < WIFI_PER_PAGE; i++) {
            int idx = base + i;
            if (idx >= count) break;
            const WifiNet *n = &snap[idx];
            Rect r = rows[i];
            int is_cur = (cur_ssid[0] && strcmp(cur_ssid, n->ssid) == 0);
            int pressed = (tdown && !g_kbd_open && rect_contains(r, tx, ty));

            gfx_fill_round_rect(r.x, r.y + 3, r.w, r.h, 20, kt->card_shadow);
            gfx_fill_round_rect(r.x, r.y, r.w, r.h, 20,
                                pressed ? kt->key_fn_bg : rgb565(255, 255, 255));
            gfx_stroke_round_rect(r.x, r.y, r.w, r.h, 20, is_cur ? 2 : 1,
                                  is_cur ? kt->confirm : kt->card_border);

            draw_signal_bars(r.x + 20, r.y + 18, n->signal, is_cur, kt);
            int ssid_clip_w = is_cur ? (r.w - 352) : (r.w - 270);
            gfx_set_clip(r.x + 56, r.y + 4, ssid_clip_w, r.h - 8);
            gfx_draw_text_bold(r.x + 58, r.y + 16, n->ssid, 21, kt->title_ink);
            gfx_reset_clip();

            if (is_cur) {
                Rect badge = {r.x + r.w - 286, r.y + 16, 74, 26};
                gfx_fill_round_rect(badge.x, badge.y, badge.w, badge.h, 13, kt->confirm);
                gfx_draw_text_centered(badge, "已连接", 13, rgb565(255, 255, 255));
            }

            const char *enc = n->is_wpa ? "加密" : "开放";
            Rect enc_r = {r.x + r.w - 204, r.y + 16, 60, 26};
            gfx_fill_round_rect(enc_r.x, enc_r.y, enc_r.w, enc_r.h, 13,
                                n->is_wpa ? kt->key_fn_bg : rgb565(228, 248, 236));
            gfx_draw_text_centered(enc_r, enc, 13,
                                   n->is_wpa ? kt->accent : rgb565(34, 168, 102));

            const char *lvl = (n->signal >= -55) ? "强" :
                              (n->signal >= -70) ? "中" : "弱";
            char sig_s[32];
            snprintf(sig_s, sizeof(sig_s), "%s %ddBm", lvl, n->signal);
            uint16_t sig_col = (n->signal >= -55) ? rgb565(38, 178, 112) :
                               (n->signal >= -70) ? rgb565(232, 152, 34) : rgb565(222, 68, 86);
            gfx_draw_text(r.x + r.w - 130, r.y + 19, sig_s, 15, sig_col);
        }
    }

    /* 底部翻页操作栏（大圆角卡通胶囊） */
    int has_prev = (g_page > 0);
    int has_next = (g_page + 1 < total_pages);

    gfx_fill_round_rect(btn_prev.x, btn_prev.y, btn_prev.w, btn_prev.h, 28,
                        has_prev ? rgb565(255, 255, 255) : rgb565(238, 242, 245));
    gfx_stroke_round_rect(btn_prev.x, btn_prev.y, btn_prev.w, btn_prev.h, 28, 1, kt->card_border);
    gfx_draw_text_centered(btn_prev, "< 上一页", 18, has_prev ? kt->title_ink : kt->sub_ink);

    char pg_s[48];
    snprintf(pg_s, sizeof(pg_s), "第 %d / %d 页", g_page + 1, total_pages);
    gfx_fill_round_rect(btn_page.x, btn_page.y, btn_page.w, btn_page.h, 28, kt->key_fn_bg);
    gfx_draw_text_centered(btn_page, pg_s, 17, kt->title_ink);

    gfx_fill_round_rect(btn_next.x, btn_next.y, btn_next.w, btn_next.h, 28,
                        has_next ? rgb565(255, 255, 255) : rgb565(238, 242, 245));
    gfx_stroke_round_rect(btn_next.x, btn_next.y, btn_next.w, btn_next.h, 28, 1, kt->card_border);
    gfx_draw_text_centered(btn_next, "下一页 >", 18, has_next ? kt->title_ink : kt->sub_ink);

    gfx_fill_round_rect(btn_scan.x, btn_scan.y, btn_scan.w, btn_scan.h, 28, kt->accent);
    gfx_draw_text_centered(btn_scan, scanning ? "扫描中..." : "刷新扫描",
                           19, rgb565(255, 255, 255));

    if (g_kbd_open) {
        render_kbd_modal(st);
    }
}

static void handle_kbd_tap(AppState *st, int x, int y) {
    Rect btn_eye, btn_clear, btn_sym, btn_cancel, btn_ok;
    get_kbd_action_rects(&btn_eye, &btn_clear, &btn_sym, &btn_cancel, &btn_ok);

    if (rect_contains(btn_eye, x, y)) {
        g_kbd_show_psk = !g_kbd_show_psk;
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(btn_clear, x, y)) {
        g_psk_buf[0] = '\0';
        g_psk_len = 0;
        g_kbd_err[0] = '\0';
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(btn_sym, x, y)) {
        g_kbd_mode = (g_kbd_mode == 2) ? 0 : 2;
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(btn_cancel, x, y)) {
        g_kbd_open = 0;
        g_kbd_err[0] = '\0';
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(btn_ok, x, y)) {
        if (g_target_wpa && g_psk_len < 8) {
            snprintf(g_kbd_err, sizeof(g_kbd_err), "WPA 密码至少需要 8 位");
            st->need_redraw = 1;
            return;
        }
        char ssid_copy[WIFI_SSID_MAX];
        char psk_copy[WIFI_PSK_MAX];
        snprintf(ssid_copy, sizeof(ssid_copy), "%s", g_target_ssid);
        snprintf(psk_copy, sizeof(psk_copy), "%s", g_psk_buf);
        g_kbd_open = 0;
        g_kbd_err[0] = '\0';
        start_connect_async(ssid_copy, psk_copy, g_target_wpa);
        st->need_redraw = 1;
        return;
    }

    KbdKey keys[40];
    int nk = build_kbd_keys(g_kbd_mode, keys, 40);
    for (int i = 0; i < nk; i++) {
        if (rect_contains(keys[i].r, x, y)) {
            g_kbd_err[0] = '\0';
            if (keys[i].kind == 0 || keys[i].kind == 3) {
                if (g_psk_len + 1 < WIFI_PSK_MAX) {
                    g_psk_buf[g_psk_len++] = keys[i].ch;
                    g_psk_buf[g_psk_len] = '\0';
                }
            } else if (keys[i].kind == 1) {
                if (g_kbd_mode == 0) g_kbd_mode = 1;
                else if (g_kbd_mode == 1) g_kbd_mode = 0;
                else g_kbd_mode = 0;
            } else if (keys[i].kind == 2) {
                if (g_psk_len > 0) {
                    g_psk_buf[--g_psk_len] = '\0';
                }
            }
            st->need_redraw = 1;
            return;
        }
    }
}

void wifi_app_handle_event(AppState *st, const TouchEvent *ev) {
    if (!ev) return;

    if (g_kbd_open) {
        if (ev->type == TOUCH_TAP) {
            handle_kbd_tap(st, ev->x, ev->y);
        }
        return;
    }

    int count = 0;
    pthread_mutex_lock(&g_mu);
    count = g_net_count;
    pthread_mutex_unlock(&g_mu);
    int total_pages = (count > 0) ? ((count + WIFI_PER_PAGE - 1) / WIFI_PER_PAGE) : 1;

    if (ev->type == TOUCH_SWIPE_LEFT || ev->type == TOUCH_SWIPE_UP) {
        if (g_page + 1 < total_pages) {
            g_page++;
            st->need_redraw = 1;
        }
        return;
    }
    if (ev->type == TOUCH_SWIPE_RIGHT || ev->type == TOUCH_SWIPE_DOWN) {
        if (g_page > 0) {
            g_page--;
            st->need_redraw = 1;
        }
        return;
    }

    if (ev->type != TOUCH_TAP) return;
    if (rect_contains((Rect){16, 11, 114, 44}, ev->x, ev->y)) {
        st->screen = g_return_screen;
        st->need_redraw = 1;
        return;
    }

    Rect status_r, rows[WIFI_PER_PAGE], btn_prev, btn_page, btn_next, btn_scan;
    get_list_rects(&status_r, rows, &btn_prev, &btn_page, &btn_next, &btn_scan);

    if (rect_contains(btn_prev, ev->x, ev->y)) {
        if (g_page > 0) {
            g_page--;
            st->need_redraw = 1;
        }
        return;
    }
    if (rect_contains(btn_next, ev->x, ev->y)) {
        if (g_page + 1 < total_pages) {
            g_page++;
            st->need_redraw = 1;
        }
        return;
    }
    if (rect_contains(btn_scan, ev->x, ev->y)) {
        start_scan_async();
        st->need_redraw = 1;
        return;
    }

    int base = g_page * WIFI_PER_PAGE;
    for (int i = 0; i < WIFI_PER_PAGE; i++) {
        int idx = base + i;
        if (idx >= count) break;
        if (rect_contains(rows[i], ev->x, ev->y)) {
            char ssid[WIFI_SSID_MAX];
            int is_wpa = 0;
            pthread_mutex_lock(&g_mu);
            if (idx < g_net_count) {
                snprintf(ssid, sizeof(ssid), "%s", g_nets[idx].ssid);
                is_wpa = g_nets[idx].is_wpa;
            } else {
                ssid[0] = '\0';
            }
            pthread_mutex_unlock(&g_mu);

            if (ssid[0] == '\0') return;
            if (!is_wpa) {
                start_connect_async(ssid, "", 0);
            } else {
                snprintf(g_target_ssid, sizeof(g_target_ssid), "%s", ssid);
                g_target_wpa = 1;
                g_psk_buf[0] = '\0';
                g_psk_len = 0;
                g_kbd_mode = 0;
                g_kbd_show_psk = 1;
                g_kbd_err[0] = '\0';
                g_kbd_open = 1;
            }
            st->need_redraw = 1;
            return;
        }
    }
}

#ifdef ZB_PREVIEW
void wifi_app_preview_seed(void) {
    pthread_mutex_lock(&g_mu);
    g_net_count = 3;
    memset(g_nets, 0, sizeof(g_nets));
    snprintf(g_nets[0].ssid, WIFI_SSID_MAX, "Home_2.4G");
    g_nets[0].signal = -46; g_nets[0].is_wpa = 1; g_nets[0].freq = 2437;
    snprintf(g_nets[1].ssid, WIFI_SSID_MAX, "KidsRoom_WiFi");
    g_nets[1].signal = -62; g_nets[1].is_wpa = 1; g_nets[1].freq = 2412;
    snprintf(g_nets[2].ssid, WIFI_SSID_MAX, "TP-LINK_520");
    g_nets[2].signal = -78; g_nets[2].is_wpa = 0; g_nets[2].freq = 2462;
    snprintf(g_cur_ssid, WIFI_SSID_MAX, "Home_2.4G");
    snprintf(g_cur_ip, sizeof(g_cur_ip), "192.168.31.33");
    snprintf(g_status_msg, sizeof(g_status_msg), "已连接");
    g_status_kind = 1;
    g_scanning = 0;
    g_page = 0;
    pthread_mutex_unlock(&g_mu);
}
#endif
