/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 离线农历：1900–2100 公历转农历（年月日、闰月）、干支年月日与生肖、二十四节气、传统与公历节日。
 * 农历月表为压缩年表（每年 17 位），数据与香港天文台公布的历表一致；节气按太阳视黄经实时计算。
 * 另有老黄历：日柱月柱、冲煞、距下一个节气天数、宜忌（宜忌词池与按日支选取的规则移植自 CrossMux，MIT）。
 * 只做纯计算，不碰硬件；字符串都是 UTF-8，可直接绘制。
 *
 * AJie offline Chinese lunar calendar: Gregorian to lunar for 1900–2100 (year, month, day, leap
 * month), sexagenary year/month/day and zodiac, the 24 solar terms, and traditional and civil
 * festivals, plus an almanac: day and month pillars, clash and sha, days to the next term, and yi/ji (the
 * word pools and the day-branch selection rule are ported from CrossMux, MIT). Lunar months come from a compressed year table (17 bits a year) matching the Hong Kong
 * Observatory tables; solar terms are computed from the Sun's apparent longitude. Pure computation,
 * no hardware; all strings are UTF-8 ready to draw.
 *
 * 节气精度：太阳视黄经用 Meeus《天文算法》第 25 章低精度公式（约 0.01°，即约 15 分钟），
 * 再按 ΔT 近似转成北京时间取日期。只有交节时刻离午夜不到约 15 分钟的个别年份可能差一天。
 * Solar-term precision: apparent solar longitude from Meeus, Astronomical Algorithms ch. 25
 * (about 0.01°, roughly 15 minutes), converted to Beijing time with an approximate ΔT. Only terms
 * within about 15 minutes of midnight may land one day off.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AJ_LUNAR_MIN_YEAR 1900
#define AJ_LUNAR_MAX_YEAR 2100

typedef struct {
    int year;            ///< 农历年（正月初一换年）/ Lunar year (changes at New Year)
    int month;           ///< 1..12
    int day;             ///< 1..30
    bool leap;           ///< 闰月 / Leap month
    int month_days;      ///< 本月天数 29/30 / Days in this month
    int gz_year;         ///< 年干支序号 0..59（甲子=0，按正月初一换年）/ Year sexagenary index (New Year boundary)
    int gz_month;        ///< 月干支序号 0..59（按“节”换月，立春换年）/ Month index (changes at the 12 jie terms)
    int gz_day;          ///< 日干支序号 0..59 / Day index
    int term;            ///< 当天节气 0..23（0=小寒），没有为 -1 / Solar term today (0 = Minor Cold) or -1
    const char* term_name;   ///< 当天节气名或 NULL / Term name or NULL
    const char* festival;    ///< 当天节日（农历优先）或 NULL / Festival today (lunar first) or NULL
    char month_str[16];  ///< "闰二月" "正月" "腊月"
    char day_str[12];    ///< "初九" "廿三"
    char date_str[28];   ///< "十月初九"
    char gz_str[12];     ///< "乙巳"
    char zodiac[8];      ///< "蛇"
    char year_str[24];   ///< "乙巳蛇年"
} aj_lunar_t;

/// 公历转农历，范围 1900-01-31 .. 2100-12-31，超出返回 false。
/// Gregorian to lunar for 1900-01-31 .. 2100-12-31; false outside the range.
bool ajie_lunar_from_solar(int y, int m, int d, aj_lunar_t* out);
/// 农历转公历；leap 只在该年确有此闰月时生效；日子超出当月天数返回 false。
/// Lunar to Gregorian; `leap` applies only if that year has that leap month; false if the day exceeds the month.
bool ajie_lunar_to_solar(int ly, int lm, int ld, bool leap, int* y, int* m, int* d);
/// 农历某年闰几月，0 表示无闰月。/ Leap month of a lunar year, 0 for none.
int ajie_lunar_leap_month(int ly);
/// 农历某月天数（29/30），无此月返回 0。/ Days of a lunar month (29/30), 0 if it does not exist.
int ajie_lunar_month_days(int ly, int lm, bool leap);

/// 某年第 idx 个节气（0=小寒 … 23=冬至）落在几号；节气 idx 在 idx/2+1 月。失败返回 0。
/// Day of month of term idx (0 = Minor Cold .. 23 = Winter Solstice) in year y; it falls in month idx/2+1. 0 on failure.
int ajie_lunar_term_day(int y, int idx);
/// 节气名。/ Term name.
const char* ajie_lunar_term_name(int idx);
/// 干支序号转两字，例如 0 → "甲子"。out 至少 8 字节。/ Sexagenary index to two characters; out >= 8 bytes.
void ajie_lunar_gz_name(int gz, char* out, int n);

/// 月历格子用的短标签：节日 > 节气 > 初一显示月名 > 日名。/ Short label for a calendar cell.
const char* ajie_lunar_cell_label(const aj_lunar_t* l);

/// 公历日期转天序号（1970-01-01 = 0），以及反向。/ Civil date to day number (1970-01-01 = 0) and back.
int ajie_days_from_civil(int y, int m, int d);
void ajie_civil_from_days(int days, int* y, int* m, int* d);

/* ---- 老黄历 / Almanac ---- */

/// 老黄历一天：农历、干支、冲煞、节气距离、宜忌。宜忌按日支取词池（移植自 CrossMux，MIT）。
/// One almanac day: lunar date, pillars, clash and sha, term distance, yi/ji. Yi/ji come from word pools chosen by
/// the day branch (ported from CrossMux, MIT).
typedef struct {
    aj_lunar_t lunar;        ///< 农历与干支年月日 / Lunar date and year/month/day pillars
    int weekday;             ///< 0=周日 / 0 = Sunday
    char day_gz[8];          ///< 日柱 "丙午" / Day pillar
    char month_gz[8];        ///< 月柱 "己亥" / Month pillar
    int clash;               ///< 冲的地支 0..11 / Clashing branch
    char clash_str[12];      ///< "子鼠"
    const char* sha;         ///< 煞方 "北" / Sha direction
    int term_cur;            ///< 最近已交节气 0..23（0=小寒）/ Most recent term on or before the day
    int term_next;           ///< 下一个节气 / Next term
    int days_to_next;        ///< 距下一个节气天数，至少 1 / Days to the next term, at least 1
    const char* yi[4];       ///< 宜 / Suitable
    const char* ji[4];       ///< 忌 / Avoid
} aj_almanac_t;

/// 公历日期的老黄历，范围同 ajie_lunar_from_solar。/ Almanac for a Gregorian date; same range as ajie_lunar_from_solar.
bool ajie_almanac_from_solar(int y, int m, int d, aj_almanac_t* out);
/// 地支与生肖名，branch 0..11（子/鼠）。/ Branch and zodiac names for branch 0..11.
const char* ajie_lunar_branch_name(int branch);
const char* ajie_lunar_zodiac_name(int branch);

#ifdef __cplusplus
}
#endif
