#include "apps.h"
#include "voice_hud.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define WEB_CTRL_PORT   9002
#define MAX_CONF_BYTES  (512 * 1024)
#define MAX_UPLOAD_SIZE (12 * 1024 * 1024)

static int g_srv_fd = -1;

static void send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        p += n;
        len -= (size_t)n;
    }
}

static void send_resp(int fd, int status, const char *ctype, const void *body, size_t len) {
    const char *msg = (status == 200) ? "OK" : (status == 204 ? "No Content" :
                      (status == 400 ? "Bad Request" : (status == 404 ? "Not Found" : "Error")));
    char hdr[512];
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET,POST,PUT,DELETE,OPTIONS\r\n"
        "Access-Control-Allow-Headers: Content-Type\r\n"
        "Cache-Control: no-cache\r\n"
        "Connection: close\r\n\r\n",
        status, msg, ctype, len);
    send_all(fd, hdr, (size_t)n);
    if (body && len > 0) send_all(fd, body, len);
}

static void send_json(int fd, int status, const char *json) {
    send_resp(fd, status, "application/json; charset=utf-8", json, strlen(json));
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < cap; i++) {
        if (src[i] == '%' && src[i + 1] && src[i + 2]) {
            int a = hex_val(src[i + 1]), b = hex_val(src[i + 2]);
            if (a >= 0 && b >= 0) {
                dst[j++] = (char)((a << 4) | b);
                i += 2;
                continue;
            }
        }
        dst[j++] = (src[i] == '+') ? ' ' : src[i];
    }
    dst[j] = '\0';
}
static int query_param(const char *qs, const char *key, char *out, size_t cap) {
    if (!qs || !key || !out || cap == 0) return 0;
    out[0] = '\0';
    size_t klen = strlen(key);
    const char *p = qs;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *v = p + klen + 1;
            const char *amp = strchr(v, '&');
            size_t len = amp ? (size_t)(amp - v) : strlen(v);
            char enc[1024];
            if (len >= sizeof(enc)) len = sizeof(enc) - 1;
            memcpy(enc, v, len);
            enc[len] = '\0';
            url_decode(enc, out, cap);
            return 1;
        }
        const char *amp = strchr(p, '&');
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

static int json_get_str(const char *src, const char *key, char *out, size_t cap) {
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(src, pat);
    if (!p) return 0;
    p = strchr(p + strlen(pat), ':');
    if (!p) return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return 0;
    p++;
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') out[j++] = '\n';
            else if (*p == 'r') out[j++] = '\r';
            else if (*p == 't') out[j++] = '\t';
            else out[j++] = *p;
            p++;
        } else {
            out[j++] = *p++;
        }
    }
    out[j] = '\0';
    return 1;
}

static int json_get_int(const char *src, const char *key, int *out) {
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(src, pat);
    if (!p) return 0;
    p = strchr(p + strlen(pat), ':');
    if (!p) return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 't' || *p == 'T') { *out = 1; return 1; }
    if (*p == 'f' || *p == 'F') { *out = 0; return 1; }
    if (*p == '-' || (*p >= '0' && *p <= '9')) {
        *out = atoi(p);
        return 1;
    }
    return 0;
}

static void json_escape(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') { dst[j++] = '\\'; dst[j++] = (char)c; }
        else if (c == '\n') { dst[j++] = '\\'; dst[j++] = 'n'; }
        else if (c == '\r') { dst[j++] = '\\'; dst[j++] = 'r'; }
        else if (c < 0x20) { dst[j++] = ' '; }
        else { dst[j++] = (char)c; }
    }
    dst[j] = '\0';
}
static const char *map_config_key(const char *key) {
    if (strcmp(key, "fm") == 0)             return "/mnt/udisk/fm_stations.txt";
    if (strcmp(key, "todos") == 0)          return "/mnt/udisk/todos.txt";
    if (strcmp(key, "alarms") == 0)         return "/mnt/udisk/alarm.conf";
    if (strcmp(key, "smarthome") == 0)      return "/mnt/udisk/smarthome.conf";
    if (strcmp(key, "fc_en") == 0)          return "/mnt/udisk/flashcards_en.txt";
    if (strcmp(key, "fc_poem") == 0)        return "/mnt/udisk/flashcards_poem.txt";
    if (strcmp(key, "k12_en") == 0)         return "/mnt/udisk/k12_english.txt";
    if (strcmp(key, "k12_cl") == 0)         return "/mnt/udisk/k12_classical_full.txt";
    if (strcmp(key, "storybooks") == 0)     return "/mnt/udisk/storybooks.txt";
    if (strcmp(key, "studio") == 0)         return "/mnt/udisk/studio.conf";
    return NULL;
}

static void reload_config_key(const char *key, AppState *st) {
    if (strcmp(key, "fm") == 0) fm_reload();
    else if (strcmp(key, "todos") == 0) todo_reload();
    else if (strcmp(key, "alarms") == 0) clock_alarm_reload();
    else if (strcmp(key, "smarthome") == 0) smarthome_reload();
    else if (strcmp(key, "fc_en") == 0 || strcmp(key, "fc_poem") == 0) flashcard_reload();
    else if (strcmp(key, "k12_en") == 0) english_study_reload();
    else if (strcmp(key, "k12_cl") == 0) classical_study_reload();
    else if (strcmp(key, "storybooks") == 0) storybook_reload();
    if (st) st->need_redraw = 1;
}

static int ensure_tf_mounted(void) {
#ifndef ZB_PREVIEW
    FILE *mf = fopen("/proc/mounts", "r");
    int mounted = 0;
    if (mf) {
        char line[256];
        while (fgets(line, sizeof(line), mf)) {
            if (strstr(line, " /mnt/card ")) { mounted = 1; break; }
        }
        fclose(mf);
    }
    if (!mounted && (access("/dev/mmcblk0p1", F_OK) == 0 || access("/dev/mmcblk0", F_OK) == 0 || access("/dev/mmcblk1p1", F_OK) == 0)) {
        system("mkdir -p /mnt/card 2>/dev/null; "
               "for dev in /dev/mmcblk0p1 /dev/mmcblk0 /dev/mmcblk1p1; do "
               "  [ -b \"$dev\" ] && (mount -t vfat -o iocharset=utf8 \"$dev\" /mnt/card 2>/dev/null || mount \"$dev\" /mnt/card 2>/dev/null) && break; "
               "done");
        mf = fopen("/proc/mounts", "r");
        if (mf) {
            char line[256];
            while (fgets(line, sizeof(line), mf)) {
                if (strstr(line, " /mnt/card ")) { mounted = 1; break; }
            }
            fclose(mf);
        }
    }
    return mounted;
#else
    return 0;
#endif
}

static void handle_status(int cfd, AppState *st) {
    char fm_name[64] = "", fm_stat[128] = "";
    char fm_name_e[128], fm_stat_e[256];
    int fm_play = 0;
    fm_get_status(fm_name, sizeof(fm_name), fm_stat, sizeof(fm_stat), &fm_play);
    json_escape(fm_name, fm_name_e, sizeof(fm_name_e));
    json_escape(fm_stat, fm_stat_e, sizeof(fm_stat_e));

    unsigned long free_mb = 0, total_mb = 0;
    struct statvfs sv;
    if (statvfs("/mnt/udisk", &sv) == 0) {
        free_mb = (unsigned long)((sv.f_bavail * (unsigned long long)sv.f_frsize) / (1024ULL * 1024ULL));
        total_mb = (unsigned long)((sv.f_blocks * (unsigned long long)sv.f_frsize) / (1024ULL * 1024ULL));
    }
    int tf_mounted = ensure_tf_mounted();
    unsigned long tf_free_mb = 0, tf_total_mb = 0;
    if (tf_mounted && statvfs("/mnt/card", &sv) == 0) {
        tf_free_mb = (unsigned long)((sv.f_bavail * (unsigned long long)sv.f_frsize) / (1024ULL * 1024ULL));
        tf_total_mb = (unsigned long)((sv.f_blocks * (unsigned long long)sv.f_frsize) / (1024ULL * 1024ULL));
    }

    int th = 0, tm = 0, tp = 0, te = 0, ah = 0, am = 0, ap = 0, ae = 0;
    study_log_get(&th, &tm, &tp, &te, &ah, &am, &ap, &ae);
    /* 跨天自动清零今日游戏局数，保证手机端显示准确 */
    {
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        int today = (tmv.tm_year + 1900) * 10000 + (tmv.tm_mon + 1) * 100 + tmv.tm_mday;
        if (st->game_today_date != today) {
            st->game_today_date = today;
            st->game_today_plays = 0;
            st->game_today_reward_mask = 0;
            app_save_config(st);
        }
    }
    char pet_e[64], title_e[64];
    json_escape(pet_get_name(), pet_e, sizeof(pet_e));
    json_escape(pet_get_title(), title_e, sizeof(title_e));
    int g_left = (st->game_daily_limit > 0) ? (st->game_daily_limit - st->game_today_plays) : -1;
    if (st->game_daily_limit > 0 && g_left < 0) g_left = 0;

    char out[1536];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"ip\":\"%s\",\"battery_pct\":%d,\"charging\":%d,"
        "\"brightness\":%d,\"volume\":%d,\"theme\":%d,\"rot\":%d,"
        "\"kid_theme\":%d,\"float_pet_on\":%d,"
        "\"game_daily_limit\":%d,\"game_today_plays\":%d,\"game_left\":%d,"
        "\"pet_name\":\"%s\",\"pet_level\":%d,\"pet_title\":\"%s\",\"pet_stars\":%d,"
        "\"study_today\":{\"hanzi\":%d,\"math\":%d,\"poem\":%d,\"english\":%d},"
        "\"study_total\":{\"hanzi\":%d,\"math\":%d,\"poem\":%d,\"english\":%d},"
        "\"autostart\":%d,\"sleep_min\":%d,\"is_sleeping\":%d,"
        "\"fm_playing\":%d,\"fm_name\":\"%s\",\"fm_status\":\"%s\","
        "\"unread_notifs\":%d,\"udisk_free_mb\":%lu,\"udisk_total_mb\":%lu,"
        "\"tf_mounted\":%d,\"tf_free_mb\":%lu,\"tf_total_mb\":%lu}",
        st->ip_addr, st->battery_pct, st->battery_charging,
        st->brightness, settings_get_vol(), st->wallpaper_theme, st->rot,
        st->kid_theme, st->float_pet_on,
        st->game_daily_limit, st->game_today_plays, g_left,
        pet_e, pet_get_level(), title_e, pet_get_stars(),
        th, tm, tp, te, ah, am, ap, ae,
        settings_get_autostart(), st->sleep_timeout_min, st->is_sleeping,
        fm_play, fm_name_e, fm_stat_e, notify_unread_count(), free_mb, total_mb,
        tf_mounted, tf_free_mb, tf_total_mb);
    send_json(cfd, 200, out);
}

static void handle_kid_cfg(int cfd, const char *body, AppState *st) {
    int v = 0;
    if (json_get_int(body, "kid_theme", &v)) {
        st->kid_theme = v ? 1 : 0;
        ui_theme_apply_kid(st->kid_theme);
        gfx_build_wallpaper(st->wallpaper_theme);
    }
    if (json_get_int(body, "game_daily_limit", &v) && v >= 0 && v <= 99) {
        st->game_daily_limit = v;
    }
    if (json_get_int(body, "reset_plays", &v) && v) {
        st->game_today_plays = 0;
    }
    if (json_get_int(body, "float_pet_on", &v)) {
        st->float_pet_on = v ? 1 : 0;
    }
    app_save_config(st);
    st->need_redraw = 1;
    send_json(cfd, 200, "{\"ok\":true}");
}

static void handle_pet_reset(int cfd, AppState *st) {
    pet_reset_all();
    st->need_redraw = 1;
    send_json(cfd, 200, "{\"ok\":true,\"pet_level\":1,\"pet_stars\":50}");
}

static int handle_action(int cfd, const char *body, AppState *st) {
    char act[32] = "";
    if (!json_get_str(body, "action", act, sizeof(act))) {
        send_json(cfd, 400, "{\"ok\":false,\"error\":\"missing action\"}");
        return 0;
    }
    if (strcmp(act, "sleep") == 0) {
        send_json(cfd, 200, "{\"ok\":true,\"action\":\"sleep\"}");
        return 1;
    }
    if (strcmp(act, "wake") == 0) {
        app_wake_from_sleep(st);
        send_json(cfd, 200, "{\"ok\":true,\"action\":\"wake\"}");
        return 0;
    }
    send_json(cfd, 400, "{\"ok\":false,\"error\":\"unknown action\"}");
    return 0;
}

static int handle_control(int cfd, const char *body, AppState *st) {
    int v = 0, deferred = 0;
    if (json_get_int(body, "brightness", &v)) app_set_brightness(st, v);
    if (json_get_int(body, "volume", &v)) settings_set_vol(v);
    if (json_get_int(body, "theme", &v) && v >= 0 && v <= 3) {
        /* 仅更新壁纸编号，严禁调用旧 ui_theme_init() 覆盖儿童主题色板 */
        st->wallpaper_theme = v;
        gfx_build_wallpaper(v);
        app_save_config(st);
    }
    if (json_get_int(body, "rot", &v) && (v == 1 || v == 3)) {
        st->rot = v;
        fb_set_rotation(v);
        touch_set_rotation(v);
        app_save_config(st);
    }
    if (json_get_int(body, "sleep_min", &v) && v >= 0 && v <= 60) {
        st->sleep_timeout_min = v;
        app_save_config(st);
    }
    if (json_get_int(body, "autostart", &v)) settings_set_autostart(v ? 1 : 0);

    char act[32] = "";
    if (json_get_str(body, "action", act, sizeof(act))) {
        if (strcmp(act, "sleep") == 0) deferred = 1;
        else if (strcmp(act, "wake") == 0) app_wake_from_sleep(st);
        else if (strcmp(act, "reboot") == 0) deferred = 2;
        else if (strcmp(act, "shutdown") == 0) deferred = 3;
        else if (strcmp(act, "standby") == 0) deferred = 4;
        else if (strcmp(act, "wakeup") == 0) {
            app_wake_from_sleep(st);
            fm_pause_if_playing();
            zen_pause_if_playing();
            voice_hud_trigger_wakeup(st->now_ms);
        } else if (strcmp(act, "abort") == 0) {
            voice_hud_trigger_abort();
        } else if (strncmp(act, "fm_", 3) == 0) {
            fm_remote_ctl(act + 3);
        }
    }
    st->need_redraw = 1;
    send_json(cfd, 200, "{\"ok\":true}");
    return deferred;
}
static void handle_config_get(int cfd, const char *qs) {
    char key[32] = "";
    query_param(qs, "key", key, sizeof(key));
    const char *path = map_config_key(key);
    if (!path) { send_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid key\"}"); return; }

    FILE *f = fopen(path, "rb");
    if (!f) { send_resp(cfd, 200, "text/plain; charset=utf-8", "", 0); return; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) sz = 0;
    if (sz > MAX_CONF_BYTES) sz = MAX_CONF_BYTES;
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); send_json(cfd, 500, "{\"ok\":false}"); return; }
    size_t n = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    send_resp(cfd, 200, "text/plain; charset=utf-8", buf, n);
    free(buf);
}

static void handle_config_post(int cfd, const char *qs, const char *body, size_t blen, AppState *st) {
    char key[32] = "";
    query_param(qs, "key", key, sizeof(key));
    const char *path = map_config_key(key);
    if (!path) { send_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid key\"}"); return; }
    if (blen > MAX_CONF_BYTES) { send_json(cfd, 400, "{\"ok\":false,\"error\":\"too large\"}"); return; }

    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { send_json(cfd, 500, "{\"ok\":false,\"error\":\"write failed\"}"); return; }
    if (blen > 0) fwrite(body, 1, blen, f);
    fclose(f);
    rename(tmp, path);
    sync();
    reload_config_key(key, st);
    send_json(cfd, 200, "{\"ok\":true}");
}

static int path_is_safe_user_dir(const char *p) {
    if (!p || strstr(p, "..")) return 0;
    return (strncmp(p, "/mnt/udisk", 10) == 0 || strncmp(p, "/mnt/card", 9) == 0);
}

static void handle_files_list(int cfd, const char *qs) {
    char dir[192] = "/mnt/udisk";
    if (!query_param(qs, "dir", dir, sizeof(dir)) || !dir[0]) snprintf(dir, sizeof(dir), "/mnt/udisk");
    if (!path_is_safe_user_dir(dir)) { send_json(cfd, 400, "{\"ok\":false,\"error\":\"forbidden\"}"); return; }
    if (strncmp(dir, "/mnt/card", 9) == 0) {
        ensure_tf_mounted();
    }

    DIR *d = opendir(dir);
    if (!d) { send_json(cfd, 200, "{\"ok\":true,\"items\":[]}"); return; }

    size_t cap = 65536, used = 0;
    char *out = (char *)malloc(cap);
    if (!out) { closedir(d); send_json(cfd, 500, "{\"ok\":false}"); return; }
    char dir_e[256];
    json_escape(dir, dir_e, sizeof(dir_e));
    int hn = snprintf(out, cap, "{\"ok\":true,\"dir\":\"%s\",\"items\":[", dir_e);
    if (hn < 0 || (size_t)hn >= cap - 16) {
        closedir(d); free(out); send_json(cfd, 500, "{\"ok\":false}"); return;
    }
    used = (size_t)hn;

    int first = 1;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char full[384];
        snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        char ne[384], pe[512];
        json_escape(ent->d_name, ne, sizeof(ne));
        json_escape(full, pe, sizeof(pe));
        size_t avail = (used < cap) ? (cap - used) : 0;
        if (avail < 32) break;
        int n = snprintf(out + used, avail,
            "%s{\"name\":\"%s\",\"path\":\"%s\",\"is_dir\":%d,\"size\":%llu}",
            first ? "" : ",", ne, pe, S_ISDIR(st.st_mode) ? 1 : 0, (unsigned long long)st.st_size);
        if (n < 0 || (size_t)n >= avail - 4) {
            out[used] = '\0';
            break;
        }
        used += (size_t)n;
        first = 0;
    }
    closedir(d);
    if (used + 3 <= cap) {
        out[used++] = ']';
        out[used++] = '}';
        out[used] = '\0';
    }
    send_resp(cfd, 200, "application/json; charset=utf-8", out, used);
    free(out);
}
static void handle_file_delete(int cfd, const char *body, AppState *st) {
    char path[256] = "";
    if (!json_get_str(body, "path", path, sizeof(path)) || !path_is_safe_user_dir(path)) {
        send_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid path\"}");
        return;
    }
    if (unlink(path) != 0) {
        send_json(cfd, 400, "{\"ok\":false,\"error\":\"delete failed\"}");
        return;
    }
    sync();
    ebook_reload(); photos_reload(); zen_reload(); video_reload(); storybook_reload();
    if (st) st->need_redraw = 1;
    send_json(cfd, 200, "{\"ok\":true}");
}

static void sanitize_fname(const char *in, char *out, size_t cap) {
    const char *base = strrchr(in, '/');
    if (base) in = base + 1;
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || strchr("\\/:*?\"<>|", c)) continue;
        out[j++] = (char)c;
    }
    out[j] = '\0';
    if (j == 0) snprintf(out, cap, "upload.bin");
}

static void handle_upload(int cfd, const char *qs, const char *initial, size_t init_len,
                          size_t content_len, AppState *st) {
    char kind[24] = "ebook", raw_name[256] = "upload.bin", fname[256] = "", target[16] = "udisk";
    query_param(qs, "kind", kind, sizeof(kind));
    query_param(qs, "name", raw_name, sizeof(raw_name));
    query_param(qs, "target", target, sizeof(target));
    sanitize_fname(raw_name, fname, sizeof(fname));

    int use_tf = (strcmp(target, "tf") == 0);
    if (use_tf && !ensure_tf_mounted()) {
        send_json(cfd, 400, "{\"ok\":false,\"error\":\"TF卡未挂载，请先插入TF卡\"}");
        return;
    }

    if (content_len == 0 || content_len > MAX_UPLOAD_SIZE) {
        send_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid size\"}");
        return;
    }

    const char *fs_root = use_tf ? "/mnt/card" : "/mnt/udisk";
    struct statvfs sv;
    if (statvfs(fs_root, &sv) == 0) {
        unsigned long long free_bytes = (unsigned long long)sv.f_bavail * (unsigned long long)sv.f_frsize;
        if (free_bytes < (unsigned long long)content_len + 262144ULL) {
            send_json(cfd, 400, "{\"ok\":false,\"error\":\"存储空间不足，请切换TF卡或删除旧儿歌\"}");
            return;
        }
    }

    const char *dir = use_tf ? "/mnt/card/Books" : "/mnt/udisk/books";
    if (strcmp(kind, "photo") == 0) dir = use_tf ? "/mnt/card/Photos" : "/mnt/udisk/photos";
    else if (strcmp(kind, "music") == 0) dir = use_tf ? "/mnt/card/Music" : "/mnt/udisk/music";
    else if (strcmp(kind, "video") == 0) dir = use_tf ? "/mnt/card/Videos" : "/mnt/udisk/videos";
    else if (strcmp(kind, "storyimg") == 0) { mkdir("/mnt/udisk/storybooks", 0755); dir = "/mnt/udisk/storybooks/img"; }

    mkdir(dir, 0755);
    char dst[512], tmp[544];
    snprintf(dst, sizeof(dst), "%s/%s", dir, fname);
    snprintf(tmp, sizeof(tmp), "%s.tmp", dst);
    FILE *f = fopen(tmp, "wb");
    if (!f) { send_json(cfd, 500, "{\"ok\":false,\"error\":\"open failed\"}"); return; }

    size_t written = 0;
    int write_err = 0;
    if (init_len > 0) {
        size_t w = (init_len > content_len) ? content_len : init_len;
        if (fwrite(initial, 1, w, f) != w) {
            write_err = 1;
        } else {
            written += w;
        }
    }
    struct timeval tv = {12, 0};
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    uint8_t buf[8192];
    while (!write_err && written < content_len) {
        size_t want = content_len - written;
        if (want > sizeof(buf)) want = sizeof(buf);
        ssize_t n = recv(cfd, buf, want, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) {
            write_err = 1;
            break;
        }
        written += (size_t)n;
    }
    if (!write_err && fflush(f) != 0) write_err = 1;
    if (fclose(f) != 0) write_err = 1;

    if (write_err) {
        unlink(tmp);
        send_json(cfd, 400, "{\"ok\":false,\"error\":\"存储空间不足，请切换TF卡或删除旧儿歌\"}");
        return;
    }
    if (written < content_len) {
        unlink(tmp);
        send_json(cfd, 400, "{\"ok\":false,\"error\":\"incomplete upload\"}");
        return;
    }
    if (rename(tmp, dst) != 0) {
        unlink(tmp);
        send_json(cfd, 500, "{\"ok\":false,\"error\":\"save failed\"}");
        return;
    }
    sync();
    if (strcmp(kind, "photo") == 0) photos_reload();
    else if (strcmp(kind, "music") == 0) zen_reload();
    else if (strcmp(kind, "video") == 0) video_reload();
    else if (strcmp(kind, "storyimg") == 0) storybook_reload();
    else ebook_reload();
    if (st) st->need_redraw = 1;

    char de[640], resp[768];
    json_escape(dst, de, sizeof(de));
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"path\":\"%s\",\"size\":%zu}", de, written);
    send_json(cfd, 200, resp);
}
static void handle_notify(int cfd, const char *body, AppState *st) {
    char title[48] = "手机推送";
    char msg[160] = "";
    const char *b = body;
    while (*b == ' ' || *b == '\r' || *b == '\n') b++;
    if (*b == '{') {
        json_get_str(b, "title", title, sizeof(title));
        if (!json_get_str(b, "body", msg, sizeof(msg))) {
            json_get_str(b, "msg", msg, sizeof(msg));
        }
    } else if (*b) {
        snprintf(msg, sizeof(msg), "%s", b);
    }
    if (msg[0] || strcmp(title, "手机推送") != 0) {
        notify_add_external(title, msg, st);
    }
    send_json(cfd, 200, "{\"ok\":true}");
}

static int serve_disk_file(int cfd, const char *path, const char *ctype) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0 || sz > 512 * 1024) { fclose(f); return 0; }
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz);
    if (!buf) { fclose(f); return 0; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    send_resp(cfd, 200, ctype, buf, n);
    free(buf);
    return 1;
}

static void serve_webapp(int cfd, const char *path) {
    if (strcmp(path, "/manifest.json") == 0) {
        if (serve_disk_file(cfd, "/var/upgrade/webapp/manifest.json", "application/manifest+json; charset=utf-8")) return;
        if (serve_disk_file(cfd, "/mnt/udisk/webapp/manifest.json", "application/manifest+json; charset=utf-8")) return;
        const char *mf = "{\"name\":\"智伴宝宝工作台\",\"short_name\":\"智伴宝宝\",\"start_url\":\"/\","
                         "\"display\":\"standalone\",\"background_color\":\"#eef8fd\","
                         "\"theme_color\":\"#1e9ce6\"}";
        send_resp(cfd, 200, "application/manifest+json; charset=utf-8", mf, strlen(mf));
        return;
    }
    if (serve_disk_file(cfd, "/var/upgrade/webapp/index.html", "text/html; charset=utf-8")) return;
    if (serve_disk_file(cfd, "/mnt/udisk/webapp/index.html", "text/html; charset=utf-8")) return;
    const char *fb =
        "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
        "<title>智伴学习与宠物工作台</title>"
        "<style>body{font-family:sans-serif;background:#f4f9fc;color:#1d3557;margin:0;padding:16px}"
        ".card{background:#fff;border-radius:16px;padding:16px;margin-bottom:14px;box-shadow:0 2px 8px rgba(0,0,0,.06)}"
        "button{border:0;border-radius:10px;padding:10px 14px;margin:4px;background:#1e9ce6;color:#fff;font-size:15px}"
        ".pink{background:#f0528b}.warn{background:#e65c52}.ok{background:#0e9e7e}</style>"
        "<h2>智伴儿童学习与宠物工作台</h2>"
        "<div class=card id=info>加载中...</div>"
        "<div class=card><b>主题与悬浮宠物</b><br>"
        "<button onclick=\"cfg({kid_theme:0})\">男宝蓝天版</button>"
        "<button class=pink onclick=\"cfg({kid_theme:1})\">女宝粉甜版</button>"
        "<button class=ok onclick=\"cfg({float_pet_on:1})\">开启悬浮宠物</button>"
        "<button onclick=\"cfg({float_pet_on:0})\">关闭悬浮宠物</button></div>"
        "<div class=card><b>防沉迷（每日游戏上限）</b><br>"
        "<button onclick=\"cfg({game_daily_limit:3})\">3局</button>"
        "<button onclick=\"cfg({game_daily_limit:5})\">5局</button>"
        "<button onclick=\"cfg({game_daily_limit:10})\">10局</button>"
        "<button onclick=\"cfg({game_daily_limit:0})\">不限</button>"
        "<button class=ok onclick=\"cfg({reset_plays:1})\">重置今日局数</button></div>"
        "<div class=card><b>宠物与电源</b><br>"
        "<button class=warn onclick=\"if(confirm('确定重置宠物回 Lv.1?'))fetch('/api/pet_reset',{method:'POST'}).then(load)\">重置宠物等级</button>"
        "<button onclick=\"fetch('/api/control',{method:'POST',body:JSON.stringify({action:'sleep'})})\">立即休眠</button>"
        "<button onclick=\"fetch('/api/control',{method:'POST',body:JSON.stringify({action:'wake'})})\">唤醒屏幕</button></div>"
        "<script>async function load(){let r=await fetch('/api/status');let d=await r.json();"
        "info.innerHTML=`<b>宠物</b>：${d.pet_name} Lv.${d.pet_level}（${d.pet_title}） · 星星币：${d.pet_stars}<br>"
        "<b>今日学习</b>：识字 ${d.study_today.hanzi} · 数学 ${d.study_today.math} · 古诗 ${d.study_today.poem} · 英语 ${d.study_today.english}<br>"
        "<b>累计学习</b>：识字 ${d.study_total.hanzi} · 数学 ${d.study_total.math} · 古诗 ${d.study_total.poem} · 英语 ${d.study_total.english}<br>"
        "<b>游戏防沉迷</b>：今日已玩 ${d.game_today_plays} 局，上限 ${d.game_daily_limit||'不限'}`}"
        "async function cfg(o){await fetch('/api/kid_cfg',{method:'POST',body:JSON.stringify(o)});load()}load()</script>";
    send_resp(cfd, 200, "text/html; charset=utf-8", fb, strlen(fb));
}
static int handle_client(int cfd, AppState *st) {
    struct timeval tv = {2, 0};
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char hdr[4096];
    int hlen = 0;
    char *body_start = NULL;
    while (hlen < (int)sizeof(hdr) - 1) {
        ssize_t n = recv(cfd, hdr + hlen, (size_t)(sizeof(hdr) - 1 - hlen), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        hlen += (int)n;
        hdr[hlen] = '\0';
        body_start = strstr(hdr, "\r\n\r\n");
        if (body_start) { body_start += 4; break; }
    }
    if (!body_start) return 0;

    char method[12] = "", target[1024] = "";
    if (sscanf(hdr, "%11s %1023s", method, target) != 2) return 0;
    if (strcmp(method, "OPTIONS") == 0) { send_resp(cfd, 204, "text/plain", "", 0); return 0; }

    char *qs = strchr(target, '?');
    if (qs) *qs++ = '\0';

    size_t content_len = 0;
    const char *cl_p = hdr;
    while (*cl_p && cl_p < body_start) {
        if ((cl_p == hdr || cl_p[-1] == '\n') && strncasecmp(cl_p, "Content-Length:", 15) == 0) {
            content_len = (size_t)strtoul(cl_p + 15, NULL, 10);
            break;
        }
        cl_p++;
    }
    size_t init_len = (size_t)(hlen - (int)(body_start - hdr));

    if (strcmp(method, "POST") == 0 && strcmp(target, "/api/upload") == 0) {
        handle_upload(cfd, qs ? qs : "", body_start, init_len, content_len, st);
        return 0;
    }

    char *body = NULL;
    size_t blen = init_len;
    if (content_len > 0 && content_len <= MAX_CONF_BYTES) {
        body = (char *)malloc(content_len + 1);
        if (!body) { send_json(cfd, 500, "{\"ok\":false}"); return 0; }
        size_t copy = (init_len > content_len) ? content_len : init_len;
        if (copy > 0) memcpy(body, body_start, copy);
        blen = copy;
        while (blen < content_len) {
            ssize_t n = recv(cfd, body + blen, content_len - blen, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            blen += (size_t)n;
        }
        body[blen] = '\0';
    } else {
        body = (char *)malloc(init_len + 1);
        if (!body) return 0;
        if (init_len > 0) memcpy(body, body_start, init_len);
        body[init_len] = '\0';
    }

    int deferred = 0;
    if (strcmp(method, "GET") == 0) {
        if (strcmp(target, "/") == 0 || strcmp(target, "/index.html") == 0 ||
            strcmp(target, "/manifest.json") == 0) serve_webapp(cfd, target);
        else if (strcmp(target, "/api/status") == 0) handle_status(cfd, st);
        else if (strcmp(target, "/api/config") == 0) handle_config_get(cfd, qs ? qs : "");
        else if (strcmp(target, "/api/files") == 0) handle_files_list(cfd, qs ? qs : "");
        else send_json(cfd, 404, "{\"ok\":false,\"error\":\"not found\"}");
    } else if (strcmp(method, "POST") == 0) {
        if (strcmp(target, "/notify") == 0 || strcmp(target, "/api/notify") == 0) handle_notify(cfd, body, st);
        else if (strcmp(target, "/api/control") == 0) deferred = handle_control(cfd, body, st);
        else if (strcmp(target, "/api/action") == 0) deferred = handle_action(cfd, body, st);
        else if (strcmp(target, "/api/config") == 0) handle_config_post(cfd, qs ? qs : "", body, blen, st);
        else if (strcmp(target, "/api/kid_cfg") == 0) handle_kid_cfg(cfd, body, st);
        else if (strcmp(target, "/api/pet_reset") == 0) handle_pet_reset(cfd, st);
        else if (strcmp(target, "/api/files/delete") == 0) handle_file_delete(cfd, body, st);
        else send_json(cfd, 404, "{\"ok\":false,\"error\":\"not found\"}");
    } else {
        send_json(cfd, 405, "{\"ok\":false}");
    }
    free(body);
    return deferred;
}

void web_ctrl_init(void) {
#ifdef ZB_PREVIEW
    return;
#endif
    if (g_srv_fd >= 0) return;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(WEB_CTRL_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 && listen(fd, 8) == 0) {
        g_srv_fd = fd;
        fprintf(stderr, "WebCtrl: listening on :%d\n", WEB_CTRL_PORT);
    } else {
        close(fd);
    }
}

void web_ctrl_shutdown(void) {
    if (g_srv_fd >= 0) { close(g_srv_fd); g_srv_fd = -1; }
}

void web_ctrl_tick(AppState *st) {
    if (g_srv_fd < 0) return;
    for (int i = 0; i < 4; i++) {
        int cfd = accept(g_srv_fd, NULL, NULL);
        if (cfd < 0) break;
        int deferred = handle_client(cfd, st);
        close(cfd);
        if (deferred == 1) { app_enter_sleep(st); break; }
        else if (deferred == 2) { app_system_reboot(st); break; }
        else if (deferred == 3) { app_system_poweroff(st); break; }
        else if (deferred == 4) { app_enter_standby(st); break; }
    }
}
