/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 老黄历画面实现。版式与几何手写大日期参照 CrossMux src/activities/apps/standby/ChineseCalendarFace.cpp
 * （MIT，Copyright (c) 2025 CrossPoint Reader organization 等，许可全文见 ajie_sloppy.c），
 * 改成 AJie 风格：全黑字、主题卡片（方块 / 简约）、黑色标题条，不用灰色。
 *
 * AJie almanac face. Layout and the geometric hand-drawn date follow CrossMux
 * src/activities/apps/standby/ChineseCalendarFace.cpp (MIT, Copyright (c) 2025 CrossPoint Reader
 * organization et al.; full license text in ajie_sloppy.c), restyled for AJie: all-black text,
 * theme cards (Blocks / Simple) and black title bars, no gray.
 */
#include "ajie_almanac_face.h"

#include <stdio.h>
#include <string.h>

#include "ajie_lunar.h"
#include "ajie_sloppy.h"
#include "ajie_ui.h"

#define DOT "\xC2\xB7"  // U+00B7 间隔号 / middle dot

static const char* const k_cjk_digit[10] = { "〇", "一", "二", "三", "四", "五", "六", "七", "八", "九" };

// 几何字形、零抖动、粗笔，和 CrossMux 一样画出来稳定不变。/ Geometric, zero jitter, thick pen: stable like CrossMux.
static const aj_sloppy_style_t k_hero = {
    .alphabet = AJ_SLOPPY_GEOMETRIC, .wobble = 0.0f, .stroke = 14, .slant_deg = 0.0f, .rotate_max = 0.0f, .gap = 18,
    .one_plain = false,
};
static aj_sloppy_seeds_t s_hero_seeds;
static bool s_hero_ready;

// 宜 / 忌 卡：主题卡片，顶部黑条白字，下面 2×2。/ Yi/ji card: theme card, black top bar with white label, 2x2 below.
static void yiji_card(uint8_t* fb, EpdRect r, const char* label, const char* const items[4]) {
    const int hdr = 58;
    int inner_w = r.width, inner_h = r.height;
    if (aj_style() == 0) {
        aj_card(fb, r);
        inner_w -= 6;  // 方块投影 / Blocks shadow
        inner_h -= 6;
        aj_fill(fb, (EpdRect){ r.x, r.y, inner_w, hdr }, AJ_INK);
    } else {
        aj_round_fill(fb, r, AJ_RADIUS + 2, AJ_INK);
        aj_round_fill(fb, (EpdRect){ r.x + 3, r.y + hdr, r.width - 6, r.height - hdr - 3 }, AJ_RADIUS - 1, AJ_WHITE);
        aj_fill(fb, (EpdRect){ r.x + 3, r.y + hdr, r.width - 6, AJ_RADIUS }, AJ_WHITE);
    }
    aj_text_center_t(fb, r.x + inner_w / 2, r.y + (hdr - 36) / 2 - 2, 36, label, true, 15, 0);
    // 标题条两端的小方块装饰。/ Small square ornaments at both ends of the title bar.
    aj_squares(fb, r.x + inner_w - 16, r.y + hdr / 2, 2, 8, AJ_WHITE);
    aj_fill(fb, (EpdRect){ r.x + 18, r.y + hdr / 2 - 4, 8, 8 }, AJ_WHITE);
    const int body = inner_h - hdr, row_h = body / 2, col_w = inner_w / 2;
    for (int i = 0; i < 4; i++) {
        const int cx = r.x + (i % 2) * col_w + col_w / 2;
        const int cy = r.y + hdr + (i / 2) * row_h + (row_h - 40) / 2 - 4;
        aj_text_center_t(fb, cx, cy, 40, items[i], false, AJ_T_INK, 15);
    }
}

bool aj_almanac_face_draw(uint8_t* fb, EpdRect r, int y, int m, int d) {
    aj_almanac_t a;
    if (!ajie_almanac_from_solar(y, m, d, &a)) return false;
    const int cx = r.x + r.width / 2;
    char buf[96];

    // 二〇二六 · 丙午年 / Year in CJK digits and the lunar-year pillar
    char yr[16] = "";
    for (int k = 1000; k >= 1; k /= 10) strncat(yr, k_cjk_digit[(y / k) % 10], sizeof(yr) - strlen(yr) - 1);
    snprintf(buf, sizeof(buf), "%s " DOT " %s年", yr, a.lunar.gz_str);
    aj_text_center_t(fb, cx, r.y + 8, AJ_PX_H2, buf, true, AJ_T_INK, 15);
    // 11月   星期六 / Month and weekday
    snprintf(buf, sizeof(buf), "%d月      星期%s", m, aj_wday_names[a.weekday]);
    aj_text_center_t(fb, cx, r.y + 70, AJ_PX_BODY, buf, false, AJ_T_INK, 15);

    // 手写大日期，宽度占 65%。/ Hand-drawn date, 65% of the width.
    if (!s_hero_ready) {
        aj_sloppy_prepare(1u, &k_hero, &s_hero_seeds);
        s_hero_ready = true;
    }
    const int hw = r.width * 65 / 100;
    snprintf(buf, sizeof(buf), "%d", d);
    aj_sloppy_draw(fb, &k_hero, &s_hero_seeds, buf, (EpdRect){ cx - hw / 2, r.y + 118, hw, 340 }, AJ_INK);
    // 大日期四角裁切标记。/ Crop marks around the big date.
    aj_corner_marks(fb, (EpdRect){ r.x + r.width / 10, r.y + 120, r.width - r.width / 5, 336 }, 30, 4);

    // 粗横线，两端斜纹方块收头。/ Thick rule capped with hatched blocks at both ends.
    const int rule_y = r.y + 474, inset = r.width / 12;
    aj_fill(fb, (EpdRect){ r.x + inset, rule_y, r.width - 2 * inset, 6 }, AJ_INK);
    for (int k = 0; k < 2; k++) {
        const EpdRect cap = { k ? r.x + r.width - inset - 54 : r.x + inset, rule_y - 12, 54, 30 };
        aj_fill(fb, cap, AJ_WHITE);
        aj_hatch(fb, cap, 8, 3);
        aj_round_stroke(fb, cap, 0, 3, AJ_INK);
    }

    // 农历 十月二十 / Lunar date
    snprintf(buf, sizeof(buf), "农历  %s", a.lunar.date_str);
    aj_text_center_t(fb, cx, rule_y + 30, AJ_PX_H1 + 4, buf, true, AJ_T_INK, 15);
    // 生肖 · 马 · 己亥月（有节日再加节日）/ Zodiac, month pillar and any festival
    if (a.lunar.festival)
        snprintf(buf, sizeof(buf), "生肖 " DOT " %s    %s月    %s", a.lunar.zodiac, a.month_gz, a.lunar.festival);
    else snprintf(buf, sizeof(buf), "生肖 " DOT " %s    %s月", a.lunar.zodiac, a.month_gz);
    aj_text_center_t(fb, cx, rule_y + 112, AJ_PX_SMALL + 2, buf, false, AJ_T_INK, 15);

    // 节气 · 小雪 · 距大雪 9 天 / Current term and days to the next
    snprintf(buf, sizeof(buf), "节气 " DOT " %s " DOT " 距%s %d 天", ajie_lunar_term_name(a.term_cur),
             ajie_lunar_term_name(a.term_next), a.days_to_next);
    aj_text_center_t(fb, cx, rule_y + 178, AJ_PX_BODY, buf, a.lunar.term >= 0, AJ_T_INK, 15);

    // 宜 / 忌 / Yi and ji cards
    // 卡片高度随底栏位置收缩（屏保留了页脚，矮一些）。/ Card height shrinks with the footer (the saver keeps a footer).
    const int foot = r.y + r.height - 76;
    const int gap = 24, cw = (r.width - 2 * AJ_MARGIN - gap) / 2, card_y = rule_y + 252;
    int ch = foot - 28 - card_y;
    ch = ch > 250 ? 250 : ch < 200 ? 200 : ch;
    yiji_card(fb, (EpdRect){ r.x + AJ_MARGIN, card_y, cw, ch }, "宜", a.yi);
    yiji_card(fb, (EpdRect){ r.x + AJ_MARGIN + cw + gap, card_y, cw, ch }, "忌", a.ji);

    // 日柱 丙午 · 冲子鼠 · 煞北 / Day pillar, clash and sha
    aj_fill(fb, (EpdRect){ r.x + AJ_MARGIN, foot, r.width - 2 * AJ_MARGIN, 2 }, AJ_INK);
    snprintf(buf, sizeof(buf), "日柱 %s " DOT " 冲%s " DOT " 煞%s", a.day_gz, a.clash_str, a.sha);
    aj_text_center_t(fb, cx, foot + 20, AJ_PX_SMALL + 2, buf, false, AJ_T_INK, 15);
    return true;
}

bool aj_almanac_face_draw_today(uint8_t* fb, EpdRect r) {
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) return false;
    return aj_almanac_face_draw(fb, r, y, mo, d);
}
