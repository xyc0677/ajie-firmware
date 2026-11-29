/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 老黄历画面：年份干支、月份星期、手写大日期、粗横线、农历、生肖月柱、节气距离、宜忌两张卡、日柱冲煞。
 * 待机页和屏保共用。版式参照 CrossMux ChineseCalendarFace（MIT）。
 *
 * AJie almanac face: year and pillar, month and weekday, a hand-drawn big date, a thick rule, the
 * lunar date, zodiac and month pillar, term distance, yi/ji cards, and the day pillar with clash and
 * sha. Shared by the standby page and the screensaver. Layout follows CrossMux ChineseCalendarFace (MIT).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "epdiy.h"

#ifdef __cplusplus
extern "C" {
#endif

/// 在 r 里画某一天（白底黑字，r 建议全宽、高约 1100）。日期超出 1900–2100 时什么都不画并返回 false。
/// Paint one day inside r (black on white; r should be full width and about 1100 tall). False and nothing drawn
/// outside 1900–2100.
bool aj_almanac_face_draw(uint8_t* fb, EpdRect r, int y, int m, int d);
/// 画今天；未对时返回 false 且不画。/ Paint today; false and nothing drawn when the clock is unset.
bool aj_almanac_face_draw_today(uint8_t* fb, EpdRect r);

#ifdef __cplusplus
}
#endif
