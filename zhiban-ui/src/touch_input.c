#include "touch_input.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define PHYS_W 480
#define PHYS_H 800
#define SWIPE_THRESHOLD 72
#define EV2_KEY_DEBOUNCE_MS 180

static uint64_t g_ev2_last_down_ms[256] = {0};

static uint64_t touch_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static int is_ev2_allowed_key(int code) {
    return code == 102 /* KEY_HOME */ ||
           code == 30  /* KEY_A (返回) */ ||
           code == 158 /* KEY_BACK */ ||
           code == 1   /* KEY_ESC */ ||
           code == 114 /* KEY_VOLUMEDOWN */ ||
           code == 115 /* KEY_VOLUMEUP */ ||
           code == 167 /* KEY_RECORD */;
}

static int g_fd = -1;
static int g_key_fd = -1;  /* 真机侧键（atc260x_onoff kbd），与触摸的虚拟键盘分开读 */
static int g_want_grab = 0;
static int g_grabbed = 0;
static char g_dev_path[64] = "/dev/input/event2";
static int g_min_x = 0, g_max_x = 479;
static int g_min_y = 0, g_max_y = 799;
static int g_rot = 1;

static int g_cur_raw_x = 0;
static int g_cur_raw_y = 0;
static int g_has_mt_xy = 0;
static int g_mt_active = 0;
static int g_btn_touch = -1;

static int g_is_down = 0;
static int g_start_x = 0, g_start_y = 0;
static int g_last_x = 0, g_last_y = 0;
static int g_moved_since_sync = 0;
static int g_pending_down = 0;
static int g_pending_up = 0;

static int probe_goodix(char *out, int out_len) {
    FILE *f = fopen("/proc/bus/input/devices", "r");
    if (!f) return -1;
    char line[512];
    int hit = 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = strstr(line, "N: Name=\"");
        if (p) {
            p += 9;
            char *e = strchr(p, '"');
            if (e) {
                size_t n = (size_t)(e - p);
                hit = (n >= 9 && strncmp(p, "goodix-ts", 9) == 0);
            }
            continue;
        }
        if (hit && (p = strstr(line, "H: Handlers="))) {
            p += 12;
            char *tok = strtok(p, " \t\r\n");
            while (tok) {
                if (strncmp(tok, "event", 5) == 0) {
                    snprintf(out, (size_t)out_len, "/dev/input/%s", tok);
                    fclose(f);
                    return 0;
                }
                tok = strtok(NULL, " \t\r\n");
            }
        }
        if (line[0] == '\n' || line[0] == '\r') hit = 0;
    }
    fclose(f);
    return -1;
}

static void map_raw_to_logical(int rx, int ry, int *lx, int *ly) {
    int dx = (g_max_x > g_min_x) ? (g_max_x - g_min_x) : 800;
    int dy = (g_max_y > g_min_y) ? (g_max_y - g_min_y) : 480;

    /*
     * Probe native orientation of touch controller:
     * On Zhiban 1X (ctp_gt5688), goodix-ts reports X=[0..800], Y=[0..480] (landscape),
     * whereas fb0 physical memory is 480x800 (portrait).
     * Map raw coordinates into fb0 physical (px in 0..479, py in 0..799) first,
     * then apply the inverse of fb_gfx rotation so all 4 rotations stay aligned.
     */
    int px, py;
    if (dx > dy) {
        /* Touch controller is native landscape (800x480), aligned with rot=1 */
        int tx = ((rx - g_min_x) * (PHYS_H - 1)) / dx; /* 0..799 */
        int ty = ((ry - g_min_y) * (PHYS_W - 1)) / dy; /* 0..479 */
        if (tx < 0) tx = 0; if (tx >= PHYS_H) tx = PHYS_H - 1;
        if (ty < 0) ty = 0; if (ty >= PHYS_W) ty = PHYS_W - 1;
        px = (PHYS_W - 1) - ty;
        py = tx;
    } else {
        /* Touch controller is native portrait (480x800) */
        px = ((rx - g_min_x) * (PHYS_W - 1)) / dx;
        py = ((ry - g_min_y) * (PHYS_H - 1)) / dy;
        if (px < 0) px = 0; if (px >= PHYS_W) px = PHYS_W - 1;
        if (py < 0) py = 0; if (py >= PHYS_H) py = PHYS_H - 1;
    }

    switch (g_rot & 3) {
        case 0:
            *lx = px;
            *ly = py;
            break;
        case 1:
            *lx = py;
            *ly = (PHYS_W - 1) - px;
            break;
        case 2:
            *lx = (PHYS_W - 1) - px;
            *ly = (PHYS_H - 1) - py;
            break;
        case 3:
        default:
            *lx = (PHYS_H - 1) - py;
            *ly = px;
            break;
    }
}

int touch_init(void) {
    if (probe_goodix(g_dev_path, sizeof(g_dev_path)) != 0) {
        snprintf(g_dev_path, sizeof(g_dev_path), "/dev/input/event2");
    }
    g_fd = open(g_dev_path, O_RDONLY | O_NONBLOCK);
    if (g_fd < 0) {
        perror("open touch");
        return -1;
    }
    /* goodix 虚拟键盘会持续上报音量/录制等杂散按键，真实的返回/主页键在 atc260x_onoff 上，
       所以侧键单独读 event0，触摸设备上的非 BTN_TOUCH 按键一律忽略。 */
    g_key_fd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);

    struct input_absinfo abs_x, abs_y;
    memset(&abs_x, 0, sizeof(abs_x));
    memset(&abs_y, 0, sizeof(abs_y));

    if (ioctl(g_fd, EVIOCGABS(ABS_MT_POSITION_X), &abs_x) == 0 && abs_x.maximum > abs_x.minimum) {
        g_min_x = abs_x.minimum;
        g_max_x = abs_x.maximum;
    } else if (ioctl(g_fd, EVIOCGABS(ABS_X), &abs_x) == 0 && abs_x.maximum > abs_x.minimum) {
        g_min_x = abs_x.minimum;
        g_max_x = abs_x.maximum;
    } else {
        g_min_x = 0;
        g_max_x = PHYS_W - 1;
    }

    if (ioctl(g_fd, EVIOCGABS(ABS_MT_POSITION_Y), &abs_y) == 0 && abs_y.maximum > abs_y.minimum) {
        g_min_y = abs_y.minimum;
        g_max_y = abs_y.maximum;
    } else if (ioctl(g_fd, EVIOCGABS(ABS_Y), &abs_y) == 0 && abs_y.maximum > abs_y.minimum) {
        g_min_y = abs_y.minimum;
        g_max_y = abs_y.maximum;
    } else {
        g_min_y = 0;
        g_max_y = PHYS_H - 1;
    }
    if (g_want_grab) touch_set_grab(1);
    return 0;
}

int touch_set_grab(int enable) {
    g_want_grab = enable ? 1 : 0;
    if (g_fd < 0) {
        g_grabbed = 0;
        return -1;
    }
    int rc = ioctl(g_fd, EVIOCGRAB, (unsigned long)(enable ? 1 : 0));
    if (rc == 0) g_grabbed = enable ? 1 : 0;
    return rc;
}

void touch_shutdown(void) {
    if (g_fd >= 0) {
        if (g_grabbed) {
            ioctl(g_fd, EVIOCGRAB, 0);
            g_grabbed = 0;
        }
        close(g_fd);
        g_fd = -1;
    }
    if (g_key_fd >= 0) {
        close(g_key_fd);
        g_key_fd = -1;
    }
}

void touch_set_rotation(int rot) {
    g_rot = rot & 3;
}

void touch_get_state(int *is_down, int *x, int *y) {
    if (is_down) *is_down = g_is_down;
    if (x) *x = g_last_x;
    if (y) *y = g_last_y;
}

void touch_get_info(char *dev_path, int dev_path_len,
                    int *min_x, int *max_x, int *min_y, int *max_y) {
    if (dev_path && dev_path_len > 0) snprintf(dev_path, (size_t)dev_path_len, "%s", g_dev_path);
    if (min_x) *min_x = g_min_x;
    if (max_x) *max_x = g_max_x;
    if (min_y) *min_y = g_min_y;
    if (max_y) *max_y = g_max_y;
}

static int g_retry_ticks = 0;

int touch_poll(TouchEvent *out_events, int max_events) {
    if (g_fd < 0) {
        if (++g_retry_ticks >= 80) {
            g_retry_ticks = 0;
            touch_init();
        }
        return 0;
    }
    if (!out_events || max_events <= 0) return 0;

    int count = 0;
    struct input_event ev;
    if (g_key_fd >= 0) {
        while (count < max_events) {
            ssize_t kn = read(g_key_fd, &ev, sizeof(ev));
            if (kn != (ssize_t)sizeof(ev)) break;
            if (ev.type != EV_KEY) continue;
            if (ev.value == 1 && count < max_events) {
                out_events[count++] = (TouchEvent){TOUCH_KEY_DOWN, 0, 0, 0, 0, ev.code};
            } else if (ev.value == 0 && count < max_events) {
                out_events[count++] = (TouchEvent){TOUCH_KEY_UP, 0, 0, 0, 0, ev.code};
            }
        }
    }
    while (count < max_events) {
        ssize_t n = read(g_fd, &ev, sizeof(ev));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }
        if (n != (ssize_t)sizeof(ev)) break;

        if (ev.type == EV_ABS) {
            if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) {
                g_cur_raw_x = ev.value;
                g_has_mt_xy = 1;
                g_moved_since_sync = 1;
            } else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) {
                g_cur_raw_y = ev.value;
                g_has_mt_xy = 1;
                g_moved_since_sync = 1;
            } else if (ev.code == ABS_MT_TRACKING_ID) {
                if (ev.value >= 0) {
                    if (!g_mt_active) {
                        g_mt_active = 1;
                        g_pending_down = 1;
                    }
                } else {
                    if (g_mt_active) {
                        g_mt_active = 0;
                        g_pending_up = 1;
                    }
                }
            }
        } else if (ev.type == EV_KEY) {
            if (ev.code == BTN_TOUCH) {
                g_btn_touch = ev.value;
                if (ev.value == 1 && !g_is_down) {
                    g_pending_down = 1;
                } else if (ev.value == 0 && g_is_down) {
                    g_pending_up = 1;
                }
            } else if (is_ev2_allowed_key(ev.code)) {
                /* goodix-ts 上的功能按键 (102/30/158/1/114/115/167)，屏蔽 value==2 重复事件并对按下做 180ms 防抖 */
                if (ev.value == 1 && count < max_events) {
                    uint64_t now = touch_monotonic_ms();
                    int idx = ev.code & 0xFF;
                    if (g_ev2_last_down_ms[idx] == 0 || (now - g_ev2_last_down_ms[idx]) >= EV2_KEY_DEBOUNCE_MS) {
                        g_ev2_last_down_ms[idx] = now;
                        out_events[count++] = (TouchEvent){TOUCH_KEY_DOWN, 0, 0, 0, 0, ev.code};
                    }
                } else if (ev.value == 0 && count < max_events) {
                    out_events[count++] = (TouchEvent){TOUCH_KEY_UP, 0, 0, 0, 0, ev.code};
                }
            }
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            int lx = g_last_x, ly = g_last_y;
            if (g_has_mt_xy) {
                map_raw_to_logical(g_cur_raw_x, g_cur_raw_y, &lx, &ly);
            }

            /* Some Type-A drivers omit BTN_TOUCH and tracking id, or send no ABS on release */
            if (g_pending_down && !g_is_down) {
                g_is_down = 1;
                g_start_x = lx;
                g_start_y = ly;
                g_last_x = lx;
                g_last_y = ly;
                if (count < max_events) {
                    out_events[count++] = (TouchEvent){TOUCH_DOWN, lx, ly, g_start_x, g_start_y, 0};
                }
            } else if (g_is_down && !g_pending_up && g_moved_since_sync) {
                g_last_x = lx;
                g_last_y = ly;
                if (count < max_events) {
                    out_events[count++] = (TouchEvent){TOUCH_MOVE, lx, ly, g_start_x, g_start_y, 0};
                }
            }

            if (g_pending_up && g_is_down) {
                g_is_down = 0;
                g_last_x = lx;
                g_last_y = ly;
                if (count < max_events) {
                    out_events[count++] = (TouchEvent){TOUCH_UP, lx, ly, g_start_x, g_start_y, 0};
                }
                int dx = lx - g_start_x;
                int dy = ly - g_start_y;
                int adx = abs(dx), ady = abs(dy);
                TouchEventType gest = TOUCH_TAP;
                if (adx >= SWIPE_THRESHOLD || ady >= SWIPE_THRESHOLD) {
                    if (adx >= ady) {
                        gest = (dx > 0) ? TOUCH_SWIPE_RIGHT : TOUCH_SWIPE_LEFT;
                    } else {
                        gest = (dy > 0) ? TOUCH_SWIPE_DOWN : TOUCH_SWIPE_UP;
                    }
                }
                int emit_x = (gest == TOUCH_TAP) ? ((g_start_x + lx) / 2) : lx;
                int emit_y = (gest == TOUCH_TAP) ? ((g_start_y + ly) / 2) : ly;
                if (count < max_events) {
                    out_events[count++] = (TouchEvent){gest, emit_x, emit_y, g_start_x, g_start_y, 0};
                }
            }

            g_pending_down = 0;
            g_pending_up = 0;
            g_moved_since_sync = 0;
        }
    }
    return count;
}
