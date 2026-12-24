#ifndef STORYBOOK_DATA_H
#define STORYBOOK_DATA_H

#define MAX_STORY_BOOKS 64
#define MAX_STORY_PAGES 8

typedef struct {
    int scene_id;        /* 0..9 内置矢量绘本插画编号 */
    char en_text[200];   /* 英文绘本/故事正文 */
    char cn_text[200];   /* 中文翻译/睡前双语 */
    char vocab[96];      /* 核心生词提示 */
    char image_file[64]; /* 可选自定义插图文件名 */
} StoryPage;

typedef struct {
    int kind;            /* 0=英语绘本 1=睡前故事 */
    int grade;           /* 1..3 对应小学1~3年级 */
    char title[64];      /* 英文或主标题 */
    char cn_title[64];   /* 中文副标题 */
    int page_cnt;
    StoryPage pages[MAX_STORY_PAGES];
} StoryBook;

static const StoryBook g_default_storybooks[] = {
    /* ===== 英语绘本 1-3 年级 (6 本) ===== */
    {0, 1, "Little Bunny's Sunny Day", "小兔子的晴朗一天", 5, {
        {0, "Good morning, sun! Little Bunny wakes up early.", "早安，太阳公公！小兔子一大早就醒啦。", "morning 早晨 · wake up 醒来", ""},
        {0, "The sky is blue and the grass is green.", "天空蓝蓝的，小草绿绿的。", "sky 天空 · grass 草地", ""},
        {0, "Hop, hop, hop! Bunny jumps to the carrot garden.", "跳呀跳！小兔子蹦蹦跳跳来到胡萝卜园。", "hop 蹦跳 · garden 花园", ""},
        {0, "Hello, little bird! Let us sing a happy song.", "你好，小鸟！我们一起唱首快乐的歌吧。", "bird 小鸟 · song 歌曲", ""},
        {0, "Bunny shares a sweet carrot with his friend. What a nice day!", "小兔子和朋友分享甜胡萝卜。多美好的一天！", "share 分享 · sweet 甜的", ""}
    }},
    {0, 1, "Good Morning, Farm!", "早安，小农场", 5, {
        {1, "The sun rises over the red farm barn.", "太阳从红色的农场谷仓后升起来了。", "rise 升起 · barn 谷仓", ""},
        {1, "Peep, peep! Three yellow chicks look for food.", "叽叽叽！三只黄色小鸡正在找食物。", "chick 小鸡 · food 食物", ""},
        {1, "Moo, moo! The big cow drinks cool water.", "哞哞！大奶牛喝着清凉的泉水。", "cow 奶牛 · drink 喝", ""},
        {1, "Quack, quack! Little ducks swim in the pond.", "嘎嘎嘎！小鸭子在池塘里欢快游泳。", "duck 鸭子 · swim 游泳", ""},
        {1, "Everyone on the farm says: Hello, new day!", "农场里的每个小伙伴都说：你好，新的一天！", "everyone 大家 · farm 农场", ""}
    }},
    {0, 2, "Max and the Red Kite", "麦克斯和红风筝", 5, {
        {2, "Today is windy and warm. Max goes to the park.", "今天微风习习很温暖，麦克斯去公园玩。", "windy 有风的 · park 公园", ""},
        {2, "He holds a bright red kite with a long tail.", "他手里拿着一只拖着长尾巴的红风筝。", "kite 风筝 · tail 尾巴", ""},
        {2, "Run fast, Max! Up, up goes the kite into the clouds.", "快跑呀麦克斯！风筝越飞越高，飞进云朵里。", "run fast 快跑 · cloud 云朵", ""},
        {2, "Look! His friend Lily comes with a yellow kite.", "看！好朋友莉莉带着一只黄风筝走过来。", "come 过来 · bright 明亮的", ""},
        {2, "Two kites dance together in the blue sky. Sharing makes play twice as fun!", "两只风筝在蓝天里一起跳舞，分享让快乐翻倍！", "together 一起 · twice 两倍", ""}
    }},
    {0, 2, "Little Bear's Bakery", "小熊的面包店", 5, {
        {3, "Little Bear opens his cozy bakery at seven o'clock.", "小熊在七点整打开了他温馨的小面包店。", "cozy 温馨的 · bakery 面包店", ""},
        {3, "First, he bakes five warm apple pies. Smell so good!", "首先，他烤了五个热乎乎的苹果派，真香呀！", "bake 烘焙 · smell 闻起来", ""},
        {3, "Knock, knock! Little Fox says: May I have one pie, please?", "咚咚咚！小狐狸说：请问可以给我一个派吗？", "please 请 · polite 礼貌的", ""},
        {3, "Sure! Here you are, says Bear with a big smile.", "当然可以！给你，小熊带着大大的微笑说道。", "smile 微笑 · sure 当然", ""},
        {3, "Thank you, Little Bear! Kind words make the bakery shine.", "谢谢你，小熊！礼貌的话语让面包店闪闪发光。", "kind 友善的 · shine 发光", ""}
    }},
    {0, 3, "Mia's Starry Space Trip", "米娅的星空之旅", 5, {
        {4, "Mia loves watching bright stars through her small window.", "米娅喜欢透过小窗户仰望闪亮的星星。", "through 透过 · window 窗户", ""},
        {4, "Tonight, she imagines riding a silver rocket into space.", "今晚，她想象自己乘着银色火箭飞向太空。", "imagine 想象 · rocket 火箭", ""},
        {4, "Whoosh! She waves at the smiling moon and a ringed planet.", "嗖！她向微笑的月亮和带光环的行星挥手。", "planet 行星 · wave 挥手", ""},
        {4, "Stars twinkle like diamonds across the quiet dark sky.", "星星像钻石一样在宁静的夜空中眨眼睛。", "twinkle 闪烁 · quiet 宁静的", ""},
        {4, "Earth looks like a blue marble. Mia whispers: I love our home!", "地球像一颗蓝色玻璃球，米娅轻声说：我爱我们的家园！", "earth 地球 · whisper 轻声说", ""}
    }},
    {0, 3, "The Brave Little Boat", "勇敢的小帆船", 5, {
        {5, "A small white sailboat wants to cross the wide blue sea.", "一艘白色小帆船想要横渡宽阔的蓝色大海。", "sailboat 帆船 · wide 宽阔的", ""},
        {5, "At first, the waves splash high and the wind blows strong.", "起初，海浪拍得高高的，海风呼呼地吹着。", "wave 海浪 · strong 强劲的", ""},
        {5, "Do not be afraid! A friendly whale swims beside the boat.", "别害怕！一头友善的鲸鱼游在小船身旁。", "afraid 害怕的 · whale 鲸鱼", ""},
        {5, "Soon the clouds clear, and a golden lighthouse guides the way.", "很快乌云散开，一座金色灯塔照亮了前行的路。", "lighthouse 灯塔 · guide 指引", ""},
        {5, "The little boat reaches the sunny island. Being brave feels great!", "小帆船抵达了阳光小岛。鼓起勇气的感觉真棒！", "reach 到达 · island 小岛", ""}
    }},
    /* ===== 睡前故事 1-3 年级 (6 篇) ===== */
    {1, 1, "The Moon Boat Lullaby", "月亮船的晚安曲", 4, {
        {6, "Night has come softly. The golden moon floats like a quiet little boat.", "夜幕轻轻降临，金色的弯月像一艘安静的小船飘在夜空。", "softly 轻轻地 · float 漂浮", ""},
        {6, "One by one, tiny stars put on their silver blankets and yawn.", "一颗接一颗，小星星盖上银色小被子，打起了哈欠。", "blanket 毯子 · yawn 打哈欠", ""},
        {6, "The night breeze hums a gentle lullaby to every tree and flower.", "晚风对着每一棵小树和花朵，轻哼着温柔的摇篮曲。", "breeze 微风 · lullaby 摇篮曲", ""},
        {6, "Close your eyes, dear child. The moon boat will guard your sweet dreams. Good night.", "闭上眼睛吧宝贝，月亮船会守护你的甜梦。晚安。", "sweet dream 甜梦 · good night 晚安", ""}
    }},
    {1, 1, "Ollie the Sleepy Owl", "爱数星星的小猫头鹰", 4, {
        {7, "High in an old pine tree sits Ollie, a fluffy little brown owl.", "在一棵老松树高高的枝头，坐着毛茸茸的小猫头鹰奥利。", "pine tree 松树 · fluffy 毛茸茸的", ""},
        {7, "Every evening, Ollie counts ten glowing stars to help his forest friends sleep.", "每天傍晚，奥利都会数出十颗亮星星，哄森林小伙伴入睡。", "count 数数 · forest 森林", ""},
        {7, "Little squirrel curls up tight. Little deer rests beside the quiet stream.", "小松鼠卷成毛球睡着了，小鹿也在安静的小溪边休息。", "squirrel 松鼠 · rest 休息", ""},
        {7, "Hoo, hoo, whispers Ollie. Everything is safe and calm. Sleep well tonight.", "咕咕，奥利轻声呢喃：一切平安又宁静，今晚好梦。", "safe 平安的 · calm 平静的", ""}
    }},
    {1, 2, "The Cloud Pillow Factory", "云朵枕头工厂", 4, {
        {8, "Far above the rainbow, friendly cloud sheep make the softest pillows in the sky.", "在彩虹高高的上方，温柔的云朵绵羊制作着最柔软的枕头。", "pillow 枕头 · soft 柔软的", ""},
        {8, "They mix a spoon of moonlight with a pinch of warm evening wind.", "它们把一勺月光和一缕温暖的晚风轻轻揉在一起。", "moonlight 月光 · warm 温暖的", ""},
        {8, "Each night, a tiny cloud drifts down to make your pillow extra cozy.", "每天夜晚，都会有一朵小云飘下来，让你的枕头格外蓬松。", "drift 飘浮 · cozy 舒适的", ""},
        {8, "Rest your head and breathe slowly. Tomorrow will be bright and joyful.", "枕好小脑袋慢慢呼吸吧，明天一定是明亮又快乐的一天。", "breathe 呼吸 · tomorrow 明天", ""}
    }},
    {1, 2, "Lumi's Little Lantern", "萤火虫的小灯笼", 4, {
        {9, "In the summer meadow lives Lumi, a tiny firefly with a golden lantern.", "夏日草地上住着一只叫露米的小萤火虫，提着金色的小灯笼。", "meadow 草地 · firefly 萤火虫", ""},
        {9, "When dusk arrives, Lumi flies past the lily pond to say good night to the frogs.", "黄昏来临时，露米飞过莲花池塘，向小青蛙道一声晚安。", "dusk 黄昏 · lantern 灯笼", ""},
        {9, "Her warm glow reminds lost ladybugs where their leafy homes are.", "她温暖的微光，指引着晚归的小瓢虫找到树叶上的家。", "glow 微光 · leaf 树叶", ""},
        {9, "Finally Lumi dims her tiny light on a soft petal and falls fast asleep.", "最后，露米在柔软的花瓣上调暗灯光，甜甜地进入了梦乡。", "petal 花瓣 · asleep 睡着的", ""}
    }},
    {1, 3, "Baby Whale's Dream Sea", "鲸鱼宝宝的梦之海", 4, {
        {5, "Beneath the starry ocean, a baby blue whale swims gently beside his mother.", "在星光映照的大海深处，蓝鲸宝宝轻轻游在妈妈身旁。", "beneath 在……下方 · gently 温柔地", ""},
        {5, "Bubbles rise like tiny pearls, carrying quiet songs across the blue water.", "泡泡像小珍珠一样升起，带着轻柔的歌声飘过蔚蓝海水。", "bubble 泡泡 · pearl 珍珠", ""},
        {5, "Silver fish slow down and hide among the swaying sea grass for the night.", "银色小鱼放慢脚步，躲进摇曳的海草丛里准备过夜。", "sway 摇曳 · slow down 放慢", ""},
        {5, "Mother whale hums a deep, peaceful note, and baby whale drifts into dreamland.", "鲸鱼妈妈哼起低沉安稳的调子，鲸鱼宝宝慢慢游进了梦乡。", "peaceful 安详的 · dreamland 梦乡", ""}
    }},
    {1, 3, "The Forest Dream Train", "森林火车去梦乡", 4, {
        {9, "At nine o'clock, a tiny wooden train puffs softly through the sleeping woods.", "九点钟到了，一列小木头火车轻声穿过沉睡的森林。", "wooden 木制的 · woods 树林", ""},
        {9, "Its golden windows glow warmly, and its wheels whisper: shh, shh, sleep now.", "金色车窗透出暖光，车轮轻声吟唱着：嘘，嘘，快睡吧。", "wheel 车轮 · whisper 轻声说", ""},
        {9, "Every carriage carries happy memories from today, wrapped in starry light.", "每节车厢都满载着今天开心的回忆，裹在温柔的星光里。", "carriage 车厢 · memory 回忆", ""},
        {9, "All aboard for Dream Station! Close your eyes and enjoy the gentle ride.", "梦乡号列车发车啦！闭上眼睛，享受这趟温柔的旅程吧。", "station 车站 · gentle 温柔的", ""}
    }}
};

#endif
