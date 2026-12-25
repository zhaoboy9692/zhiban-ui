#include "apps.h"
#include "net_http.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    const char *name;
    double lat;
    double lon;
} CityPreset;

#define CITY_COUNT 16
static const CityPreset g_cities[CITY_COUNT] = {
    {"自动定位", 0.0, 0.0},
    {"西安", 34.2658, 108.9541},
    {"北京", 39.9042, 116.4074},
    {"上海", 31.2304, 121.4737},
    {"广州", 23.1291, 113.2644},
    {"深圳", 22.5431, 114.0579},
    {"成都", 30.5728, 104.0668},
    {"杭州", 30.2741, 120.1551},
    {"武汉", 30.5928, 114.3055},
    {"南京", 32.0603, 118.7969},
    {"重庆", 29.5630, 106.5516},
    {"天津", 39.3434, 117.3616},
    {"长沙", 28.2282, 112.9388},
    {"郑州", 34.7466, 113.6254},
    {"沈阳", 41.8057, 123.4315},
    {"乌鲁木齐", 43.8256, 87.6168}
};

#define WEATHER_CONF      "/mnt/udisk/weather.conf"
#define WEATHER_AUTO_CONF "/mnt/udisk/weather_auto.conf"
#define HOUR_SHOW 24
#define DAY_SHOW 4

static char g_auto_city[48] = "";
static double g_auto_lat = 0.0;
static double g_auto_lon = 0.0;

static pthread_mutex_t g_wlock = PTHREAD_MUTEX_INITIALIZER;
static int g_city_idx = 0;
static volatile int g_fetching = 0;
static int g_has_data = 0;
static volatile int g_last_fetch_failed = 0;
static int g_dirty = 0;
static int g_tab = 0; /* 0 实时 1 逐时 2 详情 */
static uint64_t g_last_fetch_ms = 0;

static char g_city_name[48] = "定位中...";
static char g_cur_temp[16] = "--";
static char g_feels_temp[16] = "--";
static char g_humidity[16] = "--";
static char g_wind[16] = "--";
static char g_winddir[16] = "--";
static char g_pressure[16] = "--";
static char g_visibility[16] = "--";
static char g_cloud[16] = "--";
static char g_precip[16] = "--";
static int  g_is_day = 1;
static int  g_wcode = 0;
static char g_day_date[DAY_SHOW][16];
static int  g_day_code[DAY_SHOW] = {0};
static char g_day_min[DAY_SHOW][12];
static char g_day_max[DAY_SHOW][12];
static char g_day_prob[DAY_SHOW][8];
static char g_day_uv[DAY_SHOW][12];
static char g_sunrise[DAY_SHOW][8];
static char g_sunset[DAY_SHOW][8];
static char g_err_msg[64] = "";

static char g_aqi[16] = "--";
static char g_pm25[16] = "--";
static char g_pm10[16] = "--";
static int  g_aqi_val = -1;

static double g_hour_temp[HOUR_SHOW];
static int    g_hour_prob[HOUR_SHOW];
static int    g_hour_cnt = 0;
static int    g_hour_start = 0;

static const char *wind_dir_name(int deg) {
    static const char *names[8] = {"北", "东北", "东", "东南", "南", "西南", "西", "西北"};
    int idx = ((deg + 22) / 45) % 8;
    if (idx < 0) idx = 0;
    return names[idx];
}

static const char *aqi_level(int v) {
    if (v < 0) return "未知";
    if (v <= 50) return "优";
    if (v <= 100) return "良";
    if (v <= 150) return "轻度污染";
    if (v <= 200) return "中度污染";
    if (v <= 300) return "重度污染";
    return "严重污染";
}

static const char *wmo_desc(int code) {
    if (code == 0) return "晴朗";
    if (code == 1) return "大部晴朗";
    if (code == 2) return "多云";
    if (code == 3) return "阴天";
    if (code == 45 || code == 48) return "有雾";
    if (code >= 51 && code <= 57) return "毛毛雨";
    if (code >= 61 && code <= 67) return "小雨";
    if (code >= 71 && code <= 77) return "降雪";
    if (code >= 80 && code <= 82) return "阵雨";
    if (code == 85 || code == 86) return "阵雪";
    if (code >= 95) return "雷阵雨";
    return "多云";
}

static const char *wmo_tip(int code, float temp, float prob) {
    if (code >= 95) return "有雷雨，建议留在室内，关闭电器";
    if (prob >= 60.0f || (code >= 51 && code <= 99)) return "降水概率高，出门请带伞";
    if (temp <= 0.0f) return "气温冰点以下，注意防滑保暖";
    if (temp <= 8.0f) return "气温较低，注意添衣保暖";
    if (temp >= 32.0f) return "高温天气，多补水避免午后外出";
    if (temp >= 26.0f) return "天气偏热，注意防晒补水";
    return "气候舒适，适合户外活动";
}

static int json_find_str(const char *json, const char *key, char *out, size_t len) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p = strchr(p + strlen(pat), ':');
    if (!p) return -1;
    p = strchr(p, '"');
    if (!p) return -1;
    p++;
    const char *e = strchr(p, '"');
    if (!e) return -1;
    size_t n = (size_t)(e - p);
    if (n >= len) n = len - 1;
    memcpy(out, p, n);
    out[n] = '\0';
    return 0;
}

static int json_find_num(const char *json, const char *key, double *out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p = strchr(p + strlen(pat), ':');
    if (!p) return -1;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    *out = atof(p);
    return 0;
}

static int parse_array_nums(const char *arr_start, double *vals, int n) {
    const char *p = strchr(arr_start, '[');
    if (!p) return 0;
    p++;
    int got = 0;
    for (int i = 0; i < n && *p; i++) {
        while (*p == ' ' || *p == ',' || *p == '\n') p++;
        if (*p == ']' || *p == '\0') break;
        vals[i] = atof(p);
        got++;
        while (*p && *p != ',' && *p != ']') p++;
    }
    return got;
}

static int parse_array_strs(const char *arr_start, char *out, int out_stride, int n) {
    /* 必须先跳过 key 本身（key 也是带引号的），从数组的 '[' 开始取值 */
    const char *p = strchr(arr_start, '[');
    if (!p) return 0;
    int got = 0;
    for (int i = 0; i < n; i++) {
        p = strchr(p, '"');
        if (!p) break;
        p++;
        const char *e = strchr(p, '"');
        if (!e) break;
        size_t len = (size_t)(e - p);
        if (len >= (size_t)out_stride - 1) len = (size_t)out_stride - 1;
        memcpy(out + (size_t)i * out_stride, p, len);
        out[(size_t)i * out_stride + len] = '\0';
        got++;
        p = e + 1;
    }
    return got;
}

static void weather_load_auto_cache(void) {
    FILE *f = fopen(WEATHER_AUTO_CONF, "r");
    if (!f) return;
    char c[48] = "";
    double la = 0.0, lo = 0.0;
    if (fscanf(f, "%47s %lf %lf", c, &la, &lo) == 3 && c[0] && (la != 0.0 || lo != 0.0)) {
        pthread_mutex_lock(&g_wlock);
        snprintf(g_auto_city, sizeof(g_auto_city), "%s", c);
        g_auto_lat = la;
        g_auto_lon = lo;
        pthread_mutex_unlock(&g_wlock);
    }
    fclose(f);
}

static void weather_save_auto_cache(const char *c, double la, double lo) {
    if (!c || !c[0] || (la == 0.0 && lo == 0.0)) return;
    pthread_mutex_lock(&g_wlock);
    snprintf(g_auto_city, sizeof(g_auto_city), "%s", c);
    g_auto_lat = la;
    g_auto_lon = lo;
    pthread_mutex_unlock(&g_wlock);
    FILE *f = fopen(WEATHER_AUTO_CONF, "w");
    if (!f) return;
    fprintf(f, "%s %.4f %.4f\n", c, la, lo);
    fclose(f);
}

static void weather_load_city(void) {
    weather_load_auto_cache();
    FILE *f = fopen(WEATHER_CONF, "r");
    if (!f) return;
    int idx = 0;
    if (fscanf(f, "%d", &idx) == 1 && idx >= 0 && idx < CITY_COUNT) g_city_idx = idx;
    fclose(f);
}

static void weather_save_city(void) {
    FILE *f = fopen(WEATHER_CONF, "w");
    if (!f) return;
    fprintf(f, "%d\n", g_city_idx);
    fclose(f);
}

static const CityPreset g_cn_geo[] = {
    /* 直辖市与省会/首府/港澳台 */
    {"北京", 39.9042, 116.4074}, {"上海", 31.2304, 121.4737},
    {"天津", 39.3434, 117.3616}, {"重庆", 29.5630, 106.5516},
    {"广州", 23.1291, 113.2644}, {"深圳", 22.5431, 114.0579},
    {"杭州", 30.2741, 120.1551}, {"南京", 32.0603, 118.7969},
    {"武汉", 30.5928, 114.3055}, {"成都", 30.5728, 104.0668},
    {"西安", 34.2658, 108.9541}, {"长沙", 28.2282, 112.9388},
    {"郑州", 34.7466, 113.6254}, {"沈阳", 41.8057, 123.4315},
    {"哈尔滨", 45.8038, 126.5349}, {"长春", 43.8171, 125.3235},
    {"济南", 36.6512, 117.1201}, {"太原", 37.8706, 112.5489},
    {"石家庄", 38.0428, 114.5149}, {"呼和浩特", 40.8424, 111.7490},
    {"合肥", 31.8206, 117.2272}, {"福州", 26.0745, 119.2965},
    {"南昌", 28.6820, 115.8579}, {"南宁", 22.8170, 108.3665},
    {"海口", 20.0440, 110.1983}, {"贵阳", 26.6470, 106.6302},
    {"昆明", 24.8801, 102.8329}, {"拉萨", 29.6525, 91.1721},
    {"兰州", 36.0611, 103.8343}, {"西宁", 36.6171, 101.7782},
    {"银川", 38.4872, 106.2309}, {"乌鲁木齐", 43.8256, 87.6168},
    {"香港", 22.3193, 114.1694}, {"澳门", 22.1987, 113.5439},
    {"台北", 25.0330, 121.5654},
    /* 常见大中城市 */
    {"苏州", 31.2989, 120.5853}, {"青岛", 36.0671, 120.3826},
    {"宁波", 29.8683, 121.5440}, {"大连", 38.9140, 121.6147},
    {"厦门", 24.4798, 118.0894}, {"无锡", 31.4912, 120.3119},
    {"佛山", 23.0215, 113.1214}, {"东莞", 23.0207, 113.7518},
    {"烟台", 37.4638, 121.4479}, {"珠海", 22.2710, 113.5767},
    {"温州", 27.9938, 120.6994}, {"泉州", 24.8741, 118.6757},
    {"徐州", 34.2058, 117.2841}, {"常州", 31.8107, 119.9741},
    {"南通", 31.9802, 120.8943}, {"嘉兴", 30.7461, 120.7555},
    {"绍兴", 30.0303, 120.5802}, {"金华", 29.0791, 119.6474},
    {"台州", 28.6564, 121.4208}, {"惠州", 23.1118, 114.4162},
    {"中山", 22.5176, 113.3926}, {"洛阳", 34.6197, 112.4540},
    {"潍坊", 36.7069, 119.1618}, {"唐山", 39.6309, 118.1802},
    {"保定", 38.8740, 115.4646}, {"廊坊", 39.5380, 116.6838},
    {"三亚", 18.2528, 109.5119}, {"桂林", 25.2736, 110.2900},
    {"扬州", 32.3942, 119.4129}, {"威海", 37.5131, 122.1204}
};

typedef struct {
    const char *prov;
    const char *cap_city;
} ProvCapital;

static const ProvCapital g_cn_prov_cap[] = {
    {"河北", "石家庄"}, {"山西", "太原"}, {"内蒙古", "呼和浩特"},
    {"辽宁", "沈阳"}, {"吉林", "长春"}, {"黑龙江", "哈尔滨"},
    {"江苏", "南京"}, {"浙江", "杭州"}, {"安徽", "合肥"},
    {"福建", "福州"}, {"江西", "南昌"}, {"山东", "济南"},
    {"河南", "郑州"}, {"湖北", "武汉"}, {"湖南", "长沙"},
    {"广东", "广州"}, {"广西", "南宁"}, {"海南", "海口"},
    {"四川", "成都"}, {"贵州", "贵阳"}, {"云南", "昆明"},
    {"西藏", "拉萨"}, {"陕西", "西安"}, {"甘肃", "兰州"},
    {"青海", "西宁"}, {"宁夏", "银川"}, {"新疆", "乌鲁木齐"},
    {"台湾", "台北"}
};

static int lookup_cn_city(const char *raw, char *name_out, size_t ncap,
                          double *lat_out, double *lon_out) {
    if (!raw || !raw[0]) return 0;
    char s[48];
    snprintf(s, sizeof(s), "%s", raw);
    size_t len = strlen(s);
    /* 去掉末尾常见“市”或“省”（UTF-8 3 字节） */
    if (len > 3 && (strcmp(s + len - 3, "市") == 0 || strcmp(s + len - 3, "省") == 0)) {
        s[len - 3] = '\0';
    }
    int n = (int)(sizeof(g_cn_geo) / sizeof(g_cn_geo[0]));
    for (int i = 0; i < n; i++) {
        if (strcmp(s, g_cn_geo[i].name) == 0) {
            if (name_out) snprintf(name_out, ncap, "%s", g_cn_geo[i].name);
            *lat_out = g_cn_geo[i].lat;
            *lon_out = g_cn_geo[i].lon;
            return 1;
        }
    }
    for (int i = 0; i < n; i++) {
        if (strstr(s, g_cn_geo[i].name) != NULL || strstr(g_cn_geo[i].name, s) != NULL) {
            if (name_out) snprintf(name_out, ncap, "%s", g_cn_geo[i].name);
            *lat_out = g_cn_geo[i].lat;
            *lon_out = g_cn_geo[i].lon;
            return 1;
        }
    }
    /* 省份/自治区回退至省会坐标，避免小地级市定位失败 */
    int pn = (int)(sizeof(g_cn_prov_cap) / sizeof(g_cn_prov_cap[0]));
    for (int i = 0; i < pn; i++) {
        if (strstr(s, g_cn_prov_cap[i].prov) != NULL) {
            for (int j = 0; j < n; j++) {
                if (strcmp(g_cn_prov_cap[i].cap_city, g_cn_geo[j].name) == 0) {
                    if (name_out) snprintf(name_out, ncap, "%s", g_cn_geo[j].name);
                    *lat_out = g_cn_geo[j].lat;
                    *lon_out = g_cn_geo[j].lon;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static void *weather_fetch_thread(void *arg) {
    int cidx = (int)(intptr_t)arg;
    char *buf = (char *)malloc(24576);
    char *aqi_buf = (char *)malloc(4096);
    if (!buf) { g_fetching = 0; free(aqi_buf); return NULL; }

    double lat = g_cities[cidx].lat;
    double lon = g_cities[cidx].lon;
    char city[48];
    snprintf(city, sizeof(city), "%s", g_cities[cidx].name);

    if (cidx == 0) {
        /* 优先使用国内秒回纯 UTF-8 HTTP 接口 myip.ipip.net/json */
        int st_cn = http_get("http://myip.ipip.net/json", buf, 24576);
        if (st_cn == 200) {
            const char *loc_key = strstr(buf, "\"location\"");
            if (loc_key) {
                char locs[4][48];
                memset(locs, 0, sizeof(locs));
                int nloc = parse_array_strs(loc_key, &locs[0][0], 48, 4);
                if (nloc >= 3 && locs[2][0]) {
                    lookup_cn_city(locs[2], city, sizeof(city), &lat, &lon);
                }
                if (lat == 0.0 && lon == 0.0 && nloc >= 2 && locs[1][0]) {
                    lookup_cn_city(locs[1], city, sizeof(city), &lat, &lon);
                }
            }
        }
        /* 第二源：UTF-8 ip-api.com（含精确 lat/lon 与中文城市/省份名） */
        if (lat == 0.0 && lon == 0.0) {
            int st0 = http_get("http://ip-api.com/json/?lang=zh-CN", buf, 24576);
            if (st0 == 200) {
                char ctmp[48] = "";
                double la = 0.0, lo = 0.0;
                json_find_num(buf, "lat", &la);
                json_find_num(buf, "lon", &lo);
                if (la != 0.0 || lo != 0.0) {
                    lat = la;
                    lon = lo;
                    if (json_find_str(buf, "city", ctmp, sizeof(ctmp)) == 0 && ctmp[0]) {
                        snprintf(city, sizeof(city), "%s", ctmp);
                    } else if (json_find_str(buf, "regionName", ctmp, sizeof(ctmp)) == 0 && ctmp[0]) {
                        snprintf(city, sizeof(city), "%s", ctmp);
                    } else {
                        snprintf(city, sizeof(city), "本地");
                    }
                }
            }
        }
        /* 第三源：UTF-8 api.ip.sb/geoip */
        if (lat == 0.0 && lon == 0.0) {
            int st_sb = http_get("http://api.ip.sb/geoip", buf, 24576);
            if (st_sb == 200) {
                double la = 0.0, lo = 0.0;
                json_find_num(buf, "latitude", &la);
                json_find_num(buf, "longitude", &lo);
                if (la != 0.0 || lo != 0.0) {
                    lat = la;
                    lon = lo;
                    char ctmp[48] = "";
                    if (json_find_str(buf, "city", ctmp, sizeof(ctmp)) == 0 && ctmp[0]) {
                        snprintf(city, sizeof(city), "%s", ctmp);
                    } else {
                        snprintf(city, sizeof(city), "本地");
                    }
                }
            }
        }
        if (lat != 0.0 || lon != 0.0) {
            weather_save_auto_cache(city, lat, lon);
        } else {
            double c_lat = 0.0, c_lon = 0.0;
            char c_city[48] = "";
            pthread_mutex_lock(&g_wlock);
            c_lat = g_auto_lat;
            c_lon = g_auto_lon;
            snprintf(c_city, sizeof(c_city), "%s", g_auto_city);
            pthread_mutex_unlock(&g_wlock);
            if (c_lat != 0.0 || c_lon != 0.0) {
                /* 网络波动时复用上次成功定位的真实城市，绝不乱跳到西安 */
                lat = c_lat;
                lon = c_lon;
                snprintf(city, sizeof(city), "%s", c_city);
            } else {
                /* 首次开机尚未联网，记录失败状态以便 30s 后自动重试 */
                pthread_mutex_lock(&g_wlock);
                snprintf(g_err_msg, sizeof(g_err_msg), "自动定位失败，30秒后重试");
                g_last_fetch_failed = 1;
                g_dirty = 1;
                pthread_mutex_unlock(&g_wlock);
                free(buf);
                free(aqi_buf);
                g_fetching = 0;
                return NULL;
            }
        }
    }

    char url[640];
    snprintf(url, sizeof(url),
        "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
        "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,weather_code,"
        "wind_speed_10m,wind_direction_10m,pressure_msl,cloud_cover,precipitation,visibility"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,uv_index_max,"
        "precipitation_probability_max"
        "&hourly=temperature_2m,precipitation_probability"
        "&timezone=auto&forecast_days=4",
        lat, lon);

    int st = http_get(url, buf, 24576);
    if (st == 200) {
        const char *cur = strstr(buf, "\"current\"");
        const char *daily = strstr(buf, "\"daily\"");
        double t2m = 0, hum = 0, app = 0, wc = 0, ws = 0, wd = 0, pres = 0, cloud = 0, prec = 0, vis = 0, isday = 1;
        char cur_time[32] = "";
        if (cur) {
            const char *cur_obj = strchr(cur, '{');
            if (cur_obj) {
                json_find_num(cur_obj, "temperature_2m", &t2m);
                json_find_num(cur_obj, "relative_humidity_2m", &hum);
                json_find_num(cur_obj, "apparent_temperature", &app);
                json_find_num(cur_obj, "is_day", &isday);
                json_find_num(cur_obj, "weather_code", &wc);
                json_find_num(cur_obj, "wind_speed_10m", &ws);
                json_find_num(cur_obj, "wind_direction_10m", &wd);
                json_find_num(cur_obj, "pressure_msl", &pres);
                json_find_num(cur_obj, "cloud_cover", &cloud);
                json_find_num(cur_obj, "precipitation", &prec);
                json_find_num(cur_obj, "visibility", &vis);
                json_find_str(cur_obj, "time", cur_time, sizeof(cur_time));
            }
        }

        char dates[DAY_SHOW][16];
        double dcodes[DAY_SHOW] = {0}, dmax[DAY_SHOW] = {0}, dmin[DAY_SHOW] = {0};
        double duv[DAY_SHOW] = {0}, dprob[DAY_SHOW] = {0};
        char sunr[DAY_SHOW][24], suns[DAY_SHOW][24];
        memset(dates, 0, sizeof(dates));
        memset(sunr, 0, sizeof(sunr));
        memset(suns, 0, sizeof(suns));
        if (daily) {
            const char *p;
            if ((p = strstr(daily, "\"time\""))) parse_array_strs(p, &dates[0][0], 16, DAY_SHOW);
            if ((p = strstr(daily, "\"weather_code\""))) parse_array_nums(p, dcodes, DAY_SHOW);
            if ((p = strstr(daily, "\"temperature_2m_max\""))) parse_array_nums(p, dmax, DAY_SHOW);
            if ((p = strstr(daily, "\"temperature_2m_min\""))) parse_array_nums(p, dmin, DAY_SHOW);
            if ((p = strstr(daily, "\"sunrise\""))) parse_array_strs(p, &sunr[0][0], 24, DAY_SHOW);
            if ((p = strstr(daily, "\"sunset\""))) parse_array_strs(p, &suns[0][0], 24, DAY_SHOW);
            if ((p = strstr(daily, "\"uv_index_max\""))) parse_array_nums(p, duv, DAY_SHOW);
            if ((p = strstr(daily, "\"precipitation_probability_max\""))) parse_array_nums(p, dprob, DAY_SHOW);
        }

        double htemps[96];
        double hprobs[96];
        int hcnt = 0;
        const char *hourly = strstr(buf, "\"hourly\"");
        if (hourly) {
            const char *p;
            if ((p = strstr(hourly, "\"temperature_2m\""))) {
                int n1 = parse_array_nums(p, htemps, 96);
                if (n1 > 0) hcnt = n1;
            }
            if ((p = strstr(hourly, "\"precipitation_probability\""))) {
                int n2 = parse_array_nums(p, hprobs, 96);
                if (n2 < hcnt) hcnt = n2;
            }
        }

        int hour0 = 0;
        if (cur_time[0] && strlen(cur_time) >= 13) hour0 = atoi(cur_time + 11);

        /* Air quality, best effort */
        char aqi_s[16] = "--", pm25_s[16] = "--", pm10_s[16] = "--";
        int aqi_v = -1;
        if (aqi_buf) {
            char aurl[384];
            snprintf(aurl, sizeof(aurl),
                "http://air-quality-api.open-meteo.com/v1/air-quality?latitude=%.4f&longitude=%.4f"
                "&current=us_aqi,pm2_5,pm10&timezone=auto",
                lat, lon);
            int ast = http_get(aurl, aqi_buf, 4096);
            if (ast == 200) {
                double aq = -1, p25 = -1, p10 = -1;
                if (json_find_num(aqi_buf, "us_aqi", &aq) == 0 && aq >= 0) {
                    aqi_v = (int)(aq + 0.5);
                    snprintf(aqi_s, sizeof(aqi_s), "%d", aqi_v);
                }
                if (json_find_num(aqi_buf, "pm2_5", &p25) == 0 && p25 >= 0) {
                    snprintf(pm25_s, sizeof(pm25_s), "%.0f", p25);
                }
                if (json_find_num(aqi_buf, "pm10", &p10) == 0 && p10 >= 0) {
                    snprintf(pm10_s, sizeof(pm10_s), "%.0f", p10);
                }
            }
        }

        pthread_mutex_lock(&g_wlock);
        snprintf(g_city_name, sizeof(g_city_name), "%s", city);
        snprintf(g_cur_temp, sizeof(g_cur_temp), "%.0f°C", t2m);
        snprintf(g_feels_temp, sizeof(g_feels_temp), "%.0f°C", app);
        snprintf(g_humidity, sizeof(g_humidity), "%.0f%%", hum);
        snprintf(g_wind, sizeof(g_wind), "%.0f km/h", ws);
        snprintf(g_winddir, sizeof(g_winddir), "%s风", wind_dir_name((int)wd));
        snprintf(g_pressure, sizeof(g_pressure), "%.0f hPa", pres);
        snprintf(g_visibility, sizeof(g_visibility), "%.1f km", vis / 1000.0);
        snprintf(g_cloud, sizeof(g_cloud), "%.0f%%", cloud);
        snprintf(g_precip, sizeof(g_precip), "%.1f mm", prec);
        g_is_day = (int)isday;
        g_wcode = (int)wc;
        for (int i = 0; i < DAY_SHOW; i++) {
            snprintf(g_day_date[i], 16, "%s", dates[i][5] ? dates[i] + 5 : dates[i]);
            g_day_code[i] = (int)dcodes[i];
            snprintf(g_day_min[i], 12, "%.0f°", dmin[i]);
            snprintf(g_day_max[i], 12, "%.0f°", dmax[i]);
            snprintf(g_day_prob[i], 8, "%.0f%%", dprob[i]);
            snprintf(g_day_uv[i], 12, "%.1f", duv[i]);
            snprintf(g_sunrise[i], 8, "%s", strlen(sunr[i]) > 13 ? sunr[i] + 11 : "--:--");
            snprintf(g_sunset[i], 8, "%s", strlen(suns[i]) > 13 ? suns[i] + 11 : "--:--");
        }
        snprintf(g_aqi, sizeof(g_aqi), "%s", aqi_s);
        snprintf(g_pm25, sizeof(g_pm25), "%s", pm25_s);
        snprintf(g_pm10, sizeof(g_pm10), "%s", pm10_s);
        g_aqi_val = aqi_v;
        g_hour_cnt = 0;
        g_hour_start = hour0;
        for (int i = 0; i < HOUR_SHOW; i++) {
            int src = hour0 + i;
            if (src >= hcnt) break;
            g_hour_temp[i] = htemps[src];
            g_hour_prob[i] = (int)(hprobs[src] + 0.5);
            g_hour_cnt++;
        }
        g_has_data = 1;
        g_last_fetch_failed = 0;
        g_err_msg[0] = '\0';
        g_dirty = 1;
        pthread_mutex_unlock(&g_wlock);
    } else {
        pthread_mutex_lock(&g_wlock);
        snprintf(g_err_msg, sizeof(g_err_msg), "网络请求失败 (code=%d)", st);
        g_last_fetch_failed = 1;
        g_dirty = 1;
        pthread_mutex_unlock(&g_wlock);
    }

    free(buf);
    free(aqi_buf);
    g_fetching = 0;
    return NULL;
}

static void start_fetch(void) {
    if (g_fetching) return;
    g_fetching = 1;
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, weather_fetch_thread, (void *)(intptr_t)g_city_idx) != 0) {
        g_fetching = 0;
    }
    pthread_attr_destroy(&attr);
}

static void weather_cycle_city(int delta) {
    g_city_idx = (g_city_idx + delta + CITY_COUNT) % CITY_COUNT;
    weather_save_city();
    g_last_fetch_ms = 0;
    g_last_fetch_failed = 0;
    start_fetch();
}

void weather_init(void) {
    weather_load_city();
    start_fetch();
}

void weather_shutdown(void) {}

void weather_get_brief(char *out, size_t len) {
    pthread_mutex_lock(&g_wlock);
    if (g_has_data) {
        snprintf(out, len, "%s · %s · %s", g_city_name, wmo_desc(g_wcode), g_cur_temp);
    } else {
        out[0] = '\0';
    }
    pthread_mutex_unlock(&g_wlock);
}

void weather_refresh_if_needed(void) {
    if ((!g_has_data || g_last_fetch_failed) && !g_fetching) {
        start_fetch();
    }
}

static void get_weather_rects(Rect *b_prev, Rect *b_city, Rect *b_next, Rect *rf, Rect tabs[3]) {
    int w = gfx_width();
    int y = TOPBAR_H + 10;
    *b_prev = (Rect){26, y, 40, 44};
    *b_city = (Rect){74, y, 150, 44};
    *b_next = (Rect){228, y, 40, 44};
    *rf     = (Rect){w - 26 - 90, y, 90, 44};
    int ty = y;
    int tx = 300;
    for (int i = 0; i < 3; i++) tabs[i] = (Rect){tx + i * 100, ty, 100, 44};
}

void weather_handle_event(AppState *st, const TouchEvent *ev) {
    if (ev->type == TOUCH_SWIPE_LEFT) {
        weather_cycle_city(1);
        st->need_redraw = 1;
        return;
    }
    if (ev->type == TOUCH_SWIPE_RIGHT) {
        weather_cycle_city(-1);
        st->need_redraw = 1;
        return;
    }
    if (ev->type != TOUCH_TAP) return;
    if (app_handle_topbar_tap(st, ev->x, ev->y, 1)) return;

    Rect b_prev, b_city, b_next, rf, tabs[3];
    get_weather_rects(&b_prev, &b_city, &b_next, &rf, tabs);

    if (rect_contains(b_prev, ev->x, ev->y)) {
        weather_cycle_city(-1);
        st->need_redraw = 1;
    } else if (rect_contains(b_next, ev->x, ev->y) || rect_contains(b_city, ev->x, ev->y)) {
        weather_cycle_city(1);
        st->need_redraw = 1;
    } else if (rect_contains(rf, ev->x, ev->y)) {
        g_last_fetch_ms = 0;
        start_fetch();
        st->need_redraw = 1;
    } else {
        for (int i = 0; i < 3; i++) {
            if (rect_contains(tabs[i], ev->x, ev->y)) {
                g_tab = i;
                st->need_redraw = 1;
                break;
            }
        }
    }
}

void weather_tick(AppState *st) {
    if (g_dirty) {
        g_dirty = 0;
        st->need_redraw = 1;
    }
    if (st && !g_fetching) {
        if (g_last_fetch_ms == 0) {
            g_last_fetch_ms = st->now_ms;
        } else if ((!g_has_data || g_last_fetch_failed) && st->now_ms - g_last_fetch_ms >= 30000ULL) {
            /* 尚未拉到天气或切换/刷新失败，每 30s 自动重试，绝不死等 30 分钟 */
            g_last_fetch_ms = st->now_ms;
            start_fetch();
        } else if (g_has_data && !g_last_fetch_failed && st->now_ms - g_last_fetch_ms >= 1800000ULL) {
            /* 已有数据，每 30 分钟后台静默刷新一次 */
            g_last_fetch_ms = st->now_ms;
            start_fetch();
        }
    }
}

static void draw_weather_icon(int cx, int cy, int code, int is_day) {
    uint16_t ink = UI->ink;
    if (code == 0) {
        gfx_stroke_circle(cx, cy, 14, 2, ink);
        static const int dir[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};
        for (int i = 0; i < 8; i++) {
            int ddx = dir[i][0], ddy = dir[i][1];
            gfx_draw_line(cx + ddx * 19, cy + ddy * 19, cx + ddx * 27, cy + ddy * 27, 2, ink);
        }
    } else if (code >= 51) {
        gfx_stroke_circle(cx - 10, cy - 4, 10, 2, ink);
        gfx_stroke_circle(cx + 10, cy - 6, 12, 2, ink);
        gfx_stroke_circle(cx, cy + 4, 11, 2, ink);
        gfx_draw_line(cx - 18, cy + 6, cx + 20, cy + 6, 2, ink);
        for (int i = -10; i <= 14; i += 8) {
            gfx_draw_line(cx + i, cy + 14, cx + i - 4, cy + 24, 2, UI->accent);
        }
    } else {
        gfx_stroke_circle(cx - 12, cy - 12, 9, 2, ink);
        gfx_stroke_circle(cx - 2, cy - 2, 11, 2, ink);
        gfx_stroke_circle(cx + 12, cy - 4, 12, 2, ink);
        gfx_draw_line(cx - 14, cy + 6, cx + 22, cy + 6, 2, ink);
    }
    (void)is_day;
}

static void render_tab_current(AppState *st, int y, int w, int h) {
    char city[48], temp[16], feels[16], hum[16], wind[16], winddir[16], pressure[16];
    int code = 0, has = 0, is_day = 1;
    char err[64];
    char vis[16], cloud[16], precip[16];
    char ddate[DAY_SHOW][16], dmin[DAY_SHOW][12], dmax[DAY_SHOW][12], dprob[DAY_SHOW][8];
    int dcode[DAY_SHOW];

    pthread_mutex_lock(&g_wlock);
    snprintf(city, sizeof(city), "%s", g_city_name);
    snprintf(temp, sizeof(temp), "%s", g_cur_temp);
    snprintf(feels, sizeof(feels), "%s", g_feels_temp);
    snprintf(hum, sizeof(hum), "%s", g_humidity);
    snprintf(wind, sizeof(wind), "%s", g_wind);
    snprintf(winddir, sizeof(winddir), "%s", g_winddir);
    snprintf(pressure, sizeof(pressure), "%s", g_pressure);
    snprintf(vis, sizeof(vis), "%s", g_visibility);
    snprintf(cloud, sizeof(cloud), "%s", g_cloud);
    snprintf(precip, sizeof(precip), "%s", g_precip);
    snprintf(err, sizeof(err), "%s", g_err_msg);
    code = g_wcode;
    has = g_has_data;
    is_day = g_is_day;
    for (int i = 0; i < DAY_SHOW; i++) {
        snprintf(ddate[i], 16, "%s", g_day_date[i]);
        snprintf(dmin[i], 12, "%s", g_day_min[i]);
        snprintf(dmax[i], 12, "%s", g_day_max[i]);
        snprintf(dprob[i], 8, "%s", g_day_prob[i]);
        dcode[i] = g_day_code[i];
    }
    pthread_mutex_unlock(&g_wlock);

    /* 主信息不做卡片：以天气图标 + 巨号温度作为版面主角 */
    int icon_cx = 26 + 46, icon_cy = y + 62;
    draw_weather_icon(icon_cx, icon_cy, code, is_day);

    gfx_draw_text(26 + 108, y + 2, city, 17, UI->muted);
    gfx_draw_text_bold(26 + 108, y + 22, temp, 62, UI->ink);
    int temp_w = gfx_measure_text(temp, 62);
    int desc_x = 26 + 108 + temp_w + 22;
    if (desc_x < 26 + 290) desc_x = 26 + 290;
    int desc_w = w - 26 - desc_x;
    if (desc_w > 40) {
        gfx_set_clip(desc_x, y + 22, desc_w, 86);
        gfx_draw_text(desc_x, y + 30, wmo_desc(code), 24, UI->ink);
        gfx_draw_text(desc_x, y + 68,
                      err[0] ? err : (has ? wmo_tip(code, (float)atof(temp), (float)atof(dprob[0])) : "正在获取天气数据"),
                      15, err[0] ? UI->danger : UI->muted);
        gfx_reset_clip();
    }

    int my = y + 122;
    ui_hairline(26, my, w - 52);
    int mcol = (w - 52) / 4;
    const char *mlabel[4] = {"体感", "湿度", "风", "气压"};
    char mvalue[4][32];
    snprintf(mvalue[0], sizeof(mvalue[0]), "%s", feels);
    snprintf(mvalue[1], sizeof(mvalue[1]), "%s", hum);
    snprintf(mvalue[2], sizeof(mvalue[2]), "%s %s", winddir, wind);
    snprintf(mvalue[3], sizeof(mvalue[3]), "%s", pressure);
    for (int i = 0; i < 4; i++) {
        gfx_draw_text(26 + i * mcol, my + 12, mlabel[i], UI_T_LABEL, UI->muted);
        gfx_draw_text(26 + i * mcol, my + 30, mvalue[i], 17, UI->ink);
    }

    int fy = my + 64;
    int fh = h - fy - 14;
    int gap = 12;
    int fw = (w - 52 - gap * (DAY_SHOW - 1)) / DAY_SHOW;
    const char *labels[DAY_SHOW] = {"今天", "明天", "后天", "第四天"};
    for (int i = 0; i < DAY_SHOW; i++) {
        Rect fc = {26 + i * (fw + gap), fy, fw, fh};
        ui_card(fc, 0);
        char hd[40];
        snprintf(hd, sizeof(hd), "%s", labels[i]);
        gfx_draw_text(fc.x + 14, fc.y + 12, hd, 15, UI->muted);
        gfx_draw_text(fc.x + 14, fc.y + 34, wmo_desc(dcode[i]), 19, UI->ink);
        char rng[32];
        snprintf(rng, sizeof(rng), "%s / %s", dmin[i][0] ? dmin[i] : "--", dmax[i][0] ? dmax[i] : "--");
        gfx_draw_text(fc.x + 14, fc.y + 62, rng, 17, UI->ink_soft);
        char pb[24];
        snprintf(pb, sizeof(pb), "降水 %s", dprob[i][0] ? dprob[i] : "--");
        gfx_draw_text(fc.x + 14, fc.y + 86, pb, 13, UI->accent);
    }
}

static void render_tab_hourly(AppState *st, int y, int w, int h) {
    double temps[HOUR_SHOW];
    int probs[HOUR_SHOW];
    int cnt = 0, start_h = 0;

    pthread_mutex_lock(&g_wlock);
    cnt = g_hour_cnt;
    start_h = g_hour_start;
    for (int i = 0; i < HOUR_SHOW; i++) {
        temps[i] = g_hour_temp[i];
        probs[i] = g_hour_prob[i];
    }
    pthread_mutex_unlock(&g_wlock);

    Rect box = {26, y, w - 52, 182};
    ui_card(box, 0);
    gfx_draw_text(box.x + 16, box.y + 12, "未来 24 小时气温（℃）", 15, UI->muted);

    if (cnt < 2) {
        gfx_draw_text(box.x + 16, box.y + 66, "暂无逐时数据，点击「刷新」重试", 20, COL_MUTED);
    } else {
        double mn = temps[0], mx = temps[0];
        for (int i = 1; i < cnt; i++) {
            if (temps[i] < mn) mn = temps[i];
            if (temps[i] > mx) mx = temps[i];
        }
        if (mx - mn < 4.0) { mn -= 2.0; mx += 2.0; }

        int px0 = box.x + 34, px1 = box.x + box.w - 20;
        int py0 = box.y + 42, py1 = box.y + box.h - 40;
        gfx_draw_line(px0, py1, px1, py1, 1, UI->hairline);

        int step = (px1 - px0) / (cnt - 1);
        if (step < 1) step = 1;
        int prev_x = 0, prev_y = 0;
        for (int i = 0; i < cnt; i++) {
            double ratio = (temps[i] - mn) / (mx - mn);
            int x = px0 + i * step;
            int yr = py1 - (int)(ratio * (py1 - py0));
            if (i > 0) {
                gfx_draw_line(prev_x, prev_y, x, yr, 2, UI->accent);
            }
            gfx_fill_circle(x, yr, 3, UI->accent);
            prev_x = x;
            prev_y = yr;
        }
        for (int i = 0; i < cnt; i += 4) {
            int x = px0 + i * step;
            int hr = (start_h + i) % 24;
            char lbl[8];
            snprintf(lbl, sizeof(lbl), "%02d:00", hr);
            gfx_draw_text(x - 18, py1 + 8, lbl, 13, UI->muted);
            char tv[8];
            snprintf(tv, sizeof(tv), "%.0f", temps[i]);
            int ratio_y = py1 - (int)(((temps[i] - mn) / (mx - mn)) * (py1 - py0));
            gfx_draw_text(x - 8, ratio_y - 22, tv, 14, UI->ink);
        }
    }

    Rect pbox = {26, y + 192, w - 52, h - y - 192 - 14};
    if (pbox.h < 40) pbox.h = 40;
    ui_card(pbox, 0);
    gfx_draw_text(pbox.x + 16, pbox.y + 10, "降水概率（%）", 15, UI->muted);
    if (cnt >= 2) {
        int peak = 0;
        for (int i = 0; i < cnt; i++) if (probs[i] > peak) peak = probs[i];
        char pk[32];
        snprintf(pk, sizeof(pk), "峰值 %d%%", peak);
        gfx_draw_text_centered((Rect){pbox.x + pbox.w - 120, pbox.y + 8, 104, 22}, pk, 16,
                               peak >= 60 ? COL_BLUE : COL_MUTED);

        int scale = peak > 0 ? peak : 1;
        if (scale < 10) scale = 10;
        int bx0 = pbox.x + 16;
        int bar_w = (pbox.w - 32) / HOUR_SHOW;
        if (bar_w < 4) bar_w = 4;
        int base = pbox.y + pbox.h - 8;
        int max_h = pbox.h - 44;
        for (int i = 0; i < cnt; i++) {
            int bh = (probs[i] * max_h) / scale;
            if (bh < 3) bh = 3;
            uint16_t c = probs[i] >= 60 ? UI->accent : UI->ink_soft;
            gfx_fill_round_rect(bx0 + i * bar_w, base - bh, bar_w - 2, bh, 2, c);
        }
    }
}

static void draw_detail_cell(Rect r, const char *label, const char *value, const char *sub, uint16_t vcol) {
    gfx_draw_text(r.x, r.y + 6, label, UI_T_LABEL, UI->muted);
    gfx_draw_text(r.x, r.y + 26, value, 24, vcol);
    if (sub && sub[0]) {
        int vw = gfx_measure_text(value, 24);
        int sw = gfx_measure_text(sub, 13);
        int sx = r.x + r.w - sw;
        int min_x = r.x + vw + 10;
        if (sx < min_x) sx = min_x;
        int clip_w = r.x + r.w - sx;
        if (clip_w > 12) {
            gfx_set_clip(sx, r.y + 24, clip_w, 34);
            gfx_draw_text(sx, r.y + 32, sub, 13, UI->muted);
            gfx_reset_clip();
        }
    }
}

static void render_tab_detail(AppState *st, int y, int w, int h) {
    char feels[16], hum[16], wind[16], winddir[16], pres[16], vis[16];
    char uvi[16], sunrise[8], sunset[8], aqi[16], pm25[16], pm10[16];
    char city[48], temp[16];
    int aqi_v = -1, wcode = 0;

    pthread_mutex_lock(&g_wlock);
    snprintf(feels, sizeof(feels), "%s", g_feels_temp);
    snprintf(hum, sizeof(hum), "%s", g_humidity);
    snprintf(wind, sizeof(wind), "%s", g_wind);
    snprintf(winddir, sizeof(winddir), "%s", g_winddir);
    snprintf(pres, sizeof(pres), "%s", g_pressure);
    snprintf(vis, sizeof(vis), "%s", g_visibility);
    snprintf(uvi, sizeof(uvi), "%s", g_day_uv[0]);
    snprintf(sunrise, sizeof(sunrise), "%s", g_sunrise[0]);
    snprintf(sunset, sizeof(sunset), "%s", g_sunset[0]);
    snprintf(aqi, sizeof(aqi), "%s", g_aqi);
    snprintf(pm25, sizeof(pm25), "%s", g_pm25);
    snprintf(pm10, sizeof(pm10), "%s", g_pm10);
    snprintf(city, sizeof(city), "%s", g_city_name);
    snprintf(temp, sizeof(temp), "%s", g_cur_temp);
    aqi_v = g_aqi_val;
    wcode = g_wcode;
    pthread_mutex_unlock(&g_wlock);

    int gap = 24;
    int cw = (w - 52 - gap) / 2;
    int ch = 72;
    int col0 = 26, col1 = 26 + cw + gap;
    int r0 = y, r1 = y + ch + gap, r2 = y + (ch + gap) * 2;

    char sub[32];
    draw_detail_cell((Rect){col0, r0, cw, ch}, "体感温度", feels, city, COL_CYAN);
    snprintf(sub, sizeof(sub), "当前 %s", temp);
    draw_detail_cell((Rect){col1, r0, cw, ch}, "相对湿度", hum, sub, COL_CYAN);
    draw_detail_cell((Rect){col0, r1, cw, ch}, "风向风力", winddir, wind, COL_TEXT);
    draw_detail_cell((Rect){col1, r1, cw, ch}, "气压", pres, "海平面", COL_TEXT);
    draw_detail_cell((Rect){col0, r2, cw, ch}, "能见度", vis, "", COL_TEXT);

    uint16_t acol = COL_EMERALD;
    if (aqi_v > 50) acol = COL_AMBER;
    if (aqi_v > 100) acol = COL_ROSE;
    if (aqi_v > 150) acol = COL_PURPLE;
    snprintf(sub, sizeof(sub), "PM2.5 %s / PM10 %s", pm25, pm10);
    draw_detail_cell((Rect){col1, r2, cw, ch}, "空气质量", aqi, sub, acol);

    int r3 = r2 + ch + 10;
    char info[160];
    snprintf(info, sizeof(info), "日出 %s   日落 %s   紫外线 %s   %s", sunrise, sunset, uvi, aqi_level(aqi_v));
    ui_hairline(26, r2 + ch + 10, w - 52);
    gfx_draw_text(26, r3 + 6, info, 15, UI->ink_soft);

    char tip[160];
    snprintf(tip, sizeof(tip), "%s", wmo_tip(wcode, (float)atof(temp), 0));
    gfx_draw_text(26, r3 + 30, tip, 14, UI->muted);
}

void weather_render(AppState *st) {
    gfx_clear_wallpaper(st->wallpaper_theme);
    app_draw_topbar(st, "天气", 1);

    int w = gfx_width(), h = gfx_height();
    Rect b_prev, b_city, b_next, rf, tabs[3];
    get_weather_rects(&b_prev, &b_city, &b_next, &rf, tabs);

    /* 城市：< 城市名 > 是一条纯文字控件，刷新留在右侧 */
    int cx = b_prev.x + 18, cy = b_prev.y + 22;
    gfx_fill_circle(cx, cy, 17, UI->surface);
    gfx_stroke_circle(cx, cy, 17, 1, UI->hairline);
    gfx_draw_line(cx + 3, cy - 5, cx - 2, cy, 1, UI->ink_soft);
    gfx_draw_line(cx - 2, cy, cx + 3, cy + 5, 1, UI->ink_soft);

    char clbl[64];
    snprintf(clbl, sizeof(clbl), "%s", g_cities[g_city_idx].name);
    gfx_draw_text_bold(b_city.x, b_city.y + 10, clbl, 19, UI->ink);

    int nx = b_next.x + 6, ny = b_next.y + 22;
    gfx_fill_circle(nx, ny, 17, UI->surface);
    gfx_stroke_circle(nx, ny, 17, 1, UI->hairline);
    gfx_draw_line(nx - 3, ny - 5, nx + 2, ny, 1, UI->ink_soft);
    gfx_draw_line(nx + 2, ny, nx - 3, ny + 5, 1, UI->ink_soft);

    ui_btn(rf, g_fetching ? "更新中" : "刷新", UI_BTN_GHOST, 0, 16);

    const char *tab_labels[3] = {"实时", "逐时", "详情"};
    Rect seg = {tabs[0].x, tabs[0].y, 300, 44};
    ui_segmented(seg, tab_labels, 3, g_tab, 16);

    int ty = seg.y + seg.h + 18;
    if (g_tab == 0) render_tab_current(st, ty, w, h);
    else if (g_tab == 1) render_tab_hourly(st, ty, w, h);
    else render_tab_detail(st, ty, w, h);
}
