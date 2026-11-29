/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 统计各页共用的绘制：指标卡、时长格式、书的封面、日期、达标勾、页签、箭头按钮。声明在 ajie_stats.h。
 * Drawing shared by the stats pages: metric cards, durations, book covers, dates, goal checks, tabs
 * and arrow buttons. Declared in ajie_stats.h.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"

// 方块风格卡片右下有 6px 投影，内容区要让开。/ Blocks cards carry a 6px lower-right shadow; keep content clear of it.
static int shade(void) { return aj_style() == 0 ? 6 : 0; }

void aj_st_minutes(int m, char* v, int n, const char** unit) {
    if (m < 0) { snprintf(v, (size_t)n, "—"); *unit = ""; return; }
    if (m < 60) { snprintf(v, (size_t)n, "%d", m); *unit = "分钟"; return; }
    if (m < 6000) {
        int tenths = (m * 10 + 30) / 60;
        if (tenths % 10) snprintf(v, (size_t)n, "%d.%d", tenths / 10, tenths % 10);
        else snprintf(v, (size_t)n, "%d", tenths / 10);
    } else {
        snprintf(v, (size_t)n, "%d", (m + 30) / 60);
    }
    *unit = "小时";
}

void aj_st_metric(uint8_t* fb, EpdRect r, const char* label, const char* value, const char* unit, const char* sub) {
    aj_card(fb, r);
    const int w = r.width - shade();
    const int x = r.x + 20;
    aj_text_fit_t(fb, x, r.y + 16, w - 34, AJ_PX_TINY, label, false, AJ_T_INK, 15);
    // 数值放不下就降一档字号。/ Step the value down a size when it does not fit.
    int px = 48;
    const int unit_w = unit && unit[0] ? aj_text_w(AJ_PX_TINY, unit, false) + 8 : 0;
    while (px > 32 && aj_text_w(px, value, true) + unit_w > w - 36) px -= 4;
    const int vy = r.y + 48 + (48 - px) / 2;
    aj_text_t(fb, x, vy, px, value, true, AJ_T_INK, 15);
    if (unit_w) aj_text_t(fb, x + aj_text_w(px, value, true) + 8, vy + px - AJ_PX_TINY - 2, AJ_PX_TINY, unit, false, AJ_T_INK, 15);
    if (sub && sub[0]) aj_text_fit_t(fb, x, r.y + r.height - shade() - 40, w - 34, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
}

int aj_st_library_index(uint32_t k) {
    const int n = ajie_library_count();
    for (int i = 0; i < n; i++) {
        const aj_book_t* b = ajie_library_at(i);
        if (b && ajie_stats_path_hash(b->path) == k) return i;
    }
    return -1;
}

// 小封面：按书名取深浅，竖排书名前两个字。/ Mini cover: tone from the title, its first two characters stacked.
static void mini_cover(uint8_t* fb, EpdRect r, const char* title) {
    uint32_t h = 2166136261u;
    for (const char* p = title; p && *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    static const uint8_t tones[5] = { 0x30, 0x40, 0x50, 0x60, 0x70 };
    const uint8_t tone = tones[h % 5];
    aj_round_fill(fb, r, 6, tone);
    aj_fill(fb, (EpdRect){ r.x + 8, r.y, 2, r.height }, (uint8_t)(tone + 0x30));
    const int px = r.width >= 60 ? 26 : 20;
    const char* p = title ? title : "";
    for (int line = 0; line < 2 && *p; line++) {
        int n = 1;
        unsigned char c = (unsigned char)*p;
        if (c >= 0xF0) n = 4;
        else if (c >= 0xE0) n = 3;
        else if (c >= 0xC0) n = 2;
        char one[5] = { 0 };
        for (int i = 0; i < n && p[i]; i++) one[i] = p[i];
        p += strlen(one);
        aj_text_center_t(fb, r.x + 5 + r.width / 2, r.y + r.height / 2 - px - 6 + line * (px + 8), px, one, true, 15, tone >> 4);
    }
}

bool aj_st_cover(uint8_t* fb, EpdRect r, uint32_t k, const char* title) {
    const bool mini = r.width < 120;
    int idx = aj_st_library_index(k);
    if (idx >= 0) {
        aj_cover_state_t st = ajie_cover_get(idx, NULL);
        if (st != AJ_COVER_NONE || !mini) return ajie_draw_cover(fb, r, idx) == AJ_COVER_PENDING;
    }
    if (mini) mini_cover(fb, r, title);
    else aj_generated_cover(fb, r, title, NULL);
    return false;
}

void aj_st_date(char* out, int n, int32_t day, bool with_year) {
    if (day < 0) { snprintf(out, (size_t)n, "—"); return; }
    int y, m, d;
    ajie_stats_civil(day, &y, &m, &d, NULL);
    if (with_year) snprintf(out, (size_t)n, "%d/%d/%d", y, m, d);
    else snprintf(out, (size_t)n, "%d月%d日", m, d);
}

void aj_st_check(uint8_t* fb, int cx, int cy, int r, bool dark) {
    aj_round_fill(fb, (EpdRect){ cx - r, cy - r, 2 * r, 2 * r }, r, dark ? AJ_WHITE : AJ_INK);
    const uint8_t ink = dark ? AJ_INK : AJ_WHITE;
    const int w = r / 4 + 1;
    aj_line(fb, cx - r / 2, cy, cx - r / 8, cy + r * 2 / 5, w, ink);
    aj_line(fb, cx - r / 8, cy + r * 2 / 5, cx + r / 2, cy - r * 2 / 5, w, ink);
}

void aj_st_tabs(uint8_t* fb, EpdRect r, const char* a, const char* b, int sel) {
    const int gap = 16, w = (r.width - gap) / 2;
    aj_button(fb, (EpdRect){ r.x, r.y, w, r.height }, a, sel == 0);
    aj_button(fb, (EpdRect){ r.x + w + gap, r.y, w, r.height }, b, sel == 1);
}

void aj_st_arrow(uint8_t* fb, EpdRect r, int dir, bool disabled) {
    if (disabled) aj_round_stroke(fb, r, aj_style() == 0 ? 0 : r.height / 2, 1, AJ_LINE);
    else aj_round_stroke(fb, r, aj_style() == 0 ? 0 : r.height / 2, 3, AJ_INK);
    const int cx = r.x + r.width / 2, cy = r.y + r.height / 2, s = r.height / 5;
    const uint8_t ink = disabled ? AJ_LINE : AJ_INK;
    aj_line(fb, cx - dir * s / 2, cy - s, cx + dir * s / 2, cy, 5, ink);
    aj_line(fb, cx + dir * s / 2, cy, cx - dir * s / 2, cy + s, 5, ink);
}
