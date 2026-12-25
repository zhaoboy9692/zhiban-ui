#include "apps.h"

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define MAX_ENTRIES 256
#define ROWS_PER_PAGE 4

typedef enum {
    FT_DIR = 0,
    FT_TXT,
    FT_IMG,
    FT_AUDIO,
    FT_VIDEO,
    FT_OTHER
} FileKind;

typedef struct {
    char name[96];
    char path[320];
    FileKind kind;
    unsigned long size_bytes;
} FileEntry;

static const char *g_roots[3] = {"/mnt/udisk", "/mnt/card", "/mnt/external"};
static int g_root_idx = 0;
static char g_cur_dir[256] = "/mnt/udisk";
static FileEntry g_entries[MAX_ENTRIES];
static int g_entry_count = 0;
static int g_page = 0;
static int g_selected = -1;
static int g_confirm_del = 0;
static char g_status[128] = "单击文件选中，再点一次打开；选中后可点底部删除";
static volatile int g_mounting = 0;
static volatile int g_mount_done = 0;
static volatile int *g_redraw_ptr = NULL;

static FileKind classify_file(const char *name, int is_dir) {
    if (is_dir) return FT_DIR;
    const char *dot = strrchr(name, '.');
    if (!dot) return FT_OTHER;
    if (strcasecmp(dot, ".txt") == 0 || strcasecmp(dot, ".lrc") == 0 || strcasecmp(dot, ".conf") == 0) {
        return FT_TXT;
    }
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0 ||
        strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".bmp") == 0) {
        return FT_IMG;
    }
    if (strcasecmp(dot, ".mp3") == 0) return FT_AUDIO;
    if (strcasecmp(dot, ".mpg") == 0 || strcasecmp(dot, ".mpeg") == 0 ||
        strcasecmp(dot, ".mp4") == 0 || strcasecmp(dot, ".mov") == 0 ||
        strcasecmp(dot, ".mkv") == 0 || strcasecmp(dot, ".avi") == 0 ||
        strcasecmp(dot, ".rgb565") == 0) {
        return FT_VIDEO;
    }
    return FT_OTHER;
}

static int cmp_entries(const void *a, const void *b) {
    const FileEntry *ea = (const FileEntry *)a;
    const FileEntry *eb = (const FileEntry *)b;
    if ((ea->kind == FT_DIR) != (eb->kind == FT_DIR)) {
        return (ea->kind == FT_DIR) ? -1 : 1;
    }
    return strcasecmp(ea->name, eb->name);
}

static void scan_dir(void) {
    g_entry_count = 0;
    g_selected = -1;
    g_confirm_del = 0;
    DIR *d = opendir(g_cur_dir);
    if (!d) {
        snprintf(g_status, sizeof(g_status), "无法打开 %s（未插卡或未挂载）", g_cur_dir);
        return;
    }
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && g_entry_count < MAX_ENTRIES) {
        if (ent->d_name[0] == '.') continue;
        char full[320];
        snprintf(full, sizeof(full), "%s/%s", g_cur_dir, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        int is_dir = S_ISDIR(st.st_mode);
        FileEntry *e = &g_entries[g_entry_count++];
        snprintf(e->name, sizeof(e->name), "%s", ent->d_name);
        snprintf(e->path, sizeof(e->path), "%s", full);
        e->kind = classify_file(ent->d_name, is_dir);
        e->size_bytes = is_dir ? 0UL : (unsigned long)st.st_size;
    }
    closedir(d);
    if (g_entry_count > 1) {
        qsort(g_entries, (size_t)g_entry_count, sizeof(FileEntry), cmp_entries);
    }
    int tp = (g_entry_count + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE;
    if (tp < 1) tp = 1;
    if (g_page >= tp) g_page = 0;
}

static void *mount_tf_worker(void *arg) {
    (void)arg;
    int rc = system("mkdir -p /mnt/card /mnt/external 2>/dev/null; "
                    "if ! grep -q ' /mnt/card ' /proc/mounts; then "
                    "  for dev in /dev/mmcblk0p1 /dev/mmcblk0 /dev/mmcblk1p1 /dev/sda1; do "
                    "    if [ -b \"$dev\" ]; then "
                    "      mount -t vfat -o iocharset=utf8 \"$dev\" /mnt/card 2>/dev/null || "
                    "      mount \"$dev\" /mnt/card 2>/dev/null; break; "
                    "    fi; "
                    "  done; "
                    "fi");
    (void)rc;
    g_mounting = 0;
    g_mount_done = 1;
    if (g_redraw_ptr) *g_redraw_ptr = 1;
    return NULL;
}

static void try_mount_tf(AppState *st) {
    if (st) g_redraw_ptr = &st->need_redraw;
    if (g_mounting) {
        snprintf(g_status, sizeof(g_status), "正在挂载 TF 卡，请稍候...");
        return;
    }
    g_mounting = 1;
    g_mount_done = 0;
    snprintf(g_status, sizeof(g_status), "正在挂载 TF 卡...");
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, mount_tf_worker, NULL) != 0) {
        g_mounting = 0;
        snprintf(g_status, sizeof(g_status), "挂载线程启动失败");
    }
    pthread_attr_destroy(&attr);
}

static void finish_mount_if_ready(void) {
    if (!g_mount_done) return;
    g_mount_done = 0;
    g_root_idx = 1;
    snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", g_roots[1]);
    g_page = 0;
    scan_dir();
    if (g_entry_count > 0) {
        snprintf(g_status, sizeof(g_status), "TF 卡读取成功，共 %d 项", g_entry_count);
    } else {
        snprintf(g_status, sizeof(g_status), "未检测到 TF 卡 (/dev/mmcblk0*) 或目录为空");
    }
}

void files_init(void) {
    snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", g_roots[0]);
    scan_dir();
}

void files_open_tf(AppState *st) {
    g_root_idx = 1;
    snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", g_roots[1]);
    g_page = 0;
    g_selected = -1;
    g_confirm_del = 0;
    scan_dir();
    if (g_entry_count > 0) {
        snprintf(g_status, sizeof(g_status), "TF 卡已就绪，共 %d 项（单击选中，再点打开）", g_entry_count);
    } else {
        try_mount_tf(st);
    }
}

void files_shutdown(void) {}

static int total_pages(void) {
    int p = (g_entry_count + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE;
    return p > 0 ? p : 1;
}

static void open_entry(AppState *st, const FileEntry *e) {
    if (e->kind == FT_DIR) {
        snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", e->path);
        g_page = 0;
        scan_dir();
        snprintf(g_status, sizeof(g_status), "已进入 %s", g_cur_dir);
    } else if (e->kind == FT_TXT) {
        ebook_open_file(e->path);
        st->screen = SCREEN_EBOOK;
    } else if (e->kind == FT_IMG) {
        photos_open_file(e->path);
        st->screen = SCREEN_PHOTOS;
    } else if (e->kind == FT_AUDIO) {
        zen_play_file(e->path);
        st->screen = SCREEN_AUDIO_ZEN;
    } else if (e->kind == FT_VIDEO) {
        video_open_file(e->path);
        st->screen = SCREEN_VIDEO;
    } else {
        snprintf(g_status, sizeof(g_status), "仅支持直接打开 txt / 图片 / mp3 / rgb565");
    }
    st->need_redraw = 1;
}

void files_handle_event(AppState *st, const TouchEvent *ev) {
    g_redraw_ptr = &st->need_redraw;
    finish_mount_if_ready();
    if (ev->type == TOUCH_SWIPE_UP) {
        if (g_page + 1 < total_pages()) { g_page++; st->need_redraw = 1; }
        return;
    }
    if (ev->type == TOUCH_SWIPE_DOWN) {
        if (g_page > 0) { g_page--; st->need_redraw = 1; }
        return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 8;
    Rect tabs[3] = {
        {20, y, 150, 46},
        {170, y, 150, 46},
        {320, y, 150, 46}
    };
    Rect b_mnt = {w - 20 - 190, y, 190, 46};

    for (int i = 0; i < 3; i++) {
        if (rect_contains(tabs[i], ev->x, ev->y)) {
            g_root_idx = i;
            snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", g_roots[i]);
            g_page = 0;
            scan_dir();
            if (i == 1 && g_entry_count == 0) {
                try_mount_tf(st);
            } else {
                snprintf(g_status, sizeof(g_status), "已切换到 %s（共 %d 项）", g_cur_dir, g_entry_count);
            }
            st->need_redraw = 1;
            return;
        }
    }
    if (rect_contains(b_mnt, ev->x, ev->y)) {
        try_mount_tf(st);
        st->need_redraw = 1;
        return;
    }

    int list_y = y + 96;
    for (int r = 0; r < ROWS_PER_PAGE; r++) {
        int idx = g_page * ROWS_PER_PAGE + r;
        if (idx >= g_entry_count) break;
        Rect row = {20, list_y + r * 58, w - 40, 52};
        if (rect_contains(row, ev->x, ev->y)) {
            if (g_entries[idx].kind == FT_DIR || g_selected == idx) {
                open_entry(st, &g_entries[idx]);
            } else {
                g_selected = idx;
                g_confirm_del = 0;
                snprintf(g_status, sizeof(g_status),
                         "已选中: %s（再点一次打开，或点下方删除）", g_entries[idx].name);
                st->need_redraw = 1;
            }
            return;
        }
    }

    int by = h - 62;
    int bw = (w - 40 - 36) / 4;
    Rect b_prev = {20, by, bw, 52};
    Rect b_up   = {20 + (bw + 12), by, bw, 52};
    Rect b_del  = {20 + 2 * (bw + 12), by, bw, 52};
    Rect b_next = {20 + 3 * (bw + 12), by, bw, 52};

    if (rect_contains(b_prev, ev->x, ev->y)) {
        g_page = (g_page - 1 + total_pages()) % total_pages();
        st->need_redraw = 1;
    } else if (rect_contains(b_up, ev->x, ev->y)) {
        if (strcmp(g_cur_dir, g_roots[g_root_idx]) != 0) {
            char *sl = strrchr(g_cur_dir, '/');
            if (sl && sl > g_cur_dir) *sl = '\0';
            g_page = 0;
            scan_dir();
            snprintf(g_status, sizeof(g_status), "已返回 %s", g_cur_dir);
        }
        st->need_redraw = 1;
    } else if (rect_contains(b_del, ev->x, ev->y)) {
        if (g_selected >= 0 && g_selected < g_entry_count && g_entries[g_selected].kind != FT_DIR) {
            if (!g_confirm_del) {
                g_confirm_del = 1;
                snprintf(g_status, sizeof(g_status), "再点一次「确认删除」将移除: %s", g_entries[g_selected].name);
            } else {
                if (unlink(g_entries[g_selected].path) == 0) {
                    scan_dir();
                    snprintf(g_status, sizeof(g_status), "已删除文件");
                } else {
                    g_confirm_del = 0;
                    snprintf(g_status, sizeof(g_status), "删除失败（文件只读或不存在）");
                }
            }
        } else {
            scan_dir();
            snprintf(g_status, sizeof(g_status), "已刷新 %s（共 %d 项）", g_cur_dir, g_entry_count);
        }
        st->need_redraw = 1;
    } else if (rect_contains(b_next, ev->x, ev->y)) {
        g_page = (g_page + 1) % total_pages();
        st->need_redraw = 1;
    }
}

void files_render(AppState *st) {
    g_redraw_ptr = &st->need_redraw;
    finish_mount_if_ready();
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "文件", 1);

    int w = gfx_width(), h = gfx_height();
    int y = TOPBAR_H + 8;
    const char *rnames[3] = {"内置存储", "TF 卡", "U 盘"};
    ui_segmented((Rect){20, y, 450, 46}, rnames, 3, g_root_idx, 16);

    Rect b_mnt = {w - 20 - 190, y, 190, 46};
    ui_btn(b_mnt, g_mounting ? "挂载中..." : "扫描 / 挂载 TF", UI_BTN_GHOST, 0, 16);

    /* Path & capacity bar (独立显示，不吞掉 g_status) */
    struct statvfs sv;
    char cap_s[128];
    if (statvfs(g_cur_dir, &sv) == 0 && sv.f_blocks > 0) {
        unsigned long free_mb = (unsigned long)(((unsigned long long)sv.f_bavail * sv.f_frsize) >> 20);
        unsigned long tot_mb  = (unsigned long)(((unsigned long long)sv.f_blocks * sv.f_frsize) >> 20);
        snprintf(cap_s, sizeof(cap_s), "路径: %s  |  可用 %lu/%lu MB  (%d/%d页)",
                 g_cur_dir, free_mb, tot_mb, g_page + 1, total_pages());
    } else {
        snprintf(cap_s, sizeof(cap_s), "路径: %s  (%d/%d页)", g_cur_dir, g_page + 1, total_pages());
    }
    gfx_set_clip(20, y + 50, w - 40, 20);
    gfx_draw_text(20, y + 52, cap_s, 13, UI->muted);
    gfx_reset_clip();

    gfx_set_clip(20, y + 70, w - 40, 20);
    gfx_draw_text(20, y + 72, g_status, 13, g_confirm_del ? UI->danger : UI->accent);
    gfx_reset_clip();

    ui_hairline(20, y + 92, w - 40);

    int list_y = y + 96;
    const char *klabels[6] = {"目录", "文本", "图片", "音频", "视频", "文件"};

    for (int r = 0; r < ROWS_PER_PAGE; r++) {
        int idx = g_page * ROWS_PER_PAGE + r;
        if (idx >= g_entry_count) break;
        FileEntry e = g_entries[idx];
        Rect row = {20, list_y + r * 58, w - 40, 52};
        if (idx == g_selected) {
            gfx_fill_round_rect(row.x, row.y, row.w, row.h, UI_R_CTRL, UI->surface);
            gfx_stroke_round_rect(row.x, row.y, row.w, row.h, UI_R_CTRL, 1, UI->hairline);
            gfx_fill_round_rect(row.x, row.y + 10, 3, row.h - 20, 2, UI->accent);
        } else if (r > 0) {
            ui_hairline(row.x, row.y - 3, row.w);
        }

        Rect badge = {row.x + 14, row.y + 11, 62, 30};
        gfx_fill_round_rect(badge.x, badge.y, badge.w, badge.h, 8, UI->surface_alt);
        gfx_draw_text_centered(badge, klabels[e.kind], 14, UI->ink_soft);

        int right_w = 112;
        if (e.kind != FT_DIR) {
            char sz[32];
            if (e.size_bytes >= 1024 * 1024) {
                snprintf(sz, sizeof(sz), "%.1f MB", (double)e.size_bytes / (1024.0 * 1024.0));
            } else {
                snprintf(sz, sizeof(sz), "%lu KB", (e.size_bytes + 1023) / 1024);
            }
            int sw = gfx_measure_text(sz, 14);
            right_w = sw + 28;
            gfx_draw_text(row.x + row.w - sw - 16, row.y + 18, sz, 14, UI->muted);
        } else {
            right_w = 48;
            gfx_draw_text(row.x + row.w - 34, row.y + 14, ">", 19, UI->muted);
        }

        int name_w = row.w - 92 - right_w;
        if (name_w > 20) {
            gfx_set_clip(row.x + 92, row.y, name_w, row.h);
            gfx_draw_text(row.x + 92, row.y + 14, e.name, 19, UI->ink);
            gfx_reset_clip();
        }
    }

    if (g_entry_count == 0) {
        Rect empty = {40, list_y + 36, w - 80, 140};
        gfx_draw_text_centered((Rect){empty.x, empty.y + 24, empty.w, 40},
                               g_root_idx == 1 ? "未检测到 TF 卡内容" : "目录为空", 22, UI->ink);
        gfx_draw_text_centered((Rect){empty.x, empty.y + 74, empty.w, 36},
                               "插入 FAT32 TF 卡后点击右上角「扫描 / 挂载 TF」", 14, UI->muted);
    }

    int by = h - 62;
    int bw = (w - 40 - 36) / 4;
    Rect b_prev = {20, by, bw, 52};
    Rect b_up   = {20 + (bw + 12), by, bw, 52};
    Rect b_del  = {20 + 2 * (bw + 12), by, bw, 52};
    Rect b_next = {20 + 3 * (bw + 12), by, bw, 52};

    ui_btn(b_prev, "上一页", UI_BTN_GHOST, 0, 17);
    ui_btn(b_up, "返回上级", UI_BTN_QUIET, 0, 17);
    const char *del_lbl = g_confirm_del ? "确认删除" :
                          (g_selected >= 0 && g_selected < g_entry_count && g_entries[g_selected].kind != FT_DIR
                           ? "删除文件" : "刷新列表");
    ui_btn(b_del, del_lbl, g_confirm_del ? UI_BTN_DANGER : UI_BTN_GHOST, 0, 16);
    ui_btn(b_next, "下一页", UI_BTN_GHOST, 0, 17);
}
