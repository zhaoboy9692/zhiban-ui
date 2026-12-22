#ifndef KID_THEME_H
#define KID_THEME_H

#include "fb_gfx.h"

typedef struct {
    int id;
    const char *name;        /* "男宝蓝天" / "女宝粉甜" */
    const char *home_bg;     /* "home_bg.jpg" / "home_bg_girl.jpg" */
    const char *pet_bg;      /* "pet_room.jpg" / "pet_room_girl.jpg" */
    uint16_t page_bg;
    uint16_t page_bg_bot;
    uint16_t topbar_line;
    uint16_t back_btn;
    uint16_t accent;
    uint16_t accent2;
    uint16_t confirm;
    uint16_t wake_banner;
    uint16_t wake_banner_shadow;
    uint16_t voice_btn;
    uint16_t voice_btn_shadow;
    uint16_t clock_fg;
    uint16_t clock_shadow;
    uint16_t title_ink;
    uint16_t sub_ink;
    uint16_t card_border;
    uint16_t card_shadow;
    uint16_t key_fn_bg;
    uint16_t star_bg;
    uint16_t star_fg;
} KidTheme;

static inline const KidTheme *kid_theme_get(int kid_theme) {
    static const KidTheme k_boy = {
        .id = 0,
        .name = "男宝蓝天",
        .home_bg = "home_bg.jpg",
        .pet_bg = "pet_room.jpg",
        .page_bg = rgb565(242, 250, 252),        /* #F2FAFC */
        .page_bg_bot = rgb565(228, 245, 242),
        .topbar_line = rgb565(214, 236, 230),
        .back_btn = rgb565(41, 182, 246),        /* #29B6F6 */
        .accent = rgb565(41, 182, 246),          /* #29B6F6 */
        .accent2 = rgb565(0, 172, 193),          /* #00ACC1 */
        .confirm = rgb565(0, 137, 123),          /* #00897B */
        .wake_banner = rgb565(14, 138, 114),     /* #0E8A72 */
        .wake_banner_shadow = rgb565(10, 108, 90),
        .voice_btn = rgb565(0, 188, 212),        /* #00BCD4 */
        .voice_btn_shadow = rgb565(14, 136, 158),
        .clock_fg = rgb565(255, 255, 255),
        .clock_shadow = rgb565(42, 118, 188),
        .title_ink = rgb565(42, 72, 68),
        .sub_ink = rgb565(112, 136, 144),
        .card_border = rgb565(198, 226, 234),
        .card_shadow = rgb565(212, 234, 230),
        .key_fn_bg = rgb565(226, 244, 252),
        .star_bg = rgb565(255, 218, 84),
        .star_fg = rgb565(98, 58, 10),
    };
    static const KidTheme k_girl = {
        .id = 1,
        .name = "女宝粉甜",
        .home_bg = "home_bg_girl.jpg",
        .pet_bg = "pet_room_girl.jpg",
        .page_bg = rgb565(255, 245, 248),        /* #FFF5F8 */
        .page_bg_bot = rgb565(255, 235, 242),
        .topbar_line = rgb565(248, 212, 226),
        .back_btn = rgb565(255, 111, 165),       /* #FF6FA5 */
        .accent = rgb565(255, 92, 151),          /* #FF5C97 */
        .accent2 = rgb565(186, 104, 200),        /* #BA68C8 */
        .confirm = rgb565(236, 64, 122),         /* #EC407A */
        .wake_banner = rgb565(233, 93, 144),     /* #E95D90 */
        .wake_banner_shadow = rgb565(194, 62, 112),
        .voice_btn = rgb565(255, 92, 151),       /* #FF5C97 */
        .voice_btn_shadow = rgb565(200, 55, 111),
        .clock_fg = rgb565(194, 24, 91),         /* #C2185B 深莓果玫红 */
        .clock_shadow = rgb565(255, 255, 255),   /* 柔白高光描边 */
        .title_ink = rgb565(106, 44, 74),
        .sub_ink = rgb565(155, 107, 130),
        .card_border = rgb565(245, 200, 220),
        .card_shadow = rgb565(244, 214, 226),
        .key_fn_bg = rgb565(255, 230, 240),
        .star_bg = rgb565(255, 218, 84),
        .star_fg = rgb565(98, 58, 10),
    };
    return kid_theme ? &k_girl : &k_boy;
}

#endif
