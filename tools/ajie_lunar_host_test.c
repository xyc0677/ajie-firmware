/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 农历主机测试：已知日期、节气、往返转换、闰月不含中气；给了 ICU 对照表时逐日比对 1900–2100。
 * AJie lunar host test: known dates, solar terms, round trips, leap months without a principal term;
 * with an ICU reference file it also compares every day of 1900–2100.
 *
 * 用法 / Usage: ajie_lunar_host_test [oracle.txt]
 * oracle.txt 每行“公历年 月 日 干支年序 农历月 日 闰”，由 tools/ajie_lunar_oracle.swift 生成。
 * Each oracle line is "gy gm gd cycle_year lunar_month lunar_day leap", made by tools/ajie_lunar_oracle.swift.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_lunar.h"

static int s_fail, s_pass;

#define CHECK(cond, ...) do { if (cond) s_pass++; else { s_fail++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void expect_date(int y, int m, int d, const char* date_str, const char* year_str) {
    aj_lunar_t l;
    bool ok = ajie_lunar_from_solar(y, m, d, &l);
    CHECK(ok && !strcmp(l.date_str, date_str) && (!year_str || !strcmp(l.year_str, year_str)),
          "%04d-%02d-%02d -> %s %s, want %s %s", y, m, d, ok ? l.date_str : "?", ok ? l.year_str : "?", date_str,
          year_str ? year_str : "");
}

static void expect_term(int y, int idx, int day) {
    int got = ajie_lunar_term_day(y, idx);
    CHECK(got == day, "%d %s on %d, want %d", y, ajie_lunar_term_name(idx), got, day);
}

static void expect_label(int y, int m, int d, const char* label) {
    aj_lunar_t l;
    ajie_lunar_from_solar(y, m, d, &l);
    CHECK(!strcmp(ajie_lunar_cell_label(&l), label), "%04d-%02d-%02d label %s, want %s", y, m, d,
          ajie_lunar_cell_label(&l), label);
}

static void expect_gz(int y, int m, int d, const char* yr, const char* mo, const char* dy) {
    aj_lunar_t l;
    char a[8], b[8], c[8];
    ajie_lunar_from_solar(y, m, d, &l);
    ajie_lunar_gz_name(l.gz_year, a, 8);
    ajie_lunar_gz_name(l.gz_month, b, 8);
    ajie_lunar_gz_name(l.gz_day, c, 8);
    CHECK(!strcmp(a, yr) && !strcmp(b, mo) && !strcmp(c, dy), "%04d-%02d-%02d gz %s %s %s, want %s %s %s", y, m, d,
          a, b, c, yr, mo, dy);
}

static void expect_almanac(int y, int m, int d, const char* day_gz, const char* clash, const char* sha,
                           const char* cur, const char* next, int days, const char* yi0, const char* ji0) {
    aj_almanac_t a;
    bool ok = ajie_almanac_from_solar(y, m, d, &a);
    CHECK(ok && !strcmp(a.day_gz, day_gz) && !strcmp(a.clash_str, clash) && !strcmp(a.sha, sha) &&
              !strcmp(ajie_lunar_term_name(a.term_cur), cur) && !strcmp(ajie_lunar_term_name(a.term_next), next) &&
              a.days_to_next == days && !strcmp(a.yi[0], yi0) && !strcmp(a.ji[0], ji0),
          "%04d-%02d-%02d almanac %s 冲%s 煞%s %s→%s %d %s/%s, want %s 冲%s 煞%s %s→%s %d %s/%s", y, m, d,
          ok ? a.day_gz : "?", ok ? a.clash_str : "?", ok ? a.sha : "?", ok ? ajie_lunar_term_name(a.term_cur) : "?",
          ok ? ajie_lunar_term_name(a.term_next) : "?", ok ? a.days_to_next : -1, ok ? a.yi[0] : "?",
          ok ? a.ji[0] : "?", day_gz, clash, sha, cur, next, days, yi0, ji0);
}

// 每天：冲在对面、宜忌齐全、当前与下一个节气相邻且距离 1..16 天、交节当天当前节气就是它。
// Every day: the clash is opposite, yi/ji complete, current and next terms adjacent at 1..16 days, and a term day is current.
static void almanac_sweep(void) {
    int bad = 0, n = 0;
    for (int dn = ajie_days_from_civil(1900, 1, 31); dn <= ajie_days_from_civil(2100, 12, 31); dn++) {
        int y, m, d;
        ajie_civil_from_days(dn, &y, &m, &d);
        aj_almanac_t a;
        n++;
        bool ok = ajie_almanac_from_solar(y, m, d, &a);
        ok = ok && a.clash == (a.lunar.gz_day % 12 + 6) % 12 && a.sha && a.yi[3] && a.ji[3];
        ok = ok && (a.term_cur + 1) % 24 == a.term_next && a.days_to_next >= 1 && a.days_to_next <= 16;
        ok = ok && (a.lunar.term < 0 || a.lunar.term == a.term_cur);
        ok = ok && a.weekday == ((dn + 4) % 7 + 7) % 7;
        if (!ok && bad++ < 5) printf("almanac sweep %04d-%02d-%02d bad\n", y, m, d);
    }
    CHECK(bad == 0, "almanac sweep failures %d of %d", bad, n);
}

// ICU 与天文台表已知不同的年份。/ Years where ICU and the Observatory table are known to differ.
static bool known_icu_diff(int ly) { return ly == 1914 || ly == 1915 || ly == 1916 || ly == 1920 || ly == 2097; }

static void oracle(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) { printf("oracle %s missing, skipped\n", path); return; }
    int gy, gm, gd, cy, lm, ld, lp, n = 0, bad = 0, skipped = 0;
    while (fscanf(f, "%d %d %d %d %d %d %d", &gy, &gm, &gd, &cy, &lm, &ld, &lp) == 7) {
        aj_lunar_t l;
        if (!ajie_lunar_from_solar(gy, gm, gd, &l)) { bad++; continue; }
        // ICU 在 2057-09-28 给出“九月初零”（朔在午夜附近），跳过。/ ICU yields day 0 on 2057-09-28; skip it.
        if (ld == 0) { skipped++; continue; }
        n++;
        if (l.month != lm || l.day != ld || l.leap != (lp != 0)) {
            if (known_icu_diff(l.year)) { skipped++; continue; }
            if (bad++ < 10) printf("oracle diff %04d-%02d-%02d: ours %s, icu %s%d/%d\n", gy, gm, gd, l.date_str, lp ? "闰" : "", lm, ld);
        }
    }
    fclose(f);
    CHECK(bad == 0, "oracle mismatches: %d", bad);
    printf("oracle: %d days compared, %d differ in known years 1914/1915/1916/1920/2097 or ICU day 0\n", n, skipped);
}

int main(int argc, char** argv) {
    // 春节 / New Year
    expect_date(2026, 2, 17, "正月初一", "丙午马年");
    expect_date(2025, 1, 29, "正月初一", "乙巳蛇年");
    expect_date(2024, 2, 10, "正月初一", "甲辰龙年");
    expect_date(2000, 2, 5, "正月初一", "庚辰龙年");
    expect_date(1900, 1, 31, "正月初一", "庚子鼠年");
    expect_date(2100, 2, 9, "正月初一", "庚申猴年");
    expect_date(2026, 2, 16, "腊月廿九", "乙巳蛇年");
    // 2023 闰二月 / leap second month in 2023
    expect_date(2023, 3, 22, "闰二月初一", "癸卯兔年");
    expect_date(2023, 4, 19, "闰二月廿九", NULL);
    expect_date(2023, 4, 20, "三月初一", NULL);
    CHECK(ajie_lunar_leap_month(2023) == 2, "2023 leap month %d", ajie_lunar_leap_month(2023));
    CHECK(ajie_lunar_leap_month(2025) == 6, "2025 leap month %d", ajie_lunar_leap_month(2025));
    CHECK(ajie_lunar_leap_month(2026) == 0, "2026 leap month %d", ajie_lunar_leap_month(2026));
    expect_date(2025, 7, 25, "闰六月初一", NULL);
    // 今天与其它 / today and others
    expect_date(2026, 11, 28, "十月二十", "丙午马年");
    expect_date(2026, 11, 9, "十月初一", NULL);
    expect_date(2025, 10, 6, "八月十五", NULL);
    expect_date(1949, 10, 1, "八月初十", "己丑牛年");
    expect_date(2100, 12, 31, "腊月初一", NULL);
    // 节日与节气标签 / festival and term labels
    expect_label(2026, 2, 16, "除夕");
    expect_label(2026, 3, 3, "元宵");
    expect_label(2026, 6, 19, "端午");
    expect_label(2026, 9, 25, "中秋");
    expect_label(2026, 10, 1, "国庆节");
    expect_label(2026, 11, 22, "小雪");
    expect_label(2026, 11, 9, "十月");
    expect_label(2026, 11, 28, "二十");
    // 节气 / solar terms
    expect_term(2026, 2, 4);   // 立春
    expect_term(2026, 5, 20);  // 春分
    expect_term(2026, 6, 5);   // 清明
    expect_term(2026, 11, 21); // 夏至
    expect_term(2026, 17, 23); // 秋分
    expect_term(2026, 21, 22); // 小雪
    expect_term(2026, 23, 22); // 冬至
    expect_term(2025, 23, 21); // 冬至
    expect_term(2024, 2, 4);   // 立春
    expect_term(2024, 11, 21); // 夏至
    expect_term(2023, 6, 5);   // 清明
    expect_term(2020, 0, 6);   // 小寒
    expect_term(2021, 23, 21); // 冬至
    expect_term(2025, 14, 7);  // 立秋
    expect_term(2019, 2, 4);   // 立春
    expect_term(2000, 5, 20);  // 春分
    // 干支 / sexagenary
    expect_gz(2026, 11, 28, "丙午", "己亥", "丙午");
    expect_gz(1949, 10, 1, "己丑", "癸酉", "甲子");
    expect_gz(2026, 2, 3, "乙巳", "己丑", "戊申");
    expect_gz(2026, 2, 4, "乙巳", "庚寅", "己酉");
    // 老黄历 / almanac
    expect_almanac(2026, 11, 28, "丙午", "子鼠", "北", "小雪", "大雪", 9, "祭祀", "造作");
    expect_almanac(2026, 11, 22, "庚子", "午马", "南", "小雪", "大雪", 15, "祭祀", "动土");
    expect_almanac(2026, 11, 21, "己亥", "巳蛇", "西", "立冬", "小雪", 1, "嫁娶", "动土");
    expect_almanac(2000, 1, 1, "戊午", "子鼠", "北", "冬至", "小寒", 5, "祭祀", "造作");
    expect_almanac(2100, 12, 31, "丁未", "丑牛", "西", "冬至", "小寒", 5, "嫁娶", "破土");  // 下一个节气在 2101 / next term in 2101
    almanac_sweep();
    {
        aj_almanac_t a;
        CHECK(ajie_almanac_from_solar(2026, 11, 28, &a) && a.weekday == 6 && !strcmp(a.month_gz, "己亥"),
              "2026-11-28 weekday %d month %s", a.weekday, a.month_gz);
        CHECK(!ajie_almanac_from_solar(1900, 1, 30, &a), "almanac 1900-01-30 should be out of range");
        CHECK(!strcmp(ajie_lunar_zodiac_name(6), "马") && !strcmp(ajie_lunar_branch_name(11), "亥"), "branch names");
    }
    // 往返 / round trips
    int bad_rt = 0;
    for (int dn = ajie_days_from_civil(1900, 1, 31); dn <= ajie_days_from_civil(2100, 12, 31); dn++) {
        int y, m, d, y2, m2, d2;
        ajie_civil_from_days(dn, &y, &m, &d);
        aj_lunar_t l;
        if (!ajie_lunar_from_solar(y, m, d, &l) || !ajie_lunar_to_solar(l.year, l.month, l.day, l.leap, &y2, &m2, &d2) ||
            y2 != y || m2 != m || d2 != d) {
            if (bad_rt++ < 5) printf("round trip %04d-%02d-%02d failed\n", y, m, d);
        }
    }
    CHECK(bad_rt == 0, "round trip failures %d", bad_rt);
    CHECK(!ajie_lunar_from_solar(1900, 1, 30, &(aj_lunar_t){ 0 }), "1900-01-30 should be out of range");
    CHECK(!ajie_lunar_from_solar(2101, 1, 1, &(aj_lunar_t){ 0 }), "2101 should be out of range");
    CHECK(!ajie_lunar_to_solar(2026, 1, 30, false, NULL, NULL, NULL) || ajie_lunar_month_days(2026, 1, false) == 30,
          "2026 month 1 day 30");
    // 闰月里不应有中气（交节日期误差的自洽检查）。/ No principal term inside a leap month (self-check of term dates).
    int leap_bad = 0, leap_n = 0;
    for (int ly = 1901; ly <= 2099; ly++) {
        int lp = ajie_lunar_leap_month(ly);
        if (!lp) continue;
        leap_n++;
        int y, m, d;
        ajie_lunar_to_solar(ly, lp, 1, true, &y, &m, &d);
        int a = ajie_days_from_civil(y, m, d), b = a + ajie_lunar_month_days(ly, lp, true);
        for (int dn = a; dn < b; dn++) {
            int yy, mm, dd;
            ajie_civil_from_days(dn, &yy, &mm, &dd);
            aj_lunar_t l;
            ajie_lunar_from_solar(yy, mm, dd, &l);
            if (l.term >= 0 && l.term % 2 == 1) {
                if (leap_bad++ < 5) printf("leap month %d/%d contains %s on %04d-%02d-%02d\n", ly, lp, l.term_name, yy, mm, dd);
            }
        }
    }
    CHECK(leap_bad == 0, "principal terms in leap months: %d of %d leap months", leap_bad, leap_n);
    if (argc > 1) oracle(argv[1]);
    printf("%s: %d passed, %d failed\n", s_fail ? "FAIL" : "OK", s_pass, s_fail);
    return s_fail ? 1 : 0;
}
