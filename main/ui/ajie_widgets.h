/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 小组件：时钟（数字 / 表盘 / 日历）、阅读统计条、热力图、月历、本周柱状图、今日诗词。
 * 都只在给定矩形里画，供首页、小组件页、统计页、屏保共用。
 *
 * AJie widgets: clock (digital / dial / calendar), reading stats strip, heatmap, month calendar,
 * weekly bars and today's poem. Each paints inside the given rectangle; shared by the home,
 * widgets, statistics pages and the screensaver.
 */
#pragma once

#include <stdint.h>

#include "epdiy.h"

typedef enum { AJ_CLOCK_DIGITAL = 0, AJ_CLOCK_DIAL, AJ_CLOCK_CALENDAR, AJ_CLOCK_COUNT } aj_clock_style_t;

void aj_w_clock(uint8_t* fb, EpdRect r, aj_clock_style_t style);
/// 今日 / 本周 / 连续三栏。bg 为底色（白或卡片灰）。/ Today / this week / streak columns on bg.
void aj_w_stats_strip(uint8_t* fb, EpdRect r, uint8_t bg);
/// 最近 weeks 周的热力图，带月份和图例。/ Heatmap of the last `weeks` weeks with months and legend.
void aj_w_heatmap(uint8_t* fb, EpdRect r, int weeks, uint8_t bg);
/// 本月月历，读过的日子下面一个点。/ This month's calendar with a dot under reading days.
void aj_w_calendar(uint8_t* fb, EpdRect r, uint8_t bg);
/// 最近 7 天柱状图。/ Bars for the last 7 days.
void aj_w_week_bars(uint8_t* fb, EpdRect r, uint8_t bg);
/// 今日诗词。/ Today's poem.
void aj_w_poem(uint8_t* fb, EpdRect r, uint8_t bg);
/// 天气图标（按 WMO 代码画）。/ Weather icon drawn from the WMO code.
void aj_w_weather_icon(uint8_t* fb, int cx, int cy, int size, int code);
/// 天气组件：图标、温度、天气、城市、三天预报。/ Weather widget: icon, temperature, condition, city, three days.
void aj_w_weather(uint8_t* fb, EpdRect r);
/// 分钟数写成“2 小时 5 分”或“45 分钟”。/ Format minutes as hours and minutes.
void aj_fmt_minutes(char* out, int n, int minutes);
/// 粗线（端点方头）。/ Thick line with square caps.
void aj_line(uint8_t* fb, int x0, int y0, int x1, int y1, int w, uint8_t gray);
