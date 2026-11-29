/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 额外小组件实现。/ Extra AJie widgets.
 */
#include "ajie_widgets_extra.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ajie_achievements.h"
#include "ajie_countdown.h"
#include "ajie_library.h"
#include "ajie_lunar.h"
#include "ajie_prefs.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_weather.h"
#include "ajie_widgets.h"
#include "nvs.h"
#include "read_pico_sd.h"

void aj_w_countdown(uint8_t* fb, EpdRect r) {
    int idx[AJ_COUNT_MAX];
    int n = ajie_countdown_sorted(idx, AJ_COUNT_MAX);
    if (!n) {
        aj_icon(fb, r.x, r.y + (r.height - 40) / 2, AJ_ICON_COUNTDOWN, 40, AJ_INK, AJ_WHITE);
        aj_text_t(fb, r.x + 60, r.y + (r.height - AJ_PX_SMALL) / 2 - 2, AJ_PX_SMALL, "在传书网页里添加倒数日", false, AJ_T_SUB, 15);
        return;
    }
    if (n > 2) n = 2;
    const int rh = r.height / 2;
    for (int i = 0; i < n; i++) {
        aj_count_entry_t e;
        if (!ajie_countdown_get(idx[i], &e)) continue;
        const aj_count_eval_t v = ajie_countdown_eval(&e);
        const int y = r.y + i * rh, cy = y + rh / 2;
        char num[16];
        const char* unit = "天";
        const char* tag = v.kind == AJ_COUNT_SINCE ? "已经" : "还有";
        if (v.kind == AJ_COUNT_UNKNOWN) { snprintf(num, sizeof(num), "—"); unit = ""; tag = "未对时"; }
        else if (v.kind == AJ_COUNT_UNTIL && v.days == 0) { snprintf(num, sizeof(num), "今天"); unit = ""; tag = "就是"; }
        else snprintf(num, sizeof(num), "%d", v.days);
        // 一行：左名称，右“还有 N 天”。/ One line: name left, "还有 N 天" right.
        const int big = 48;
        const int uw = unit[0] ? aj_text_w(AJ_PX_TINY, unit, false) + 8 : 0;
        const int nw = aj_text_w(big, num, true);
        const int gw = aj_text_w(AJ_PX_TINY, tag, false) + 10;
        const int xr = r.x + r.width;
        const int base = cy + big / 2 - 6;  // 小字与大字底边对齐 / bottom-align small and big text
        aj_text_t(fb, xr - uw - nw, cy - big / 2 - 6, big, num, true, AJ_T_INK, 15);
        if (uw) aj_text_t(fb, xr - uw + 8, base - AJ_PX_TINY, AJ_PX_TINY, unit, false, AJ_T_SUB, 15);
        aj_text_t(fb, xr - uw - nw - gw, base - AJ_PX_TINY, AJ_PX_TINY, tag, false, AJ_T_SUB, 15);
        aj_text_fit_t(fb, r.x, cy - AJ_PX_BODY / 2 - 4, r.width - uw - nw - gw - 20, AJ_PX_BODY, e.name, true, AJ_T_INK, 15);
        if (i + 1 < n) aj_fill(fb, (EpdRect){ r.x, y + rh - 1, r.width, 2 }, AJ_INK);
    }
}

void aj_w_lunar_line(char* out, int n) {
    if (!out || n <= 0) return;
    out[0] = 0;
    int y, m, d, wd, h, mi;
    aj_lunar_t l;
    if (!aj_local_time(&y, &m, &d, &wd, &h, &mi) || !ajie_lunar_from_solar(y, m, d, &l)) return;
    const char* extra = l.festival;
    if (!extra) {
        // 当前所处节气：今天或之前最近的一个。/ The current term: the latest on or before today.
        int idx = (m - 1) * 2 + 1;
        if (d < ajie_lunar_term_day(y, idx)) idx--;
        if (idx >= 0 && d < ajie_lunar_term_day(y, idx)) idx--;
        extra = ajie_lunar_term_name(idx < 0 ? 23 : idx);
    }
    snprintf(out, (size_t)n, "%s · %s", l.date_str, extra);
}

/* ======================================================================
 * 第三批小组件 / Third batch of widgets
 * 纯黑白方块风格：3px 黑框、实心黑块、反白字，不用灰。/ Pure black-and-white blocks: 3px frames,
 * solid black blocks, inverted text, no grays.
 * ====================================================================== */

#define PI_F 3.14159265f

static void frame(uint8_t* fb, EpdRect r, int w) { aj_round_stroke(fb, r, 0, w, AJ_INK); }

/// 黑底白字小签条，返回宽度。/ Small white-on-black tag; returns its width.
static int chip(uint8_t* fb, int x, int y, int px, const char* s, bool right) {
    const int w = aj_text_w(px, s, true) + 24, h = px + 16;
    if (right) x -= w;
    aj_fill(fb, (EpdRect){ x, y, w, h }, AJ_INK);
    aj_text_t(fb, x + 12, y + 5, px, s, true, 15, 0);
    return w;
}

/// 当前 UTC 分钟数（自 1970-01-01）；未对时 -1。/ Current UTC minutes since 1970-01-01; -1 when unset.
static int64_t utc_minutes(void) {
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) return -1;
    return (int64_t)ajie_days_from_civil(y, mo, d) * 1440 + h * 60 + mi - ajie_prefs_tz_offset_min();
}

static int wday_of(int dn) { return ((dn + 4) % 7 + 7) % 7; }  // 0 = 周日 / Sunday

/// 某月第 n 个周日的天序号；n = -1 为最后一个。/ Day number of the n-th Sunday of a month; n = -1 for the last.
static int nth_sunday(int y, int m, int n) {
    if (n > 0) {
        const int d1 = ajie_days_from_civil(y, m, 1);
        return d1 + (7 - wday_of(d1)) % 7 + (n - 1) * 7;
    }
    const int last = ajie_days_from_civil(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1) - 1;
    return last - wday_of(last);
}

/* ---- 世界时钟 / World clock ---- */

enum { DST_NONE = 0, DST_EU, DST_US, DST_AU, DST_NZ };
typedef struct { const char* name; int16_t off; uint8_t dst; } aj_city_t;

// 标准时偏移（分钟）+ 夏令时规则。/ Standard offset in minutes plus the DST rule.
static const aj_city_t k_cities[] = {
    { "北京", 480, DST_NONE },   { "香港", 480, DST_NONE },     { "台北", 480, DST_NONE },
    { "新加坡", 480, DST_NONE }, { "东京", 540, DST_NONE },     { "首尔", 540, DST_NONE },
    { "曼谷", 420, DST_NONE },   { "新德里", 330, DST_NONE },   { "迪拜", 240, DST_NONE },
    { "莫斯科", 180, DST_NONE }, { "伊斯坦布尔", 180, DST_NONE }, { "伦敦", 0, DST_EU },
    { "巴黎", 60, DST_EU },      { "柏林", 60, DST_EU },        { "罗马", 60, DST_EU },
    { "马德里", 60, DST_EU },    { "阿姆斯特丹", 60, DST_EU },  { "纽约", -300, DST_US },
    { "多伦多", -300, DST_US },  { "芝加哥", -360, DST_US },    { "丹佛", -420, DST_US },
    { "洛杉矶", -480, DST_US },  { "温哥华", -480, DST_US },    { "檀香山", -600, DST_NONE },
    { "圣保罗", -180, DST_NONE }, { "悉尼", 600, DST_AU },      { "墨尔本", 600, DST_AU },
    { "奥克兰", 720, DST_NZ },   { "UTC", 0, DST_NONE },
};
#define CITY_N ((int)(sizeof(k_cities) / sizeof(k_cities[0])))

static int8_t s_world[AJ_WORLD_SLOTS] = { -1, -1, -1 };

int aj_world_city_count(void) { return CITY_N; }
const char* aj_world_city_name(int c) { return c >= 0 && c < CITY_N ? k_cities[c].name : ""; }

int aj_world_city_get(int slot) {
    if (slot < 0 || slot >= AJ_WORLD_SLOTS) return 0;
    if (s_world[slot] < 0) {
        static const int8_t k_default[AJ_WORLD_SLOTS] = { 0, 11, 17 };  // 北京 / 伦敦 / 纽约
        uint8_t v = 0xFF;
        nvs_handle_t h;
        char key[8];
        snprintf(key, sizeof(key), "wc%d", slot);
        if (nvs_open("ajie", NVS_READONLY, &h) == ESP_OK) {
            if (nvs_get_u8(h, key, &v) != ESP_OK) v = 0xFF;
            nvs_close(h);
        }
        s_world[slot] = v < CITY_N ? (int8_t)v : k_default[slot];
    }
    return s_world[slot];
}

bool aj_world_city_set(int slot, int city) {
    if (slot < 0 || slot >= AJ_WORLD_SLOTS || city < 0 || city >= CITY_N) return false;
    s_world[slot] = (int8_t)city;
    nvs_handle_t h;
    char key[8];
    snprintf(key, sizeof(key), "wc%d", slot);
    if (nvs_open("ajie", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, key, (uint8_t)city);
        nvs_commit(h);
        nvs_close(h);
    }
    return true;
}

/// 城市在 UTC 分钟 t 时的偏移（含夏令时）。/ The city's offset at UTC minute t, DST included.
static int city_offset(const aj_city_t* c, int64_t t) {
    const int off = c->off;
    if (c->dst == DST_NONE) return off;
    int y, m, d;
    ajie_civil_from_days((int)(t / 1440), &y, &m, &d);
    bool on = false;
    switch (c->dst) {
        case DST_EU:  // 3 月最后周日 01:00 UTC 至 10 月最后周日 01:00 UTC / last Sun Mar to last Sun Oct, 01:00 UTC
            on = t >= (int64_t)nth_sunday(y, 3, -1) * 1440 + 60 && t < (int64_t)nth_sunday(y, 10, -1) * 1440 + 60;
            break;
        case DST_US:  // 3 月第二个周日 02:00 至 11 月第一个周日 02:00（当地）/ 2nd Sun Mar to 1st Sun Nov, 02:00 local
            on = t >= (int64_t)nth_sunday(y, 3, 2) * 1440 + 120 - off &&
                 t < (int64_t)nth_sunday(y, 11, 1) * 1440 + 120 - off - 60;
            break;
        case DST_AU:  // 10 月第一个周日至次年 4 月第一个周日 / 1st Sun Oct to 1st Sun Apr
            on = t < (int64_t)nth_sunday(y, 4, 1) * 1440 + 180 - off - 60 || t >= (int64_t)nth_sunday(y, 10, 1) * 1440 + 120 - off;
            break;
        case DST_NZ:  // 9 月最后周日至次年 4 月第一个周日 / last Sun Sep to 1st Sun Apr
            on = t < (int64_t)nth_sunday(y, 4, 1) * 1440 + 180 - off - 60 || t >= (int64_t)nth_sunday(y, 9, -1) * 1440 + 120 - off;
            break;
        default: break;
    }
    return on ? off + 60 : off;
}

static void fmt_diff(char* out, int n, int minutes) {
    const int a = minutes < 0 ? -minutes : minutes;
    if (!minutes) snprintf(out, (size_t)n, "同时区");
    else if (a % 60) snprintf(out, (size_t)n, "%c%d:%02d", minutes < 0 ? '-' : '+', a / 60, a % 60);
    else snprintf(out, (size_t)n, "%c%d 小时", minutes < 0 ? '-' : '+', a / 60);
}

void aj_w_world_clock(uint8_t* fb, EpdRect r) {
    const int64_t t = utc_minutes();
    const int local_off = ajie_prefs_tz_offset_min();
    char tz[24], line[48];
    ajie_tz_name(local_off, tz, sizeof(tz));
    aj_text_t(fb, r.x, r.y, AJ_PX_TINY, "世界时钟", true, AJ_T_INK, 15);
    snprintf(line, sizeof(line), "本地 %s", tz);
    aj_text_right_t(fb, r.x + r.width, r.y, AJ_PX_TINY, line, false, AJ_T_INK, 15);
    const int block = 214;
    int top = r.y + 44 + (r.height - 44 - block) / 2;
    if (top < r.y + 44) top = r.y + 44;
    const int cw = r.width / AJ_WORLD_SLOTS;
    const int64_t local_day = t < 0 ? 0 : (t + local_off) / 1440;
    for (int i = 0; i < AJ_WORLD_SLOTS; i++) {
        const aj_city_t* c = &k_cities[aj_world_city_get(i)];
        const int x = r.x + i * cw + (i ? 16 : 0);
        const int w = cw - (i ? 16 : 0) - (i + 1 < AJ_WORLD_SLOTS ? 16 : 0);
        if (i) aj_fill(fb, (EpdRect){ r.x + i * cw - 1, top, 3, block }, AJ_INK);
        int hh = 0, mm = 0, dd = 0;
        if (t >= 0) {
            const int off = city_offset(c, t);
            const int64_t ct = t + off;
            hh = (int)(ct % 1440 / 60);
            mm = (int)(ct % 60);
            dd = (int)(ct / 1440 - local_day);
            fmt_diff(line, sizeof(line), off - local_off);
        }
        // 城市名：夜里（18–6 点）黑底反白，白天黑框。/ City name: inverted at night (18-6), framed by day.
        const bool night = t >= 0 && (hh < 6 || hh >= 18);
        EpdRect nb = { x, top, w, 48 };
        if (night) aj_fill(fb, nb, AJ_INK);
        else frame(fb, nb, 3);
        aj_text_fit_t(fb, x + 12, top + 9, w - 24, AJ_PX_SMALL, c->name, true, night ? 15 : AJ_T_INK, night ? 0 : 15);
        char tm[12] = "--:--";
        if (t >= 0) snprintf(tm, sizeof(tm), "%02d:%02d", hh, mm);
        int px = 64;
        while (px > 40 && aj_text_w(px, tm, true) > w) px -= 4;
        aj_text_t(fb, x - 2, top + 62, px, tm, true, AJ_T_INK, 15);
        if (t < 0) {
            aj_text_t(fb, x, top + 146, AJ_PX_TINY, "未对时", false, AJ_T_INK, 15);
            continue;
        }
        char sub[96];
        snprintf(sub, sizeof(sub), "%s · %s", dd > 0 ? "明天" : dd < 0 ? "昨天" : "今天", line);
        aj_text_fit_t(fb, x, top + 146, w, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
        // 24 格点阵：已过的小时实心，当前小时加高。/ 24-cell strip: past hours solid, the current hour taller.
        const int cell = (w + 2) / 24;
        const int sy = top + block - 20;
        for (int k = 0; k < 24; k++) {
            EpdRect q = { x + k * cell, sy, cell - 2, 14 };
            if (k == hh) aj_fill(fb, (EpdRect){ q.x, sy - 8, q.width, 22 }, AJ_INK);
            else if (k < hh) aj_fill(fb, q, AJ_INK);
            else aj_fill(fb, (EpdRect){ q.x, sy + 10, q.width, 4 }, AJ_INK);
        }
    }
}

/* ---- 时间进度 / Time progress ---- */

static void ruler_bar(uint8_t* fb, EpdRect b, int permille, int segments) {
    frame(fb, b, 3);
    const int iw = b.width - 6, fill = iw * permille / 1000;
    aj_fill(fb, (EpdRect){ b.x + 3, b.y + 3, fill, b.height - 6 }, AJ_INK);
    // 分段刻度：已填部分画白线，未填部分画黑短刻度。/ Segment ticks: white lines in the fill, short black ticks beyond.
    for (int k = 1; k < segments; k++) {
        const int x = b.x + 3 + iw * k / segments;
        if (x < b.x + 3 + fill) aj_fill(fb, (EpdRect){ x - 1, b.y + 3, 2, b.height - 6 }, AJ_WHITE);
        else aj_fill(fb, (EpdRect){ x - 1, b.y + b.height - 3 - (b.height - 6) / 2, 2, (b.height - 6) / 2 }, AJ_INK);
    }
}

void aj_w_time_progress(uint8_t* fb, EpdRect r) {
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) {
        aj_text_t(fb, r.x, r.y, AJ_PX_TINY, "时间进度", true, AJ_T_INK, 15);
        aj_text_t(fb, r.x, r.y + r.height / 2 - 20, AJ_PX_SMALL, "联网对时后显示", false, AJ_T_INK, 15);
        return;
    }
    const int now = h * 60 + mi;
    const int dn = ajie_days_from_civil(y, mo, d);
    const int y0 = ajie_days_from_civil(y, 1, 1), y1 = ajie_days_from_civil(y + 1, 1, 1);
    const int m0 = ajie_days_from_civil(y, mo, 1);
    const int m1 = ajie_days_from_civil(mo == 12 ? y + 1 : y, mo == 12 ? 1 : mo + 1, 1);
    const int dow = (wd + 6) % 7;  // 周一 = 0 / Monday = 0
    const int64_t mins = (int64_t)dn * 1440 + now;
    struct { const char* label; int64_t a, b; int seg; } rows[4] = {
        { "今天", (int64_t)dn * 1440, (int64_t)(dn + 1) * 1440, 24 },
        { "本周", (int64_t)(dn - dow) * 1440, (int64_t)(dn - dow + 7) * 1440, 7 },
        { "本月", (int64_t)m0 * 1440, (int64_t)m1 * 1440, m1 - m0 },
        { "今年", (int64_t)y0 * 1440, (int64_t)y1 * 1440, 12 },
    };
    int pm[4];
    for (int i = 0; i < 4; i++) pm[i] = (int)((mins - rows[i].a) * 1000 / (rows[i].b - rows[i].a));
    char big[48], left[32];
    snprintf(big, sizeof(big), "%d 年已过 %d%%", y, pm[3] / 10);
    aj_text_t(fb, r.x, r.y - 4, AJ_PX_H2, big, true, AJ_T_INK, 15);
    snprintf(left, sizeof(left), "还剩 %d 天", y1 - dn - 1);
    chip(fb, r.x + r.width, r.y - 2, AJ_PX_TINY, left, true);
    const int top = r.y + 66;
    const int rh = (r.y + r.height - top) / 4;
    const int bh = rh > 64 ? 30 : 24;
    for (int i = 0; i < 4; i++) {
        const int cy = top + i * rh + rh / 2;
        aj_text_t(fb, r.x, cy - AJ_PX_SMALL / 2 - 4, AJ_PX_SMALL, rows[i].label, true, AJ_T_INK, 15);
        char p[12];
        snprintf(p, sizeof(p), "%d%%", pm[i] / 10);
        aj_text_right_t(fb, r.x + r.width, cy - AJ_PX_SMALL / 2 - 4, AJ_PX_SMALL, p, true, AJ_T_INK, 15);
        ruler_bar(fb, (EpdRect){ r.x + 84, cy - bh / 2, r.width - 84 - 90, bh }, pm[i], rows[i].seg);
    }
}

/* ---- 月相 / Moon phase ---- */

#define SYNODIC 29.530589f

/// 月龄（天，0 = 新月）。/ Moon age in days (0 = new moon).
static float moon_age(int64_t utc_min) {
    // 参考新月：2000-01-06 18:14 UTC（天序号 10962.76）。/ Reference new moon 2000-01-06 18:14 UTC (day 10962.76).
    const double days = (double)utc_min / 1440.0 - 10962.7597;
    double a = fmod(days, (double)SYNODIC);
    if (a < 0) a += SYNODIC;
    return (float)a;
}

static const char* moon_name(float age) {
    if (age < 1.0f || age >= 28.5f) return "新月";
    if (age < 6.4f) return "蛾眉月";
    if (age < 8.4f) return "上弦月";
    if (age < 13.8f) return "盈凸月";
    if (age < 15.8f) return "满月";
    if (age < 21.1f) return "亏凸月";
    if (age < 23.1f) return "下弦月";
    return "残月";
}

/// 月盘：暗面实心黑，亮面白，外圈 3px 黑框。/ Disc: dark side solid black, lit side white, 3px black rim.
static void moon_disc(uint8_t* fb, int cx, int cy, int R, float age) {
    const float c = cosf(2.0f * PI_F * age / SYNODIC);
    const bool waxing = age < SYNODIC / 2;
    for (int dy = -R; dy <= R; dy++) {
        const float half = sqrtf((float)(R * R - dy * dy));
        const int hx = (int)(half + 0.5f);
        aj_fill(fb, (EpdRect){ cx - hx, cy + dy, 2 * hx + 1, 1 }, AJ_INK);
        const float xt = half * c;
        int a, b;
        if (waxing) { a = (int)(xt + 0.5f); b = hx; }
        else { a = -hx; b = (int)(-xt + 0.5f); }
        if (b > a) aj_fill(fb, (EpdRect){ cx + a, cy + dy, b - a, 1 }, AJ_WHITE);
    }
    aj_round_stroke(fb, (EpdRect){ cx - R - 1, cy - R - 1, 2 * R + 3, 2 * R + 3 }, R + 1, 4, AJ_INK);
}

void aj_w_moon(uint8_t* fb, EpdRect r) {
    const int64_t t = utc_minutes();
    int R = r.height / 2 - 12;
    if (R > 118) R = 118;
    const int cx = r.x + R + 8, cy = r.y + r.height / 2;
    const int tx = cx + R + 40;
    const float age = t < 0 ? 7.4f : moon_age(t);
    moon_disc(fb, cx, cy, R, age);
    aj_text_t(fb, tx, r.y + 4, AJ_PX_TINY, "月相", true, AJ_T_INK, 15);
    if (t < 0) {
        aj_text_t(fb, tx, r.y + 60, AJ_PX_SMALL, "联网对时后显示", false, AJ_T_INK, 15);
        return;
    }
    const char* name = moon_name(age);
    aj_text_t(fb, tx, r.y + 44, AJ_PX_H1 + 8, name, true, AJ_T_INK, 15);
    const int illum = (int)((1.0f - cosf(2.0f * PI_F * age / SYNODIC)) * 50.0f + 0.5f);
    char line[48];
    snprintf(line, sizeof(line), "亮面 %d%% · 月龄 %d 天", illum, (int)(age + 0.5f));
    aj_text_t(fb, tx, r.y + 128, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    int y, mo, d, wd, h, mi;
    aj_lunar_t l;
    if (aj_local_time(&y, &mo, &d, &wd, &h, &mi) && ajie_lunar_from_solar(y, mo, d, &l)) {
        snprintf(line, sizeof(line), "农历%s", l.date_str);
        aj_text_t(fb, tx, r.y + 172, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    }
    const bool waxing = age < SYNODIC / 2;
    float left = waxing ? SYNODIC / 2 - age : SYNODIC - age;
    const int days = (int)(left + 0.5f);
    if (!strcmp(name, "满月")) snprintf(line, sizeof(line), "今夜满月");
    else if (!strcmp(name, "新月")) snprintf(line, sizeof(line), "今夜新月");
    else snprintf(line, sizeof(line), "距%s %d 天", waxing ? "满月" : "新月", days);
    chip(fb, tx, r.y + r.height - AJ_PX_SMALL - 22, AJ_PX_SMALL, line, false);
}

/* ---- 日出日落 / Sunrise and sunset ---- */

/// NOAA 简化算法：返回 UTC 小时（0–24），不升起 / 不落下时返回 -1 / -2。
/// Simplified NOAA algorithm: UTC hours (0-24); -1 if the sun never rises, -2 if it never sets.
static float sun_event_utc(int doy, float lat, float lon, bool rise) {
    const float rad = PI_F / 180.0f;
    const float lng_hour = lon / 15.0f;
    const float t = (float)doy + ((rise ? 6.0f : 18.0f) - lng_hour) / 24.0f;
    const float M = 0.9856f * t - 3.289f;
    float L = M + 1.916f * sinf(M * rad) + 0.020f * sinf(2 * M * rad) + 282.634f;
    L = fmodf(L + 720.0f, 360.0f);
    float RA = atanf(0.91764f * tanf(L * rad)) / rad;
    RA = fmodf(RA + 720.0f, 360.0f);
    RA += floorf(L / 90.0f) * 90.0f - floorf(RA / 90.0f) * 90.0f;
    RA /= 15.0f;
    const float sin_dec = 0.39782f * sinf(L * rad);
    const float cos_dec = cosf(asinf(sin_dec));
    const float cos_h = (cosf(90.833f * rad) - sin_dec * sinf(lat * rad)) / (cos_dec * cosf(lat * rad));
    if (cos_h > 1) return -1;
    if (cos_h < -1) return -2;
    float H = acosf(cos_h) / rad;
    if (rise) H = 360.0f - H;
    const float T = H / 15.0f + RA - 0.06571f * t - 6.622f;
    return fmodf(T - lng_hour + 48.0f, 24.0f);
}

static void fmt_hm(char* out, int n, int m) {
    m = ((m % 1440) + 1440) % 1440;
    snprintf(out, (size_t)n, "%02d:%02d", m / 60, m % 60);
}

void aj_w_sun_at(uint8_t* fb, EpdRect r, float lat, float lon, const char* place) {
    char title[64];
    snprintf(title, sizeof(title), place && place[0] ? "日出日落 · %s" : "日出日落", place);
    aj_text_fit_t(fb, r.x, r.y, r.width - 240, AJ_PX_TINY, title, true, AJ_T_INK, 15);
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) {
        aj_text_t(fb, r.x, r.y + r.height / 2 - 20, AJ_PX_SMALL, "联网对时后显示", false, AJ_T_INK, 15);
        return;
    }
    const int doy = ajie_days_from_civil(y, mo, d) - ajie_days_from_civil(y, 1, 1) + 1;
    const int tz = ajie_prefs_tz_offset_min();
    const float ur = sun_event_utc(doy, lat, lon, true), us = sun_event_utc(doy, lat, lon, false);
    const int now = h * 60 + mi;
    const int base = r.y + r.height - 64;
    aj_fill(fb, (EpdRect){ r.x, base, r.width, 4 }, AJ_INK);
    int Rc = r.width / 2 - 80;
    if (Rc > base - r.y - 64) Rc = base - r.y - 64;
    const int cx = r.x + r.width / 2;
    // 点阵弧线。/ Dotted arc.
    for (int k = 0; k <= 36; k++) {
        const float a = PI_F * (float)k / 36.0f;
        const int x = cx + (int)(Rc * cosf(a)), yy = base - (int)(Rc * sinf(a));
        aj_fill(fb, (EpdRect){ x - 3, yy - 3, 6, 6 }, AJ_INK);
    }
    if (ur < 0 || us < 0) {
        const bool polar_night = ur == -1 || us == -1;
        chip(fb, r.x + r.width, r.y - 2, AJ_PX_TINY, polar_night ? "极夜" : "极昼", true);
        return;
    }
    int rise = (int)(ur * 60.0f + 0.5f) + tz, set = (int)(us * 60.0f + 0.5f) + tz;
    rise = ((rise % 1440) + 1440) % 1440;
    set = ((set % 1440) + 1440) % 1440;
    int len = set - rise;
    if (len <= 0) len += 1440;
    int since = ((now - rise) % 1440 + 1440) % 1440;
    char a[16], b[16], line[48];
    if (since <= len) {
        // 白天：太阳在弧上，黑心白圈。/ Daytime: the sun on the arc, black core with a white ring.
        const float ang = PI_F * (1.0f - (float)since / (float)len);
        const int sx = cx + (int)(Rc * cosf(ang)), sy = base - (int)(Rc * sinf(ang));
        aj_round_fill(fb, (EpdRect){ sx - 26, sy - 26, 52, 52 }, 26, AJ_WHITE);
        aj_round_fill(fb, (EpdRect){ sx - 20, sy - 20, 40, 40 }, 20, AJ_INK);
        const int left = len - since;
        snprintf(line, sizeof(line), "距日落 %d:%02d", left / 60, left % 60);
    } else {
        const int left = 1440 - since;
        snprintf(line, sizeof(line), "距日出 %d:%02d", left / 60, left % 60);
    }
    chip(fb, r.x + r.width, r.y - 2, AJ_PX_TINY, line, true);
    fmt_hm(a, sizeof(a), rise);
    fmt_hm(b, sizeof(b), set);
    const int ty = base + 18;
    aj_text_t(fb, r.x, ty, AJ_PX_TINY, "日出", false, AJ_T_INK, 15);
    aj_text_t(fb, r.x + aj_text_w(AJ_PX_TINY, "日出", false) + 10, ty - 6, AJ_PX_BODY, a, true, AJ_T_INK, 15);
    const int bw = aj_text_w(AJ_PX_BODY, b, true);
    aj_text_right_t(fb, r.x + r.width, ty - 6, AJ_PX_BODY, b, true, AJ_T_INK, 15);
    aj_text_right_t(fb, r.x + r.width - bw - 10, ty, AJ_PX_TINY, "日落", false, AJ_T_INK, 15);
    snprintf(line, sizeof(line), "昼长 %d 小时 %d 分", len / 60, len % 60);
    aj_text_center_t(fb, cx, base - 44, AJ_PX_TINY, line, false, AJ_T_INK, 15);
}

void aj_w_sun(uint8_t* fb, EpdRect r) {
    float lat, lon;
    if (!ajie_weather_coords(&lat, &lon)) {
        aj_text_t(fb, r.x, r.y, AJ_PX_TINY, "日出日落", true, AJ_T_INK, 15);
        aj_w_weather_icon(fb, r.x + 60, r.y + r.height / 2 + 10, 100, 0);
        aj_text_t(fb, r.x + 150, r.y + r.height / 2 - 10, AJ_PX_SMALL, "在传书网页设置天气城市", false, AJ_T_INK, 15);
        return;
    }
    aj_w_sun_at(fb, r, lat, lon, ajie_weather_city());
}

/* ---- 节气与节日 / Solar terms and festivals ---- */

typedef struct { int dn; int term; int term_days; int n; const char* name[3]; int days[3]; int8_t m[3], d[3]; } terms_cache_t;
static terms_cache_t s_terms = { .dn = -1 };

static void terms_compute(int y, int mo, int d) {
    const int dn = ajie_days_from_civil(y, mo, d);
    if (s_terms.dn == dn) return;
    memset(&s_terms, 0, sizeof(s_terms));
    s_terms.dn = dn;
    s_terms.term = -1;
    for (int k = 0; k < 48 && s_terms.term < 0; k++) {
        const int ty = y + k / 24, idx = k % 24;
        const int td = ajie_lunar_term_day(ty, idx);
        if (!td) continue;
        const int tdn = ajie_days_from_civil(ty, idx / 2 + 1, td);
        if (tdn >= dn) { s_terms.term = idx; s_terms.term_days = tdn - dn; }
    }
    // 往后找 120 天里的三个节日（按天缓存，一天只算一次）。/ Next three festivals within 120 days (cached per day).
    for (int k = 0; k <= 120 && s_terms.n < 3; k++) {
        int yy, mm, dd;
        ajie_civil_from_days(dn + k, &yy, &mm, &dd);
        aj_lunar_t l;
        if (!ajie_lunar_from_solar(yy, mm, dd, &l) || !l.festival) continue;
        bool dup = false;
        for (int i = 0; i < s_terms.n; i++) dup |= !strcmp(s_terms.name[i], l.festival);
        if (dup) continue;
        s_terms.name[s_terms.n] = l.festival;
        s_terms.days[s_terms.n] = k;
        s_terms.m[s_terms.n] = (int8_t)mm;
        s_terms.d[s_terms.n] = (int8_t)dd;
        s_terms.n++;
    }
}

void aj_w_terms(uint8_t* fb, EpdRect r) {
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) {
        aj_text_t(fb, r.x, r.y, AJ_PX_TINY, "节气节日", true, AJ_T_INK, 15);
        aj_text_t(fb, r.x, r.y + r.height / 2 - 20, AJ_PX_SMALL, "联网对时后显示", false, AJ_T_INK, 15);
        return;
    }
    terms_compute(y, mo, d);
    // 左：下一个节气黑块。/ Left: the next term as a black block.
    const int bw = 220;
    EpdRect blk = { r.x, r.y, bw, r.height };
    aj_fill(fb, blk, AJ_INK);
    char line[48];
    aj_text_t(fb, blk.x + 20, blk.y + 16, AJ_PX_TINY, s_terms.term_days ? "下一个节气" : "今日节气", false, 15, 0);
    if (s_terms.term >= 0) {
        // 上：节气名大字；下：白线、日期、天数，从底边往上排。/ Top: big term name; bottom up: rule, date, days.
        const bool tall = blk.height >= 240;
        aj_text_t(fb, blk.x + 18, blk.y + 46, tall ? 72 : 60, ajie_lunar_term_name(s_terms.term), true, 15, 0);
        int ty = y, tm = s_terms.term / 2 + 1;
        if (tm < mo) ty++;
        const int base = blk.y + blk.height;
        aj_fill(fb, (EpdRect){ blk.x + 20, base - 94, bw - 40, 3 }, AJ_WHITE);
        snprintf(line, sizeof(line), "%d月%d日", tm, ajie_lunar_term_day(ty, s_terms.term));
        aj_text_t(fb, blk.x + 20, base - 84, AJ_PX_TINY, line, false, 15, 0);
        if (s_terms.term_days) snprintf(line, sizeof(line), "还有 %d 天", s_terms.term_days);
        else snprintf(line, sizeof(line), "就是今天");
        aj_text_t(fb, blk.x + 20, base - 50, AJ_PX_BODY, line, true, 15, 0);
    }
    // 右：节日列表。/ Right: festival list.
    const int lx = r.x + bw + 28, lw = r.x + r.width - lx;
    aj_text_t(fb, lx, r.y, AJ_PX_TINY, "节日", true, AJ_T_INK, 15);
    if (!s_terms.n) {
        aj_text_t(fb, lx, r.y + 60, AJ_PX_SMALL, "近期没有节日", false, AJ_T_INK, 15);
        return;
    }
    const int top = r.y + 40, rh = (r.y + r.height - top) / 3;
    for (int i = 0; i < s_terms.n; i++) {
        const int yy = top + i * rh;
        if (i) aj_fill(fb, (EpdRect){ lx, yy, lw, 2 }, AJ_INK);
        const int cy = yy + rh / 2;
        char num[16];
        const char* unit = " 天";
        if (s_terms.days[i] == 0) { snprintf(num, sizeof(num), "今天"); unit = ""; }
        else snprintf(num, sizeof(num), "%d", s_terms.days[i]);
        const int uw = unit[0] ? aj_text_w(AJ_PX_TINY, unit, false) : 0;
        const int nw = aj_text_w(AJ_PX_H2, num, true);
        aj_text_t(fb, lx + lw - uw - nw, cy - AJ_PX_H2 / 2 - 6, AJ_PX_H2, num, true, AJ_T_INK, 15);
        if (uw) aj_text_t(fb, lx + lw - uw, cy - 4, AJ_PX_TINY, unit, false, AJ_T_INK, 15);
        // 一行：节日名 + 小字日期，右边天数。/ One line: festival name and small date, days on the right.
        const int room = lw - uw - nw - 16;
        snprintf(line, sizeof(line), "%d月%d日", s_terms.m[i], s_terms.d[i]);
        const int dw = aj_text_w(AJ_PX_TINY, line, false) + 12;
        const int namew = aj_text_w(AJ_PX_SMALL, s_terms.name[i], true);
        aj_text_fit_t(fb, lx, cy - AJ_PX_SMALL / 2 - 4, room - (namew + dw <= room ? dw : 0), AJ_PX_SMALL, s_terms.name[i], true, AJ_T_INK, 15);
        if (namew + dw <= room) aj_text_t(fb, lx + namew + 12, cy - AJ_PX_TINY / 2, AJ_PX_TINY, line, false, AJ_T_INK, 15);
    }
}

/* ---- 设备 / Device ---- */

static void fmt_gb(char* out, int n, uint64_t bytes) {
    const uint64_t mb = bytes >> 20;
    if (mb >= 10240) snprintf(out, (size_t)n, "%u GB", (unsigned)(mb >> 10));
    else if (mb >= 1024) snprintf(out, (size_t)n, "%u.%u GB", (unsigned)(mb >> 10), (unsigned)((mb & 1023) * 10 / 1024));
    else snprintf(out, (size_t)n, "%u MB", (unsigned)mb);
}

void aj_w_device(uint8_t* fb, EpdRect r) {
    bool chg = false;
    const int pct = aj_battery_percent(&chg);
    // 左：分格电池。/ Left: a segmented battery.
    const int lw = 220;
    aj_text_t(fb, r.x, r.y, AJ_PX_TINY, chg ? "电量 · 充电中" : "电量", true, AJ_T_INK, 15);
    EpdRect body = { r.x, r.y + 44, 176, 72 };
    frame(fb, body, 4);
    aj_fill(fb, (EpdRect){ body.x + body.width, body.y + 22, 12, 28 }, AJ_INK);
    const int seg = 5, sw = (body.width - 8 - (seg + 1) * 5) / seg;
    const int on = pct < 0 ? 0 : (pct + 19) / 20;
    for (int i = 0; i < seg; i++)
        if (i < on) aj_fill(fb, (EpdRect){ body.x + 9 + i * (sw + 5), body.y + 9, sw, body.height - 18 }, AJ_INK);
    char v[24];
    if (pct < 0) snprintf(v, sizeof(v), "—");
    else snprintf(v, sizeof(v), "%d%%", pct);
    aj_text_t(fb, r.x - 2, r.y + 132, 64, v, true, AJ_T_INK, 15);
    aj_fill(fb, (EpdRect){ r.x + lw, r.y, 3, r.height }, AJ_INK);
    // 右：存储卡与书本。/ Right: TF card and books.
    const int rx = r.x + lw + 28, rw = r.x + r.width - rx;
    aj_text_t(fb, rx, r.y, AJ_PX_TINY, "存储卡", true, AJ_T_INK, 15);
    read_pico_sd_info_t info = { 0 };
    const esp_err_t e = read_pico_sd_get_info(&info);
    char line[64], a[16], b[16];
    if (e == ESP_OK && info.mounted && info.capacity_bytes) {
        fmt_gb(a, sizeof(a), info.free_bytes);
        fmt_gb(b, sizeof(b), info.capacity_bytes);
        snprintf(line, sizeof(line), "剩余 %s / %s", a, b);
        aj_text_fit_t(fb, rx, r.y + 36, rw, AJ_PX_SMALL, line, true, AJ_T_INK, 15);
        const int used = (int)((info.capacity_bytes - info.free_bytes) * 1000 / info.capacity_bytes);
        ruler_bar(fb, (EpdRect){ rx, r.y + 82, rw, 24 }, used, 10);
    } else {
        aj_text_t(fb, rx, r.y + 36, AJ_PX_SMALL, e == ESP_ERR_NOT_FINISHED ? "正在检测" : "未插卡", true, AJ_T_INK, 15);
    }
    const int by = r.y + (r.height > 260 ? 148 : 126);
    aj_text_t(fb, rx, by, AJ_PX_TINY, "书架", true, AJ_T_INK, 15);
    snprintf(v, sizeof(v), "%d", ajie_library_count());
    aj_text_t(fb, rx, by + 30, AJ_PX_H1, v, true, AJ_T_INK, 15);
    const int nw = aj_text_w(AJ_PX_H1, v, true);
    aj_stats_t st;
    ajie_stats_get(&st);
    snprintf(line, sizeof(line), "本书 · 读完 %d 本", st.finished);
    aj_text_fit_t(fb, rx + nw + 10, by + 30 + AJ_PX_H1 - AJ_PX_SMALL - 6, rw - nw - 10, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
}

/* ---- 下一个成就 / Next achievement ---- */

static const char* metric_unit(aj_ach_metric_t m) {
    switch (m) {
        case AJ_ACH_BOOKS_STARTED:
        case AJ_ACH_BOOKS_FINISHED: return "本";
        case AJ_ACH_SESSIONS: return "次";
        case AJ_ACH_GOAL_DAYS:
        case AJ_ACH_GOAL_STREAK: return "天";
        default: return "分钟";
    }
}

void aj_w_next_achievement(uint8_t* fb, EpdRect r) {
    int best = -1;
    uint32_t bc = 0, bt = 1;
    for (int i = 0; i < AJ_ACH_COUNT; i++) {
        if (ajie_achievement_unlocked(i)) continue;
        uint32_t c, t;
        ajie_achievement_progress(i, &c, &t);
        if (!t) continue;
        if (c > t) c = t;
        // 比较 c/t 是否更大（交叉相乘）。/ Compare c/t by cross-multiplication.
        if (best < 0 || (uint64_t)c * bt > (uint64_t)bc * t) { best = i; bc = c; bt = t; }
    }
    // 右：已解锁数黑块。/ Right: unlocked count in a black block.
    const int bw = 168;
    EpdRect blk = { r.x + r.width - bw, r.y, bw, r.height };
    aj_fill(fb, blk, AJ_INK);
    char v[48];
    snprintf(v, sizeof(v), "%d", ajie_achievements_unlocked_count());
    aj_text_center_t(fb, blk.x + bw / 2, blk.y + 18, AJ_PX_TINY, "已解锁", false, 15, 0);
    aj_text_center_t(fb, blk.x + bw / 2, blk.y + blk.height / 2 - 40, 72, v, true, 15, 0);
    snprintf(v, sizeof(v), "共 %d 项", AJ_ACH_COUNT);
    aj_text_center_t(fb, blk.x + bw / 2, blk.y + blk.height - 46, AJ_PX_TINY, v, false, 15, 0);
    const int w = r.width - bw - 28;
    aj_text_t(fb, r.x, r.y, AJ_PX_TINY, "下一个成就", true, AJ_T_INK, 15);
    if (best < 0) {
        aj_text_t(fb, r.x, r.y + 60, AJ_PX_H2, "全部成就已解锁", true, AJ_T_INK, 15);
        return;
    }
    aj_text_fit_t(fb, r.x, r.y + 38, w, AJ_PX_H2, ajie_achievement_title(best), true, AJ_T_INK, 15);
    char desc[96];
    ajie_achievement_desc(best, desc, sizeof(desc));
    const int lines = r.height > 260 ? 2 : 1;
    aj_text_wrap_t(fb, r.x, r.y + 86, w, AJ_PX_SMALL, AJ_PX_SMALL + 10, desc, lines, false, AJ_T_INK, 15);
    const aj_ach_metric_t m = ajie_achievement_metric(best);
    const char* unit = metric_unit(m);
    uint32_t c = bc, t = bt;
    if ((m == AJ_ACH_TOTAL_MIN) && t >= 120) { c /= 60; t /= 60; unit = "小时"; }
    const int by = r.y + r.height - 34;
    ruler_bar(fb, (EpdRect){ r.x, by, w, 28 }, (int)((uint64_t)bc * 1000 / bt), 10);
    snprintf(v, sizeof(v), "%u / %u %s", (unsigned)c, (unsigned)t, unit);
    aj_text_t(fb, r.x, by - AJ_PX_BODY - 12, AJ_PX_BODY, v, true, AJ_T_INK, 15);
    snprintf(v, sizeof(v), "还差 %u", (unsigned)(t - c));
    aj_text_right_t(fb, r.x + w, by - AJ_PX_TINY - 14, AJ_PX_TINY, v, false, AJ_T_INK, 15);
}
