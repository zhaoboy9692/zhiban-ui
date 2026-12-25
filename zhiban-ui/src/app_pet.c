#include "apps.h"
#include "assets.h"
#include "kid_theme.h"
#include "sound_fx.h"
#include "voice_hud.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PET_SAVE_PATH "/mnt/udisk/pet_save.conf"

typedef struct {
    int species;        /* 0=奶糖犬, 1=大熊猫 */
    int panda_scene;    /* 0=竹林啃竹, 1=丛林荡秋千, 2=泳池玩水 */
    int level;
    int exp;
    int stars;
    int hunger;
    int mood;
    int clean;
    int energy;
    int dress;          /* 0=原装蝴蝶结, 1=小皇冠, 2=酷墨镜, 3=星星发卡, 4=暖围巾 */
    int dress_unlocked; /* bitmask: bit i = 1 已解锁 */
    int sound_on;
    int feed_cnt;
    int bath_cnt;
    int play_cnt;
    int pet_cnt;
    int today_date;     /* YYYYMMDD */
    int today_exp_acts; /* 今日获经验次数 (上限 15) */
    int today_chests;   /* 今日领宝箱次数 (上限 3) */
    long last_reward_ts;
} PetData;

static PetData g_pet = {
    .species = 0, .panda_scene = 0,
    .level = 1, .exp = 14, .stars = 97,
    .hunger = 82, .mood = 88, .clean = 76, .energy = 85,
    .dress = 0, .dress_unlocked = 1, .sound_on = 1,
    .feed_cnt = 3, .bath_cnt = 2, .play_cnt = 4, .pet_cnt = 6,
    .today_date = 0, .today_exp_acts = 0, .today_chests = 0,
    .last_reward_ts = 0
};
static uint64_t g_last_pat_ms = 0;
static int g_loaded = 0;

static char g_bubble[96] = "汪汪！点我摸摸头呀~";
static uint64_t g_bubble_until = 0;
static uint64_t g_bubble_fx_until = 0;
static uint64_t g_heart_fx_until = 0;
static uint64_t g_last_decay_ms = 0;

/* 弹窗模式：0=无, 1=升级庆祝, 2=成长档案, 3=装扮衣橱, 4=选择宠物与主题(4套组合) */
static int g_modal = 0;
static int g_lvl_from = 1, g_lvl_to = 2;
static uint64_t g_reset_confirm_until = 0;

/* 桌面悬浮宠物状态 */
static int g_float_x = 748;
static int g_float_y = 176;
static int g_float_dragging = 0;
static int g_float_moved = 0;
static int g_float_suppress_tap = 0;
static uint64_t g_float_up_ms = 0;
static uint64_t g_float_last_anim_ms = 0;
static int g_float_down_x = 0, g_float_down_y = 0;
static int g_float_off_x = 0, g_float_off_y = 0;
static char g_float_bubble[64] = "";
static uint64_t g_float_bubble_until = 0;
static uint64_t g_float_heart_until = 0;

static int pet_exp_max(int lv) {
    if (lv < 1) lv = 1;
    return 30 + (lv - 1) * 10;
}

static const char *pet_title(int lv) {
    if (g_pet.species == 1) {
        if (lv <= 1) return "团子宝宝";
        if (lv == 2) return "竹林小侠";
        if (lv == 3) return "秋千达人";
        if (lv == 4) return "泳池冠军";
        if (lv == 5) return "国宝小星";
        return "超级功夫熊";
    }
    if (lv <= 1) return "奶糖宝宝";
    if (lv == 2) return "好奇小狗";
    if (lv == 3) return "乖巧小伴";
    if (lv == 4) return "活力达人";
    if (lv == 5) return "闪亮小星";
    return "超级守护星";
}

const char *pet_get_name(void) {
    return (g_pet.species == 1) ? "大熊猫" : "奶糖犬";
}

int pet_get_level(void) {
    return g_pet.level;
}

const char *pet_get_title(void) {
    return pet_title(g_pet.level);
}

static int get_today_yyyymmdd(void) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    return (tmv.tm_year + 1900) * 10000 + (tmv.tm_mon + 1) * 100 + tmv.tm_mday;
}

static void pet_roll_day(void) {
    int today = get_today_yyyymmdd();
    if (g_pet.today_date != today) {
        g_pet.today_date = today;
        g_pet.today_exp_acts = 0;
        g_pet.today_chests = 0;
    }
}

static int dress_req_level(int idx) {
    static const int req[5] = {1, 2, 3, 4, 5};
    return (idx >= 0 && idx < 5) ? req[idx] : 1;
}

static const char *dress_name(int idx) {
    static const char *names[5] = {"原装蝴蝶结", "金色小皇冠", "酷炫墨镜", "星星发卡", "暖暖围巾"};
    return (idx >= 0 && idx < 5) ? names[idx] : "原装蝴蝶结";
}

static void url_encode_utf8(const char *src, char *dst, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    for (size_t i = 0; src && src[i] != '\0' && j + 4 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            dst[j++] = (char)c;
        } else {
            dst[j++] = '%';
            dst[j++] = hex[(c >> 4) & 0x0F];
            dst[j++] = hex[c & 0x0F];
        }
    }
    dst[j] = '\0';
}

/* 真实互动中文语音播报（复用 youdao TTS + /mnt/udisk/tts_cache/ 离线缓存） */
static void pet_say(const char *zh_text, const char *key) {
    if (!g_pet.sound_on || voice_hud_is_session_busy()) return;
#ifndef ZB_PREVIEW
    char enc[256], url[384], cache[160];
    url_encode_utf8(zh_text, enc, sizeof(enc));
    snprintf(url, sizeof(url), "http://dict.youdao.com/dictvoice?audio=%s&le=zh", enc);
    snprintf(cache, sizeof(cache), "/mnt/udisk/tts_cache/pet_%s.mp3", key);
    sound_fx_play_mp3_url(url, cache);
#else
    (void)zh_text;
    (void)key;
#endif
}

static void pet_save(void) {
    FILE *f = fopen(PET_SAVE_PATH, "w");
    if (!f) return;
    fprintf(f,
            "species=%d\npanda_scene=%d\n"
            "level=%d\nexp=%d\nstars=%d\nhunger=%d\nmood=%d\nclean=%d\nenergy=%d\n"
            "dress=%d\ndress_unlocked=%d\nsound_on=%d\n"
            "feed_cnt=%d\nbath_cnt=%d\nplay_cnt=%d\npet_cnt=%d\n"
            "today_date=%d\ntoday_exp_acts=%d\ntoday_chests=%d\nlast_reward_ts=%ld\n",
            g_pet.species, g_pet.panda_scene,
            g_pet.level, g_pet.exp, g_pet.stars,
            g_pet.hunger, g_pet.mood, g_pet.clean, g_pet.energy,
            g_pet.dress, g_pet.dress_unlocked, g_pet.sound_on,
            g_pet.feed_cnt, g_pet.bath_cnt, g_pet.play_cnt, g_pet.pet_cnt,
            g_pet.today_date, g_pet.today_exp_acts, g_pet.today_chests,
            g_pet.last_reward_ts);
    fclose(f);
}

static void clamp_and_levelup(int allow_modal) {
    if (g_pet.level < 1) g_pet.level = 1;
    if (g_pet.exp < 0) g_pet.exp = 0;

    int leveled = 0;
    int old_lv = g_pet.level;
    while (g_pet.exp >= pet_exp_max(g_pet.level)) {
        g_pet.exp -= pet_exp_max(g_pet.level);
        g_pet.level++;
        g_pet.stars += 15;
        leveled = 1;
    }
    /* 自动解锁达到等级要求的装扮 */
    for (int i = 0; i < 5; i++) {
        if (g_pet.level >= dress_req_level(i)) {
            g_pet.dress_unlocked |= (1 << i);
        }
    }
    if (leveled && allow_modal) {
        g_lvl_from = old_lv;
        g_lvl_to = g_pet.level;
        g_modal = 1;
        pet_say("哇，我升级啦，长大一岁喽！", "levelup");
    }

    if (g_pet.stars < 0) g_pet.stars = 0;
    if (g_pet.hunger < 0) g_pet.hunger = 0;
    if (g_pet.hunger > 100) g_pet.hunger = 100;
    if (g_pet.mood < 0) g_pet.mood = 0;
    if (g_pet.mood > 100) g_pet.mood = 100;
    if (g_pet.clean < 0) g_pet.clean = 0;
    if (g_pet.clean > 100) g_pet.clean = 100;
    if (g_pet.energy < 0) g_pet.energy = 0;
    if (g_pet.energy > 100) g_pet.energy = 100;
    if (g_pet.dress < 0 || g_pet.dress >= 5) g_pet.dress = 0;
    g_pet.sound_on = g_pet.sound_on ? 1 : 0;
}

static void pet_load(void) {
    if (g_loaded) return;
    g_loaded = 1;
    FILE *f = fopen(PET_SAVE_PATH, "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        int v = 0;
        long lv = 0;
        if (sscanf(line, "species=%d", &v) == 1) g_pet.species = v ? 1 : 0;
        else if (sscanf(line, "panda_scene=%d", &v) == 1 && v >= 0 && v <= 2) g_pet.panda_scene = v;
        else if (sscanf(line, "level=%d", &v) == 1) g_pet.level = v;
        else if (sscanf(line, "exp=%d", &v) == 1) g_pet.exp = v;
        else if (sscanf(line, "stars=%d", &v) == 1) g_pet.stars = v;
        else if (sscanf(line, "hunger=%d", &v) == 1) g_pet.hunger = v;
        else if (sscanf(line, "mood=%d", &v) == 1) g_pet.mood = v;
        else if (sscanf(line, "clean=%d", &v) == 1) g_pet.clean = v;
        else if (sscanf(line, "energy=%d", &v) == 1) g_pet.energy = v;
        else if (sscanf(line, "dress=%d", &v) == 1) g_pet.dress = v;
        else if (sscanf(line, "dress_unlocked=%d", &v) == 1) g_pet.dress_unlocked = v;
        else if (sscanf(line, "sound_on=%d", &v) == 1) g_pet.sound_on = v;
        else if (sscanf(line, "feed_cnt=%d", &v) == 1) g_pet.feed_cnt = v;
        else if (sscanf(line, "bath_cnt=%d", &v) == 1) g_pet.bath_cnt = v;
        else if (sscanf(line, "play_cnt=%d", &v) == 1) g_pet.play_cnt = v;
        else if (sscanf(line, "pet_cnt=%d", &v) == 1) g_pet.pet_cnt = v;
        else if (sscanf(line, "today_date=%d", &v) == 1) g_pet.today_date = v;
        else if (sscanf(line, "today_exp_acts=%d", &v) == 1) g_pet.today_exp_acts = v;
        else if (sscanf(line, "today_chests=%d", &v) == 1) g_pet.today_chests = v;
        else if (sscanf(line, "last_reward_ts=%ld", &lv) == 1) g_pet.last_reward_ts = lv;
    }
    fclose(f);
    pet_roll_day();
    clamp_and_levelup(0);
}

void pet_init(void) { pet_load(); }

int pet_get_stars(void) {
    pet_load();
    return g_pet.stars;
}

void pet_add_stars(int delta) {
    pet_load();
    g_pet.stars += delta;
    if (delta > 0) g_pet.exp += 3;
    clamp_and_levelup(0);
    pet_save();
}

void pet_reset_all(void) {
    pet_load();
    int sp = g_pet.species;
    int snd = g_pet.sound_on;
    g_pet.species = sp;
    g_pet.panda_scene = 0;
    g_pet.level = 1;
    g_pet.exp = 0;
    g_pet.stars = 50;
    g_pet.hunger = 82;
    g_pet.mood = 88;
    g_pet.clean = 76;
    g_pet.energy = 85;
    g_pet.dress = 0;
    g_pet.dress_unlocked = 1;
    g_pet.sound_on = snd;
    g_pet.feed_cnt = 0;
    g_pet.bath_cnt = 0;
    g_pet.play_cnt = 0;
    g_pet.pet_cnt = 0;
    g_pet.today_exp_acts = 0;
    g_pet.today_chests = 0;
    g_pet.last_reward_ts = 0;
    g_reset_confirm_until = 0;
    pet_save();
}

#ifdef ZB_PREVIEW
void pet_preview_show_levelup(void) {
    pet_load();
    g_lvl_from = 1;
    g_lvl_to = 2;
    g_pet.level = 2;
    g_pet.exp = 8;
    g_pet.stars = 112;
    g_modal = 1;
}

void pet_preview_set(int species, int panda_scene, int modal) {
    pet_load();
    g_pet.species = species ? 1 : 0;
    g_pet.panda_scene = (panda_scene >= 0 && panda_scene <= 2) ? panda_scene : 0;
    g_pet.dress = 0;
    g_modal = modal;
    g_bubble_until = 0;
    if (g_pet.species == 1) {
        if (g_pet.panda_scene == 0) snprintf(g_bubble, sizeof(g_bubble), "咔嚓咔嚓，嫩竹子真甜呀！");
        else if (g_pet.panda_scene == 1) snprintf(g_bubble, sizeof(g_bubble), "好高呀，丛林荡秋千真好玩！");
        else snprintf(g_bubble, sizeof(g_bubble), "哗啦啦，泳池玩水好凉快呀！");
    } else {
        snprintf(g_bubble, sizeof(g_bubble), "汪汪！点我摸摸头呀~");
    }
}

void pet_preview_set_dress(int species, int panda_scene, int dress) {
    pet_preview_set(species, panda_scene, 0);
    g_pet.dress = (dress >= 0 && dress < 5) ? dress : 0;
    g_pet.dress_unlocked |= (1 << g_pet.dress);
}

void pet_preview_float_tap(AppState *st) {
    pet_load();
    g_float_x = 748;
    g_float_y = 210;
    snprintf(g_float_bubble, sizeof(g_float_bubble),
             g_pet.species ? "嘿嘿，给我一根竹子嘛~" : "汪汪！摸摸头真开心~");
    g_float_bubble_until = (st ? st->now_ms : 0) + 5000;
    g_float_heart_until  = (st ? st->now_ms : 0) + 5000;
}
#endif

static void set_bubble(AppState *st, const char *msg, uint64_t ms) {
    snprintf(g_bubble, sizeof(g_bubble), "%s", msg);
    g_bubble_until = st->now_ms + ms;
    st->need_redraw = 1;
}

void pet_tick(AppState *st) {
    if (!st) return;
    if (g_last_decay_ms == 0) g_last_decay_ms = st->now_ms;
    if (st->now_ms - g_last_decay_ms >= 90000ULL) {
        g_last_decay_ms = st->now_ms;
        if (g_pet.hunger > 15) g_pet.hunger -= 1;
        if (g_pet.clean > 15)  g_pet.clean -= 1;
        if (g_pet.energy > 15) g_pet.energy -= 1;
        if (g_pet.mood > 20)   g_pet.mood -= 1;
        pet_save();
        st->need_redraw = 1;
    }
    if ((g_bubble_fx_until > 0 && st->now_ms < g_bubble_fx_until) ||
        (g_heart_fx_until > 0 && st->now_ms < g_heart_fx_until)) {
        st->need_redraw = 1;
    } else if (g_bubble_fx_until > 0 && st->now_ms >= g_bubble_fx_until) {
        g_bubble_fx_until = 0; st->need_redraw = 1;
    } else if (g_heart_fx_until > 0 && st->now_ms >= g_heart_fx_until) {
        g_heart_fx_until = 0; st->need_redraw = 1;
    }
}

static void draw_heart(int cx, int cy, int r, uint16_t col) {
    gfx_fill_circle(cx - r / 2, cy - r / 4, r / 2 + 1, col);
    gfx_fill_circle(cx + r / 2, cy - r / 4, r / 2 + 1, col);
    for (int y = 0; y <= r + 2; y++) {
        int hw = r - (y * r) / (r + 2);
        if (hw > 0) gfx_fill_rect(cx - hw, cy + y - 1, hw * 2, 1, col);
    }
}

static void draw_panda_pink_bow(int cx, int cy) {
    /* 贴合大熊猫头顶轮廓的萌系粉红蝴蝶结发卡 */
    uint16_t pink = rgb565(255, 102, 162);
    uint16_t deep = rgb565(228, 62, 126);
    uint16_t hi   = rgb565(255, 206, 228);
    gfx_fill_circle(cx - 14, cy + 2, 10, pink);
    gfx_fill_circle(cx + 14, cy - 2, 10, pink);
    gfx_fill_circle(cx - 15, cy - 1, 3, hi);
    gfx_fill_circle(cx + 13, cy - 5, 3, hi);
    gfx_stroke_circle(cx - 14, cy + 2, 10, 1, deep);
    gfx_stroke_circle(cx + 14, cy - 2, 10, 1, deep);
    gfx_fill_circle(cx, cy, 6, deep);
    gfx_fill_circle(cx - 1, cy - 1, 2, hi);
}

typedef struct {
    int crown_x, crown_y;
    int gl_x, gl_y, gr_x, gr_y, gl_w, gl_h;
    int star_x, star_y;
    int scarf_cx, scarf_cy, scarf_w, tail_x;
} PetAnchor;

static const PetAnchor *get_pet_anchor(int is_panda, int is_girl, int panda_scene) {
    static const PetAnchor a_boy_dog    = {392, 134, 365, 214, 421, 206, 44, 28, 446, 178, 402, 290, 104, 418};
    static const PetAnchor a_girl_dog   = {400, 124, 373, 198, 437, 207, 46, 28, 352, 152, 402, 286, 108, 418};
    static const PetAnchor a_panda_eat  = {392,  92, 368, 174, 434, 166, 50, 32, 444, 118, 404, 250, 132, 426};
    static const PetAnchor a_panda_play = {382, 108, 356, 178, 420, 168, 50, 32, 428, 124, 394, 246, 132, 416};
    static const PetAnchor a_panda_bath = {378,  86, 352, 164, 418, 152, 50, 32, 428, 104, 388, 228, 124, 412};
    if (!is_panda) return is_girl ? &a_girl_dog : &a_boy_dog;
    if (panda_scene == 1) return &a_panda_play;
    if (panda_scene == 2) return &a_panda_bath;
    return &a_panda_eat;
}

static void draw_dress_accessory(int dress, int is_panda, int is_girl) {
    const PetAnchor *a = get_pet_anchor(is_panda, is_girl, g_pet.panda_scene);
    if (dress == 0) {
        if (is_panda && is_girl) {
            draw_panda_pink_bow(a->star_x, a->star_y);
        }
        return;
    } else if (dress == 1) {
        /* 金色小皇冠（底边精准落在 crown_y） */
        int cx = a->crown_x, by = a->crown_y;
        uint16_t gold = rgb565(255, 210, 62);
        uint16_t rim  = rgb565(228, 148, 18);
        gfx_fill_round_rect(cx - 32, by - 18, 64, 18, 4, gold);
        for (int i = 0; i < 18; i++) {
            int hw = i / 2 + 2;
            gfx_fill_rect(cx - 24 - hw / 2, by - 34 + i, hw, 1, gold);
            gfx_fill_rect(cx - hw / 2, by - 38 + i, hw, 1, gold);
            gfx_fill_rect(cx + 24 - hw / 2, by - 34 + i, hw, 1, gold);
        }
        gfx_fill_circle(cx - 24, by - 34, 4, rgb565(255, 100, 120));
        gfx_fill_circle(cx, by - 39, 5, rgb565(72, 210, 255));
        gfx_fill_circle(cx + 24, by - 34, 4, rgb565(255, 100, 120));
        gfx_stroke_round_rect(cx - 32, by - 18, 64, 18, 4, 1, rim);
    } else if (dress == 2) {
        /* 酷炫墨镜（左右镜片按真实眼中心独立对齐 + 鼻梁横杠） */
        int gw = a->gl_w, gh = a->gl_h;
        uint16_t blue = rgb565(42, 162, 252);
        uint16_t navy = rgb565(20, 74, 142);
        gfx_fill_round_rect(a->gl_x - gw / 2, a->gl_y - gh / 2, gw, gh, gh / 2 - 2, blue);
        gfx_fill_round_rect(a->gr_x - gw / 2, a->gr_y - gh / 2, gw, gh, gh / 2 - 2, blue);
        gfx_stroke_round_rect(a->gl_x - gw / 2, a->gl_y - gh / 2, gw, gh, gh / 2 - 2, 2, navy);
        gfx_stroke_round_rect(a->gr_x - gw / 2, a->gr_y - gh / 2, gw, gh, gh / 2 - 2, 2, navy);
        gfx_draw_line(a->gl_x + gw / 2 - 2, a->gl_y - 2, a->gr_x - gw / 2 + 2, a->gr_y - 2, 4, navy);
        /* 镜片斜高光 */
        gfx_fill_circle(a->gl_x - gw / 4, a->gl_y - gh / 5, 3, rgb565(225, 246, 255));
        gfx_fill_circle(a->gr_x - gw / 4, a->gr_y - gh / 5, 3, rgb565(225, 246, 255));
    } else if (dress == 3) {
        /* 星星发卡（精准贴耳根/发际） */
        int sx = a->star_x, sy = a->star_y;
        uint16_t star = rgb565(255, 224, 66);
        uint16_t pin  = rgb565(255, 118, 168);
        gfx_fill_round_rect(sx - 14, sy - 5, 28, 10, 5, pin);
        gfx_fill_circle(sx - 8, sy, 12, star);
        gfx_stroke_circle(sx - 8, sy, 12, 2, rgb565(255, 255, 255));
    } else {
        /* 暖暖围巾（精确套在脖颈，横条 + 可爱斜条纹 + 右侧垂尾） */
        int sx = a->scarf_cx - a->scarf_w / 2;
        int sy = a->scarf_cy - 12;
        int sw = a->scarf_w;
        int tx = a->tail_x;
        uint16_t pink   = rgb565(255, 108, 158);
        uint16_t border = rgb565(222, 68, 122);
        uint16_t stripe = rgb565(255, 224, 236);
        /* 垂尾先画，再画横条压住接口 */
        gfx_fill_round_rect(tx, sy + 18, 22, 44, 9, pink);
        gfx_stroke_round_rect(tx, sy + 18, 22, 44, 9, 1, border);
        gfx_fill_rect(tx + 2, sy + 36, 18, 5, stripe);
        gfx_fill_rect(tx + 2, sy + 46, 18, 5, stripe);
        /* 主围脖横条 */
        gfx_fill_round_rect(sx, sy, sw, 24, 12, pink);
        gfx_stroke_round_rect(sx, sy, sw, 24, 12, 1, border);
        for (int ox = 18; ox < sw - 18; ox += 22) {
            gfx_fill_rect(sx + ox, sy + 4, 5, 16, stripe);
        }
    }
}

static void draw_stat_bar(int x, int y, int w, const char *label, int val, uint16_t col, const KidTheme *kt) {
    gfx_draw_text_bold(x, y, label, 17, kt->title_ink);
    char num[16];
    snprintf(num, sizeof(num), "%d%%", val);
    int nw = gfx_measure_text(num, 15);
    gfx_draw_text(x + w - nw, y + 2, num, 15, col);

    int by = y + 28, bh = 16;
    gfx_fill_round_rect(x, by, w, bh, 8, rgb565(235, 230, 226));
    int fw = (w * val) / 100;
    if (fw < 12 && val > 0) fw = 12;
    if (fw > 0) gfx_fill_round_rect(x, by, fw, bh, 8, col);
}

static void get_pet_rects(Rect *b_back, Rect *b_voice, Rect *b_sound, Rect *b_archive,
                          Rect *b_chest, Rect *dog_area, Rect bottom[5]) {
    *b_back    = (Rect){12, 10, 96, 44};
    *b_voice   = (Rect){306, 10, 88, 44};
    *b_sound   = (Rect){590, 10, 90, 44};
    *b_archive = (Rect){690, 10, 98, 44};
    *b_chest   = (Rect){604, 76, 180, 134};
    *dog_area  = (Rect){236, 98, 328, 246};

    int pad = 16, gap = 12, bw = (800 - pad * 2 - gap * 4) / 5;
    for (int i = 0; i < 5; i++) {
        bottom[i] = (Rect){pad + i * (bw + gap), 360, bw, 106};
    }
}

void pet_handle_event(AppState *st, const TouchEvent *ev) {
    if (!ev || ev->type != TOUCH_TAP) return;
    pet_load();

    /* 弹窗事件处理 */
    if (g_modal == 1) {
        /* 升级庆祝弹窗：点「太棒啦」或任意处关闭 */
        if (rect_contains((Rect){270, 326, 260, 62}, ev->x, ev->y) || ev->y > 60) {
            g_modal = 0;
            st->need_redraw = 1;
        }
        return;
    }
    if (g_modal == 2) {
        /* 成长档案卡片（重置宠物等级统一收口至「设置 -> 家长与电源」经算术锁保护） */
        Rect b_close = {280, 366, 240, 54};
        if (rect_contains(b_close, ev->x, ev->y) ||
            !rect_contains((Rect){100, 48, 600, 388}, ev->x, ev->y)) {
            g_reset_confirm_until = 0;
            g_modal = 0;
            st->need_redraw = 1;
        }
        return;
    }
    if (g_modal == 3) {
        /* 装扮衣橱卡片 */
        for (int i = 0; i < 5; i++) {
            int row = i / 3, col = i % 3;
            int cw = 186, ch = 104, gx = 16, gy = 16;
            int x0 = (row == 0) ? 105 : 206;
            Rect cr = {x0 + col * (cw + gx), 124 + row * (ch + gy), cw, ch};
            if (rect_contains(cr, ev->x, ev->y)) {
                if (g_pet.dress_unlocked & (1 << i)) {
                    g_pet.dress = i;
                    pet_save();
                    char tip[64];
                    snprintf(tip, sizeof(tip), "换上【%s】，帅不帅？", dress_name(i));
                    set_bubble(st, tip, 2400);
                    pet_say(g_pet.species ? "新装扮真好看，嘿嘿！" : "新衣服真好看，汪汪！",
                            g_pet.species ? "panda_dress_ok" : "dress_ok");
                    g_modal = 0;
                } else if (g_pet.stars >= 20) {
                    g_pet.stars -= 20;
                    g_pet.dress_unlocked |= (1 << i);
                    g_pet.dress = i;
                    pet_save();
                    char tip[64];
                    snprintf(tip, sizeof(tip), "解锁并换上【%s】！", dress_name(i));
                    set_bubble(st, tip, 2600);
                    pet_say("太开心啦，解锁新装扮喽！", "dress_buy");
                    g_modal = 0;
                } else {
                    set_bubble(st, "需要 20 星星币提前解锁哦~", 2200);
                }
                st->need_redraw = 1;
                return;
            }
        }
        if (rect_contains((Rect){280, 376, 240, 52}, ev->x, ev->y)) {
            g_modal = 0;
            st->need_redraw = 1;
        }
        return;
    }

    /* 弹窗模式 4：选择宠物与主题（2x2 卡片，4 套组合一键秒切） */
    if (g_modal == 4) {
        for (int i = 0; i < 4; i++) {
            int r = i / 2, c = i % 2;
            Rect cr = {104 + c * 304, 116 + r * 126, 288, 110};
            if (rect_contains(cr, ev->x, ev->y)) {
                int sp = (i >= 2) ? 1 : 0;
                int kt_id = (i == 1 || i == 3) ? 1 : 0;
                g_pet.species = sp;
                g_pet.panda_scene = 0;
                g_pet.dress = 0;
                st->kid_theme = kt_id;
                ui_theme_apply_kid(kt_id);
                gfx_build_wallpaper(st->wallpaper_theme);
                pet_save();
                app_save_config(st);
                g_modal = 0;
                set_bubble(st, sp ? "嗨！我是你的大熊猫好朋友~" : "汪汪！奶糖犬来陪你啦~", 2400);
                st->need_redraw = 1;
                return;
            }
        }
        if (rect_contains((Rect){280, 384, 240, 52}, ev->x, ev->y)) {
            g_modal = 0;
            st->need_redraw = 1;
        }
        return;
    }

    Rect b_back, b_voice, b_sound, b_archive, b_chest, dog_area, bottom[5];
    get_pet_rects(&b_back, &b_voice, &b_sound, &b_archive, &b_chest, &dog_area, bottom);

    /* 点击顶栏第二个名称胶囊「奶糖犬/大熊猫 Lv.X ›」弹出 4 套宠物组合切换 */
    if (rect_contains((Rect){116, 10, 180, 44}, ev->x, ev->y)) {
        g_modal = 4;
        st->need_redraw = 1;
        return;
    }

    if (rect_contains(b_back, ev->x, ev->y)) {
        st->screen = SCREEN_HOME;
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(b_voice, ev->x, ev->y)) {
        fm_pause_if_playing();
        zen_pause_if_playing();
        voice_hud_trigger_wakeup(st->now_ms);
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(b_sound, ev->x, ev->y)) {
        g_pet.sound_on = !g_pet.sound_on;
        pet_save();
        set_bubble(st, g_pet.sound_on ? "打开声音啦，汪汪！" : "先悄悄静音陪你~", 2000);
        return;
    }
    if (rect_contains(b_archive, ev->x, ev->y)) {
        g_modal = 2;
        st->need_redraw = 1;
        return;
    }
    if (rect_contains(b_chest, ev->x, ev->y)) {
        pet_roll_day();
        if (g_pet.today_chests >= 3) {
            set_bubble(st, "今天宝箱领满啦，明日再来~", 2400);
            return;
        }
        long now = (long)time(NULL);
        if (now - g_pet.last_reward_ts >= 300 || g_pet.last_reward_ts == 0) {
            g_pet.last_reward_ts = now;
            g_pet.today_chests++;
            g_pet.stars += 20;
            g_pet.exp += 6;
            clamp_and_levelup(1);
            pet_save();
            g_heart_fx_until = st->now_ms + 1400;
            set_bubble(st, "哇！领到 +20 星星币！", 2600);
            if (g_modal == 0) pet_say("哇，领到好多星星币呀！", "chest");
        } else {
            long wait_s = 300 - (now - g_pet.last_reward_ts);
            char tip[64];
            snprintf(tip, sizeof(tip), "宝箱充能中，%ld秒后再领~", wait_s > 0 ? wait_s : 1);
            set_bubble(st, tip, 2200);
        }
        return;
    }
    if (rect_contains(dog_area, ev->x, ev->y)) {
        pet_roll_day();
        g_heart_fx_until = st->now_ms + 1400;
        if (g_last_pat_ms > 0 && st->now_ms - g_last_pat_ms < 4000ULL) {
            set_bubble(st, "嘿嘿，好痒呀~", 1800);
            return;
        }
        g_last_pat_ms = st->now_ms;
        g_pet.pet_cnt++;
        g_pet.mood += 6;
        if (g_pet.today_exp_acts < 15) {
            g_pet.today_exp_acts++;
            g_pet.exp += 3;
        }
        clamp_and_levelup(1);
        pet_save();
        if (g_pet.species == 1) {
            const char *msg = "嘿嘿，最喜欢你摸摸我的圆耳朵啦！";
            set_bubble(st, msg, 2400);
            if (g_modal == 0) pet_say(msg, "panda_pet");
        } else {
            static const char *msgs[3] = {
                "摸摸头好开心呀，汪汪！",
                "最喜欢和你在一起啦！",
                "今天也要做棒宝宝哦~"
            };
            static const char *keys[3] = {"pet0", "pet1", "pet2"};
            int k = rand() % 3;
            set_bubble(st, msgs[k], 2400);
            if (g_modal == 0) pet_say(msgs[k], keys[k]);
        }
        return;
    }

    if (rect_contains(bottom[0], ev->x, ev->y)) {
        pet_roll_day();
        if (g_pet.species == 1) g_pet.panda_scene = 0;
        if (g_pet.hunger >= 98) {
            set_bubble(st, "肚子圆鼓鼓的啦，等会儿再吃吧！", 2400);
            if (g_modal == 0) pet_say("肚子圆鼓鼓的啦，等会儿再吃吧！", "full");
            return;
        }
        g_pet.feed_cnt++;
        g_pet.hunger += 18; g_pet.mood += 6;
        if (g_pet.today_exp_acts < 15) {
            g_pet.today_exp_acts++; g_pet.exp += 6; g_pet.stars += 2;
        } else {
            set_bubble(st, "今天长大好多啦，明天继续加油！", 2400);
            clamp_and_levelup(1); pet_save(); return;
        }
        clamp_and_levelup(1); pet_save();
        g_heart_fx_until = st->now_ms + 1200;
        if (g_pet.species == 1) {
            const char *msg = "咔嚓咔嚓，嫩竹子真甜呀！";
            set_bubble(st, msg, 2400);
            if (g_modal == 0) pet_say(msg, "panda_eat");
        } else {
            static const char *msgs[2] = {"汪汪，苹果好甜呀！", "啊呜啊呜，真好吃呀！"};
            int k = rand() % 2;
            set_bubble(st, msgs[k], 2400);
            if (g_modal == 0) pet_say(msgs[k], k ? "feed1" : "feed0");
        }
    } else if (rect_contains(bottom[1], ev->x, ev->y)) {
        pet_roll_day();
        if (g_pet.species == 1) g_pet.panda_scene = 2;
        if (g_pet.clean >= 98) {
            set_bubble(st, "已经香喷喷啦，不用再洗喽！", 2400);
            if (g_modal == 0) pet_say("已经香喷喷啦，不用再洗喽！", "clean_ok");
            return;
        }
        g_bubble_fx_until = st->now_ms + 2200;
        g_pet.bath_cnt++;
        g_pet.clean += 24; g_pet.mood += 8;
        if (g_pet.today_exp_acts < 15) {
            g_pet.today_exp_acts++; g_pet.exp += 6; g_pet.stars += 2;
        } else {
            set_bubble(st, "今天长大好多啦，明天继续加油！", 2400);
            clamp_and_levelup(1); pet_save(); return;
        }
        clamp_and_levelup(1); pet_save();
        if (g_pet.species == 1) {
            const char *msg = "哗啦啦，套着泳圈玩水好凉快呀！";
            set_bubble(st, msg, 2600);
            if (g_modal == 0) pet_say(msg, "panda_bath");
        } else {
            static const char *msgs[2] = {"洗香香啦，泡泡真好玩！", "呼噜噜，好清爽呀！"};
            int k = rand() % 2;
            set_bubble(st, msgs[k], 2600);
            if (g_modal == 0) pet_say(msgs[k], k ? "bath1" : "bath0");
        }
    } else if (rect_contains(bottom[2], ev->x, ev->y)) {
        pet_roll_day();
        if (g_pet.species == 1) g_pet.panda_scene = 1;
        g_pet.play_cnt++;
        g_pet.mood += 18; g_pet.energy -= 6;
        g_heart_fx_until = st->now_ms + 1400;
        if (g_pet.today_exp_acts < 15) {
            g_pet.today_exp_acts++; g_pet.exp += 8; g_pet.stars += 3;
        } else {
            set_bubble(st, "今天长大好多啦，明天继续加油！", 2400);
            clamp_and_levelup(1); pet_save(); return;
        }
        clamp_and_levelup(1); pet_save();
        if (g_pet.species == 1) {
            const char *msg = "好高呀，丛林荡秋千真好玩！";
            set_bubble(st, msg, 2400);
            if (g_modal == 0) pet_say(msg, "panda_play");
        } else {
            static const char *msgs[2] = {"太开心啦，陪我玩球吧！", "耶！跳得高高真好玩！"};
            int k = rand() % 2;
            set_bubble(st, msgs[k], 2400);
            if (g_modal == 0) pet_say(msgs[k], k ? "play1" : "play0");
        }
    } else if (rect_contains(bottom[3], ev->x, ev->y)) {
        pet_roll_day();
        if (g_pet.energy >= 98) {
            set_bubble(st, "精力满满呀，一起去学习吧！", 2400);
            if (g_modal == 0) pet_say("精力满满呀，一起去学习吧！", "energy_ok");
            return;
        }
        g_pet.energy += 26; g_pet.mood += 6;
        if (g_pet.today_exp_acts < 15) {
            g_pet.today_exp_acts++; g_pet.exp += 5;
        }
        clamp_and_levelup(1); pet_save();
        if (g_pet.species == 1) {
            const char *msg = "吃饱竹子啦，我要呼呼大睡喽~";
            set_bubble(st, msg, 2400);
            if (g_modal == 0) pet_say(msg, "panda_sleep");
        } else {
            set_bubble(st, "晚安啦，我要呼呼大睡啦！", 2400);
            if (g_modal == 0) pet_say("晚安啦，我要呼呼大睡啦！", "sleep0");
        }
    } else if (rect_contains(bottom[4], ev->x, ev->y)) {
        g_modal = 3;
        st->need_redraw = 1;
    }
}

static void render_levelup_modal(const KidTheme *kt) {
    gfx_fill_rect_alpha(0, 0, 800, 480, rgb565(0, 0, 0), 135);
    Rect panel = {140, 62, 520, 356};
    gfx_fill_round_rect(panel.x, panel.y + 5, panel.w, panel.h, 30, rgb565(220, 174, 52));
    gfx_fill_round_rect(panel.x, panel.y, panel.w, panel.h, 30, rgb565(255, 252, 240));
    gfx_stroke_round_rect(panel.x, panel.y, panel.w, panel.h, 30, 3, rgb565(255, 198, 56));

    /* 彩色撒花小圆点 */
    uint16_t conf[4] = {rgb565(255, 96, 152), rgb565(56, 188, 252), rgb565(255, 206, 52), rgb565(64, 212, 132)};
    static const int sx[10] = {178, 224, 276, 528, 578, 622, 188, 612, 210, 594};
    static const int sy[10] = {96,  84,  106, 94,  86,  104, 248, 242, 316, 310};
    for (int i = 0; i < 10; i++) {
        gfx_fill_circle(sx[i], sy[i], 6 + (i % 3) * 2, conf[i % 4]);
    }

    gfx_draw_text_centered((Rect){panel.x, panel.y + 26, panel.w, 54},
                           "升级啦！", 40, kt->accent);

    char lv_s[48];
    snprintf(lv_s, sizeof(lv_s), "Lv.%d  →  Lv.%d", g_lvl_from, g_lvl_to);
    gfx_draw_text_centered((Rect){panel.x, panel.y + 98, panel.w, 44}, lv_s, 30, kt->title_ink);

    char t_s[64];
    snprintf(t_s, sizeof(t_s), "新称号：【%s】", pet_title(g_lvl_to));
    Rect tp = {panel.x + 110, panel.y + 156, 300, 44};
    gfx_fill_round_rect(tp.x, tp.y, tp.w, tp.h, 22, kt->key_fn_bg);
    gfx_draw_text_centered(tp, t_s, 21, kt->accent);

    gfx_draw_text_centered((Rect){panel.x, panel.y + 216, panel.w, 34},
                           "恭喜获得奖励：+15 星星币！", 21, rgb565(222, 134, 18));

    Rect b_ok = {270, 326, 260, 62};
    gfx_fill_round_rect(b_ok.x, b_ok.y, b_ok.w, b_ok.h, 31, kt->accent);
    gfx_draw_text_centered(b_ok, "太棒啦！", 26, rgb565(255, 255, 255));
}

static void render_archive_modal(const AppState *st, const KidTheme *kt) {
    gfx_fill_rect_alpha(0, 0, 800, 480, rgb565(0, 0, 0), 135);
    Rect panel = {100, 48, 600, 388};
    gfx_fill_round_rect(panel.x, panel.y, panel.w, panel.h, 28, rgb565(255, 255, 255));
    gfx_stroke_round_rect(panel.x, panel.y, panel.w, panel.h, 28, 3, kt->accent);

    char hdr[48];
    snprintf(hdr, sizeof(hdr), "%s成长档案", pet_get_name());
    gfx_draw_text_centered((Rect){panel.x, panel.y + 18, panel.w, 42}, hdr, 26, kt->title_ink);

    char sub[64];
    snprintf(sub, sizeof(sub), "Lv.%d  %s   ·   星星币: %d", g_pet.level, pet_title(g_pet.level), g_pet.stars);
    gfx_draw_text_centered((Rect){panel.x, panel.y + 68, panel.w, 32}, sub, 20, kt->accent);

    int emax = pet_exp_max(g_pet.level);
    char eb[32];
    snprintf(eb, sizeof(eb), "成长进度: %d / %d", g_pet.exp, emax);
    gfx_draw_text(panel.x + 56, panel.y + 114, eb, 18, kt->title_ink);
    gfx_fill_round_rect(panel.x + 56, panel.y + 146, 488, 22, 11, rgb565(236, 238, 242));
    int ew = (488 * g_pet.exp) / emax;
    if (ew > 0) gfx_fill_round_rect(panel.x + 56, panel.y + 146, ew, 22, 11, rgb565(255, 164, 58));

    /* 4 项互动统计 */
    const char *lbls[4] = {"喂饭次数", "洗澡次数", "玩耍次数", "摸头次数"};
    int vals[4] = {g_pet.feed_cnt, g_pet.bath_cnt, g_pet.play_cnt, g_pet.pet_cnt};
    for (int i = 0; i < 4; i++) {
        Rect cr = {panel.x + 48 + i * 130, panel.y + 190, 116, 86};
        gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 18, kt->key_fn_bg);
        char vb[16];
        snprintf(vb, sizeof(vb), "%d", vals[i]);
        gfx_draw_text_centered((Rect){cr.x, cr.y + 12, cr.w, 38}, vb, 28, kt->accent);
        gfx_draw_text_centered((Rect){cr.x, cr.y + 52, cr.w, 24}, lbls[i], 14, kt->sub_ink);
    }

    int un_cnt = 0;
    for (int i = 0; i < 5; i++) if (g_pet.dress_unlocked & (1 << i)) un_cnt++;
    char db[64];
    snprintf(db, sizeof(db), "已解锁装扮: %d / 5   当前穿戴: %s", un_cnt, dress_name(g_pet.dress));
    gfx_draw_text_centered((Rect){panel.x, panel.y + 286, panel.w, 28}, db, 17, kt->sub_ink);
    gfx_draw_text_centered((Rect){panel.x + 24, panel.y + 322, panel.w - 48, 28},
                           "如需重置宠物等级，请家长前往「设置 -> 家长与电源」", 14, kt->sub_ink);

    (void)st;
    Rect b_close = {280, 366, 240, 54};
    gfx_fill_round_rect(b_close.x, b_close.y, b_close.w, b_close.h, 27, kt->accent);
    gfx_draw_text_centered(b_close, "知道了", 21, rgb565(255, 255, 255));
}

static void render_wardrobe_modal(const KidTheme *kt) {
    gfx_fill_rect_alpha(0, 0, 800, 480, rgb565(0, 0, 0), 135);
    Rect panel = {68, 42, 664, 404};
    gfx_fill_round_rect(panel.x, panel.y, panel.w, panel.h, 28, rgb565(255, 255, 255));
    gfx_stroke_round_rect(panel.x, panel.y, panel.w, panel.h, 28, 3, kt->accent);

    char title[64];
    snprintf(title, sizeof(title), "%s装扮衣橱  (星星币: %d)", pet_get_name(), g_pet.stars);
    gfx_draw_text_centered((Rect){panel.x, panel.y + 18, panel.w, 40}, title, 24, kt->title_ink);

    for (int i = 0; i < 5; i++) {
        int row = i / 3, col = i % 3;
        int cw = 186, ch = 104, gx = 16, gy = 16;
        int x0 = (row == 0) ? 105 : 206;
        Rect cr = {x0 + col * (cw + gx), 124 + row * (ch + gy), cw, ch};
        int unlocked = (g_pet.dress_unlocked & (1 << i)) != 0;
        int wearing  = (g_pet.dress == i);

        gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 20,
                            wearing ? kt->accent : (unlocked ? kt->key_fn_bg : rgb565(242, 242, 246)));
        gfx_stroke_round_rect(cr.x, cr.y, cr.w, cr.h, 20, wearing ? 3 : 1,
                              wearing ? kt->accent : kt->card_border);
        gfx_draw_text_centered((Rect){cr.x + 6, cr.y + 18, cr.w - 12, 34},
                               dress_name(i), 20, wearing ? rgb565(255, 255, 255) : kt->title_ink);
        char st_s[40];
        if (wearing) snprintf(st_s, sizeof(st_s), "穿戴中");
        else if (unlocked) snprintf(st_s, sizeof(st_s), "点击换上");
        else snprintf(st_s, sizeof(st_s), "Lv.%d / 20星解锁", dress_req_level(i));
        gfx_draw_text_centered((Rect){cr.x + 6, cr.y + 62, cr.w - 12, 26},
                               st_s, 14, wearing ? rgb565(255, 245, 250) : kt->sub_ink);
    }

    Rect b_close = {280, 376, 240, 52};
    gfx_fill_round_rect(b_close.x, b_close.y, b_close.w, b_close.h, 26, rgb565(234, 238, 242));
    gfx_draw_text_centered(b_close, "返回", 20, kt->title_ink);
}

static void render_picker_modal(const AppState *st, const KidTheme *kt) {
    gfx_fill_rect_alpha(0, 0, 800, 480, rgb565(0, 0, 0), 135);
    Rect panel = {72, 40, 656, 412};
    gfx_fill_round_rect(panel.x, panel.y, panel.w, panel.h, 28, rgb565(255, 255, 255));
    gfx_stroke_round_rect(panel.x, panel.y, panel.w, panel.h, 28, 3, kt->accent);

    gfx_draw_text_centered((Rect){panel.x, panel.y + 18, panel.w, 42},
                           "选择宠物与主题", 27, kt->title_ink);

    static const char *titles[4] = {
        "蓝色 · 奶糖犬", "粉色 · 奶糖犬", "蓝色 · 大熊猫", "粉色 · 大熊猫"
    };
    static const char *subs[4] = {
        "蓝天飞机房 · 飞行奶糖",
        "梦幻公主房 · 皇冠奶糖",
        "竹林秋千泳池 · 酷熊猫",
        "竹林秋千泳池 · 甜熊猫"
    };
    static const uint16_t bgs[4] = {
        rgb565(224, 244, 254), rgb565(255, 232, 242),
        rgb565(224, 246, 238), rgb565(255, 234, 240)
    };
    static const uint16_t borders[4] = {
        rgb565(41, 182, 246), rgb565(255, 92, 151),
        rgb565(14, 158, 126), rgb565(236, 64, 122)
    };
    static const char *icons[4] = {"ic_pet.png", "ic_pet.png", "ic_panda.png", "ic_panda.png"};

    for (int i = 0; i < 4; i++) {
        int r = i / 2, c = i % 2;
        int sp = (i >= 2) ? 1 : 0;
        int kt_id = (i == 1 || i == 3) ? 1 : 0;
        int active = (g_pet.species == sp && st->kid_theme == kt_id);
        Rect cr = {104 + c * 304, 116 + r * 126, 288, 110};
        gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 22, bgs[i]);
        gfx_stroke_round_rect(cr.x, cr.y, cr.w, cr.h, 22, active ? 3 : 1, borders[i]);

        if (assets_draw_icon(icons[i], cr.x + 16, cr.y + 23, 64, 64) != 0) {
            gfx_fill_circle(cr.x + 48, cr.y + 55, 26, borders[i]);
        }
        gfx_draw_text_bold(cr.x + 92, cr.y + 26, titles[i], 21, kt->title_ink);
        gfx_set_clip(cr.x + 90, cr.y + 58, cr.w - 98, 32);
        gfx_draw_text(cr.x + 92, cr.y + 62, subs[i], 12, kt->sub_ink);
        gfx_reset_clip();
        if (active) {
            Rect badge = {cr.x + cr.w - 78, cr.y + 8, 68, 22};
            gfx_fill_round_rect(badge.x, badge.y, badge.w, badge.h, 11, borders[i]);
            gfx_draw_text_centered(badge, "使用中", 12, rgb565(255, 255, 255));
        }
    }

    Rect b_close = {280, 384, 240, 52};
    gfx_fill_round_rect(b_close.x, b_close.y, b_close.w, b_close.h, 26, rgb565(234, 238, 242));
    gfx_draw_text_centered(b_close, "返回", 20, kt->title_ink);
}

void pet_render(AppState *st) {
    pet_load();
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    int w = gfx_width(), h = gfx_height();

    const char *bg_name = kt->pet_bg;
    if (g_pet.species == 1) {
        if (g_pet.panda_scene == 1) bg_name = "pet_panda_play.jpg";
        else if (g_pet.panda_scene == 2) bg_name = "pet_panda_bath.jpg";
        else bg_name = "pet_panda_eat.jpg";
    }
    if (assets_draw_bg(bg_name) != 0) {
        gfx_clear(kt->page_bg);
        gfx_fill_rect(0, 320, w, h - 320, kt->page_bg_bot);
    }

    Rect b_back, b_voice, b_sound, b_archive, b_chest, dog_area, bottom[5];
    get_pet_rects(&b_back, &b_voice, &b_sound, &b_archive, &b_chest, &dog_area, bottom);

    /* 顶栏 6 枚清爽胶囊 */
    gfx_fill_round_rect(b_back.x, b_back.y, b_back.w, b_back.h, 22, kt->back_btn);
    gfx_draw_text_centered(b_back, "< 返回", 18, rgb565(255, 255, 255));

    Rect lv_pill = {116, 10, 180, 44};
    gfx_fill_round_rect_alpha(lv_pill.x, lv_pill.y, lv_pill.w, lv_pill.h, 22, rgb565(255, 255, 255), 234);
    gfx_stroke_round_rect(lv_pill.x, lv_pill.y, lv_pill.w, lv_pill.h, 22, 1, kt->card_border);
    char lv_s[40];
    snprintf(lv_s, sizeof(lv_s), "%s Lv.%d >", pet_get_name(), g_pet.level);
    gfx_draw_text_centered(lv_pill, lv_s, 18, kt->title_ink);

    gfx_fill_round_rect(b_voice.x, b_voice.y, b_voice.w, b_voice.h, 22, kt->voice_btn);
    gfx_draw_text_centered(b_voice, "小智", 18, rgb565(255, 255, 255));

    Rect st_pill = {404, 10, 176, 44};
    gfx_fill_round_rect(st_pill.x, st_pill.y, st_pill.w, st_pill.h, 22, kt->star_bg);
    char st_s[32];
    snprintf(st_s, sizeof(st_s), "星星: %d", g_pet.stars);
    gfx_draw_text_centered(st_pill, st_s, 18, kt->star_fg);

    gfx_fill_round_rect_alpha(b_sound.x, b_sound.y, b_sound.w, b_sound.h, 22, rgb565(255, 255, 255), 234);
    gfx_stroke_round_rect(b_sound.x, b_sound.y, b_sound.w, b_sound.h, 22, 1, kt->card_border);
    gfx_draw_text_centered(b_sound, g_pet.sound_on ? "有声" : "静音", 18, kt->title_ink);

    gfx_fill_round_rect(b_archive.x, b_archive.y, b_archive.w, b_archive.h, 22, kt->accent2);
    gfx_draw_text_centered(b_archive, "档案", 18, rgb565(255, 255, 255));

    /* 左侧状态卡片 */
    Rect lcard = {16, 72, 190, 270};
    gfx_fill_round_rect_alpha(lcard.x, lcard.y, lcard.w, lcard.h, 22, rgb565(255, 255, 255), 230);
    gfx_stroke_round_rect(lcard.x, lcard.y, lcard.w, lcard.h, 22, 1, kt->card_border);
    draw_stat_bar(32, 88,  158, "饱腹", g_pet.hunger, rgb565(255, 159, 67), kt);
    draw_stat_bar(32, 150, 158, "心情", g_pet.mood,   rgb565(255, 107, 157), kt);
    draw_stat_bar(32, 212, 158, "清洁", g_pet.clean,  rgb565(46, 196, 241), kt);
    draw_stat_bar(32, 274, 158, "活力", g_pet.energy, rgb565(46, 213, 115), kt);

    draw_dress_accessory(g_pet.dress, g_pet.species == 1, st->kid_theme == 1);

    if (g_bubble_fx_until > 0 && st->now_ms < g_bubble_fx_until) {
        int ph = (int)((st->now_ms / 80) % 16);
        uint16_t bcols[3] = {rgb565(132, 232, 255), rgb565(255, 200, 236), rgb565(255, 255, 255)};
        for (int i = 0; i < 6; i++) {
            int bx = 290 + i * 44;
            int by = 290 - ((ph * 8 + i * 29) % 160);
            int br = 10 + (i % 3) * 5;
            gfx_fill_circle(bx, by, br, bcols[i % 3]);
            gfx_stroke_circle(bx, by, br, 1, rgb565(255, 255, 255));
        }
    }

    if (g_heart_fx_until > 0 && st->now_ms < g_heart_fx_until) {
        int dy = (int)((st->now_ms / 40) % 24);
        draw_heart(326, 148 - dy, 10, rgb565(255, 92, 138));
        draw_heart(476, 138 - (dy / 2), 12, rgb565(255, 118, 158));
    }

    if (g_bubble_until == 0 || st->now_ms < g_bubble_until) {
        int bw = gfx_measure_text(g_bubble, 17) + 46;
        if (bw < 210) bw = 210;
        if (bw > 372) bw = 372;
        Rect bub = {400 - bw / 2, 66, bw, 42};
        gfx_fill_round_rect(bub.x, bub.y, bub.w, bub.h, 21, rgb565(255, 255, 255));
        gfx_stroke_round_rect(bub.x, bub.y, bub.w, bub.h, 21, 1, kt->card_border);
        gfx_draw_text_centered(bub, g_bubble, 17, kt->title_ink);
    }

    /* 右侧上卡：宝箱领奖励 */
    pet_roll_day();
    int chest_full = (g_pet.today_chests >= 3);
    gfx_fill_round_rect_alpha(b_chest.x, b_chest.y, b_chest.w, b_chest.h, 22, rgb565(255, 255, 255), 232);
    gfx_stroke_round_rect(b_chest.x, b_chest.y, b_chest.w, b_chest.h, 22, 1,
                          chest_full ? kt->card_border : rgb565(255, 232, 180));
    if (assets_draw_icon("ic_chest.png", b_chest.x + 56, b_chest.y + 12, 68, 68) != 0) {
        gfx_fill_round_rect(b_chest.x + 56, b_chest.y + 18, 68, 54, 12, rgb565(255, 196, 62));
    }
    Rect creward = {b_chest.x + 26, b_chest.y + 88, 128, 34};
    gfx_fill_round_rect(creward.x, creward.y, creward.w, creward.h, 17,
                        chest_full ? rgb565(188, 194, 200) : rgb565(255, 176, 48));
    gfx_draw_text_centered(creward, chest_full ? "明日再来" : "领奖励", 18, rgb565(255, 255, 255));

    /* 右侧下卡：成长进度 + 当前称号 */
    Rect gcard = {604, 228, 180, 114};
    gfx_fill_round_rect_alpha(gcard.x, gcard.y, gcard.w, gcard.h, 22, rgb565(255, 255, 255), 232);
    gfx_stroke_round_rect(gcard.x, gcard.y, gcard.w, gcard.h, 22, 1, kt->card_border);
    int emax = pet_exp_max(g_pet.level);
    char exp_s[32];
    snprintf(exp_s, sizeof(exp_s), "成长 %d/%d", g_pet.exp, emax);
    gfx_draw_text_bold(gcard.x + 18, gcard.y + 16, exp_s, 18, kt->title_ink);
    gfx_draw_text(gcard.x + 18, gcard.y + 44, pet_title(g_pet.level), 14, kt->accent);
    gfx_fill_round_rect(gcard.x + 18, gcard.y + 74, 144, 20, 10, rgb565(238, 232, 226));
    int efw = (144 * g_pet.exp) / emax;
    if (efw > 0) gfx_fill_round_rect(gcard.x + 18, gcard.y + 74, efw, 20, 10, rgb565(255, 154, 62));

    /* 底部 5 大彩色卡通按钮 */
    static const char *icons[5] = {"ic_feed.png", "ic_bath.png", "ic_play.png", "ic_sleep.png", "ic_dress.png"};
    static const char *labels[5] = {"开饭", "洗澡", "玩耍", "睡觉", "装扮"};
    static const uint16_t bcols[5] = {
        rgb565(255, 159, 67), rgb565(46, 196, 241), rgb565(255, 107, 157),
        rgb565(155, 114, 255), rgb565(46, 213, 115)
    };
    for (int i = 0; i < 5; i++) {
        Rect r = bottom[i];
        gfx_fill_round_rect_alpha(r.x, r.y, r.w, r.h, 22, rgb565(255, 255, 255), 240);
        gfx_stroke_round_rect(r.x, r.y, r.w, r.h, 22, 2, bcols[i]);
        if (assets_draw_icon(icons[i], r.x + (r.w - 56) / 2, r.y + 10, 56, 56) != 0) {
            gfx_fill_circle(r.x + r.w / 2, r.y + 38, 24, bcols[i]);
        }
        gfx_draw_text_centered((Rect){r.x, r.y + 70, r.w, 28}, labels[i], 20, kt->title_ink);
    }

    if (g_modal == 1) render_levelup_modal(kt);
    else if (g_modal == 2) render_archive_modal(st, kt);
    else if (g_modal == 3) render_wardrobe_modal(kt);
    else if (g_modal == 4) render_picker_modal(st, kt);
}

/* ==================== 全局可拖动桌面悬浮宠物 ==================== */
static void float_bubble_rect(int cx, int cy, const char *msg, Rect *out) {
    int bw = gfx_measure_text(msg, 15) + 32;
    if (bw < 150) bw = 150;
    if (bw > 250) bw = 250;
    int bh = 36;
    int bx = (cx > 400) ? (cx - 38 - bw) : (cx + 38);
    if (bx < 10) bx = 10;
    if (bx + bw > 790) bx = 790 - bw;
    int by = cy - bh / 2;
    if (by < 70) by = 70;
    if (by + bh > 440) by = 440 - bh;
    *out = (Rect){bx, by, bw, bh};
}

void pet_float_tick(AppState *st) {
    if (!st || !st->float_pet_on || st->screen == SCREEN_PET || st->is_sleeping) return;
    int need = 0;
    if (g_float_bubble_until > 0 && st->now_ms >= g_float_bubble_until) {
        g_float_bubble_until = 0;
        g_float_bubble[0] = '\0';
        need = 1;
    }
    if (g_float_heart_until > 0) {
        if (st->now_ms >= g_float_heart_until) {
            g_float_heart_until = 0;
            need = 1;
        } else if (st->now_ms - g_float_last_anim_ms >= 80ULL) {
            g_float_last_anim_ms = st->now_ms;
            need = 1;
        }
    }
    if (need) st->need_redraw = 1;
}

void pet_float_draw(AppState *st) {
    if (!st || !st->float_pet_on || st->screen == SCREEN_PET || st->is_sleeping) return;
    pet_load();
    const KidTheme *kt = kid_theme_get(st->kid_theme);

    int bob = 0;
    int ph = (int)((st->now_ms / 240) % 8);
    static const int k_bob[8] = {0, -2, -3, -2, 0, 2, 3, 2};
    bob = k_bob[ph];

    int cx = g_float_x, cy = g_float_y + bob;
    /* 柔和光环 + 白色圆底 */
    gfx_fill_circle(cx, cy + 3, 33, rgb565(220, 228, 236));
    gfx_fill_circle(cx, cy, 33, rgb565(255, 255, 255));
    gfx_stroke_circle(cx, cy, 33, 3, kt->accent);

    const char *ic = (g_pet.species == 1) ? "ic_panda.png" : "ic_pet.png";
    if (assets_draw_icon(ic, cx - 26, cy - 26, 52, 52) != 0) {
        gfx_fill_circle(cx, cy, 22, kt->accent);
    }

    if (g_float_heart_until > 0 && st->now_ms < g_float_heart_until) {
        int dy = (int)((st->now_ms / 50) % 18);
        draw_heart(cx - 20, cy - 34 - dy / 2, 7, rgb565(255, 92, 138));
        draw_heart(cx + 18, cy - 38 - dy / 3, 6, rgb565(255, 118, 158));
    }

    if (g_float_bubble_until > 0 && st->now_ms < g_float_bubble_until && g_float_bubble[0]) {
        Rect br;
        float_bubble_rect(cx, cy, g_float_bubble, &br);
        gfx_fill_round_rect(br.x, br.y + 2, br.w, br.h, 18, kt->card_shadow);
        gfx_fill_round_rect(br.x, br.y, br.w, br.h, 18, rgb565(255, 255, 255));
        gfx_stroke_round_rect(br.x, br.y, br.w, br.h, 18, 2, kt->accent);
        gfx_draw_text_centered(br, g_float_bubble, 15, kt->title_ink);
    }
}

int pet_float_handle_touch(AppState *st, const TouchEvent *ev) {
    if (!st || !ev || !st->float_pet_on || st->screen == SCREEN_PET || st->is_sleeping) return 0;
    pet_load();

    int dx = ev->x - g_float_x;
    int dy = ev->y - g_float_y;
    int hit_pet = (dx * dx + dy * dy <= 38 * 38);

    int hit_bub = 0;
    if (g_float_bubble_until > 0 && st->now_ms < g_float_bubble_until && g_float_bubble[0]) {
        Rect br;
        float_bubble_rect(g_float_x, g_float_y, g_float_bubble, &br);
        hit_bub = rect_contains(br, ev->x, ev->y);
    }

    if (ev->type == TOUCH_DOWN) {
        if (hit_pet) {
            g_float_dragging = 1;
            g_float_moved = 0;
            g_float_suppress_tap = 0;
            g_float_down_x = ev->x;
            g_float_down_y = ev->y;
            g_float_off_x = g_float_x - ev->x;
            g_float_off_y = g_float_y - ev->y;
            return 1;
        }
        return hit_bub ? 1 : 0;
    }

    if (ev->type == TOUCH_MOVE && g_float_dragging) {
        int mdx = ev->x - g_float_down_x;
        int mdy = ev->y - g_float_down_y;
        if (mdx * mdx + mdy * mdy > 12 * 12) g_float_moved = 1;
        if (g_float_moved) {
            int nx = ev->x + g_float_off_x;
            int ny = ev->y + g_float_off_y;
            if (nx < 36) nx = 36;
            if (nx > 764) nx = 764;
            if (ny < 72) ny = 72;
            if (ny > 436) ny = 436;
            g_float_x = nx;
            g_float_y = ny;
            st->need_redraw = 1;
        }
        return 1;
    }

    if (ev->type == TOUCH_UP && g_float_dragging) {
        g_float_dragging = 0;
        g_float_suppress_tap = g_float_moved;
        g_float_up_ms = st->now_ms;
        g_float_moved = 0;
        return 1;
    }

    if (ev->type == TOUCH_SWIPE_LEFT || ev->type == TOUCH_SWIPE_RIGHT ||
        ev->type == TOUCH_SWIPE_UP || ev->type == TOUCH_SWIPE_DOWN) {
        if (g_float_suppress_tap && st->now_ms - g_float_up_ms < 250ULL) {
            g_float_suppress_tap = 0;
            return 1;
        }
        g_float_suppress_tap = 0;
        return 0;
    }

    if (ev->type == TOUCH_TAP) {
        if (g_float_suppress_tap && st->now_ms - g_float_up_ms < 250ULL) {
            g_float_suppress_tap = 0;
            return 1;
        }
        g_float_suppress_tap = 0;
        if (hit_bub) {
            g_float_bubble_until = 0;
            st->screen = SCREEN_PET;
            st->need_redraw = 1;
            return 1;
        }
        if (hit_pet) {
            if (g_float_bubble_until > 0 && st->now_ms < g_float_bubble_until) {
                g_float_bubble_until = 0;
                st->screen = SCREEN_PET;
                st->need_redraw = 1;
                return 1;
            }
            static const char *dog_msgs[3] = {
                "汪汪！摸摸头真开心~",
                "陪我去学认字吧！",
                "再点我进宠物小窝哦~"
            };
            const char *msg = g_pet.species ? "嘿嘿，给我一根竹子嘛~" : dog_msgs[rand() % 3];
            snprintf(g_float_bubble, sizeof(g_float_bubble), "%s", msg);
            g_float_bubble_until = st->now_ms + 2500ULL;
            g_float_heart_until  = st->now_ms + 1600ULL;
            pet_say(msg, g_pet.species ? "float_panda" : "float_dog");
            st->need_redraw = 1;
            return 1;
        }
    }
    return 0;
}
