/*
 * mp_cli.c - Tiny uClibc bridge to Zhiban 1X native libaudio_service_api.so & libmsg_server_api.so.
 * Avoids <stdio.h> so musl/uClibc FILE* ABI differences cannot occur.
 */

#define RTLD_NOW      2
#define RTLD_GLOBAL   0x100
#define SIGINT        2
#define SIGPIPE       13
#define SIGALRM       14
#define SIGTERM       15
#define SIGCONT       18
#define SIGSTOP       19
#define SIGHUP        1
#define APP_INFO_SIZE 392

extern int read(int fd, void *buf, unsigned int count);
extern int write(int fd, const void *buf, unsigned int count);
extern int usleep(unsigned int usec);
extern void (*signal(int sig, void (*func)(int)))(int);
extern int strcmp(const char *s1, const char *s2);
extern unsigned int strlen(const char *s);
extern void _exit(int status);

extern void *dlopen(const char *filename, int flag);
extern void *dlsym(void *handle, const char *symbol);
extern char *dlerror(void);
extern int dlclose(void *handle);

typedef struct {
    int *channel_data[6];
    int  num_channels;
    int  num_samples;
    int  shift_bits;
    int  reserved[3];
} audio_track_write_params_t;

typedef void *(*at_create_fn)(const char *);
typedef int (*at_init_fn)(void *, int, int, int);
typedef int (*at_handle_fn)(void *);
typedef void (*at_delete_fn)(void *);
typedef int (*at_write_fn)(void *, audio_track_write_params_t *);

typedef void *(*ac_create_fn)(int, int);
typedef int (*ac_init_fn)(void *, int, int);
typedef int (*ac_handle_fn)(void *);
typedef void (*ac_delete_fn)(void *);
typedef int (*ac_getdata_fn)(void *, int *, int);

static void err_str(const char *s) {
    if (s) write(2, s, strlen(s));
}

typedef int (*applib_reg_fn)(const char *);
typedef int (*applib_init_fn)(int, char **);
typedef void (*applib_quit_fn)(void);
typedef void *(*applib_get_info_fn)(void);
typedef int (*applib_del_fn)(const char *);
typedef int (*applib_list_init_fn)(void);
typedef int (*applib_list_deinit_fn)(void);
typedef unsigned char *(*applib_get_app_fn)(const char *);
typedef int (*applib_set_app_fn)(const char *, const void *);

typedef int (*vol_get_fn)(void);
typedef int (*vol_set_fn)(int);
typedef int (*kill_fn)(int, int);
typedef unsigned int (*alarm_fn)(unsigned int);

static volatile int g_stop = 0;
static volatile int g_alrm_fired = 0;
static kill_fn g_alrm_kill = 0;
static int g_alrm_pid = 0;

static void on_sig(int sig) {
    (void)sig;
    g_stop = 1;
}

static void on_alrm(int sig) {
    (void)sig;
    g_alrm_fired = 1;
    if (g_alrm_kill && g_alrm_pid > 0) {
        g_alrm_kill(g_alrm_pid, SIGCONT);
    }
}

static int parse_int(const char *s) {
    int v = 0;
    if (!s) return 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return v;
}

static void out_str(const char *s) {
    if (s) write(1, s, strlen(s));
}

static void out_int(int v) {
    char buf[16];
    int i = 0;
    unsigned int uv;
    if (v < 0) {
        write(1, "-", 1);
        uv = (unsigned int)(-v);
    } else {
        uv = (unsigned int)v;
    }
    if (uv == 0) {
        write(1, "0", 1);
        return;
    }
    while (uv > 0 && i < 15) {
        buf[i++] = (char)('0' + (uv % 10));
        uv /= 10;
    }
    while (i > 0) {
        write(1, &buf[--i], 1);
    }
}

static void preload_deps(void) {
    dlopen("libapconfig.so", RTLD_NOW | RTLD_GLOBAL);
    dlopen("libconfigpart.so", RTLD_NOW | RTLD_GLOBAL);
    dlopen("libapplib.so", RTLD_NOW | RTLD_GLOBAL);
}

static int cmd_vol(int argc, char **argv) {
    preload_deps();
    void *lib = dlopen("libmsg_server_api.so", RTLD_NOW);
    if (!lib) {
        out_str("VOL_ERR:dlopen\n");
        return 1;
    }
    vol_get_fn f_get = (vol_get_fn)dlsym(lib, "sound_get_sys_volume");
    vol_set_fn f_set = (vol_set_fn)dlsym(lib, "sound_set_sys_volume");
    if (!f_get || !f_set) {
        dlclose(lib);
        out_str("VOL_ERR:dlsym\n");
        return 1;
    }
    if (argc >= 3) {
        int v = parse_int(argv[2]);
        if (v < 0) v = 0;
        if (v > 40) v = 40;
        f_set(v);
    }
    int cur = f_get();
    out_str("VOL:");
    out_int(cur);
    out_str("\n");
    dlclose(lib);
    return 0;
}

static int cmd_pcm(int argc, char **argv, int sample_rate) {
    if (sample_rate < 8000 || sample_rate > 48000) sample_rate = 24000;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGHUP, on_sig);

    preload_deps();
    void *applib = dlopen("libapplib.so", RTLD_NOW | RTLD_GLOBAL);
    applib_reg_fn      f_reg      = applib ? (applib_reg_fn)dlsym(applib, "applib_register_app") : 0;
    applib_init_fn     f_app_init = applib ? (applib_init_fn)dlsym(applib, "applib_init") : 0;
    applib_quit_fn     f_app_quit = applib ? (applib_quit_fn)dlsym(applib, "applib_quit") : 0;
    applib_get_info_fn f_get_info = applib ? (applib_get_info_fn)dlsym(applib, "app_running_list_get_this_app_info") : 0;
    applib_del_fn      f_del      = applib ? (applib_del_fn)dlsym(applib, "app_running_list_delete") : 0;

    if (!f_reg || !f_app_init || !f_app_quit || !f_del) {
        out_str("PCM_ERR:applib_sym\n");
        return 1;
    }

    (void)argc;
    (void)argv;
    char *app_argv[2] = {"mp_cli", 0};
    f_del("mp_cli");
    int r_reg = f_reg("mp_cli");
    int r_ini = f_app_init(1, app_argv);
    (void)r_reg;
    (void)r_ini;
    if (f_get_info) {
        unsigned char *info = (unsigned char *)f_get_info();
        if (info) info[0x78] = 1; /* soft_watchdog_forbid = 1 */
    }

    void *lib = dlopen("libaudio_service_api.so", RTLD_NOW);
    if (!lib) {
        f_app_quit();
        f_del("mp_cli");
        out_str("PCM_ERR:dlopen\n");
        return 1;
    }

    at_create_fn f_create = (at_create_fn)dlsym(lib, "audio_track_create");
    at_init_fn   f_init   = (at_init_fn)dlsym(lib, "audio_track_init");
    at_handle_fn f_play   = (at_handle_fn)dlsym(lib, "audio_track_play");
    at_write_fn  f_write  = (at_write_fn)dlsym(lib, "audio_track_write_data");
    at_handle_fn f_flush  = (at_handle_fn)dlsym(lib, "audio_track_flush");
    at_handle_fn f_stop   = (at_handle_fn)dlsym(lib, "audio_track_stop");
    at_delete_fn f_delete = (at_delete_fn)dlsym(lib, "audio_track_delete");

    if (!f_create || !f_init || !f_play || !f_write || !f_flush || !f_stop || !f_delete) {
        out_str("PCM_ERR:dlsym\n");
        dlclose(lib);
        f_app_quit();
        f_del("mp_cli");
        return 1;
    }

    void *h = f_create("mp_cli");
    if (!h) {
        out_str("PCM_ERR:create\n");
        dlclose(lib);
        f_app_quit();
        f_del("mp_cli");
        return 1;
    }

    if (f_init(h, 1, sample_rate, 1) != 0) {
        f_delete(h);
        dlclose(lib);
        f_app_quit();
        f_del("mp_cli");
        out_str("PCM_ERR:init\n");
        return 1;
    }
    if (f_play(h) != 0) {
        f_delete(h);
        dlclose(lib);
        f_app_quit();
        f_del("mp_cli");
        out_str("PCM_ERR:play\n");
        return 1;
    }
    out_str("PCM_OK\n");

    short s16[960];
    int s32[960];
    unsigned char *raw = (unsigned char *)s16;

    while (!g_stop) {
        int want = (int)sizeof(s16);
        int got = 0;
        while (got < want && !g_stop) {
            int n = read(0, raw + got, (unsigned int)(want - got));
            if (n <= 0) break;
            got += n;
        }
        int n_samples = got / 2;
        if (n_samples > 0) {
            for (int i = 0; i < n_samples; i++) {
                s32[i] = (int)s16[i];
            }
            audio_track_write_params_t p;
            p.channel_data[0] = s32;
            p.channel_data[1] = 0;
            p.channel_data[2] = 0;
            p.channel_data[3] = 0;
            p.channel_data[4] = 0;
            p.channel_data[5] = 0;
            p.num_channels = 1;
            p.num_samples = n_samples;
            p.shift_bits = 0;
            p.reserved[0] = 0;
            p.reserved[1] = 0;
            p.reserved[2] = 0;
            f_write(h, &p);
        }
        if (got < want) break;
    }

    f_flush(h);
    f_stop(h);
    f_delete(h);
    dlclose(lib);
    f_app_quit();
    f_del("mp_cli");
    out_str("PCM_DONE\n");
    return 0;
}

static int cmd_cap(int sample_rate, int max_sec) {
    if (sample_rate < 8000 || sample_rate > 48000) sample_rate = 16000;
    if (max_sec <= 0 || max_sec > 30) max_sec = 10;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGHUP, on_sig);
    signal(SIGPIPE, on_sig);

    preload_deps();
    void *applib = dlopen("libapplib.so", RTLD_NOW | RTLD_GLOBAL);
    applib_reg_fn      f_reg      = applib ? (applib_reg_fn)dlsym(applib, "applib_register_app") : 0;
    applib_init_fn     f_app_init = applib ? (applib_init_fn)dlsym(applib, "applib_init") : 0;
    applib_quit_fn     f_app_quit = applib ? (applib_quit_fn)dlsym(applib, "applib_quit") : 0;
    applib_get_info_fn f_get_info = applib ? (applib_get_info_fn)dlsym(applib, "app_running_list_get_this_app_info") : 0;
    applib_del_fn      f_del      = applib ? (applib_del_fn)dlsym(applib, "app_running_list_delete") : 0;

    if (!f_reg || !f_app_init || !f_app_quit || !f_del) {
        err_str("CAP_ERR:applib_sym\n");
        return 1;
    }

    char *app_argv[2] = {"mp_cli_cap", 0};
    f_del("mp_cli_cap");
    f_reg("mp_cli_cap");
    f_app_init(1, app_argv);
    if (f_get_info) {
        unsigned char *info = (unsigned char *)f_get_info();
        if (info) info[0x78] = 1; /* soft_watchdog_forbid = 1 */
    }

    void *lib = dlopen("libaudio_service_api.so", RTLD_NOW);
    if (!lib) {
        f_app_quit();
        f_del("mp_cli_cap");
        err_str("CAP_ERR:dlopen\n");
        return 1;
    }

    ac_create_fn  f_create  = (ac_create_fn)dlsym(lib, "audio_capture_create");
    ac_init_fn    f_init    = (ac_init_fn)dlsym(lib, "audio_capture_init");
    ac_handle_fn  f_start   = (ac_handle_fn)dlsym(lib, "audio_capture_start");
    ac_getdata_fn f_getdata = (ac_getdata_fn)dlsym(lib, "audio_capture_get_data");
    ac_handle_fn  f_stop    = (ac_handle_fn)dlsym(lib, "audio_capture_stop");
    ac_delete_fn  f_delete  = (ac_delete_fn)dlsym(lib, "audio_capture_delete");

    if (!f_create || !f_init || !f_start || !f_getdata || !f_stop || !f_delete) {
        dlclose(lib);
        f_app_quit();
        f_del("mp_cli_cap");
        err_str("CAP_ERR:dlsym\n");
        return 1;
    }

    void *h = f_create(0, 0);
    if (!h) {
        dlclose(lib);
        f_app_quit();
        f_del("mp_cli_cap");
        err_str("CAP_ERR:create\n");
        return 1;
    }

    if (f_init(h, 1, sample_rate) != 0) {
        f_delete(h);
        dlclose(lib);
        f_app_quit();
        f_del("mp_cli_cap");
        err_str("CAP_ERR:init\n");
        return 1;
    }

    if (f_start(h) != 0) {
        f_delete(h);
        dlclose(lib);
        f_app_quit();
        f_del("mp_cli_cap");
        err_str("CAP_ERR:start\n");
        return 1;
    }

    int s32[480];
    short s16[480];
    int total_frames = 0;
    int max_frames = sample_rate * max_sec;
    while (!g_stop && total_frames < max_frames) {
        int rc = f_getdata(h, s32, 480);
        if (rc < 0) break;
        for (int i = 0; i < 480; i++) {
            s16[i] = (short)(s32[i] >> 16);
        }
        const unsigned char *p = (const unsigned char *)s16;
        int rem = 480 * 2;
        while (rem > 0 && !g_stop) {
            int wn = write(1, p, (unsigned int)rem);
            if (wn <= 0) {
                g_stop = 1;
                break;
            }
            p += wn;
            rem -= wn;
        }
        total_frames += 480;
    }

    f_stop(h);
    f_delete(h);
    dlclose(lib);
    f_app_quit();
    f_del("mp_cli_cap");
    return 0;
}

static int read_le32(const unsigned char *p) {
    unsigned int v = (unsigned int)p[0] |
                     ((unsigned int)p[1] << 8) |
                     ((unsigned int)p[2] << 16) |
                     ((unsigned int)p[3] << 24);
    return (int)v;
}

static void zero_wdt_deadline(unsigned char *copy) {
    for (int i = 0; i < 8; i++) {
        copy[0x70 + i] = 0;
    }
}

static int has_nonzero_wdt(const unsigned char *info) {
    for (int i = 0; i < 8; i++) {
        if (info[0x70 + i] != 0) return 1;
    }
    return 0;
}

static int cmd_launcher_ctl(int do_pause) {
    preload_deps();
    void *applib = dlopen("libapplib.so", RTLD_NOW | RTLD_GLOBAL);
    void *libc   = dlopen("libc.so.0", RTLD_NOW);

    applib_list_init_fn   f_list_init   = applib ? (applib_list_init_fn)dlsym(applib, "app_running_list_init") : 0;
    applib_list_deinit_fn f_list_deinit = applib ? (applib_list_deinit_fn)dlsym(applib, "app_running_list_deinit") : 0;
    applib_get_app_fn     f_get_app     = applib ? (applib_get_app_fn)dlsym(applib, "app_running_list_get_app_info") : 0;
    applib_set_app_fn     f_set_app     = applib ? (applib_set_app_fn)dlsym(applib, "app_running_list_set_app_info") : 0;
    kill_fn               f_kill        = libc ? (kill_fn)dlsym(libc, "kill") : 0;
    alarm_fn              f_alarm       = libc ? (alarm_fn)dlsym(libc, "alarm") : 0;

    if (!f_list_init || !f_list_deinit || !f_get_app || !f_set_app || !f_kill) {
        if (libc) dlclose(libc);
        if (applib) dlclose(applib);
        out_str(do_pause ? "PAUSE_ERR:sym\n" : "RESUME_ERR:sym\n");
        return 1;
    }

    f_list_init();

    unsigned char *info = f_get_app("launcher");
    if (!info) {
        f_list_deinit();
        dlclose(libc);
        dlclose(applib);
        out_str(do_pause ? "PAUSE_ERR:no_launcher\n" : "RESUME_ERR:no_launcher\n");
        return 1;
    }

    int pid = read_le32(info);
    if (pid <= 1) {
        f_list_deinit();
        dlclose(libc);
        dlclose(applib);
        out_str(do_pause ? "PAUSE_ERR:bad_pid\n" : "RESUME_ERR:bad_pid\n");
        return 1;
    }

    unsigned char copy[APP_INFO_SIZE];

    if (do_pause) {
        g_alrm_kill = f_kill;
        g_alrm_pid = pid;
        signal(SIGALRM, on_alrm);

        for (int attempt = 0; attempt < 3; attempt++) {
            g_alrm_fired = 0;
            for (int i = 0; i < APP_INFO_SIZE; i++) copy[i] = info[i];
            zero_wdt_deadline(copy);
            copy[0x184] = 1; /* msg_blocked = 1 */
            f_set_app("launcher", copy);

            f_kill(pid, SIGSTOP);
            usleep(30000);

            if (f_alarm) f_alarm(2);
            unsigned char *cur = f_get_app("launcher");
            if (f_alarm) f_alarm(0);

            if (!cur) break;
            info = cur;
            if (g_alrm_fired) {
                /* SIGALRM woke launcher out of semaphore; retry stopping cleanly */
                usleep(10000);
                continue;
            }
            if (has_nonzero_wdt(cur) || cur[0x184] != 1) {
                for (int i = 0; i < APP_INFO_SIZE; i++) copy[i] = cur[i];
                zero_wdt_deadline(copy);
                copy[0x184] = 1;
                if (f_alarm) f_alarm(2);
                f_set_app("launcher", copy);
                if (f_alarm) f_alarm(0);
            }
            break;
        }

        if (f_alarm) f_alarm(0);
        g_alrm_pid = 0;
        g_alrm_kill = 0;

        out_str("PAUSE_OK:");
        out_int(pid);
        out_str("\n");
    } else {
        for (int i = 0; i < APP_INFO_SIZE; i++) copy[i] = info[i];
        copy[0x184] = 0; /* unblock IPC messages */
        /* Keep wdt_deadline = 0 until launcher ticks and updates it naturally */
        f_set_app("launcher", copy);
        f_kill(pid, SIGCONT);

        out_str("RESUME_OK:");
        out_int(pid);
        out_str("\n");
    }

    f_list_deinit();
    dlclose(libc);
    dlclose(applib);
    return 0;
}

typedef int (*get_cfg_fn)(const char *key, char *val, int len);
typedef int (*set_cfg_fn)(const char *key, const char *val, int len);
typedef int (*sync_cfg_fn)(void);

static void *open_apconfig(void) {
    preload_deps();
    dlopen("/lib/libgcc_s.so.1", RTLD_NOW | RTLD_GLOBAL);
    dlopen("/usr/lib/libconfigpart.so", RTLD_NOW | RTLD_GLOBAL);
    void *h = dlopen("/usr/lib/libapconfig.so", RTLD_NOW | RTLD_GLOBAL);
    if (!h) h = dlopen("libapconfig.so", RTLD_NOW | RTLD_GLOBAL);
    return h;
}

static int cmd_get_cfg(int argc, char **argv) {
    if (argc < 3) {
        out_str("MP_ERR:args\n");
        return 1;
    }
    void *cfglib = open_apconfig();
    if (!cfglib) {
        out_str("MP_ERR:dlopen\n");
        return 1;
    }
    get_cfg_fn f_get = (get_cfg_fn)dlsym(cfglib, "get_config");
    if (!f_get) {
        dlclose(cfglib);
        out_str("MP_ERR:sym\n");
        return 1;
    }
    char buf[256];
    for (int i = 0; i < 256; i++) buf[i] = 0;
    int rc = f_get(argv[2], buf, 255);
    dlclose(cfglib);
    if (rc < 0) {
        out_str("MP_ERR:get_cfg\n");
        return 1;
    }
    out_str(buf);
    out_str("\n");
    return 0;
}

static int cmd_set_cfg(int argc, char **argv) {
    if (argc < 4) {
        out_str("MP_ERR:args\n");
        return 1;
    }
    void *cfglib = open_apconfig();
    if (!cfglib) {
        out_str("MP_ERR:dlopen\n");
        return 1;
    }
    set_cfg_fn f_set = (set_cfg_fn)dlsym(cfglib, "set_config");
    sync_cfg_fn f_sync = (sync_cfg_fn)dlsym(cfglib, "sync_config");
    if (!f_set) {
        dlclose(cfglib);
        out_str("MP_ERR:sym\n");
        return 1;
    }
    int vlen = (int)strlen(argv[3]) + 1;
    int rc = f_set(argv[2], argv[3], vlen);
    if (rc >= 0 && f_sync) {
        f_sync();
    }
    dlclose(cfglib);
    if (rc < 0) {
        out_str("MP_ERR:set_cfg\n");
        return 1;
    }
    out_str("SET_CFG_OK\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        out_str("Usage: mp_cli vol [0..40] | mp_cli pcm <sample_rate> | mp_cli cap [rate] [sec] | mp_cli pause_launcher | mp_cli resume_launcher | mp_cli get_cfg <key> | mp_cli set_cfg <key> <val>\n");
        return 1;
    }
    if (strcmp(argv[1], "vol") == 0) {
        return cmd_vol(argc, argv);
    }
    if (strcmp(argv[1], "pcm") == 0) {
        int sr = (argc >= 3) ? parse_int(argv[2]) : 24000;
        return cmd_pcm(argc, argv, sr);
    }
    if (strcmp(argv[1], "cap") == 0) {
        int sr = (argc >= 3) ? parse_int(argv[2]) : 16000;
        int sc = (argc >= 4) ? parse_int(argv[3]) : 10;
        return cmd_cap(sr, sc);
    }
    if (strcmp(argv[1], "pause_launcher") == 0) {
        return cmd_launcher_ctl(1);
    }
    if (strcmp(argv[1], "resume_launcher") == 0) {
        return cmd_launcher_ctl(0);
    }
    if (strcmp(argv[1], "get_cfg") == 0) {
        return cmd_get_cfg(argc, argv);
    }
    if (strcmp(argv[1], "set_cfg") == 0) {
        return cmd_set_cfg(argc, argv);
    }
    out_str("MP_ERR:args\n");
    return 1;
}
