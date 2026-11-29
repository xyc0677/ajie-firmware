/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 离线农历实现。算法自写：年表逐年累加天数定位农历日；节气用太阳视黄经牛顿迭代求交节时刻。
 * 年表是历法事实数据（香港天文台 1900–2100 公历与农历对照表的压缩形式），不含第三方代码；
 * 只有老黄历的宜忌词池及按日支选取的规则移植自 CrossMux（MIT），出处写在定义处。
 *
 * AJie offline lunar calendar. Own implementation: walk the year table to locate the lunar day;
 * solve solar-term instants by Newton iteration on the Sun's apparent longitude. The year table is
 * calendar fact data (a compressed form of the Hong Kong Observatory 1900–2100 conversion tables)
 * and contains no third-party code, except the almanac yi/ji word pools and their day-branch rule, which
 * are ported from CrossMux (MIT) and credited where they are defined.
 *
 * 年表每项 17 位：bit0-3 闰几月（0 无）；bit4-15 正月到腊月大小（bit15=正月，1 为 30 天）；bit16 闰月大小。
 * Each entry has 17 bits: bits 0-3 leap month (0 none); bits 4-15 month sizes from month 1 (bit 15)
 * to month 12 (bit 4), 1 = 30 days; bit 16 the leap month size.
 *
 * 与 ICU（苹果/安卓系统农历）的差异只有 1914、1915、1916、1920（民国初年用北京地方时）和 2097
 * （当年一次朔接近午夜）五年里的个别月大小；这里按天文台表。
 * Differences from ICU (system Chinese calendars) are limited to single month sizes in 1914, 1915,
 * 1916, 1920 (early Republic used Beijing local time) and 2097 (a new moon close to midnight); this
 * table follows the Observatory.
 */
#include "ajie_lunar.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const uint32_t k_info[AJ_LUNAR_MAX_YEAR - AJ_LUNAR_MIN_YEAR + 1] = {
    0x04bd8, 0x04ae0, 0x0a570, 0x054d5, 0x0d260, 0x0d950, 0x16554, 0x056a0, 0x09ad0, 0x055d2,  // 1900
    0x04ae0, 0x0a5b6, 0x0a4d0, 0x0d250, 0x1d255, 0x0b540, 0x0d6a0, 0x0ada2, 0x095b0, 0x14977,  // 1910
    0x04970, 0x0a4b0, 0x0b4b5, 0x06a50, 0x06d40, 0x1ab54, 0x02b60, 0x09570, 0x052f2, 0x04970,  // 1920
    0x06566, 0x0d4a0, 0x0ea50, 0x16a95, 0x05ad0, 0x02b60, 0x186e3, 0x092e0, 0x1c8d7, 0x0c950,  // 1930
    0x0d4a0, 0x1d8a6, 0x0b550, 0x056a0, 0x1a5b4, 0x025d0, 0x092d0, 0x0d2b2, 0x0a950, 0x0b557,  // 1940
    0x06ca0, 0x0b550, 0x15355, 0x04da0, 0x0a5b0, 0x14573, 0x052b0, 0x0a9a8, 0x0e950, 0x06aa0,  // 1950
    0x0aea6, 0x0ab50, 0x04b60, 0x0aae4, 0x0a570, 0x05260, 0x0f263, 0x0d950, 0x05b57, 0x056a0,  // 1960
    0x096d0, 0x04dd5, 0x04ad0, 0x0a4d0, 0x0d4d4, 0x0d250, 0x0d558, 0x0b540, 0x0b6a0, 0x195a6,  // 1970
    0x095b0, 0x049b0, 0x0a974, 0x0a4b0, 0x0b27a, 0x06a50, 0x06d40, 0x0af46, 0x0ab60, 0x09570,  // 1980
    0x04af5, 0x04970, 0x064b0, 0x074a3, 0x0ea50, 0x06b58, 0x05ac0, 0x0ab60, 0x096d5, 0x092e0,  // 1990
    0x0c960, 0x0d954, 0x0d4a0, 0x0da50, 0x07552, 0x056a0, 0x0abb7, 0x025d0, 0x092d0, 0x0cab5,  // 2000
    0x0a950, 0x0b4a0, 0x0baa4, 0x0ad50, 0x055d9, 0x04ba0, 0x0a5b0, 0x15176, 0x052b0, 0x0a930,  // 2010
    0x07954, 0x06aa0, 0x0ad50, 0x05b52, 0x04b60, 0x0a6e6, 0x0a4e0, 0x0d260, 0x0ea65, 0x0d530,  // 2020
    0x05aa0, 0x076a3, 0x096d0, 0x04afb, 0x04ad0, 0x0a4d0, 0x1d0b6, 0x0d250, 0x0d520, 0x0dd45,  // 2030
    0x0b5a0, 0x056d0, 0x055b2, 0x049b0, 0x0a577, 0x0a4b0, 0x0aa50, 0x1b255, 0x06d20, 0x0ada0,  // 2040
    0x14b63, 0x09370, 0x049f8, 0x04970, 0x064b0, 0x168a6, 0x0ea50, 0x06b20, 0x1a6c4, 0x0aae0,  // 2050
    0x092e0, 0x0d2e3, 0x0c960, 0x0d557, 0x0d4a0, 0x0da50, 0x05d55, 0x056a0, 0x0a6d0, 0x055d4,  // 2060
    0x052d0, 0x0a9b8, 0x0a950, 0x0b4a0, 0x0b6a6, 0x0ad50, 0x055a0, 0x0aba4, 0x0a5b0, 0x052b0,  // 2070
    0x0b273, 0x06930, 0x07337, 0x06aa0, 0x0ad50, 0x14b55, 0x04b60, 0x0a570, 0x054e4, 0x0d160,  // 2080
    0x0e968, 0x0d520, 0x0daa0, 0x16aa6, 0x056d0, 0x04ae0, 0x0a9d4, 0x0a2d0, 0x0d150, 0x0f252,  // 2090
    0x0d520,                                                                                    // 2100
};

static const char* const k_stem[10] = { "甲", "乙", "丙", "丁", "戊", "己", "庚", "辛", "壬", "癸" };
static const char* const k_branch[12] = { "子", "丑", "寅", "卯", "辰", "巳", "午", "未", "申", "酉", "戌", "亥" };
static const char* const k_zodiac[12] = { "鼠", "牛", "虎", "兔", "龙", "蛇", "马", "羊", "猴", "鸡", "狗", "猪" };
static const char* const k_month[12] = { "正", "二", "三", "四", "五", "六", "七", "八", "九", "十", "冬", "腊" };
static const char* const k_digit[10] = { "", "一", "二", "三", "四", "五", "六", "七", "八", "九" };
static const char* const k_term[24] = {
    "小寒", "大寒", "立春", "雨水", "惊蛰", "春分", "清明", "谷雨", "立夏", "小满", "芒种", "夏至",
    "小暑", "大暑", "立秋", "处暑", "白露", "秋分", "寒露", "霜降", "立冬", "小雪", "大雪", "冬至",
};

/* ---- 公历天序号 / Civil day numbers ---- */

// Howard Hinnant 的 days_from_civil / civil_from_days（公有领域算法）。
// Howard Hinnant's days_from_civil / civil_from_days (public-domain algorithms).
int ajie_days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void ajie_civil_from_days(int z, int* y, int* m, int* d) {
    z += 719468;
    const int era = (z >= 0 ? z : z - 146096) / 146097;
    const int doe = z - era * 146097;
    const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + era * 400 + (*m <= 2);
}

static bool valid_civil(int y, int m, int d) {
    static const int k_md[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12 || d < 1) return false;
    int n = k_md[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) n = 29;
    return d <= n;
}

/* ---- 年表 / Year table ---- */

static uint32_t info(int ly) { return k_info[ly - AJ_LUNAR_MIN_YEAR]; }

int ajie_lunar_leap_month(int ly) {
    if (ly < AJ_LUNAR_MIN_YEAR || ly > AJ_LUNAR_MAX_YEAR) return 0;
    return (int)(info(ly) & 0xF);
}

static int leap_days(int ly) {
    if (!ajie_lunar_leap_month(ly)) return 0;
    return (info(ly) & 0x10000) ? 30 : 29;
}

int ajie_lunar_month_days(int ly, int lm, bool leap) {
    if (ly < AJ_LUNAR_MIN_YEAR || ly > AJ_LUNAR_MAX_YEAR || lm < 1 || lm > 12) return 0;
    if (leap) return ajie_lunar_leap_month(ly) == lm ? leap_days(ly) : 0;
    return (info(ly) & (0x10000u >> lm)) ? 30 : 29;
}

static int year_days(int ly) {
    int n = 348;  // 12 × 29
    for (uint32_t bit = 0x8000; bit > 0x8; bit >>= 1) n += (info(ly) & bit) ? 1 : 0;
    return n + leap_days(ly);
}

// 1900 年正月初一 = 1900-01-31。/ Lunar New Year 1900 was 1900-01-31.
#define BASE_DAY (-25537)  // ajie_days_from_civil(1900, 1, 31)

/* ---- 节气 / Solar terms ---- */

#define DEG (3.14159265358979323846 / 180.0)

// 太阳视黄经（度），jde 为力学时儒略日。Meeus 第 25 章。/ Apparent solar longitude in degrees (Meeus ch. 25).
static double sun_longitude(double jde) {
    const double t = (jde - 2451545.0) / 36525.0;
    const double l0 = 280.46646 + 36000.76983 * t + 0.0003032 * t * t;
    const double mm = (357.52911 + 35999.05029 * t - 0.0001537 * t * t) * DEG;
    const double c = (1.914602 - 0.004817 * t - 0.000014 * t * t) * sin(mm) + (0.019993 - 0.000101 * t) * sin(2 * mm) +
                     0.000289 * sin(3 * mm);
    const double om = (125.04 - 1934.136 * t) * DEG;
    double l = l0 + c - 0.00569 - 0.00478 * sin(om);
    l = fmod(l, 360.0);
    return l < 0 ? l + 360.0 : l;
}

// ΔT（秒）近似，Espenak & Meeus 分段多项式。/ ΔT in seconds, Espenak & Meeus piecewise fits.
static double delta_t(double y) {
    double t;
    if (y < 1920) { t = y - 1900; return -2.79 + 1.494119 * t - 0.0598939 * t * t + 0.0061966 * t * t * t - 0.000197 * t * t * t * t; }
    if (y < 1941) { t = y - 1920; return 21.20 + 0.84493 * t - 0.076100 * t * t + 0.0020936 * t * t * t; }
    if (y < 1961) { t = y - 1950; return 29.07 + 0.407 * t - t * t / 233 + t * t * t / 2547; }
    if (y < 1986) { t = y - 1975; return 45.45 + 1.067 * t - t * t / 260 - t * t * t / 718; }
    if (y < 2005) {
        t = y - 2000;
        return 63.86 + 0.3345 * t - 0.060374 * t * t + 0.0017275 * t * t * t + 0.000651814 * t * t * t * t +
               0.00002373599 * t * t * t * t * t;
    }
    if (y < 2050) { t = y - 2000; return 62.92 + 0.32217 * t + 0.005589 * t * t; }
    t = (y - 1820) / 100;
    return -20 + 32 * t * t - 0.5628 * (2150 - y);
}

// 第 idx 个节气的北京时间日期天序号。/ Beijing-time day number of term idx in year y.
static int term_daynum(int y, int idx) {
    const double target = fmod(285.0 + 15.0 * idx, 360.0);
    // 初值：该月 6 日或 21 日附近。/ Start near the 6th or 21st of its month.
    const int m = idx / 2 + 1;
    double jd = 2440587.5 + ajie_days_from_civil(y, m, idx % 2 ? 20 : 6);
    for (int i = 0; i < 6; i++) {
        double diff = target - sun_longitude(jd);
        while (diff > 180) diff -= 360;
        while (diff < -180) diff += 360;
        jd += diff / 0.98564736;
        if (fabs(diff) < 1e-7) break;
    }
    const double ut = jd - delta_t(y + (m - 0.5) / 12.0) / 86400.0;
    return (int)floor(ut + 8.0 / 24.0 - 2440587.5);
}

static int s_term_year = -1;
static uint8_t s_term_days[24];

static const uint8_t* term_table(int y) {
    if (y != s_term_year) {
        for (int i = 0; i < 24; i++) {
            int yy, mm, dd;
            ajie_civil_from_days(term_daynum(y, i), &yy, &mm, &dd);
            s_term_days[i] = (uint8_t)dd;
        }
        s_term_year = y;
    }
    return s_term_days;
}

int ajie_lunar_term_day(int y, int idx) {
    if (idx < 0 || idx > 23 || y < AJ_LUNAR_MIN_YEAR - 1 || y > AJ_LUNAR_MAX_YEAR + 1) return 0;
    return term_table(y)[idx];
}

const char* ajie_lunar_term_name(int idx) { return idx >= 0 && idx < 24 ? k_term[idx] : ""; }

void ajie_lunar_gz_name(int gz, char* out, int n) {
    gz = ((gz % 60) + 60) % 60;
    snprintf(out, (size_t)n, "%s%s", k_stem[gz % 10], k_branch[gz % 12]);
}

/* ---- 节日 / Festivals ---- */

static const char* lunar_festival(int m, int d, bool leap, int month_days) {
    if (leap) return NULL;
    if (m == 12 && d == month_days) return "除夕";
    static const struct { uint8_t m, d; const char* name; } k[] = {
        { 1, 1, "春节" }, { 1, 15, "元宵" }, { 2, 2, "龙抬头" }, { 5, 5, "端午" }, { 7, 7, "七夕" },
        { 7, 15, "中元" }, { 8, 15, "中秋" }, { 9, 9, "重阳" }, { 12, 8, "腊八" }, { 12, 23, "小年" },
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++)
        if (k[i].m == m && k[i].d == d) return k[i].name;
    return NULL;
}

static const char* solar_festival(int m, int d) {
    static const struct { uint8_t m, d; const char* name; } k[] = {
        { 1, 1, "元旦" }, { 2, 14, "情人节" }, { 3, 8, "妇女节" }, { 3, 12, "植树节" }, { 4, 1, "愚人节" },
        { 5, 1, "劳动节" }, { 5, 4, "青年节" }, { 6, 1, "儿童节" }, { 7, 1, "建党节" }, { 8, 1, "建军节" },
        { 9, 10, "教师节" }, { 10, 1, "国庆节" }, { 12, 24, "平安夜" }, { 12, 25, "圣诞节" },
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++)
        if (k[i].m == m && k[i].d == d) return k[i].name;
    return NULL;
}

/* ---- 转换 / Conversion ---- */

static void day_name(int d, char* out, size_t n) {
    if (d == 10) snprintf(out, n, "初十");
    else if (d == 20) snprintf(out, n, "二十");
    else if (d == 30) snprintf(out, n, "三十");
    else snprintf(out, n, "%s%s", d < 10 ? "初" : d < 20 ? "十" : "廿", k_digit[d % 10]);
}

bool ajie_lunar_from_solar(int y, int m, int d, aj_lunar_t* out) {
    if (!out || !valid_civil(y, m, d)) return false;
    memset(out, 0, sizeof(*out));
    const int dn = ajie_days_from_civil(y, m, d);
    int off = dn - BASE_DAY;
    if (off < 0 || y > AJ_LUNAR_MAX_YEAR) return false;
    int ly = AJ_LUNAR_MIN_YEAR;
    while (ly <= AJ_LUNAR_MAX_YEAR && off >= year_days(ly)) off -= year_days(ly++);
    if (ly > AJ_LUNAR_MAX_YEAR) return false;
    const int lp = ajie_lunar_leap_month(ly);
    int lm = 1, n = 0;
    bool leap = false;
    for (;;) {
        n = ajie_lunar_month_days(ly, lm, leap);
        if (off < n) break;
        off -= n;
        if (!leap && lm == lp) leap = true;
        else { leap = false; lm++; }
    }
    out->year = ly;
    out->month = lm;
    out->day = off + 1;
    out->leap = leap;
    out->month_days = n;
    out->gz_year = ((ly - 1984) % 60 + 60) % 60;  // 1984 甲子年 / 1984 was jiazi
    // 1949-10-01 是甲子日。/ 1949-10-01 was a jiazi day.
    out->gz_day = ((dn - ajie_days_from_civil(1949, 10, 1)) % 60 + 60) % 60;
    // 月干支：小寒起丑月，立春起寅月；立春前算上一年。/ Month pillar: Minor Cold opens chou, Start of Spring opens yin.
    {
        int k = (m - 1) * 2;  // 本月的“节” / this month's jie term
        int mi = d >= ajie_lunar_term_day(y, k) ? m : m - 1;  // 节后月序（1=丑月）/ jie month (1 = chou)
        int sy = y;  // 立春年 / solar year by Start of Spring
        if (mi <= 1) sy = y - 1;
        if (mi == 0) mi = 12;
        int branch = mi % 12;  // 1→丑 2→寅 … 12→子 / 1 = chou ... 12 = zi
        int ystem = ((sy - 1984) % 10 + 10) % 10;
        int yin_stem = (ystem * 2 + 2) % 10;  // 甲己之年丙作首 / yin-month stem
        int stem = (yin_stem + ((branch - 2 + 12) % 12)) % 10;
        for (int g = 0; g < 60; g++)
            if (g % 10 == stem && g % 12 == branch) { out->gz_month = g; break; }
    }
    const int t0 = (m - 1) * 2;
    if (ajie_lunar_term_day(y, t0) == d) out->term = t0;
    else if (ajie_lunar_term_day(y, t0 + 1) == d) out->term = t0 + 1;
    else out->term = -1;
    out->term_name = out->term >= 0 ? k_term[out->term] : NULL;
    out->festival = lunar_festival(lm, out->day, leap, n);
    if (!out->festival) out->festival = solar_festival(m, d);
    snprintf(out->month_str, sizeof(out->month_str), "%s%s月", leap ? "闰" : "", k_month[lm - 1]);
    day_name(out->day, out->day_str, sizeof(out->day_str));
    snprintf(out->date_str, sizeof(out->date_str), "%s%s", out->month_str, out->day_str);
    ajie_lunar_gz_name(out->gz_year, out->gz_str, sizeof(out->gz_str));
    snprintf(out->zodiac, sizeof(out->zodiac), "%s", k_zodiac[out->gz_year % 12]);
    snprintf(out->year_str, sizeof(out->year_str), "%s%s年", out->gz_str, out->zodiac);
    return true;
}

bool ajie_lunar_to_solar(int ly, int lm, int ld, bool leap, int* y, int* m, int* d) {
    if (ly < AJ_LUNAR_MIN_YEAR || ly > AJ_LUNAR_MAX_YEAR || lm < 1 || lm > 12 || ld < 1) return false;
    if (leap && ajie_lunar_leap_month(ly) != lm) leap = false;
    if (ld > ajie_lunar_month_days(ly, lm, leap)) return false;
    int off = 0;
    for (int yy = AJ_LUNAR_MIN_YEAR; yy < ly; yy++) off += year_days(yy);
    const int lp = ajie_lunar_leap_month(ly);
    for (int i = 1; i < lm; i++) {
        off += ajie_lunar_month_days(ly, i, false);
        if (i == lp) off += leap_days(ly);
    }
    if (leap) off += ajie_lunar_month_days(ly, lm, false);
    off += ld - 1;
    int yy, mm, dd;
    ajie_civil_from_days(BASE_DAY + off, &yy, &mm, &dd);
    if (yy > AJ_LUNAR_MAX_YEAR) return false;
    if (y) *y = yy;
    if (m) *m = mm;
    if (d) *d = dd;
    return true;
}

const char* ajie_lunar_cell_label(const aj_lunar_t* l) {
    if (!l) return "";
    if (l->festival) return l->festival;
    if (l->term_name) return l->term_name;
    if (l->day == 1) return l->month_str;
    return l->day_str;
}

/* ---- 老黄历 / Almanac ---- */

// 宜忌词池按日支（子..亥）取，每格两字，移植自 CrossMux ChineseAlmanac.cpp（MIT，Copyright (c) 2025 CrossPoint
// Reader organization 等）；“祭典”改为黄历常用的“祭祀”。
// Yi/ji pools indexed by the day branch (zi..hai), two characters each, ported from CrossMux ChineseAlmanac.cpp
// (MIT, Copyright (c) 2025 CrossPoint Reader organization et al.); "祭典" is replaced by the usual almanac word "祭祀".
static const char* const k_yi[12][4] = {
    { "祭祀", "祈福", "出行", "入学" }, { "交易", "纳财", "开市", "立券" }, { "出行", "求医", "治病", "入学" },
    { "会友", "美容", "沐浴", "结网" }, { "开市", "立券", "交易", "纳财" }, { "入学", "祭祀", "求医", "祈福" },
    { "祭祀", "祈福", "出行", "纳采" }, { "嫁娶", "纳采", "结网", "纳财" }, { "开市", "出行", "纳财", "立券" },
    { "嫁娶", "祭祀", "立券", "纳财" }, { "祭祀", "祈福", "出行", "沐浴" }, { "嫁娶", "纳采", "入学", "求医" },
};
static const char* const k_ji[12][4] = {
    { "动土", "嫁娶", "安葬", "破土" }, { "破土", "安葬", "嫁娶", "造作" }, { "嫁娶", "安葬", "动土", "破土" },
    { "动土", "破土", "嫁娶", "安葬" }, { "破土", "安葬", "造作", "动土" }, { "安葬", "动土", "破土", "造作" },
    { "造作", "动土", "安葬", "嫁娶" }, { "破土", "动土", "安葬", "出行" }, { "嫁娶", "安葬", "造作", "破土" },
    { "动土", "破土", "造作", "出行" }, { "嫁娶", "动土", "安葬", "破土" }, { "动土", "破土", "安葬", "造作" },
};
// 煞方按三合局：申子辰煞南，寅午戌煞北，亥卯未煞西，巳酉丑煞东。
// Sha direction by the three-harmony groups: shen-zi-chen south, yin-wu-xu north, hai-mao-wei west, si-you-chou east.
static const char* const k_sha[12] = { "南", "东", "北", "西", "南", "东", "北", "西", "南", "东", "北", "西" };

const char* ajie_lunar_branch_name(int b) { return k_branch[((b % 12) + 12) % 12]; }
const char* ajie_lunar_zodiac_name(int b) { return k_zodiac[((b % 12) + 12) % 12]; }

// 节气 (y, idx) 的天序号；idx 越界时换年。/ Day number of term (y, idx); idx wraps into the adjacent year.
static int term_dn(int y, int idx) {
    while (idx < 0) { idx += 24; y--; }
    while (idx > 23) { idx -= 24; y++; }
    return ajie_days_from_civil(y, idx / 2 + 1, ajie_lunar_term_day(y, idx));
}

bool ajie_almanac_from_solar(int y, int m, int d, aj_almanac_t* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!ajie_lunar_from_solar(y, m, d, &out->lunar)) return false;
    const int dn = ajie_days_from_civil(y, m, d);
    out->weekday = ((dn + 4) % 7 + 7) % 7;  // 1970-01-01 是周四 / 1970-01-01 was a Thursday
    ajie_lunar_gz_name(out->lunar.gz_day, out->day_gz, sizeof(out->day_gz));
    ajie_lunar_gz_name(out->lunar.gz_month, out->month_gz, sizeof(out->month_gz));
    const int branch = out->lunar.gz_day % 12;
    out->clash = (branch + 6) % 12;
    snprintf(out->clash_str, sizeof(out->clash_str), "%s%s", k_branch[out->clash], k_zodiac[out->clash]);
    out->sha = k_sha[branch];
    for (int i = 0; i < 4; i++) {
        out->yi[i] = k_yi[branch][i];
        out->ji[i] = k_ji[branch][i];
    }
    // 本月两个节气前后各找一个：最后一个不晚于今天的是当前，之后第一个是下一个。
    // Search around this month's two terms: the last one not after today is current, the first after it is next.
    int idx = (m - 1) * 2 + 1;
    while (term_dn(y, idx) > dn) idx--;
    int next = idx + 1;
    out->term_cur = ((idx % 24) + 24) % 24;
    out->term_next = ((next % 24) + 24) % 24;
    out->days_to_next = term_dn(y, next) - dn;
    return true;
}
