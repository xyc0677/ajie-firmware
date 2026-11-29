/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 额外小组件：最近两个倒数日、今日农历一行字；第三批：世界时钟、时间进度、月相、日出日落、
 * 节气节日、设备、下一个成就。只画给定矩形 / 只写字符串，不刷屏。
 * Extra AJie widgets: the next two countdowns and a one-line lunar date; third batch: world clock,
 * time progress, moon phase, sunrise and sunset, terms and festivals, device and next achievement.
 * Paint inside the rectangle or fill the string only; no display update.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "epdiy.h"

#ifdef __cplusplus
extern "C" {
#endif

/// 最近的两个倒数日（白底，左名称右天数）；没有时写“在传书网页里添加”。建议高度 ≥ 150。
/// The next two countdowns (white background, name left, days right); a hint when empty. Height >= 150 recommended.
void aj_w_countdown(uint8_t* fb, EpdRect r);
/// 今天的农历一行，例如“十月二十 · 小雪”（节日优先，否则当前所处节气）；未对时写空串。
/// Today's lunar line such as "十月二十 · 小雪" (festival first, else the current solar term); empty when time is unset.
void aj_w_lunar_line(char* out, int n);

/* ---- 第三批小组件（离线计算为主）/ Third batch of widgets (mostly offline) ----
 * 都画在白底内容区 r 里（卡片由调用方画），宽度按 ≥ 540 设计，高度 220–340 自适应。
 * All paint into a white content area r (the caller draws the card); designed for width >= 540 and
 * heights of 220-340. */

/// 世界时钟：三个城市的时间、日期差、昼夜（夜里城市名反白）。城市在传书网页里选。
/// World clock: three cities with time, day offset and day/night (city name inverted at night). Cities are picked on the transfer page.
void aj_w_world_clock(uint8_t* fb, EpdRect r);
/// 时间进度：今年已过百分比大字，加今天 / 本周 / 本月 / 今年四条进度条。
/// Time progress: the year's percentage in large type plus bars for today / this week / this month / this year.
void aj_w_time_progress(uint8_t* fb, EpdRect r);
/// 月相：本地算出的月龄画成黑白月盘，配月相名、亮面百分比、农历日期和距满月 / 新月天数。
/// Moon phase: a black-and-white disc from the locally computed age, with name, illumination, lunar date and days to full / new moon.
void aj_w_moon(uint8_t* fb, EpdRect r);
/// 日出日落：用天气城市坐标本地计算；没有坐标时写提示。/ Sunrise and sunset from the weather city's coordinates; a hint without them.
void aj_w_sun(uint8_t* fb, EpdRect r);
/// 同上，直接给坐标（度）和地名。/ Same with explicit coordinates (degrees) and place name.
void aj_w_sun_at(uint8_t* fb, EpdRect r, float lat, float lon, const char* place);
/// 节气与节日：下一个节气（黑块）和接下来的三个节日倒计时。/ Next solar term (black block) and countdowns to the next three festivals.
void aj_w_terms(uint8_t* fb, EpdRect r);
/// 设备：电量大字与电池图、存储卡剩余空间条、书架书本数。/ Device: battery percentage and glyph, TF free-space bar, book count.
void aj_w_device(uint8_t* fb, EpdRect r);
/// 下一个成就：进度最接近的未解锁成就、进度条，右边已解锁数。/ Next achievement: the closest locked one with a bar, unlocked count on the right.
void aj_w_next_achievement(uint8_t* fb, EpdRect r);

/* ---- 世界时钟城市 / World clock cities ---- */

#define AJ_WORLD_SLOTS 3
int aj_world_city_count(void);
const char* aj_world_city_name(int city);
/// 第 slot 个位置选的城市下标（0..count-1）。/ City index chosen for slot 0..2.
int aj_world_city_get(int slot);
/// 设置并存 NVS；越界返回 false。/ Set and save to NVS; false when out of range.
bool aj_world_city_set(int slot, int city);

#ifdef __cplusplus
}
#endif
