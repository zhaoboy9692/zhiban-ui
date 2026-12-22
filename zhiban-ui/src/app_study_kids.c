#include "apps.h"
#include "assets.h"
#include "kid_theme.h"
#include "sound_fx.h"
#include "voice_hud.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define STUDY_LOG_PATH "/mnt/udisk/study_log.conf"

/* ==================== 学习打卡与持久化 ==================== */
typedef struct {
    int today_date;
    int t_hanzi, t_math, t_poem, t_en;
    int tot_hanzi, tot_math, tot_poem, tot_en;
    int today_stars; /* 每日学习星星次数上限 10 */
} StudyLog;

static StudyLog g_log = {
    .today_date = 0,
    .t_hanzi = 2, .t_math = 3, .t_poem = 1, .t_en = 4,
    .tot_hanzi = 28, .tot_math = 35, .tot_poem = 12, .tot_en = 46,
    .today_stars = 0
};
static int g_log_loaded = 0;

static int study_today_ymd(void) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    return (tmv.tm_year + 1900) * 10000 + (tmv.tm_mon + 1) * 100 + tmv.tm_mday;
}

static void study_log_roll(void) {
    int today = study_today_ymd();
    if (g_log.today_date != today) {
        g_log.today_date = today;
        g_log.t_hanzi = 0;
        g_log.t_math = 0;
        g_log.t_poem = 0;
        g_log.t_en = 0;
        g_log.today_stars = 0;
    }
}

static void study_log_load(void) {
    if (g_log_loaded) return;
    g_log_loaded = 1;
    FILE *f = fopen(STUDY_LOG_PATH, "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        int v = 0;
        if (sscanf(line, "today_date=%d", &v) == 1) g_log.today_date = v;
        else if (sscanf(line, "t_hanzi=%d", &v) == 1) g_log.t_hanzi = v;
        else if (sscanf(line, "t_math=%d", &v) == 1) g_log.t_math = v;
        else if (sscanf(line, "t_poem=%d", &v) == 1) g_log.t_poem = v;
        else if (sscanf(line, "t_en=%d", &v) == 1) g_log.t_en = v;
        else if (sscanf(line, "tot_hanzi=%d", &v) == 1) g_log.tot_hanzi = v;
        else if (sscanf(line, "tot_math=%d", &v) == 1) g_log.tot_math = v;
        else if (sscanf(line, "tot_poem=%d", &v) == 1) g_log.tot_poem = v;
        else if (sscanf(line, "tot_en=%d", &v) == 1) g_log.tot_en = v;
        else if (sscanf(line, "today_stars=%d", &v) == 1) g_log.today_stars = v;
    }
    fclose(f);
    study_log_roll();
}

static void study_log_save(void) {
    FILE *f = fopen(STUDY_LOG_PATH, "w");
    if (!f) return;
    fprintf(f,
            "today_date=%d\nt_hanzi=%d\nt_math=%d\nt_poem=%d\nt_en=%d\n"
            "tot_hanzi=%d\ntot_math=%d\ntot_poem=%d\ntot_en=%d\ntoday_stars=%d\n",
            g_log.today_date, g_log.t_hanzi, g_log.t_math, g_log.t_poem, g_log.t_en,
            g_log.tot_hanzi, g_log.tot_math, g_log.tot_poem, g_log.tot_en, g_log.today_stars);
    fclose(f);
}

void study_log_add(int kind) {
    study_log_load();
    study_log_roll();
    if (kind == 0) { g_log.t_hanzi++; g_log.tot_hanzi++; }
    else if (kind == 1) { g_log.t_math++; g_log.tot_math++; }
    else if (kind == 2) { g_log.t_poem++; g_log.tot_poem++; }
    else if (kind == 3) { g_log.t_en++; g_log.tot_en++; }
    /* 学习激励：取消每日上限，每次打卡/答对大方奖励 +3 星星币！ */
    pet_add_stars(3);
    study_log_save();
}

void study_log_get(int *t_hanzi, int *t_math, int *t_poem, int *t_en,
                   int *tot_hanzi, int *tot_math, int *tot_poem, int *tot_en) {
    study_log_load();
    study_log_roll();
    if (t_hanzi)   *t_hanzi = g_log.t_hanzi;
    if (t_math)    *t_math = g_log.t_math;
    if (t_poem)    *t_poem = g_log.t_poem;
    if (t_en)      *t_en = g_log.t_en;
    if (tot_hanzi) *tot_hanzi = g_log.tot_hanzi;
    if (tot_math)  *tot_math = g_log.tot_math;
    if (tot_poem)  *tot_poem = g_log.tot_poem;
    if (tot_en)    *tot_en = g_log.tot_en;
}

static void url_enc(const char *src, char *dst, size_t cap) {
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

static void speak_zh(const char *text, const char *key) {
    if (voice_hud_is_session_busy() || !text || !text[0]) return;
#ifndef ZB_PREVIEW
    char enc[256], url[384], cache[160];
    url_enc(text, enc, sizeof(enc));
    snprintf(url, sizeof(url), "http://dict.youdao.com/dictvoice?audio=%s&le=zh", enc);
    snprintf(cache, sizeof(cache), "/mnt/udisk/tts_cache/st_%s.mp3", key);
    sound_fx_play_mp3_url(url, cache);
#else
    (void)key;
#endif
}

/* ==================== 120 个 3~6 岁高频核心启蒙汉字 ==================== */
typedef struct {
    const char *ch;
    const char *py;
    const char *words;
    const char *sent;
    const char *cat;
} HanziItem;

#define HANZI_COUNT 120
static const HanziItem g_hanzi[HANZI_COUNT] = {
    /* 数字 (12) */
    {"一", "yi", "一个 · 第一", "我有一个红苹果。", "数字"},
    {"二", "er", "二月 · 第二", "二月春风吹绿草。", "数字"},
    {"三", "san", "三月 · 三个", "天空飞过三只鸟。", "数字"},
    {"四", "si", "四季 · 四个", "一年有春夏秋冬四季。", "数字"},
    {"五", "wu", "五角星 · 五个", "夜空闪着五角星。", "数字"},
    {"六", "liu", "六月 · 六只", "六一儿童节真快乐。", "数字"},
    {"七", "qi", "七天 · 七彩", "雨后出现七彩虹。", "数字"},
    {"八", "ba", "八月 · 八颗", "八月桂花真香呀。", "数字"},
    {"九", "jiu", "九月 · 九朵", "花园开了九朵花。", "数字"},
    {"十", "shi", "十个 · 十足", "我有十根小手指。", "数字"},
    {"百", "bai", "一百 · 百合", "妈妈买了一束百合。", "数字"},
    {"千", "qian", "一千 · 秋千", "公园里荡高高秋千。", "数字"},
    /* 自然 (28) */
    {"日", "ri", "日出 · 太阳日", "红日慢慢升起来了。", "自然"},
    {"月", "yue", "月亮 · 月牙", "弯弯的月亮挂天边。", "自然"},
    {"星", "xing", "星星 · 星空", "小星星眨着亮眼睛。", "自然"},
    {"云", "yun", "白云 · 乌云", "天上飘着棉花糖白云。", "自然"},
    {"风", "feng", "春风 · 大风", "微风轻轻吹过脸颊。", "自然"},
    {"雨", "yu", "小雨 · 雨伞", "下雨啦快撑起小花伞。", "自然"},
    {"雪", "xue", "下雪 · 雪人", "我们一起堆白雪人。", "自然"},
    {"霜", "shuang", "冰霜 · 霜降", "冬天早上草上有白霜。", "自然"},
    {"电", "dian", "闪电 · 电视", "打雷时天空有闪电。", "自然"},
    {"雷", "lei", "打雷 · 雷雨", "轰隆隆天空打雷啦。", "自然"},
    {"山", "shan", "大山 · 上山", "远远的山像绿色的画。", "自然"},
    {"水", "shui", "喝水 · 流水", "每天要多喝温开水。", "自然"},
    {"火", "huo", "红火 · 火车", "呜呜小火车开来啦。", "自然"},
    {"土", "tu", "泥土 · 土地", "小种子睡在泥土里。", "自然"},
    {"石", "shi", "石头 · 宝石", "小溪边有圆圆的石头。", "自然"},
    {"田", "tian", "田野 · 种田", "金黄色的稻田真美。", "自然"},
    {"禾", "he", "禾苗 · 稻禾", "小禾苗喝雨水长高。", "自然"},
    {"木", "mu", "木头 · 积木", "我用积木搭大城堡。", "自然"},
    {"林", "lin", "树林 · 竹林", "大熊猫住在绿竹林。", "自然"},
    {"森", "sen", "森林 · 森森", "大森林里有很多小动物。", "自然"},
    {"花", "hua", "红花 · 花朵", "小蜜蜂去花朵采蜜。", "自然"},
    {"草", "cao", "小草 · 草地", "我们在绿草地上奔跑。", "自然"},
    {"树", "shu", "大树 · 树叶", "小鸟在大树上唱歌。", "自然"},
    {"叶", "ye", "叶子 · 绿叶", "秋天树叶变黄飘落。", "自然"},
    {"竹", "zhu", "竹子 · 竹叶", "熊猫最爱吃嫩绿竹子。", "自然"},
    {"河", "he", "小河 · 河水", "小鱼在清澈小河里游。", "自然"},
    {"海", "hai", "大海 · 海浪", "蓝蓝的大海真宽广。", "自然"},
    {"天", "tian", "蓝天 · 今天", "今天天气晴朗真好。", "自然"},
    /* 身体 (16) */
    {"人", "ren", "大人 · 好人", "大家都是爱学习的人。", "身体"},
    {"口", "kou", "门口 · 开口", "宝宝大口大口吃饭。", "身体"},
    {"目", "mu", "目光 · 题目", "护眼让双目明亮。", "身体"},
    {"耳", "er", "耳朵 · 木耳", "小兔子有长长的耳朵。", "身体"},
    {"手", "shou", "小手 · 拍手", "饭前便后要洗小手。", "身体"},
    {"足", "zu", "足球 · 手足", "哥哥在草坪踢足球。", "身体"},
    {"心", "xin", "开心 · 爱心", "每天都要开开心心。", "身体"},
    {"牙", "ya", "刷牙 · 牙齿", "早晚都要认真刷牙。", "身体"},
    {"发", "fa", "头发 · 发现", "姐姐梳着长长的头发。", "身体"},
    {"面", "mian", "面条 · 笑面", "妈妈煮了香香的面条。", "身体"},
    {"头", "tou", "点头 · 抬头", "抬头看看蓝天白云。", "身体"},
    {"身", "shen", "身体 · 身边", "多运动让身体棒棒。", "身体"},
    {"脚", "jiao", "小脚 · 脚步", "光着小脚踩软软沙子。", "身体"},
    {"鼻", "bi", "鼻子 · 鼻尖", "小狗用鼻子闻香味。", "身体"},
    {"舌", "she", "舌头 · 口舌", "尝一尝西瓜真甜。", "身体"},
    {"眉", "mei", "眉毛 · 眉眼", "妹妹笑起来眉眼弯弯。", "身体"},
    /* 动物 (20) */
    {"猫", "mao", "小猫 · 熊猫", "小猫开着黄色小飞机。", "动物"},
    {"狗", "gou", "小狗 · 奶糖狗", "小狗摇尾巴欢迎你。", "动物"},
    {"熊", "xiong", "熊猫 · 小熊", "圆滚滚的大熊猫真萌。", "动物"},
    {"鸟", "niao", "小鸟 · 飞鸟", "早起的小鸟叽叽叫。", "动物"},
    {"鱼", "yu", "小鱼 · 金鱼", "小金鱼吹着白泡泡。", "动物"},
    {"虫", "chong", "小虫 · 萤火虫", "萤火虫提着小灯笼。", "动物"},
    {"马", "ma", "小马 · 马车", "小马哒哒哒跑得快。", "动物"},
    {"牛", "niu", "小牛 · 牛奶", "早上一杯热牛奶。", "动物"},
    {"羊", "yang", "小羊 · 羊毛", "小羊在草地上吃青草。", "动物"},
    {"兔", "tu", "小兔 · 白兔", "小白兔蹦蹦跳跳真可爱。", "动物"},
    {"鸡", "ji", "小鸡 · 公鸡", "大公鸡喔喔叫天亮啦。", "动物"},
    {"鸭", "ya", "小鸭 · 鸭子", "小黄鸭在水里游呀游。", "动物"},
    {"鹅", "e", "白鹅 · 咏鹅", "白鹅红掌拨清波。", "动物"},
    {"猪", "zhu", "小猪 · 胖猪", "粉红色的小猪爱洗澡。", "动物"},
    {"鹿", "lu", "小鹿 · 长颈鹿", "长颈鹿有高高的脖子。", "动物"},
    {"虎", "hu", "老虎 · 小虎", "小老虎真威风呀。", "动物"},
    {"象", "xiang", "大象 · 象鼻", "大象有长长的鼻子。", "动物"},
    {"猴", "hou", "小猴 · 猴子", "小猴子爬树摘桃子。", "动物"},
    {"蛙", "wa", "青蛙 · 蛙叫", "小青蛙呱呱叫捉害虫。", "动物"},
    {"蝶", "die", "蝴蝶 · 彩蝶", "彩色蝴蝶在花丛飞舞。", "动物"},
    /* 生活 (44) */
    {"大", "da", "大人 · 大海", "大大的西瓜真甜呀。", "生活"},
    {"小", "xiao", "小手 · 小孩", "小小的蚂蚁排成队。", "生活"},
    {"上", "shang", "上学 · 早上", "早上起来先刷牙。", "生活"},
    {"下", "xia", "下雨 · 下楼", "下楼散步呼吸新鲜空气。", "生活"},
    {"左", "zuo", "左手 · 左边", "左手画圆右手画方。", "生活"},
    {"右", "you", "右手 · 右边", "过马路看看左右两边。", "生活"},
    {"中", "zhong", "中间 · 中国", "我爱美丽的祖国。", "生活"},
    {"多", "duo", "很多 · 多少", "天上的星星数不清多少。", "生活"},
    {"少", "shao", "多少 · 很少", "少吃糖果保护牙齿。", "生活"},
    {"来", "lai", "回来 · 起来", "欢迎小朋友来我家玩。", "生活"},
    {"去", "qu", "回去 · 去玩", "周末去公园放风筝。", "生活"},
    {"出", "chu", "日出 · 出来", "太阳从东边升出来。", "生活"},
    {"入", "ru", "入口 · 进入", "从游乐园入口进去。", "生活"},
    {"开", "kai", "开心 · 开门", "每天都开开心心成长。", "生活"},
    {"关", "guan", "关门 · 关心", "出门记得关好小灯。", "生活"},
    {"爸", "ba", "爸爸 · 好爸爸", "爸爸陪我搭高高积木。", "生活"},
    {"妈", "ma", "妈妈 · 好妈妈", "妈妈给我讲睡前故事。", "生活"},
    {"我", "wo", "我们 · 我爱", "我爱爸爸妈妈和老师。", "生活"},
    {"你", "ni", "你好 · 你们", "见到朋友要说你好。", "生活"},
    {"他", "ta", "他们 · 他人", "我们和大家友好相处。", "生活"},
    {"好", "hao", "很好 · 你好", "今天又是美好的一天。", "生活"},
    {"爱", "ai", "爱心 · 热爱", "我爱画画也爱唱歌。", "生活"},
    {"家", "jia", "回家 · 大家", "温暖的家最舒服。", "生活"},
    {"门", "men", "大门 · 开门", "敲敲门再走进房间。", "生活"},
    {"床", "chuang", "小床 · 起床", "小宝宝自己整理小床。", "生活"},
    {"书", "shu", "看书 · 绘本", "睡前最喜欢看绘本书。", "生活"},
    {"画", "hua", "画画 · 彩色画", "我用蜡笔画了一座彩虹。", "生活"},
    {"歌", "ge", "唱歌 · 儿歌", "大家一起欢快唱儿歌。", "生活"},
    {"球", "qiu", "气球 · 足球", "彩色气球飞上蓝天。", "生活"},
    {"车", "che", "汽车 · 火车", "嘟嘟小汽车礼让行人。", "生活"},
    {"船", "chuan", "小船 · 纸船", "小纸船在水面上漂呀漂。", "生活"},
    {"飞", "fei", "飞机 · 飞翔", "小飞机在云朵里飞翔。", "生活"},
    {"米", "mi", "大米 · 米饭", "白白的米饭香喷喷。", "生活"},
    {"果", "guo", "苹果 · 水果", "多吃新鲜水果身体好。", "生活"},
    {"瓜", "gua", "西瓜 · 南瓜", "夏天吃冰凉甜西瓜。", "生活"},
    {"豆", "dou", "红豆 · 豆子", "碗里有圆圆的小红豆。", "生活"},
    {"茶", "cha", "喝茶 · 茶杯", "请爷爷喝一杯热茶。", "生活"},
    {"衣", "yi", "衣服 · 毛衣", "天气变凉快穿上小毛衣。", "生活"},
    {"鞋", "xie", "小鞋 · 穿鞋", "自己学会穿好小鞋子。", "生活"},
    {"帽", "mao", "帽子 · 小帽", "出门戴上可爱太阳帽。", "生活"},
    {"灯", "deng", "台灯 · 星星灯", "夜里亮起温暖小台灯。", "生活"},
    {"笑", "xiao", "微笑 · 哈哈笑", "宝宝笑起来像小太阳。", "生活"},
    {"早", "zao", "早上 · 早睡", "早睡早起身体最棒。", "生活"},
    {"晚", "wan", "晚上 · 晚安", "晚上和月亮说声晚安。", "生活"}
};

/* ==================== 36 首经典必背古诗 ==================== */
typedef struct {
    const char *title;
    const char *author;
    const char *l1;
    const char *l2;
    const char *l3;
    const char *l4;
    const char *hint;
} PoemItem;

#define POEM_COUNT 36
static const PoemItem g_poems[POEM_COUNT] = {
    {"咏鹅", "唐·骆宾王", "鹅，鹅，鹅，", "曲项向天歌。", "白毛浮绿水，", "红掌拨清波。", "白白的大鹅在水里快乐划水唱歌！"},
    {"静夜思", "唐·李白", "床前明月光，", "疑是地上霜。", "举头望明月，", "低头思故乡。", "夜晚看着明亮的月亮想念家里的亲人。"},
    {"春晓", "唐·孟浩然", "春眠不觉晓，", "处处闻啼鸟。", "夜来风雨声，", "花落知多少。", "春天早上听到到处是小鸟欢快的叫声。"},
    {"悯农", "唐·李绅", "锄禾日当午，", "汗滴禾下土。", "谁知盘中餐，", "粒粒皆辛苦。", "每一粒白米饭都来之不易，要爱惜粮食哦！"},
    {"画", "唐·王维", "远看山有色，", "近听水无声。", "春去花还在，", "人来鸟不惊。", "这是一幅永远不会褪色的美丽山水画！"},
    {"寻隐者不遇", "唐·贾岛", "松下问童子，", "言师采药去。", "只在此山中，", "云深不知处。", "小朋友说师父就在云雾缭绕的大山里采药。"},
    {"登鹳雀楼", "唐·王之涣", "白日依山尽，", "黄河入海流。", "欲穷千里目，", "更上一层楼。", "想看到更远的风景，就要勇敢再上一层楼！"},
    {"望庐山瀑布", "唐·李白", "日照香炉生紫烟，", "遥看瀑布挂前川。", "飞流直下三千尺，", "疑是银河落九天。", "高高的瀑布飞流下来，像天空的银河一样壮观！"},
    {"早发白帝城", "唐·李白", "朝辞白帝彩云间，", "千里江陵一日还。", "两岸猿声啼不住，", "轻舟已过万重山。", "小船顺着水流飞快前行，转眼穿过好多大山！"},
    {"绝句", "唐·杜甫", "两个黄鹂鸣翠柳，", "一行白鹭上青天。", "窗含西岭千秋雪，", "门泊东吴万里船。", "黄鹂、翠柳、白鹭、青天，像一幅五彩画卷。"},
    {"村居", "清·高鼎", "草长莺飞二月天，", "拂堤杨柳醉春烟。", "儿童散学归来早，", "忙趁东风放纸鸢。", "春风暖暖，小朋友们早早出来放风筝啦！"},
    {"小池", "宋·杨万里", "泉眼无声惜细流，", "树阴照水爱晴柔。", "小荷才露尖尖角，", "早有蜻蜓立上头。", "刚冒出的小荷叶尖上停着一只可爱小蜻蜓。"},
    {"池上", "唐·白居易", "小娃撑小艇，", "偷采白莲回。", "不解藏踪迹，", "浮萍一道开。", "小娃娃偷偷划船采莲蓬，留下一道水路。"},
    {"所见", "清·袁枚", "牧童骑黄牛，", "歌声振林樾。", "意欲捕鸣蝉，", "忽然闭口立。", "骑牛唱歌的小朋友突然停下来想捉蝉儿。"},
    {"江雪", "唐·柳宗元", "千山鸟飞绝，", "万径人踪灭。", "孤舟蓑笠翁，", "独钓寒江雪。", "白雪茫茫的大江上，老爷爷安静地垂钓。"},
    {"梅花", "宋·王安石", "墙角数枝梅，", "凌寒独自开。", "遥知不是雪，", "为有暗香来。", "冬天寒风里，梅花开得真香真勇敢！"},
    {"鹿柴", "唐·王维", "空山不见人，", "但闻人语响。", "返景入深林，", "复照青苔上。", "夕阳穿过安静的树林，洒在绿绿青苔上。"},
    {"相思", "唐·王维", "红豆生南国，", "春来发几枝。", "愿君多采撷，", "此物最相思。", "红彤彤的小豆子代表着满满的思念和爱。"},
    {"回乡偶书", "唐·贺知章", "少小离家老大回，", "乡音无改鬓毛衰。", "儿童相见不相识，", "笑问客从何处来。", "老爷爷回到故乡，小朋友们笑着问他从哪来。"},
    {"赠汪伦", "唐·李白", "李白乘舟将欲行，", "忽闻岸上踏歌声。", "桃花潭水深千尺，", "不及汪伦送我情。", "好朋友汪伦踏着歌声来送别，情谊真深！"},
    {"黄鹤楼送孟浩然之广陵", "唐·李白", "故人西辞黄鹤楼，", "烟花三月下扬州。", "孤帆远影碧空尽，", "唯见长江天际流。", "目送好朋友的小船越走越远直到消失在天边。"},
    {"枫桥夜泊", "唐·张继", "月落乌啼霜满天，", "江枫渔火对愁眠。", "姑苏城外寒山寺，", "夜半钟声到客船。", "半夜的寺庙钟声远远飘到了小船上。"},
    {"游子吟", "唐·孟郊", "慈母手中线，", "游子身上衣。", "临行密密缝，", "意恐迟迟归。", "妈妈一针一线缝衣服，满满都是对宝宝的爱。"},
    {"清明", "唐·杜牧", "清明时节雨纷纷，", "路上行人欲断魂。", "借问酒家何处有，", "牧童遥指杏花村。", "细雨蒙蒙的清明节，小牧童指向杏花村。"},
    {"江南", "汉乐府", "江南可采莲，", "莲叶何田田。", "鱼戏莲叶间，", "鱼戏莲叶东南西北。", "小鱼儿在圆圆的荷叶下面开心地捉迷藏！"},
    {"敕勒歌", "北朝民歌", "敕勒川，阴山下。", "天似穹庐，笼盖四野。", "天苍苍，野茫茫，", "风吹草低见牛羊。", "大草原蓝蓝的天空下，风吹过露出好多牛羊。"},
    {"风", "唐·李峤", "解落三秋叶，", "能开二月花。", "过江千尺浪，", "入竹万竿斜。", "看不见的风儿真神奇，能吹落秋叶也能吹开花！"},
    {"山行", "唐·杜牧", "远上寒山石径斜，", "白云生处有人家。", "停车坐爱枫林晚，", "霜叶红于二月花。", "秋天的红枫叶比春天的花儿还要鲜艳美丽！"},
    {"九月九日忆山东兄弟", "唐·王维", "独在异乡为异客，", "每逢佳节倍思亲。", "遥知兄弟登高处，", "遍插茱萸少一人。", "过节的时候大家都会格外想念家里的亲人。"},
    {"凉州词", "唐·王翰", "葡萄美酒夜光杯，", "欲饮琵琶马上催。", "醉卧沙场君莫笑，", "古来征战几人回。", "边关月夜，战士们豪迈地举起夜光杯。"},
    {"出塞", "唐·王昌龄", "秦时明月汉时关，", "万里长征人未还。", "但使龙城飞将在，", "不教胡马度阴山。", "古今明月照耀着保卫家园的勇敢战士。"},
    {"芙蓉楼送辛渐", "唐·王昌龄", "寒雨连江夜入吴，", "平明送客楚山孤。", "洛阳亲友如相问，", "一片冰心在玉壶。", "我的心像玉壶里的冰一样纯洁透明。"},
    {"饮湖上初晴后雨", "宋·苏轼", "水光潋滟晴方好，", "山色空蒙雨亦奇。", "欲把西湖比西子，", "淡妆浓抹总相宜。", "西湖无论是晴天还是雨天都像仙女一样美！"},
    {"惠崇春江晚景", "宋·苏轼", "竹外桃花三两枝，", "春江水暖鸭先知。", "蒌蒿满地芦芽短，", "正是河豚欲上时。", "江水变暖和了，小鸭子第一个游下水知道啦！"},
    {"题西林壁", "宋·苏轼", "横看成岭侧成峰，", "远近高低各不同。", "不识庐山真面目，", "只缘身在此山中。", "从不同的角度看大山，看到的风景完全不一样！"},
    {"元日", "宋·王安石", "爆竹声中一岁除，", "春风送暖入屠苏。", "千门万户曈曈日，", "总把新桃换旧符。", "噼里啪啦放鞭炮贴春联，快快乐乐迎新年啦！"}
};

/* ==================== 页面状态 ==================== */
static int g_hz_idx = 0, g_hz_quiz = 0, g_hz_opts[4] = {0, 1, 2, 3}, g_hz_ans = 0;
static int g_math_mode = 0; /* 0=启蒙点数(10以内), 1=凑十法引导(20以内) */
static int g_ma = 3, g_mb = 4, g_m_ans = 7, g_m_opts[4] = {5, 7, 8, 9};
static int g_m_show_tip = 1;
static int g_pm_idx = 0, g_pm_quiz = 0, g_pm_opts[4] = {0, 1, 2, 3}, g_pm_ans = 0;
static char g_toast[64] = "";
static int g_toast_ok = 0;

static void make_hanzi_quiz(void) {
    g_hz_ans = rand() % 4;
    g_hz_opts[g_hz_ans] = g_hz_idx;
    for (int i = 0; i < 4; i++) {
        if (i == g_hz_ans) continue;
        int p = rand() % HANZI_COUNT;
        while (p == g_hz_idx) p = rand() % HANZI_COUNT;
        g_hz_opts[i] = p;
    }
}

static void make_math_q(void) {
    if (g_math_mode == 0) {
        g_ma = 1 + (rand() % 5);
        g_mb = 1 + (rand() % 5);
    } else {
        /* 20 以内进位加法（凑十法经典题） */
        g_ma = 7 + (rand() % 3); /* 7, 8, 9 */
        int need = 10 - g_ma;
        g_mb = need + 1 + (rand() % (9 - need));
        if (g_ma + g_mb > 18) g_mb = 18 - g_ma;
    }
    g_m_ans = g_ma + g_mb;
    int pos = rand() % 4;
    for (int i = 0; i < 4; i++) {
        if (i == pos) g_m_opts[i] = g_m_ans;
        else {
            int v = g_m_ans + (i - pos) * (rand() % 2 ? 1 : 2);
            if (v <= 0 || v == g_m_ans) v = g_m_ans + i + 1;
            g_m_opts[i] = v;
        }
    }
    g_toast[0] = '\0';
}

static void make_poem_quiz(void) {
    g_pm_ans = rand() % 4;
    g_pm_opts[g_pm_ans] = g_pm_idx;
    for (int i = 0; i < 4; i++) {
        if (i == g_pm_ans) continue;
        int p = rand() % POEM_COUNT;
        while (p == g_pm_idx) p = rand() % POEM_COUNT;
        g_pm_opts[i] = p;
    }
}

void study_kids_init(void) {
    study_log_load();
    g_ma = 8; g_mb = 5; g_m_ans = 13;
    g_m_opts[0] = 12; g_m_opts[1] = 13; g_m_opts[2] = 14; g_m_opts[3] = 15;
    make_hanzi_quiz();
    make_poem_quiz();
}

#ifdef ZB_PREVIEW
void study_kids_preview_math_ten(void) {
    g_math_mode = 1;
    g_m_show_tip = 1;
    g_ma = 8; g_mb = 5; g_m_ans = 13;
    g_m_opts[0] = 12; g_m_opts[1] = 13; g_m_opts[2] = 14; g_m_opts[3] = 15;
}
#endif

static void draw_study_topbar(const AppState *st, const char *title) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_fill_rect(0, 0, 800, 70, rgb565(255, 255, 255));
    gfx_fill_rect(0, 69, 800, 2, kt->topbar_line);

    Rect b_back = {16, 12, 108, 46};
    gfx_fill_round_rect(b_back.x, b_back.y, b_back.w, b_back.h, 23, kt->back_btn);
    gfx_draw_text_centered(b_back, "‹ 返回", 20, rgb565(255, 255, 255));

    gfx_draw_text_centered((Rect){160, 12, 460, 46}, title, 27, kt->title_ink);

    Rect sp = {630, 12, 154, 46};
    gfx_fill_round_rect(sp.x, sp.y, sp.w, sp.h, 23, kt->star_bg);
    char sb[32];
    snprintf(sb, sizeof(sb), "星星: %d", pet_get_stars());
    gfx_draw_text_centered(sp, sb, 18, kt->star_fg);
}

/* ---------- 1. 趣味识字（米字格大字 + 听读音 + 测验） ---------- */
static void draw_tianzige(int x, int y, int sz, uint16_t border, uint16_t line_col) {
    gfx_fill_round_rect(x, y, sz, sz, 18, rgb565(255, 255, 255));
    gfx_stroke_round_rect(x, y, sz, sz, 18, 3, border);
    /* 虚线十字 + 对角米字格 */
    for (int i = 10; i < sz - 10; i += 14) {
        gfx_fill_rect(x + i, y + sz / 2, 7, 1, line_col);
        gfx_fill_rect(x + sz / 2, y + i, 1, 7, line_col);
    }
    for (int i = 14; i < sz - 14; i += 16) {
        gfx_fill_rect(x + i, y + i, 3, 3, line_col);
        gfx_fill_rect(x + sz - i, y + i, 3, 3, line_col);
    }
}

static void render_hanzi(const AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_clear(kt->page_bg);
    draw_study_topbar(st, "趣味识字");
    const HanziItem *it = &g_hanzi[g_hz_idx];

    if (!g_hz_quiz) {
        /* 左侧米字格 + 拼音 */
        draw_tianzige(46, 128, 224, kt->accent, kt->card_border);
        gfx_draw_text_centered((Rect){46, 86, 224, 34}, it->py, 26, kt->accent);
        gfx_draw_text_centered((Rect){46, 168, 224, 140}, it->ch, 96, kt->title_ink);

        char pg[32];
        snprintf(pg, sizeof(pg), "%s  ·  %d / %d", it->cat, g_hz_idx + 1, HANZI_COUNT);
        gfx_draw_text_centered((Rect){46, 362, 224, 28}, pg, 16, kt->sub_ink);

        /* 右侧卡片：组词 + 例句 */
        Rect rc = {300, 98, 464, 256};
        gfx_fill_round_rect(rc.x, rc.y, rc.w, rc.h, 24, rgb565(255, 255, 255));
        gfx_stroke_round_rect(rc.x, rc.y, rc.w, rc.h, 24, 2, kt->card_border);
        gfx_draw_text_bold(rc.x + 28, rc.y + 28, "常用组词", 19, kt->accent);
        gfx_draw_text_bold(rc.x + 28, rc.y + 66, it->words, 28, kt->title_ink);
        gfx_fill_rect(rc.x + 28, rc.y + 124, rc.w - 56, 2, kt->topbar_line);
        gfx_draw_text_bold(rc.x + 28, rc.y + 144, "童趣例句", 19, kt->confirm);
        gfx_draw_text(rc.x + 28, rc.y + 186, it->sent, 22, kt->title_ink);

        /* 底部操作行 */
        Rect b_prev = {46, 398, 136, 56};
        Rect b_say  = {198, 398, 184, 56};
        Rect b_quiz = {398, 398, 214, 56};
        Rect b_next = {628, 398, 136, 56};
        gfx_fill_round_rect(b_prev.x, b_prev.y, b_prev.w, b_prev.h, 22, rgb565(255, 255, 255));
        gfx_stroke_round_rect(b_prev.x, b_prev.y, b_prev.w, b_prev.h, 22, 2, kt->card_border);
        gfx_draw_text_centered(b_prev, "‹ 上一字", 19, kt->title_ink);

        gfx_fill_round_rect(b_say.x, b_say.y, b_say.w, b_say.h, 22, kt->accent);
        gfx_draw_text_centered(b_say, "听读音", 21, rgb565(255, 255, 255));

        gfx_fill_round_rect(b_quiz.x, b_quiz.y, b_quiz.w, b_quiz.h, 22, kt->confirm);
        gfx_draw_text_centered(b_quiz, "听音选字测验", 19, rgb565(255, 255, 255));

        gfx_fill_round_rect(b_next.x, b_next.y, b_next.w, b_next.h, 22, rgb565(255, 255, 255));
        gfx_stroke_round_rect(b_next.x, b_next.y, b_next.w, b_next.h, 22, 2, kt->card_border);
        gfx_draw_text_centered(b_next, "下一字 ›", 19, kt->title_ink);
    } else {
        char qbuf[80];
        snprintf(qbuf, sizeof(qbuf), "找一找读「%s」的字！（提示：%s）", it->py, it->words);
        gfx_draw_text_centered((Rect){30, 88, 740, 42}, qbuf, 23, kt->title_ink);

        for (int i = 0; i < 4; i++) {
            Rect cr = {56 + i * 176, 162, 156, 178};
            gfx_fill_round_rect(cr.x, cr.y + 4, cr.w, cr.h, 24, kt->card_shadow);
            gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 24, rgb565(255, 255, 255));
            gfx_stroke_round_rect(cr.x, cr.y, cr.w, cr.h, 24, 2, kt->accent);
            gfx_draw_text_centered(cr, g_hanzi[g_hz_opts[i]].ch, 78, kt->title_ink);
        }
        if (g_toast[0]) {
            gfx_draw_text_centered((Rect){100, 356, 600, 32}, g_toast, 21,
                                   g_toast_ok ? kt->confirm : rgb565(222, 68, 86));
        }
        Rect b_say = {170, 398, 220, 56};
        Rect b_back_l = {410, 398, 220, 56};
        gfx_fill_round_rect(b_say.x, b_say.y, b_say.w, b_say.h, 22, kt->accent);
        gfx_draw_text_centered(b_say, "再听读音", 20, rgb565(255, 255, 255));
        gfx_fill_round_rect(b_back_l.x, b_back_l.y, b_back_l.w, b_back_l.h, 22, rgb565(255, 255, 255));
        gfx_stroke_round_rect(b_back_l.x, b_back_l.y, b_back_l.w, b_back_l.h, 22, 2, kt->card_border);
        gfx_draw_text_centered(b_back_l, "返回认字卡片", 19, kt->title_ink);
    }
}

/* ---------- 2. 趣味数学 & 凑十法引导 ---------- */
static void render_math(const AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_clear(kt->page_bg);
    draw_study_topbar(st, "趣味数学");

    /* 顶部双模式切换 */
    Rect m0 = {152, 82, 238, 46};
    Rect m1 = {410, 82, 238, 46};
    gfx_fill_round_rect(m0.x, m0.y, m0.w, m0.h, 23, g_math_mode == 0 ? kt->accent : rgb565(255, 255, 255));
    gfx_draw_text_centered(m0, "启蒙点数 (10以内)", 18, g_math_mode == 0 ? rgb565(255, 255, 255) : kt->title_ink);
    gfx_fill_round_rect(m1.x, m1.y, m1.w, m1.h, 23, g_math_mode == 1 ? kt->accent : rgb565(255, 255, 255));
    gfx_draw_text_centered(m1, "凑十法引导 (20以内)", 18, g_math_mode == 1 ? rgb565(255, 255, 255) : kt->title_ink);

    /* 主算式卡片 */
    Rect card = {44, 140, 712, 218};
    gfx_fill_round_rect(card.x, card.y, card.w, card.h, 26, rgb565(255, 255, 255));
    gfx_stroke_round_rect(card.x, card.y, card.w, card.h, 26, 2, kt->card_border);

    char eq[32];
    snprintf(eq, sizeof(eq), "%d  +  %d  =  ?", g_ma, g_mb);
    gfx_draw_text_centered((Rect){card.x, card.y + 10, card.w, 60}, eq, 48, kt->title_ink);

    if (g_math_mode == 0) {
        /* 两组彩色小圆点自适应居中排列，中间留足 + 号空隙不重叠 */
        int step = (g_ma + g_mb > 10) ? 28 : 34;
        int r = (g_ma + g_mb > 10) ? 10 : 12;
        int gap_plus = 44;
        int total_w = g_ma * step + gap_plus + g_mb * step;
        int sx = 400 - total_w / 2;
        for (int i = 0; i < g_ma; i++) {
            gfx_fill_circle(sx + i * step + r, 266, r, rgb565(255, 102, 128));
        }
        int px = sx + g_ma * step;
        gfx_draw_text_centered((Rect){px, 246, gap_plus, 40}, "+", 28, kt->sub_ink);
        int bx = px + gap_plus;
        for (int i = 0; i < g_mb; i++) {
            gfx_fill_circle(bx + i * step + r, 266, r, rgb565(56, 178, 252));
        }
        gfx_draw_text_centered((Rect){card.x, 304, card.w, 30}, "数一数一共有多少颗彩色小糖豆呀？", 18, kt->sub_ink);
    } else if (g_m_show_tip) {
        /* 凑十法拆解可视化图解：如 8 + 5 -> 5 拆成 2 + 3，框出 8 + 2 = 10，再 10 + 3 = 13 */
        int p1 = 10 - g_ma;
        int p2 = g_mb - p1;

        /* 拆解分支线 */
        gfx_draw_line(396, 214, 344, 248, 3, kt->accent);
        gfx_draw_line(426, 214, 476, 248, 3, kt->accent);

        /* 左凑十高亮框 */
        Rect box10 = {152, 248, 224, 52};
        gfx_fill_round_rect(box10.x, box10.y, box10.w, box10.h, 18, kt->key_fn_bg);
        gfx_stroke_round_rect(box10.x, box10.y, box10.w, box10.h, 18, 2, kt->accent);
        char s1[48];
        snprintf(s1, sizeof(s1), "%d + %d = 10", g_ma, p1);
        gfx_draw_text_centered(box10, s1, 24, kt->accent);

        /* 右边剩余部分圆徽章 */
        Rect box_r = {442, 248, 72, 52};
        gfx_fill_round_rect(box_r.x, box_r.y, box_r.w, box_r.h, 18, rgb565(255, 240, 212));
        gfx_stroke_round_rect(box_r.x, box_r.y, box_r.w, box_r.h, 18, 2, rgb565(255, 176, 48));
        char s2[16];
        snprintf(s2, sizeof(s2), "%d", p2);
        gfx_draw_text_centered(box_r, s2, 24, rgb565(204, 114, 12));

        /* 第二步汇总公式 */
        char s3[64];
        snprintf(s3, sizeof(s3), "凑十法：先算 %d + %d = 10，再算 10 + %d = ?", g_ma, p1, p2);
        gfx_draw_text_centered((Rect){card.x, 312, card.w, 32}, s3, 19, kt->confirm);
    }

    if (g_toast[0]) {
        gfx_draw_text_centered((Rect){100, 360, 600, 26}, g_toast, 18,
                               g_toast_ok ? kt->confirm : rgb565(222, 68, 86));
    }

    /* 下方 4 个大数字选项按钮 */
    for (int i = 0; i < 4; i++) {
        Rect br = {64 + i * 176, 392, 148, 66};
        gfx_fill_round_rect(br.x, br.y + 3, br.w, br.h, 22, kt->card_shadow);
        gfx_fill_round_rect(br.x, br.y, br.w, br.h, 22, rgb565(255, 255, 255));
        gfx_stroke_round_rect(br.x, br.y, br.w, br.h, 22, 2, kt->accent);
        char nb[16];
        snprintf(nb, sizeof(nb), "%d", g_m_opts[i]);
        gfx_draw_text_centered(br, nb, 32, kt->title_ink);
    }
}

/* ---------- 3. 古诗跟背与接龙 ---------- */
static void render_poem(const AppState *st) {
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_clear(kt->page_bg);
    draw_study_topbar(st, "古诗跟背与接龙");
    const PoemItem *p = &g_poems[g_pm_idx];

    Rect card = {44, 88, 712, 294};
    gfx_fill_round_rect(card.x, card.y, card.w, card.h, 26, rgb565(255, 255, 255));
    gfx_stroke_round_rect(card.x, card.y, card.w, card.h, 26, 2, kt->card_border);

    if (!g_pm_quiz) {
        char head[96];
        snprintf(head, sizeof(head), "《%s》   %s", p->title, p->author);
        gfx_draw_text_centered((Rect){card.x, card.y + 18, card.w, 38}, head, 25, kt->accent);

        gfx_draw_text_centered((Rect){card.x, card.y + 72, card.w, 38}, p->l1, 28, kt->title_ink);
        gfx_draw_text_centered((Rect){card.x, card.y + 114, card.w, 38}, p->l2, 28, kt->title_ink);
        gfx_draw_text_centered((Rect){card.x, card.y + 156, card.w, 38}, p->l3, 28, kt->title_ink);
        gfx_draw_text_centered((Rect){card.x, card.y + 198, card.w, 38}, p->l4, 28, kt->title_ink);

        Rect tip = {card.x + 36, card.y + 244, card.w - 72, 36};
        gfx_fill_round_rect(tip.x, tip.y, tip.w, tip.h, 18, kt->key_fn_bg);
        gfx_draw_text_centered(tip, p->hint, 16, kt->title_ink);

        Rect b_prev = {44, 398, 138, 56};
        Rect b_say  = {198, 398, 184, 56};
        Rect b_quiz = {398, 398, 214, 56};
        Rect b_next = {628, 398, 128, 56};
        gfx_fill_round_rect(b_prev.x, b_prev.y, b_prev.w, b_prev.h, 22, rgb565(255, 255, 255));
        gfx_stroke_round_rect(b_prev.x, b_prev.y, b_prev.w, b_prev.h, 22, 2, kt->card_border);
        gfx_draw_text_centered(b_prev, "‹ 上一首", 19, kt->title_ink);

        gfx_fill_round_rect(b_say.x, b_say.y, b_say.w, b_say.h, 22, kt->accent);
        gfx_draw_text_centered(b_say, "朗读古诗", 21, rgb565(255, 255, 255));

        gfx_fill_round_rect(b_quiz.x, b_quiz.y, b_quiz.w, b_quiz.h, 22, kt->confirm);
        gfx_draw_text_centered(b_quiz, "趣味接龙测验", 19, rgb565(255, 255, 255));

        gfx_fill_round_rect(b_next.x, b_next.y, b_next.w, b_next.h, 22, rgb565(255, 255, 255));
        gfx_stroke_round_rect(b_next.x, b_next.y, b_next.w, b_next.h, 22, 2, kt->card_border);
        gfx_draw_text_centered(b_next, "下一首 ›", 19, kt->title_ink);
    } else {
        char head[96];
        snprintf(head, sizeof(head), "《%s》 · 接出下一句", p->title);
        gfx_draw_text_centered((Rect){card.x, card.y + 18, card.w, 34}, head, 22, kt->accent);
        gfx_draw_text_centered((Rect){card.x, card.y + 60, card.w, 40}, p->l3, 30, kt->title_ink);
        gfx_draw_text_centered((Rect){card.x, card.y + 102, card.w, 30}, "______________ ?", 22, kt->sub_ink);

        for (int i = 0; i < 4; i++) {
            int r = i / 2, c = i % 2;
            Rect or = {card.x + 28 + c * 336, card.y + 148 + r * 68, 320, 56};
            gfx_fill_round_rect(or.x, or.y, or.w, or.h, 18, kt->key_fn_bg);
            gfx_stroke_round_rect(or.x, or.y, or.w, or.h, 18, 2, kt->card_border);
            gfx_draw_text_centered(or, g_poems[g_pm_opts[i]].l4, 19, kt->title_ink);
        }
        if (g_toast[0]) {
            gfx_draw_text_centered((Rect){100, 396, 360, 54}, g_toast, 21,
                                   g_toast_ok ? kt->confirm : rgb565(222, 68, 86));
        }
        Rect b_back_l = {480, 398, 240, 56};
        gfx_fill_round_rect(b_back_l.x, b_back_l.y, b_back_l.w, b_back_l.h, 22, kt->accent);
        gfx_draw_text_centered(b_back_l, "返回跟背朗读", 20, rgb565(255, 255, 255));
    }
}

/* ---------- 4. 学习成长报告 ---------- */
static void render_report(const AppState *st) {
    study_log_load();
    const KidTheme *kt = kid_theme_get(st->kid_theme);
    gfx_clear(kt->page_bg);
    draw_study_topbar(st, "学习成长报告");

    /* 今日打卡 4 张数据卡 */
    const char *names[4] = {"趣味识字", "趣味数学", "古诗接龙", "英语学习"};
    int today_v[4] = {g_log.t_hanzi, g_log.t_math, g_log.t_poem, g_log.t_en};
    int tot_v[4]   = {g_log.tot_hanzi, g_log.tot_math, g_log.tot_poem, g_log.tot_en};
    uint16_t cols[4] = {rgb565(255, 148, 86), rgb565(56, 178, 252), rgb565(142, 118, 252), rgb565(52, 204, 142)};

    for (int i = 0; i < 4; i++) {
        Rect cr = {28 + i * 190, 96, 174, 152};
        gfx_fill_round_rect(cr.x, cr.y + 3, cr.w, cr.h, 22, kt->card_shadow);
        gfx_fill_round_rect(cr.x, cr.y, cr.w, cr.h, 22, rgb565(255, 255, 255));
        gfx_stroke_round_rect(cr.x, cr.y, cr.w, cr.h, 22, 2, cols[i]);
        gfx_draw_text_centered((Rect){cr.x, cr.y + 14, cr.w, 28}, names[i], 18, kt->title_ink);
        char tv[16];
        snprintf(tv, sizeof(tv), "%d", today_v[i]);
        gfx_draw_text_centered((Rect){cr.x, cr.y + 52, cr.w, 48}, tv, 40, cols[i]);
        char sub[32];
        snprintf(sub, sizeof(sub), "累计 %d 次", tot_v[i]);
        gfx_draw_text_centered((Rect){cr.x, cr.y + 112, cr.w, 24}, sub, 14, kt->sub_ink);
    }

    /* 勋章墙 */
    Rect mcard = {28, 272, 744, 110};
    gfx_fill_round_rect(mcard.x, mcard.y, mcard.w, mcard.h, 22, rgb565(255, 255, 255));
    gfx_stroke_round_rect(mcard.x, mcard.y, mcard.w, mcard.h, 22, 1, kt->card_border);
    gfx_draw_text_bold(50, 288, "成就勋章墙", 19, kt->title_ink);
    const char *medals[4] = {"小小识字王", "算术小能手", "诗词小博士", "英语小达人"};
    for (int i = 0; i < 4; i++) {
        int got = (tot_v[i] >= 5);
        Rect mr = {48 + i * 178, 326, 162, 42};
        gfx_fill_round_rect(mr.x, mr.y, mr.w, mr.h, 21, got ? kt->star_bg : rgb565(238, 240, 244));
        gfx_draw_text_centered(mr, medals[i], 16, got ? kt->star_fg : kt->sub_ink);
    }

    /* 宠物成长概览 */
    Rect pcard = {28, 400, 744, 62};
    gfx_fill_round_rect(pcard.x, pcard.y, pcard.w, pcard.h, 22, kt->key_fn_bg);
    char pb[96];
    snprintf(pb, sizeof(pb), "当前宠物：%s  Lv.%d 【%s】   ·   星星币：%d",
             pet_get_name(), pet_get_level(), pet_get_title(), pet_get_stars());
    gfx_draw_text_centered(pcard, pb, 20, kt->title_ink);
}

void study_kids_render(AppState *st) {
    if (st->screen == SCREEN_STUDY_HANZI) render_hanzi(st);
    else if (st->screen == SCREEN_STUDY_MATH) render_math(st);
    else if (st->screen == SCREEN_STUDY_POEM) render_poem(st);
    else if (st->screen == SCREEN_STUDY_REPORT) render_report(st);
}

void study_kids_handle_event(AppState *st, const TouchEvent *ev) {
    if (!ev || ev->type != TOUCH_TAP) return;
    if (rect_contains((Rect){16, 12, 108, 46}, ev->x, ev->y)) {
        st->screen = SCREEN_HUB_LEARN;
        g_toast[0] = '\0';
        st->need_redraw = 1;
        return;
    }

    if (st->screen == SCREEN_STUDY_HANZI) {
        if (!g_hz_quiz) {
            if (rect_contains((Rect){46, 398, 136, 56}, ev->x, ev->y)) {
                g_hz_idx = (g_hz_idx + HANZI_COUNT - 1) % HANZI_COUNT;
                st->need_redraw = 1;
            } else if (rect_contains((Rect){198, 398, 184, 56}, ev->x, ev->y)) {
                char key[24];
                snprintf(key, sizeof(key), "hz_%d", g_hz_idx);
                speak_zh(g_hanzi[g_hz_idx].ch, key);
                study_log_add(0);
                st->need_redraw = 1;
            } else if (rect_contains((Rect){398, 398, 214, 56}, ev->x, ev->y)) {
                make_hanzi_quiz();
                g_hz_quiz = 1;
                g_toast[0] = '\0';
                st->need_redraw = 1;
            } else if (rect_contains((Rect){628, 398, 136, 56}, ev->x, ev->y)) {
                g_hz_idx = (g_hz_idx + 1) % HANZI_COUNT;
                st->need_redraw = 1;
            }
        } else {
            for (int i = 0; i < 4; i++) {
                if (rect_contains((Rect){56 + i * 176, 162, 156, 178}, ev->x, ev->y)) {
                    if (i == g_hz_ans) {
                        study_log_add(0);
                        snprintf(g_toast, sizeof(g_toast), "答对啦！+3 星星币，继续下一题~");
                        g_toast_ok = 1;
                        g_hz_idx = (g_hz_idx + 1) % HANZI_COUNT;
                        make_hanzi_quiz();
                    } else {
                        snprintf(g_toast, sizeof(g_toast), "再仔细听听看，换一个试试~");
                        g_toast_ok = 0;
                    }
                    st->need_redraw = 1;
                    return;
                }
            }
            if (rect_contains((Rect){170, 398, 220, 56}, ev->x, ev->y)) {
                char key[24];
                snprintf(key, sizeof(key), "hz_%d", g_hz_idx);
                speak_zh(g_hanzi[g_hz_idx].ch, key);
            } else if (rect_contains((Rect){410, 398, 220, 56}, ev->x, ev->y)) {
                g_hz_quiz = 0;
                st->need_redraw = 1;
            }
        }
    } else if (st->screen == SCREEN_STUDY_MATH) {
        if (rect_contains((Rect){152, 82, 238, 46}, ev->x, ev->y)) {
            g_math_mode = 0; make_math_q(); st->need_redraw = 1; return;
        }
        if (rect_contains((Rect){410, 82, 238, 46}, ev->x, ev->y)) {
            g_math_mode = 1; make_math_q(); st->need_redraw = 1; return;
        }
        for (int i = 0; i < 4; i++) {
            if (rect_contains((Rect){64 + i * 176, 392, 148, 66}, ev->x, ev->y)) {
                if (g_m_opts[i] == g_m_ans) {
                    study_log_add(1);
                    snprintf(g_toast, sizeof(g_toast), "太聪明啦！答对 +3 星星币！");
                    g_toast_ok = 1;
                    make_math_q();
                } else {
                    snprintf(g_toast, sizeof(g_toast), "差一点点，再数数看哦~");
                    g_toast_ok = 0;
                }
                st->need_redraw = 1;
                return;
            }
        }
    } else if (st->screen == SCREEN_STUDY_POEM) {
        if (!g_pm_quiz) {
            if (rect_contains((Rect){44, 398, 138, 56}, ev->x, ev->y)) {
                g_pm_idx = (g_pm_idx + POEM_COUNT - 1) % POEM_COUNT;
                st->need_redraw = 1;
            } else if (rect_contains((Rect){198, 398, 184, 56}, ev->x, ev->y)) {
                char full[256], key[24];
                snprintf(full, sizeof(full), "%s。%s%s%s%s",
                         g_poems[g_pm_idx].title, g_poems[g_pm_idx].l1,
                         g_poems[g_pm_idx].l2, g_poems[g_pm_idx].l3, g_poems[g_pm_idx].l4);
                snprintf(key, sizeof(key), "pm_%d", g_pm_idx);
                speak_zh(full, key);
                study_log_add(2);
                st->need_redraw = 1;
            } else if (rect_contains((Rect){398, 398, 214, 56}, ev->x, ev->y)) {
                make_poem_quiz();
                g_pm_quiz = 1;
                g_toast[0] = '\0';
                st->need_redraw = 1;
            } else if (rect_contains((Rect){628, 398, 128, 56}, ev->x, ev->y)) {
                g_pm_idx = (g_pm_idx + 1) % POEM_COUNT;
                st->need_redraw = 1;
            }
        } else {
            for (int i = 0; i < 4; i++) {
                int r = i / 2, c = i % 2;
                Rect or = {72 + c * 336, 236 + r * 68, 320, 56};
                if (rect_contains(or, ev->x, ev->y)) {
                    if (i == g_pm_ans) {
                        study_log_add(2);
                        snprintf(g_toast, sizeof(g_toast), "接龙成功！+3 星星币");
                        g_toast_ok = 1;
                        g_pm_idx = (g_pm_idx + 1) % POEM_COUNT;
                        make_poem_quiz();
                    } else {
                        snprintf(g_toast, sizeof(g_toast), "再想想这首诗的下一句~");
                        g_toast_ok = 0;
                    }
                    st->need_redraw = 1;
                    return;
                }
            }
            if (rect_contains((Rect){480, 398, 240, 56}, ev->x, ev->y)) {
                g_pm_quiz = 0;
                st->need_redraw = 1;
            }
        }
    }
}
