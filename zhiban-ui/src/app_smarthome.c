#include "apps.h"
#include "net_http.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char name[48];
    int is_on;
    char entity[64];
} HomeDevice;

static HomeDevice g_devs[6] = {
    {"客厅主灯", 1, "light.living_room"},
    {"书房台灯", 0, "light.study_lamp"},
    {"客厅空调", 1, "climate.living_room"},
    {"智能窗帘", 1, "cover.curtain"},
    {"影院模式", 0, "scene.cinema"},
    {"睡眠模式", 0, "scene.sleep"}
};

static int g_ac_temp = 24;
static char g_ha_url[160] = "";
static char g_ha_token[256] = "";
static char g_toast[96] = "本地模拟模式 (可在 /mnt/udisk/smarthome.conf 接入 Home Assistant)";
static pthread_mutex_t g_hlock = PTHREAD_MUTEX_INITIALIZER;
static volatile int *g_redraw_ptr = NULL;

static void set_toast(const char *msg) {
    pthread_mutex_lock(&g_hlock);
    snprintf(g_toast, sizeof(g_toast), "%s", msg ? msg : "");
    pthread_mutex_unlock(&g_hlock);
}

static Rect ac_minus_rect(Rect t) {
    return (Rect){t.x + 16, t.y + t.h - 56, 76, 46};
}

static Rect ac_plus_rect(Rect t) {
    return (Rect){t.x + t.w - 92, t.y + t.h - 56, 76, 46};
}

static void load_conf(void) {
    FILE *f = fopen("/mnt/udisk/smarthome.conf", "r");
    if (!f) return;
    char line[320];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        if (strncmp(line, "HA_URL=", 7) == 0) {
            snprintf(g_ha_url, sizeof(g_ha_url), "%s", line + 7);
        } else if (strncmp(line, "HA_TOKEN=", 9) == 0) {
            snprintf(g_ha_token, sizeof(g_ha_token), "%s", line + 9);
        } else if (strncmp(line, "DEV", 3) == 0 && line[3] >= '0' && line[3] <= '5' && line[4] == '=') {
            int idx = line[3] - '0';
            char *sep = strchr(line + 5, '|');
            if (sep) {
                *sep = '\0';
                snprintf(g_devs[idx].name, sizeof(g_devs[idx].name), "%s", line + 5);
                snprintf(g_devs[idx].entity, sizeof(g_devs[idx].entity), "%s", sep + 1);
            }
        }
    }
    fclose(f);
    if (g_ha_url[0]) {
        char buf[96];
        snprintf(buf, sizeof(buf), "已配置 HA: %s", g_ha_url);
        set_toast(buf);
    }
}

void smarthome_reload(void) {
    load_conf();
}

typedef struct {
    char url[256];
    char token[256];
    char body[160];
    char label[48];
} HaCall;

static void *ha_post_thread(void *arg) {
    HaCall *c = (HaCall *)arg;
    char resp[512];
    int code = http_post(c->url, c->token, c->body, resp, sizeof(resp));
    pthread_mutex_lock(&g_hlock);
    if (code >= 200 && code < 300) {
        snprintf(g_toast, sizeof(g_toast), "HA 已执行: %s (HTTP %d)", c->label, code);
    } else {
        snprintf(g_toast, sizeof(g_toast), "HA 请求状态: %d (%s)", code, c->label);
    }
    pthread_mutex_unlock(&g_hlock);
    if (g_redraw_ptr) *g_redraw_ptr = 1;
    free(c);
    return NULL;
}

static void launch_ha_call(const char *domain, const char *svc, const char *body, const char *label) {
    if (!g_ha_url[0]) return;
    HaCall *c = (HaCall *)malloc(sizeof(HaCall));
    if (!c) return;
    snprintf(c->url, sizeof(c->url), "%s/api/services/%s/%s", g_ha_url, domain, svc);
    snprintf(c->token, sizeof(c->token), "%s", g_ha_token);
    snprintf(c->body, sizeof(c->body), "%s", body);
    snprintf(c->label, sizeof(c->label), "%s", label);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, ha_post_thread, c) != 0) free(c);
    pthread_attr_destroy(&attr);
}

static void trigger_device(int idx) {
    g_devs[idx].is_on = !g_devs[idx].is_on;
    char tb[96];
    snprintf(tb, sizeof(tb), "%s -> %s",
             g_devs[idx].name, g_devs[idx].is_on ? "已开启" : "已关闭");
    set_toast(tb);
    if (!g_ha_url[0]) return;

    const char *domain = "switch";
    const char *svc = g_devs[idx].is_on ? "turn_on" : "turn_off";
    if (strncmp(g_devs[idx].entity, "light.", 6) == 0) {
        domain = "light";
    } else if (strncmp(g_devs[idx].entity, "climate.", 8) == 0) {
        domain = "climate";
    } else if (strncmp(g_devs[idx].entity, "cover.", 6) == 0) {
        domain = "cover";
        svc = g_devs[idx].is_on ? "open_cover" : "close_cover";
    } else if (strncmp(g_devs[idx].entity, "scene.", 6) == 0) {
        domain = "scene";
        if (!g_devs[idx].is_on) return; /* HA scene 无 turn_off 服务 */
        svc = "turn_on";
    }
    char body[160];
    snprintf(body, sizeof(body), "{\"entity_id\":\"%s\"}", g_devs[idx].entity);
    launch_ha_call(domain, svc, body, g_devs[idx].name);
}

void smarthome_init(void) { load_conf(); }
void smarthome_shutdown(void) {}

void smarthome_handle_event(AppState *st, const TouchEvent *ev) {
    g_redraw_ptr = &st->need_redraw;
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    int w = gfx_width(), h = gfx_height();
    int top_y = TOPBAR_H + 14;
    int cw = (w - 48 - 28) / 3;
    int ch = (h - top_y - 68) / 2;

    /* Check AC temp buttons inside tile 2 (与绘制共用 Rect 辅助函数，零错位) */
    Rect ac = {24 + 2 * (cw + 14), top_y, cw, ch};
    Rect b_minus = ac_minus_rect(ac);
    Rect b_plus  = ac_plus_rect(ac);
    if (rect_contains(b_minus, ev->x, ev->y) || rect_contains(b_plus, ev->x, ev->y)) {
        if (rect_contains(b_minus, ev->x, ev->y)) {
            if (g_ac_temp > 16) g_ac_temp--;
        } else {
            if (g_ac_temp < 30) g_ac_temp++;
        }
        char tb[96];
        snprintf(tb, sizeof(tb), "客厅空调设定温度: %d°C", g_ac_temp);
        set_toast(tb);
        if (g_ha_url[0]) {
            char body[160];
            snprintf(body, sizeof(body), "{\"entity_id\":\"%s\",\"temperature\":%d}",
                     g_devs[2].entity, g_ac_temp);
            launch_ha_call("climate", "set_temperature", body, "空调调温");
        }
        st->need_redraw = 1;
        return;
    }

    for (int i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        Rect tile = {24 + col * (cw + 14), top_y + row * (ch + 14), cw, ch};
        if (rect_contains(tile, ev->x, ev->y)) {
            trigger_device(i);
            st->need_redraw = 1;
            return;
        }
    }
}

void smarthome_render(AppState *st) {
    g_redraw_ptr = &st->need_redraw;
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "智能家居", 1);

    int w = gfx_width(), h = gfx_height();
    int top_y = TOPBAR_H + 14;
    int cw = (w - 48 - 28) / 3;
    int ch = (h - top_y - 68) / 2;

    const uint16_t on_cols[6] = {UI->accent, UI->accent, UI->ink_soft, UI->ink_soft, UI->ink_soft, UI->ok};

    for (int i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        Rect t = {24 + col * (cw + 14), top_y + row * (ch + 14), cw, ch};
        int on = g_devs[i].is_on;
        ui_card(t, 0);
        if (on) gfx_stroke_round_rect(t.x, t.y, t.w, t.h, UI_R_CARD, 2, UI->accent);
        gfx_fill_circle(t.x + 34, t.y + 36, 13, on ? on_cols[i] : UI->hairline);
        gfx_draw_text(t.x + 58, t.y + 24, g_devs[i].name, 20, UI->ink);

        if (i == 2) {
            char tb[24];
            snprintf(tb, sizeof(tb), "%d°C", g_ac_temp);
            gfx_draw_text_bold(t.x + 24, t.y + 62, tb, 26, on ? UI->ink : UI->muted);
            Rect bm = ac_minus_rect(t);
            Rect bp = ac_plus_rect(t);
            ui_btn(bm, "－", UI_BTN_QUIET, 0, 18);
            ui_btn(bp, "＋", UI_BTN_QUIET, 0, 18);
        } else {
            gfx_draw_text(t.x + 24, t.y + t.h - 46, on ? "已开启" : "已关闭", 15,
                          on ? UI->accent : UI->muted);
        }
    }

    char msg[96];
    pthread_mutex_lock(&g_hlock);
    snprintf(msg, sizeof(msg), "%s", g_toast);
    pthread_mutex_unlock(&g_hlock);
    gfx_set_clip(24, h - 34, w - 48, 28);
    gfx_draw_text(26, h - 30, msg, 13, UI->muted);
    gfx_reset_clip();
}
