/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 小组件。见 ajie_widgets.h。/ AJie widgets. See ajie_widgets.h.
 */
#include "ajie_widgets.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_weather.h"
#include "ajie_widgets_extra.h"

static const char* const k_months[12] = { "1月", "2月", "3月", "4月", "5月", "6月", "7月", "8月", "9月", "10月", "11月", "12月" };

void aj_fmt_minutes(char* out, int n, int m) {
    if (m < 0) snprintf(out, (size_t)n, "—");
    else if (m < 60) snprintf(out, (size_t)n, "%d 分钟", m);
    else if (m % 60 == 0) snprintf(out, (size_t)n, "%d 小时", m / 60);
    else snprintf(out, (size_t)n, "%d 小时 %d 分", m / 60, m % 60);
}

void aj_line(uint8_t* fb, int x0, int y0, int x1, int y1, int w, uint8_t gray) {
    int dx = x1 - x0, dy = y1 - y0;
    int steps = (int)fmaxf(fabsf((float)dx), fabsf((float)dy));
    if (steps < 1) steps = 1;
    for (int i = 0; i <= steps; i++) {
        int x = x0 + dx * i / steps, y = y0 + dy * i / steps;
        aj_fill(fb, (EpdRect){ x - w / 2, y - w / 2, w, w }, gray);
    }
}

static int heat_gray(int minutes) {
    if (minutes <= 0) return -1;
    if (minutes < 15) return 0xA0;
    if (minutes < 30) return 0x70;
    if (minutes < 60) return 0x40;
    return 0x00;
}

/* ---- 时钟 / Clock ---- */

static void clock_digital(uint8_t* fb, EpdRect r, bool ok, int mo, int d, int wd, int h, int mi) {
    char t[16] = "--:--", date[96] = "联网后自动对时";
    if (ok) {
        snprintf(t, sizeof(t), "%02d:%02d", h, mi);
        char lunar[48] = "";
        aj_w_lunar_line(lunar, sizeof(lunar));
        snprintf(date, sizeof(date), "%d月%d日 星期%s%s%s", mo, d, aj_wday_names[wd], lunar[0] ? "  " : "", lunar);
    }
    aj_text_t(fb, r.x - 6, r.y, AJ_PX_HERO, t, true, AJ_T_INK, 15);
    aj_text_t(fb, r.x, r.y + AJ_PX_HERO + 22, AJ_PX_BODY, date, false, AJ_T_SUB, 15);
}

static void clock_dial(uint8_t* fb, EpdRect r, bool ok, int mo, int d, int wd, int h, int mi) {
    const int R = r.height / 2 - 4;
    const int cx = r.x + R + 4, cy = r.y + r.height / 2;
    aj_round_stroke(fb, (EpdRect){ cx - R, cy - R, 2 * R, 2 * R }, R, 4, AJ_INK);
    for (int k = 0; k < 12; k++) {
        float a = (float)k * 3.14159265f / 6.0f;
        int len = k % 3 == 0 ? 18 : 9;
        int x0 = cx + (int)((R - 12) * sinf(a)), y0 = cy - (int)((R - 12) * cosf(a));
        int x1 = cx + (int)((R - 12 - len) * sinf(a)), y1 = cy - (int)((R - 12 - len) * cosf(a));
        aj_line(fb, x0, y0, x1, y1, k % 3 == 0 ? 5 : 3, k % 3 == 0 ? AJ_INK : AJ_MUTED);
    }
    if (ok) {
        float am = (float)mi * 3.14159265f / 30.0f;
        float ah = ((float)(h % 12) + mi / 60.0f) * 3.14159265f / 6.0f;
        aj_line(fb, cx, cy, cx + (int)((R * 0.5f) * sinf(ah)), cy - (int)((R * 0.5f) * cosf(ah)), 9, AJ_INK);
        aj_line(fb, cx, cy, cx + (int)((R * 0.75f) * sinf(am)), cy - (int)((R * 0.75f) * cosf(am)), 5, AJ_INK);
    }
    aj_round_fill(fb, (EpdRect){ cx - 9, cy - 9, 18, 18 }, 9, AJ_INK);
    const int tx = cx + R + 40;
    char a[32] = "--", b[32] = "联网后自动对时", c[16] = "";
    if (ok) {
        snprintf(a, sizeof(a), "%d", d);
        snprintf(b, sizeof(b), "%s  星期%s", k_months[(mo + 11) % 12], aj_wday_names[wd]);
        snprintf(c, sizeof(c), "%02d:%02d", h, mi);
    }
    aj_text_t(fb, tx, r.y + 20, 110, a, true, AJ_T_INK, 15);
    aj_text_t(fb, tx + 4, r.y + 150, AJ_PX_BODY, b, false, AJ_T_SUB, 15);
    aj_text_t(fb, tx + 4, r.y + 196, AJ_PX_SMALL, c, false, AJ_T_HINT, 15);
}

static void clock_calendar(uint8_t* fb, EpdRect r, bool ok, int y, int mo, int d, int wd, int h, int mi) {
    // 左边一张撕页日历，右边时间与年份。/ A tear-off calendar page on the left; time and year on the right.
    EpdRect page = { r.x, r.y, 200, r.height };
    aj_round_fill(fb, page, AJ_RADIUS, AJ_INK);
    char m[16] = "--", day[8] = "--", w[16] = "", t[16] = "--:--", yr[32] = "联网后自动对时";
    if (ok) {
        snprintf(m, sizeof(m), "%s", k_months[(mo + 11) % 12]);
        snprintf(day, sizeof(day), "%d", d);
        snprintf(w, sizeof(w), "星期%s", aj_wday_names[wd]);
        snprintf(t, sizeof(t), "%02d:%02d", h, mi);
        snprintf(yr, sizeof(yr), "%d 年", y);
    }
    aj_text_center_t(fb, page.x + page.width / 2, page.y + 18, AJ_PX_SMALL, m, false, 12, 0);
    aj_text_center_t(fb, page.x + page.width / 2, page.y + 56, 110, day, true, 15, 0);
    aj_text_center_t(fb, page.x + page.width / 2, page.y + page.height - 50, AJ_PX_SMALL, w, false, 12, 0);
    aj_text_t(fb, page.x + page.width + 40, r.y + 10, 120, t, true, AJ_T_INK, 15);
    aj_text_t(fb, page.x + page.width + 46, r.y + 160, AJ_PX_BODY, yr, false, AJ_T_SUB, 15);
}

void aj_w_clock(uint8_t* fb, EpdRect r, aj_clock_style_t style) {
    int y = 0, mo = 1, d = 1, wd = 0, h = 0, mi = 0;
    bool ok = aj_local_time(&y, &mo, &d, &wd, &h, &mi);
    if (style == AJ_CLOCK_DIAL) clock_dial(fb, r, ok, mo, d, wd, h, mi);
    else if (style == AJ_CLOCK_CALENDAR) clock_calendar(fb, r, ok, y, mo, d, wd, h, mi);
    else clock_digital(fb, r, ok, mo, d, wd, h, mi);
}

/* ---- 统计 / Stats ---- */

void aj_w_stats_strip(uint8_t* fb, EpdRect r, uint8_t bg) {
    aj_stats_t st;
    ajie_stats_get(&st);
    char v[3][32];
    if (st.dated) {
        snprintf(v[0], sizeof(v[0]), "%d", st.today_min);
        snprintf(v[1], sizeof(v[1]), "%.1f", st.week_min / 60.0);
        snprintf(v[2], sizeof(v[2]), "%d", st.streak);
    } else {
        snprintf(v[0], sizeof(v[0]), "—");
        snprintf(v[1], sizeof(v[1]), "—");
        snprintf(v[2], sizeof(v[2]), "—");
    }
    static const char* const unit[3] = { "分钟", "小时", "天" };
    static const char* const label[3] = { "今日阅读", "本周", "连续阅读" };
    const int cw = r.width / 3;
    const int b4 = bg >> 4;
    for (int i = 0; i < 3; i++) {
        int x = r.x + i * cw;
        if (i) aj_fill(fb, (EpdRect){ x, r.y + 14, 2, r.height - 28 }, AJ_INK);
        int nx = x + (i ? 24 : 0);
        aj_text_t(fb, nx, r.y + 6, AJ_PX_TINY, label[i], false, AJ_T_HINT, b4);
        aj_text_t(fb, nx, r.y + 40, 52, v[i], true, AJ_T_INK, b4);
        aj_text_t(fb, nx + aj_text_w(52, v[i], true) + 8, r.y + 64, AJ_PX_TINY, unit[i], false, AJ_T_SUB, b4);
    }
}

void aj_w_heatmap(uint8_t* fb, EpdRect r, int weeks, uint8_t bg) {
    const int b4 = bg >> 4;
    const int wd = ajie_stats_weekday();
    const int label_w = 34, top = 34, legend_h = 34;
    const int gap = 4;
    int cell = (r.width - label_w - (weeks - 1) * gap) / weeks;
    int cell_h = (r.height - top - legend_h - 6 * gap) / 7;
    if (cell_h < cell) cell = cell_h;
    if (cell < 6) cell = 6;
    const int gx = r.x + label_w;
    static const char* const rows[7] = { "一", "", "三", "", "五", "", "日" };
    for (int k = 0; k < 7; k++)
        aj_text_t(fb, r.x, r.y + top + k * (cell + gap) + cell / 2 - 11, AJ_PX_TINY - 4, rows[k], false, AJ_T_HINT, b4);
    if (wd < 0) {
        aj_text_t(fb, gx, r.y + top + 3 * (cell + gap), AJ_PX_SMALL, "联网对时后开始按天记录", false, AJ_T_SUB, b4);
        return;
    }
    // 列 weeks-1 是本周；行 0 是周一。/ Column weeks-1 is this week; row 0 is Monday.
    const int today_row = (wd + 6) % 7;
    int y, mo, d, w2, h, mi;
    aj_local_time(&y, &mo, &d, &w2, &h, &mi);
    int last_month_col = -10;
    for (int col = 0; col < weeks; col++) {
        for (int row = 0; row < 7; row++) {
            int days_ago = (weeks - 1 - col) * 7 + (today_row - row);
            if (days_ago < 0) continue;
            EpdRect c = { gx + col * (cell + gap), r.y + top + row * (cell + gap), cell, cell };
            int g = heat_gray(ajie_stats_day(days_ago));
            if (g < 0) aj_round_stroke(fb, c, 2, 1, AJ_LINE);
            else aj_round_fill(fb, c, 3, (uint8_t)g);
            if (days_ago == 0) aj_round_stroke(fb, (EpdRect){ c.x - 3, c.y - 3, c.width + 6, c.height + 6 }, 5, 2, AJ_INK);
        }
        // 每月第一周标月份。/ Label the month on its first week.
        int days_ago_mon = (weeks - 1 - col) * 7 + today_row;
        int dd = d - days_ago_mon, mm = mo;
        while (dd <= 0) { mm = mm == 1 ? 12 : mm - 1; dd += 30; }
        if (dd <= 7 && col - last_month_col >= 3) {
            aj_text_t(fb, gx + col * (cell + gap), r.y + 2, AJ_PX_TINY - 2, k_months[mm - 1], false, AJ_T_SUB, b4);
            last_month_col = col;
        }
    }
    // 图例。/ Legend.
    int ly = r.y + top + 7 * (cell + gap) + 8;
    int lx = r.x + r.width - 5 * (16 + 6) - 90;
    aj_text_t(fb, lx - 10 - aj_text_w(AJ_PX_TINY - 4, "少", false), ly - 3, AJ_PX_TINY - 4, "少", false, AJ_T_HINT, b4);
    const uint8_t lg[5] = { 0, 0xA0, 0x70, 0x40, 0x00 };
    for (int i = 0; i < 5; i++) {
        EpdRect c = { lx + i * 22, ly, 16, 16 };
        if (i == 0) aj_round_stroke(fb, c, 2, 1, AJ_LINE);
        else aj_round_fill(fb, c, 2, lg[i]);
    }
    aj_text_t(fb, lx + 5 * 22 + 4, ly - 3, AJ_PX_TINY - 4, "多", false, AJ_T_HINT, b4);
}

void aj_w_calendar(uint8_t* fb, EpdRect r, uint8_t bg) {
    const int b4 = bg >> 4;
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) {
        aj_text_t(fb, r.x, r.y + 20, AJ_PX_SMALL, "联网对时后显示月历", false, AJ_T_SUB, b4);
        return;
    }
    char title[24];
    snprintf(title, sizeof(title), "%d 年 %d 月", y, mo);
    aj_text_t(fb, r.x, r.y, AJ_PX_SMALL, title, true, AJ_T_INK, b4);
    static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int days = mdays[mo - 1] + (mo == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
    int first_wd = ((wd - (d - 1)) % 7 + 7) % 7;  // 1 号星期几（0 周日）/ Weekday of the 1st (0 = Sunday)
    int first_col = (first_wd + 6) % 7;          // 周一为第一列 / Monday first
    const int cw = r.width / 7;
    const int top = r.y + 48;
    static const char* const heads[7] = { "一", "二", "三", "四", "五", "六", "日" };
    for (int i = 0; i < 7; i++) aj_text_center_t(fb, r.x + i * cw + cw / 2, top, AJ_PX_TINY - 2, heads[i], false, AJ_T_HINT, b4);
    const int rh = (r.height - 90) / 6;
    for (int day = 1; day <= days; day++) {
        int idx = first_col + day - 1;
        int cx = r.x + (idx % 7) * cw + cw / 2, cy = top + 40 + (idx / 7) * rh + rh / 2;
        char t[12];
        snprintf(t, sizeof(t), "%d", day);
        bool today = day == d;
        if (today) aj_round_fill(fb, (EpdRect){ cx - 22, cy - 22, 44, 44 }, 22, AJ_INK);
        aj_text_center_t(fb, cx, cy - 14, AJ_PX_TINY, t, today, today ? 15 : (day > d ? AJ_T_HINT : AJ_T_INK), today ? 0 : b4);
        if (day <= d && ajie_stats_day(d - day) > 0)
            aj_round_fill(fb, (EpdRect){ cx - 3, cy + 16, 6, 6 }, 3, today ? AJ_WHITE : AJ_INK);
    }
}

void aj_w_week_bars(uint8_t* fb, EpdRect r, uint8_t bg) {
    const int b4 = bg >> 4;
    int wd = ajie_stats_weekday();
    int v[7], vmax = 30;
    for (int i = 0; i < 7; i++) {
        v[i] = wd < 0 ? 0 : ajie_stats_day(6 - i);
        if (v[i] > vmax) vmax = v[i];
    }
    const int cw = r.width / 7, bw = cw / 2, base = r.y + r.height - 34;
    const int hmax = r.height - 80;
    for (int i = 0; i < 7; i++) {
        int x = r.x + i * cw + (cw - bw) / 2;
        int hh = v[i] * hmax / vmax;
        aj_round_stroke(fb, (EpdRect){ x, base - hmax, bw, hmax }, aj_style() == 0 ? 0 : 8, 2, AJ_LINE);
        if (hh > 0) aj_round_fill(fb, (EpdRect){ x, base - (hh < 16 ? 16 : hh), bw, hh < 16 ? 16 : hh }, aj_style() == 0 ? 0 : 8, i == 6 ? AJ_INK : 0x50);
        if (v[i] > 0) {
            char t[12];
            snprintf(t, sizeof(t), "%d", v[i]);
            aj_text_center_t(fb, x + bw / 2, base - (hh < 16 ? 16 : hh) - 30, AJ_PX_TINY - 4, t, false, AJ_T_SUB, b4);
        }
        const char* lab = wd < 0 ? "" : (i == 6 ? "今天" : aj_wday_names[((wd - (6 - i)) % 7 + 7) % 7]);
        aj_text_center_t(fb, x + bw / 2, base + 6, AJ_PX_TINY - 2, lab, i == 6, i == 6 ? AJ_T_INK : AJ_T_HINT, b4);
    }
}

void aj_w_poem(uint8_t* fb, EpdRect r, uint8_t bg) {
    const int b4 = bg >> 4;
    char poem[512];
    int i = aj_poem_today();
    if (i < 0 || !aj_poem_line(i, poem, sizeof(poem))) return;
    char* f[12]; int nf = 0; char* sv = NULL;
    for (char* t = strtok_r(poem, "|", &sv); t && nf < 12; t = strtok_r(NULL, "|", &sv)) f[nf++] = t;
    if (nf < 3) return;
    int y = r.y;
    for (int k = 2; k < nf && y + 46 < r.y + r.height - 34; k++)
        y = aj_text_wrap_t(fb, r.x, y, r.width, AJ_PX_BODY, AJ_PX_BODY + 16, f[k], 2, false, AJ_T_INK, b4);
    char by[96];
    snprintf(by, sizeof(by), "—— %s《%s》", f[1], f[0]);
    aj_text_right_t(fb, r.x + r.width, y + 6, AJ_PX_TINY, by, false, AJ_T_SUB, b4);
}

/* ---- 天气 / Weather ---- */

static void cloud(uint8_t* fb, int cx, int cy, int s, uint8_t fill) {
    // 三个圆叠成云，先黑后白做描边。/ Three circles form a cloud; black then white for an outline.
    const int r1 = s * 22 / 100, r2 = s * 30 / 100, r3 = s * 20 / 100, w = s * 5 / 100 + 2;
    for (int pass = 0; pass < 2; pass++) {
        int d = pass ? 0 : w;
        uint8_t g = pass ? fill : AJ_INK;
        aj_round_fill(fb, (EpdRect){ cx - s * 30 / 100 - r1 - d, cy - r1 - d, 2 * (r1 + d), 2 * (r1 + d) }, r1 + d, g);
        aj_round_fill(fb, (EpdRect){ cx - r2 - d, cy - s * 14 / 100 - r2 - d, 2 * (r2 + d), 2 * (r2 + d) }, r2 + d, g);
        aj_round_fill(fb, (EpdRect){ cx + s * 28 / 100 - r3 - d, cy - r3 + s * 2 / 100 - d, 2 * (r3 + d), 2 * (r3 + d) }, r3 + d, g);
        aj_fill(fb, (EpdRect){ cx - s * 30 / 100 - d, cy - d, s * 58 / 100 + 2 * d, r1 + d }, g);
    }
}

static void sun(uint8_t* fb, int cx, int cy, int s) {
    const int r = s * 22 / 100;
    for (int k = 0; k < 8; k++) {
        float a = k * 3.14159265f / 4;
        aj_line(fb, cx + (int)((r + s / 12) * cosf(a)), cy + (int)((r + s / 12) * sinf(a)),
                cx + (int)((r + s / 5) * cosf(a)), cy + (int)((r + s / 5) * sinf(a)), s / 18 + 2, AJ_INK);
    }
    aj_round_fill(fb, (EpdRect){ cx - r, cy - r, 2 * r, 2 * r }, r, AJ_INK);
}

void aj_w_weather_icon(uint8_t* fb, int cx, int cy, int s, int c) {
    if (c == 0) { sun(fb, cx, cy, s); return; }
    if (c <= 2) { sun(fb, cx + s / 6, cy - s / 6, s * 7 / 10); cloud(fb, cx - s / 10, cy + s / 10, s * 8 / 10, AJ_WHITE); return; }
    bool rain = (c >= 51 && c <= 67) || (c >= 80 && c <= 82) || c >= 95;
    bool snow = (c >= 71 && c <= 77) || c == 85 || c == 86;
    bool fog = c == 45 || c == 48;
    cloud(fb, cx, cy - (rain || snow ? s / 8 : 0), s, c == 3 || fog ? 0x80 : AJ_WHITE);
    if (rain) for (int k = -1; k <= 1; k++) aj_line(fb, cx + k * s / 5, cy + s / 5, cx + k * s / 5 - s / 12, cy + s * 4 / 10, s / 20 + 2, AJ_INK);
    if (snow) for (int k = -1; k <= 1; k++) aj_round_fill(fb, (EpdRect){ cx + k * s / 5 - s / 20, cy + s / 4, s / 10, s / 10 }, s / 20, AJ_INK);
    if (fog) for (int k = 0; k < 2; k++) aj_fill(fb, (EpdRect){ cx - s * 4 / 10, cy + s / 5 + k * s / 9, s * 8 / 10, s / 24 + 2 }, AJ_INK);
    if (c >= 95) aj_line(fb, cx + s / 10, cy + s / 6, cx - s / 12, cy + s * 4 / 10, s / 16 + 2, AJ_INK);
}

void aj_w_weather(uint8_t* fb, EpdRect r) {
    const aj_weather_t* w = ajie_weather_get();
    if (!w->valid) {
        aj_w_weather_icon(fb, r.x + 70, r.y + r.height / 2, 110, 2);
        aj_text_t(fb, r.x + 150, r.y + r.height / 2 - 50, AJ_PX_H2, "天气", true, AJ_T_INK, 15);
        aj_text_t(fb, r.x + 150, r.y + r.height / 2 + 6, AJ_PX_SMALL,
                  ajie_weather_city()[0] ? "联网后自动更新" : "在传书网页设置城市", false, AJ_T_SUB, 15);
        return;
    }
    const int top = r.y;
    aj_w_weather_icon(fb, r.x + 70, top + 80, 120, w->code);
    char t[24];
    snprintf(t, sizeof(t), "%d°", (w->temp10 + (w->temp10 >= 0 ? 5 : -5)) / 10);
    aj_text_t(fb, r.x + 160, top + 14, 100, t, true, AJ_T_INK, 15);
    char line[64];
    snprintf(line, sizeof(line), "%s  ·  湿度 %d%%", ajie_weather_text(w->code), w->humidity);
    aj_text_t(fb, r.x + 160 + aj_text_w(100, t, true) + 20, top + 30, AJ_PX_BODY, w->city, true, AJ_T_INK, 15);
    aj_text_t(fb, r.x + 160 + aj_text_w(100, t, true) + 20, top + 78, AJ_PX_SMALL, line, false, AJ_T_SUB, 15);
    if (r.height < 260) return;
    static const char* const names[3] = { "今天", "明天", "后天" };
    const int cw = r.width / 3, y = top + 170;
    for (int i = 0; i < 3; i++) {
        int x = r.x + i * cw;
        if (i) aj_fill(fb, (EpdRect){ x, y + 6, 2, r.height - 180 }, AJ_INK);
        aj_text_center_t(fb, x + cw / 2, y, AJ_PX_SMALL, names[i], i == 0, AJ_T_INK, 15);
        aj_w_weather_icon(fb, x + cw / 2, y + 80, 60, w->day[i].code);
        char d[32];
        snprintf(d, sizeof(d), "%d° / %d°", (w->day[i].min10 + 5) / 10, (w->day[i].max10 + 5) / 10);
        aj_text_center_t(fb, x + cw / 2, y + 122, AJ_PX_TINY, d, false, AJ_T_SUB, 15);
    }
}
