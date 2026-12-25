#include "apps.h"
#include "sound_fx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_WORDS 120
#define MAX_POEMS 60
#define FC_EN_PATH   "/mnt/udisk/flashcards_en.txt"
#define FC_POEM_PATH "/mnt/udisk/flashcards_poem.txt"
#define FC_PROG_PATH "/mnt/udisk/flashcard_progress.txt"

typedef struct {
    char word[48];
    char phonetic[48];
    char meaning[128];
    char example[160];
} WordCard;

typedef struct {
    char title[48];
    char author[32];
    char lines[256];
    char meaning[256];
} PoemCard;

static const WordCard g_default_words[30] = {
    {"serendipity", "/ser.en.dip.i.ti/", "n. 意外发现珍奇事物的运气", "Finding that book was pure serendipity."},
    {"resilient", "/ri.zil.i.ent/", "adj. 有弹性的；迅速恢复的", "Kids are often remarkably resilient."},
    {"ephemeral", "/i.fem.er.al/", "adj. 短暂的；瞬息的", "Cherry blossoms have an ephemeral beauty."},
    {"eloquent", "/el.o.kwent/", "adj. 雄辩的；有说服力的", "She gave an eloquent speech on science."},
    {"ubiquitous", "/ju.bik.wi.tus/", "adj. 无处不在的", "Smartphones are ubiquitous today."},
    {"pragmatic", "/prag.mat.ik/", "adj. 务实的；实用主义的", "Let us take a pragmatic approach."},
    {"curiosity", "/kju.ri.os.i.ti/", "n. 好奇心；求知欲", "Curiosity drives scientific discovery."},
    {"perseverance", "/per.si.vir.ens/", "n. 坚持不懈；毅力", "Success comes from daily perseverance."},
    {"innovate", "/in.o.veit/", "v. 创新；革新", "Engineers constantly innovate new tools."},
    {"harmony", "/har.mo.ni/", "n. 和谐；融洽", "Nature and technology can live in harmony."},
    {"momentum", "/mo.men.tum/", "n. 动力；势头；动量", "The project gained strong momentum."},
    {"luminous", "/lu.mi.nus/", "adj. 发光的；明亮清晰的", "A luminous moon lit the quiet valley."},
    {"versatile", "/ver.se.til/", "adj. 多才多艺的；多用途的", "Python is a versatile programming language."},
    {"ambition", "/am.bish.en/", "n. 抱负；雄心", "She worked hard to achieve her ambition."},
    {"tranquil", "/trang.kwil/", "adj. 宁静的；平静的", "The lake looked tranquil at sunrise."},
    {"clarity", "/klar.i.ti/", "n. 清晰；明晰", "Write with clarity and precision."},
    {"empathy", "/em.pe.thi/", "n. 同理心；共情", "Listening builds genuine empathy."},
    {"catalyst", "/kat.a.list/", "n. 催化剂；促进因素", "Good teachers act as a catalyst for growth."},
    {"horizon", "/he.rai.zen/", "n. 地平线；眼界", "Reading widens our intellectual horizon."},
    {"synergy", "/sin.er.ji/", "n. 协同效应", "Team synergy created better results."},
    {"paradigm", "/par.a.daim/", "n. 范式；典范", "AI brought a new computing paradigm."},
    {"diligent", "/dil.i.jent/", "adj. 勤奋的；用功的", "A diligent learner improves every day."},
    {"authentic", "/o.then.tik/", "adj. 真实的；地道的", "Speak in an authentic voice."},
    {"zenith", "/ze.nith/", "n. 顶点；巅峰", "The sun reached its zenith at noon."},
    {"solitude", "/sol.i.tjud/", "n. 独处；清静", "Quiet solitude helps deep thinking."},
    {"nuance", "/nju.ans/", "n. 细微差别", "Notice the subtle nuance in the poem."},
    {"brilliant", "/bril.jent/", "adj. 杰出的；灿烂的", "That is a brilliant solution!"},
    {"gratitude", "/grat.i.tjud/", "n. 感恩之心", "Express gratitude for small kindnesses."},
    {"autonomous", "/o.ton.o.mus/", "adj. 自主的；自动的", "Autonomous robots assist daily life."},
    {"voyage", "/voi.ij/", "n. 航行；探索之旅", "Learning is a lifelong voyage."}
};

static const PoemCard g_default_poems[20] = {
    {"静夜思", "李白 (唐)", "床前明月光，疑是地上霜。举头望明月，低头思故乡。", "洁白月光洒在床前像秋霜，抬头望月不禁勾起思乡之情。"},
    {"春晓", "孟浩然 (唐)", "春眠不觉晓，处处闻啼鸟。夜来风雨声，花落知多少。", "春日酣睡不知天明，醒来听见四处鸟鸣与昨夜风雨。"},
    {"登鹳雀楼", "王之涣 (唐)", "白日依山尽，黄河入海流。欲穷千里目，更上一层楼。", "站得更高才能看得更远，勉励人不断进取。"},
    {"水调歌头 (节选)", "苏轼 (宋)", "但愿人长久，千里共婵娟。", "愿亲人平安长久，即便相隔千里也能共赏一轮明月。"},
    {"望庐山瀑布", "李白 (唐)", "飞流直下三千尺，疑是银河落九天。", "极写庐山瀑布凌空飞泻、气势磅礴的奇观。"},
    {"饮湖上初晴后雨", "苏轼 (宋)", "水光潋滟晴方好，山色空蒙雨亦奇。", "晴天波光粼粼、雨天山色朦胧，西湖各有千秋。"},
    {"早发白帝城", "李白 (唐)", "两岸猿声啼不住，轻舟已过万重山。", "轻快小舟顺流而下，抒发遇赦后无比畅快的心情。"},
    {"江雪", "柳宗元 (唐)", "千山鸟飞绝，万径人踪灭。孤舟蓑笠翁，独钓寒江雪。", "洁净孤傲的雪景画卷，象征不屈的精神境界。"},
    {"赋得古原草送别", "白居易 (唐)", "野火烧不尽，春风吹又生。", "赞美小草顽强的生命力与生生不息的希望。"},
    {"泊船瓜洲", "王安石 (宋)", "春风又绿江南岸，明月何时照我还。", "一个“绿”字传神写出春回大地的生机与归思。"},
    {"山行", "杜牧 (唐)", "停车坐爱枫林晚，霜叶红于二月花。", "深秋傍晚的枫林比二月春花更加艳丽动人。"},
    {"送元二使安西", "王维 (唐)", "劝君更尽一杯酒，西出阳关无故人。", "惜别友人即将远赴边关的真挚深情。"},
    {"己亥杂诗", "龚自珍 (清)", "落红不是无情物，化作春泥更护花。", "飘落的花瓣化为春泥滋养新花，蕴含奉献精神。"},
    {"题西林壁", "苏轼 (宋)", "不识庐山真面目，只缘身在此山中。", "身处局部往往看不清全貌，提醒要跳出局限思考。"},
    {"游子吟", "孟郊 (唐)", "谁言寸草心，报得三春晖。", "歌颂慈母春晖般深厚无私的养育之恩。"},
    {"鹿柴", "王维 (唐)", "空山不见人，但闻人语响。返景入深林，复照青苔上。", "以声衬静，描绘夕阳深林中空灵静谧的禅意。"},
    {"清明", "杜牧 (唐)", "清明时节雨纷纷，路上行人欲断魂。", "清明细雨中行人的淡淡哀愁与孤旅情怀。"},
    {"逢雪宿芙蓉山主人", "刘长卿 (唐)", "柴门闻犬吠，风雪夜归人。", "寒夜风雪中听到犬吠与归人脚步，富有生活气息。"},
    {"绝句", "杜甫 (唐)", "两个黄鹂鸣翠柳，一行白鹭上青天。", "色彩明快对仗工整，展现成都草堂明媚春色。"},
    {"观书有感", "朱熹 (宋)", "问渠那得清如许？为有源头活水来。", "只有不断学习吸收新知，思想才不会枯竭。"}
};

static WordCard g_words[MAX_WORDS];
static int g_word_count = 0;
static PoemCard g_poems[MAX_POEMS];
static int g_poem_count = 0;
static uint8_t g_mastered_words[MAX_WORDS];
static uint8_t g_mastered_poems[MAX_POEMS];
static uint8_t g_rewarded_words[MAX_WORDS];
static uint8_t g_rewarded_poems[MAX_POEMS];

static void save_fc_progress(void) {
    FILE *f = fopen(FC_PROG_PATH ".tmp", "w");
    if (!f) return;
    for (int i = 0; i < g_word_count && i < MAX_WORDS; i++) {
        if (g_mastered_words[i] || g_rewarded_words[i]) {
            fprintf(f, "W|%s|%d|%d\n", g_words[i].word,
                    g_mastered_words[i] ? 1 : 0, g_rewarded_words[i] ? 1 : 0);
        }
    }
    for (int i = 0; i < g_poem_count && i < MAX_POEMS; i++) {
        if (g_mastered_poems[i] || g_rewarded_poems[i]) {
            fprintf(f, "P|%s|%d|%d\n", g_poems[i].title,
                    g_mastered_poems[i] ? 1 : 0, g_rewarded_poems[i] ? 1 : 0);
        }
    }
    if (fclose(f) == 0) rename(FC_PROG_PATH ".tmp", FC_PROG_PATH);
}

static void load_fc_progress(void) {
    memset(g_mastered_words, 0, sizeof(g_mastered_words));
    memset(g_mastered_poems, 0, sizeof(g_mastered_poems));
    memset(g_rewarded_words, 0, sizeof(g_rewarded_words));
    memset(g_rewarded_poems, 0, sizeof(g_rewarded_poems));
    FILE *f = fopen(FC_PROG_PATH, "r");
    if (!f) return;
    char line[160];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        char *p1 = strchr(line, '|');
        char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
        char *p3 = p2 ? strchr(p2 + 1, '|') : NULL;
        if (!p1 || !p2) continue;
        *p1 = '\0'; *p2 = '\0';
        int m = atoi(p2 + 1) ? 1 : 0;
        int r = p3 ? (atoi(p3 + 1) ? 1 : 0) : m;
        if (line[0] == 'W') {
            for (int i = 0; i < g_word_count && i < MAX_WORDS; i++) {
                if (strcmp(g_words[i].word, p1 + 1) == 0) {
                    g_mastered_words[i] = (uint8_t)m;
                    g_rewarded_words[i] = (uint8_t)(r || m);
                    break;
                }
            }
        } else if (line[0] == 'P') {
            for (int i = 0; i < g_poem_count && i < MAX_POEMS; i++) {
                if (strcmp(g_poems[i].title, p1 + 1) == 0) {
                    g_mastered_poems[i] = (uint8_t)m;
                    g_rewarded_poems[i] = (uint8_t)(r || m);
                    break;
                }
            }
        }
    }
    fclose(f);
}

static int g_tab = 0; /* 0=English, 1=Poetry, 2=Mental Math */
static int g_word_idx = 0;
static int g_poem_idx = 0;
static int g_flipped = 0;
static int g_auto_speak = 1;

/* Math quiz */
static int g_math_a = 12, g_math_b = 7, g_math_op = 0;
static int g_math_ans = 19;
static int g_math_opts[4] = {17, 19, 21, 23};
static int g_math_pick = -1;
static int g_math_streak = 0;
static int g_math_total = 0;
static int g_math_right = 0;

static void load_flashcards(void) {
    g_word_count = 0;
    FILE *fw = fopen(FC_EN_PATH, "r");
    if (fw) {
        char line[512];
        while (fgets(line, sizeof(line), fw) && g_word_count < MAX_WORDS) {
            char *nl = strpbrk(line, "\r\n");
            if (nl) *nl = '\0';
            if (!line[0] || line[0] == '#') continue;
            char *p1 = strchr(line, '|');
            if (!p1) continue;
            *p1 = '\0';
            char *p2 = strchr(p1 + 1, '|');
            char *p3 = p2 ? strchr(p2 + 1, '|') : NULL;
            WordCard *wc = &g_words[g_word_count++];
            memset(wc, 0, sizeof(*wc));
            snprintf(wc->word, sizeof(wc->word), "%s", line);
            if (p2) {
                *p2 = '\0';
                snprintf(wc->phonetic, sizeof(wc->phonetic), "%s", p1 + 1);
                if (p3) {
                    *p3 = '\0';
                    snprintf(wc->meaning, sizeof(wc->meaning), "%s", p2 + 1);
                    snprintf(wc->example, sizeof(wc->example), "%s", p3 + 1);
                } else {
                    snprintf(wc->meaning, sizeof(wc->meaning), "%s", p2 + 1);
                }
            } else {
                snprintf(wc->meaning, sizeof(wc->meaning), "%s", p1 + 1);
            }
        }
        fclose(fw);
    }
    if (g_word_count == 0) {
        for (int i = 0; i < 30; i++) g_words[i] = g_default_words[i];
        g_word_count = 30;
    }
    if (g_word_idx >= g_word_count) g_word_idx = 0;

    g_poem_count = 0;
    FILE *fp = fopen(FC_POEM_PATH, "r");
    if (fp) {
        char line[640];
        while (fgets(line, sizeof(line), fp) && g_poem_count < MAX_POEMS) {
            char *nl = strpbrk(line, "\r\n");
            if (nl) *nl = '\0';
            if (!line[0] || line[0] == '#') continue;
            char *p1 = strchr(line, '|');
            char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
            char *p3 = p2 ? strchr(p2 + 1, '|') : NULL;
            if (!p1 || !p2) continue;
            *p1 = '\0'; *p2 = '\0';
            PoemCard *pc = &g_poems[g_poem_count++];
            memset(pc, 0, sizeof(*pc));
            snprintf(pc->title, sizeof(pc->title), "%s", line);
            snprintf(pc->author, sizeof(pc->author), "%s", p1 + 1);
            if (p3) {
                *p3 = '\0';
                snprintf(pc->lines, sizeof(pc->lines), "%s", p2 + 1);
                snprintf(pc->meaning, sizeof(pc->meaning), "%s", p3 + 1);
            } else {
                snprintf(pc->lines, sizeof(pc->lines), "%s", p2 + 1);
                snprintf(pc->meaning, sizeof(pc->meaning), "暂无赏析注释");
            }
        }
        fclose(fp);
    }
    if (g_poem_count == 0) {
        for (int i = 0; i < 20; i++) g_poems[i] = g_default_poems[i];
        g_poem_count = 20;
    }
    if (g_poem_idx >= g_poem_count) g_poem_idx = 0;
    load_fc_progress();
}

static unsigned int fc_hash(const char *s) {
    unsigned int h = 2166136261u;
    for (; s && *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
    return h;
}

static void url_encode_word(const char *src, char *dst, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    if (!cap) return;
    size_t j = 0;
    const char *p = src ? src : "";
    const char *end = p + strlen(p);
    while (p < end) {
        const char *cur = p;
        utf8_next(&p, end);
        size_t clen = (size_t)(p - cur);
        size_t need = 0;
        for (size_t k = 0; k < clen; k++) {
            unsigned char c = (unsigned char)cur[k];
            need += ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '-' || c == '_') ? 1 : 3;
        }
        if (j + need >= cap) break;
        for (size_t k = 0; k < clen; k++) {
            unsigned char c = (unsigned char)cur[k];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_') {
                dst[j++] = (char)c;
            } else {
                dst[j++] = '%'; dst[j++] = hex[(c >> 4) & 0xF]; dst[j++] = hex[c & 0xF];
            }
        }
    }
    dst[j] = '\0';
}

static void speak_word(const char *word, int accent_type) {
    if (!word || !word[0]) return;
    sound_fx_stop();
    char enc[256], url[384], cache[160];
    url_encode_word(word, enc, sizeof(enc));
    snprintf(url, sizeof(url), "http://dict.youdao.com/dictvoice?audio=%s&type=%d", enc, accent_type);
    snprintf(cache, sizeof(cache), "/mnt/udisk/tts_cache/fc_%08x_%d.mp3", fc_hash(word), accent_type);
    sound_fx_play_mp3_url(url, cache);
}

static void gen_math_question(void) {
    g_math_pick = -1;
    g_math_op = rand() % 3;
    if (g_math_op == 0) {
        g_math_a = 11 + rand() % 75;
        g_math_b = 12 + rand() % 68;
        g_math_ans = g_math_a + g_math_b;
    } else if (g_math_op == 1) {
        g_math_a = 28 + rand() % 70;
        g_math_b = 9 + rand() % (g_math_a - 5);
        g_math_ans = g_math_a - g_math_b;
    } else {
        g_math_a = 4 + rand() % 16;
        g_math_b = 3 + rand() % 15;
        g_math_ans = g_math_a * g_math_b;
    }
    int correct_pos = rand() % 4;
    for (int i = 0; i < 4; i++) g_math_opts[i] = -1;
    g_math_opts[correct_pos] = g_math_ans;
    for (int i = 0; i < 4; i++) {
        if (i == correct_pos) continue;
        int cand = -1;
        for (int tries = 0; tries < 64; tries++) {
            int delta = (rand() % 12) + 1;
            if (rand() % 2) delta = -delta;
            int v = g_math_ans + delta;
            if (v <= 0 || v == g_math_ans) continue;
            int dup = 0;
            for (int j = 0; j < 4; j++) {
                if (g_math_opts[j] == v) { dup = 1; break; }
            }
            if (!dup) { cand = v; break; }
        }
        if (cand <= 0) {
            cand = g_math_ans + 1;
            while (1) {
                int dup = 0;
                for (int j = 0; j < 4; j++) if (g_math_opts[j] == cand) { dup = 1; break; }
                if (!dup && cand > 0) break;
                cand++;
            }
        }
        g_math_opts[i] = cand;
    }
}

void flashcard_init(void) {
    load_flashcards();
    gen_math_question();
}

void flashcard_reload(void) {
    load_flashcards();
}

void flashcard_shutdown(void) {
    sound_fx_stop();
    save_fc_progress();
}

static void get_fc_rects(Rect tabs[3], Rect *card, Rect btns[4], Rect math_opts[4],
                         Rect *b_us, Rect *b_uk, Rect *b_auto, Rect *b_next_m) {
    int w = gfx_width(), h = gfx_height();
    int ty = TOPBAR_H + 10;
    int seg_w = w - 40;
    int seg = (seg_w - 8) / 3;
    for (int i = 0; i < 3; i++) {
        int tx = 20 + 4 + i * seg;
        int tw = (i == 2) ? (20 + seg_w - 4 - tx) : seg;
        tabs[i] = (Rect){tx, ty, tw, 50};
    }
    *card = (Rect){20, ty + 60, w - 40, h - (ty + 60) - 76};
    int bw = (w - 40 - 42) / 4;
    for (int i = 0; i < 4; i++) {
        btns[i] = (Rect){20 + i * (bw + 14), h - 66, bw, 56};
    }
    int ow = (card->w - 64) / 2;
    int oh = 78;
    int oy = card->y + card->h - 174;
    math_opts[0] = (Rect){card->x + 22, oy, ow, oh};
    math_opts[1] = (Rect){card->x + 42 + ow, oy, ow, oh};
    math_opts[2] = (Rect){card->x + 22, oy + oh + 14, ow, oh};
    math_opts[3] = (Rect){card->x + 42 + ow, oy + oh + 14, ow, oh};

    *b_us     = (Rect){card->x + 24, card->y + card->h - 68, 176, 54};
    *b_uk     = (Rect){card->x + 214, card->y + card->h - 68, 176, 54};
    *b_auto   = (Rect){card->x + card->w - 196, card->y + card->h - 68, 172, 54};
    *b_next_m = (Rect){w / 2 - 110, h - 66, 220, 56};
}

static void step_card(int dir) {
    g_flipped = 0;
    if (g_tab == 0 && g_word_count > 0) {
        g_word_idx = (g_word_idx + dir + g_word_count) % g_word_count;
        if (g_auto_speak) speak_word(g_words[g_word_idx].word, 2);
    } else if (g_tab == 1 && g_poem_count > 0) {
        g_poem_idx = (g_poem_idx + dir + g_poem_count) % g_poem_count;
    }
}

void flashcard_handle_event(AppState *st, const TouchEvent *ev) {
    if (g_tab < 2) {
        if (ev->type == TOUCH_SWIPE_LEFT) { step_card(1); st->need_redraw = 1; return; }
        if (ev->type == TOUCH_SWIPE_RIGHT) { step_card(-1); st->need_redraw = 1; return; }
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) {
        if (st->screen != SCREEN_FLASHCARD) sound_fx_stop();
        return;
    }

    Rect tabs[3], card, btns[4], mopts[4], b_us, b_uk, b_auto, b_next_m;
    get_fc_rects(tabs, &card, btns, mopts, &b_us, &b_uk, &b_auto, &b_next_m);

    for (int i = 0; i < 3; i++) {
        if (rect_contains(tabs[i], ev->x, ev->y)) {
            if (g_tab != i) sound_fx_stop();
            g_tab = i;
            g_flipped = 0;
            st->need_redraw = 1;
            return;
        }
    }

    if (g_tab == 0 && g_word_count > 0) {
        if (rect_contains(b_us, ev->x, ev->y)) {
            speak_word(g_words[g_word_idx].word, 2);
            st->need_redraw = 1;
            return;
        }
        if (rect_contains(b_uk, ev->x, ev->y)) {
            speak_word(g_words[g_word_idx].word, 1);
            st->need_redraw = 1;
            return;
        }
        if (rect_contains(b_auto, ev->x, ev->y)) {
            g_auto_speak = !g_auto_speak;
            st->need_redraw = 1;
            return;
        }
    }

    if (g_tab < 2) {
        if (rect_contains(btns[0], ev->x, ev->y)) { step_card(-1); st->need_redraw = 1; }
        else if (rect_contains(btns[1], ev->x, ev->y) || rect_contains(card, ev->x, ev->y)) {
            g_flipped = !g_flipped;
            st->need_redraw = 1;
        } else if (rect_contains(btns[2], ev->x, ev->y)) {
            if (g_tab == 0 && g_word_idx < MAX_WORDS && g_word_count > 0) {
                g_mastered_words[g_word_idx] ^= 1;
                if (g_mastered_words[g_word_idx] && !g_rewarded_words[g_word_idx]) {
                    g_rewarded_words[g_word_idx] = 1;
                    study_log_add(3);
                }
                save_fc_progress();
            } else if (g_tab == 1 && g_poem_idx < MAX_POEMS && g_poem_count > 0) {
                g_mastered_poems[g_poem_idx] ^= 1;
                if (g_mastered_poems[g_poem_idx] && !g_rewarded_poems[g_poem_idx]) {
                    g_rewarded_poems[g_poem_idx] = 1;
                    study_log_add(2);
                }
                save_fc_progress();
            }
            sound_fx_play(SFX_DING);
            st->need_redraw = 1;
        } else if (rect_contains(btns[3], ev->x, ev->y)) {
            step_card(1);
            st->need_redraw = 1;
        }
    } else {
        for (int i = 0; i < 4; i++) {
            if (rect_contains(mopts[i], ev->x, ev->y)) {
                if (g_math_pick < 0) {
                    g_math_pick = i;
                    g_math_total++;
                    if (g_math_opts[i] == g_math_ans) {
                        g_math_right++;
                        g_math_streak++;
                        study_log_add(1);
                        sound_fx_play(SFX_DING);
                    } else {
                        g_math_streak = 0;
                    }
                } else {
                    gen_math_question();
                }
                st->need_redraw = 1;
                return;
            }
        }
        if (rect_contains(b_next_m, ev->x, ev->y)) {
            gen_math_question();
            st->need_redraw = 1;
        }
    }
}

void flashcard_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "英语闪卡", 1);

    Rect tabs[3], card, btns[4], mopts[4], b_us, b_uk, b_auto, b_next_m;
    get_fc_rects(tabs, &card, btns, mopts, &b_us, &b_uk, &b_auto, &b_next_m);

    char t0[32], t1[32];
    snprintf(t0, sizeof(t0), "英语单词 (%d)", g_word_count);
    snprintf(t1, sizeof(t1), "诗词/背诵 (%d)", g_poem_count);
    const char *tnames[3] = {t0, t1, "心算口算"};
    ui_segmented((Rect){20, TOPBAR_H + 10, gfx_width() - 40, 50}, tnames, 3, g_tab, 17);

    ui_card(card, 0);

    if (g_tab == 0 && g_word_count > 0) {
        const WordCard *wc = &g_words[g_word_idx];
        int done = g_mastered_words[g_word_idx];
        char idx_s[64];
        snprintf(idx_s, sizeof(idx_s), "%d / %d  %s", g_word_idx + 1, g_word_count,
                 done ? "[已掌握]" : "点击卡片显示中文释义");
        gfx_draw_text(card.x + 22, card.y + 12, idx_s, 14, done ? COL_EMERALD : UI->muted);

        gfx_set_clip(card.x + 16, card.y + 36, card.w - 32, 56);
        gfx_draw_text_centered((Rect){card.x + 20, card.y + 38, card.w - 40, 52}, wc->word, 46, COL_TEXT);
        gfx_set_clip(card.x + 16, card.y + 92, card.w - 32, 32);
        gfx_draw_text_centered((Rect){card.x + 20, card.y + 94, card.w - 40, 28}, wc->phonetic, 21, COL_CYAN);
        gfx_reset_clip();

        if (g_flipped) {
            ui_hairline(card.x + 22, card.y + 124, card.w - 44);
            Rect mbox = {card.x + 26, card.y + 130, card.w - 52, 32};
            gfx_set_clip(mbox.x, mbox.y, mbox.w, mbox.h);
            gfx_draw_text_centered(mbox, wc->meaning, 20, UI->ink);
            gfx_reset_clip();
            Rect ebox = {card.x + 26, card.y + 164, card.w - 52, card.h - 236};
            if (ebox.h < 28) ebox.h = 28;
            gfx_set_clip(ebox.x, ebox.y, ebox.w, ebox.h);
            gfx_draw_text_page(ebox, wc->example, (int)strlen(wc->example), 0, 15, 4, COL_TEXT);
            gfx_reset_clip();
        } else {
            gfx_draw_text_centered((Rect){card.x + 20, card.y + 142, card.w - 40, 36},
                                   "[ 点击此处翻转查看释义与例句 ]", 21, COL_MUTED);
        }

        ui_btn(b_us, "美音朗读", UI_BTN_GHOST, 0, 17);
        ui_btn(b_uk, "英音朗读", UI_BTN_GHOST, 0, 17);
        ui_btn(b_auto, g_auto_speak ? "自动发音 开" : "自动发音 关",
               g_auto_speak ? UI_BTN_PRIMARY : UI_BTN_QUIET, 0, 16);
    } else if (g_tab == 1 && g_poem_count > 0) {
        const PoemCard *pc = &g_poems[g_poem_idx];
        int done = g_mastered_poems[g_poem_idx];
        char idx_s[48];
        snprintf(idx_s, sizeof(idx_s), "%d / %d  %s", g_poem_idx + 1, g_poem_count,
                 done ? "[已背诵]" : "点击卡片查看赏析");
        gfx_draw_text(card.x + 22, card.y + 14, idx_s, 14, done ? COL_EMERALD : UI->muted);

        gfx_set_clip(card.x + 16, card.y + 38, card.w - 32, 42);
        gfx_draw_text_centered((Rect){card.x + 20, card.y + 40, card.w - 40, 38}, pc->title, 30, UI->ink);
        gfx_set_clip(card.x + 16, card.y + 76, card.w - 32, 30);
        gfx_draw_text_centered((Rect){card.x + 20, card.y + 78, card.w - 40, 26}, pc->author, 15, UI->muted);
        gfx_reset_clip();

        if (!g_flipped) {
            Rect pbox = {card.x + 36, card.y + 116, card.w - 72, card.h - 130};
            gfx_set_clip(pbox.x, pbox.y, pbox.w, pbox.h);
            gfx_draw_text_page(pbox, pc->lines, (int)strlen(pc->lines), 0, 27, 12, COL_TEXT);
            gfx_reset_clip();
        } else {
            ui_hairline(card.x + 22, card.y + 112, card.w - 44);
            Rect mbox = {card.x + 38, card.y + 130, card.w - 76, card.h - 150};
            gfx_set_clip(mbox.x, mbox.y, mbox.w, mbox.h);
            gfx_draw_text_page(mbox, pc->meaning, (int)strlen(pc->meaning), 0, 23, 10, COL_EMERALD);
            gfx_reset_clip();
        }
    } else {
        char stat_s[80];
        snprintf(stat_s, sizeof(stat_s), "连对: %d   |   正确: %d / %d", g_math_streak, g_math_right, g_math_total);
        gfx_draw_text(card.x + 22, card.y + 12, stat_s, 14, UI->muted);

        const char ops[3] = {'+', '-', 'x'};
        char qstr[48];
        snprintf(qstr, sizeof(qstr), "%d  %c  %d  =  ?", g_math_a, ops[g_math_op], g_math_b);
        gfx_draw_text_centered((Rect){card.x + 20, card.y + 38, card.w - 40, 56}, qstr, 44, COL_TEXT);

        for (int i = 0; i < 4; i++) {
            int kind = UI_BTN_QUIET;
            if (g_math_pick >= 0) {
                if (g_math_opts[i] == g_math_ans) kind = UI_BTN_PRIMARY;
                else if (i == g_math_pick) kind = UI_BTN_DANGER;
            }
            char ostr[20];
            snprintf(ostr, sizeof(ostr), "%d", g_math_opts[i]);
            ui_btn(mopts[i], ostr, kind, 0, 30);
        }
    }

    if (g_tab < 2) {
        const char *blabels[4] = {"上一张", "翻转答案", "标记掌握", "下一张"};
        const int bkinds[4] = {UI_BTN_GHOST, UI_BTN_QUIET, UI_BTN_GHOST, UI_BTN_GHOST};
        for (int i = 0; i < 4; i++) ui_btn(btns[i], blabels[i], bkinds[i], 0, 17);
    } else {
        ui_btn(b_next_m, "下一题", UI_BTN_PRIMARY, 0, 19);
    }
}
