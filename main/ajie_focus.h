/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 专注记录：番茄钟时长设置，以及按天记下完成的番茄数和专注分钟（NVS 小记录，保留最近 14 天）。
 * 阅读统计、首页小组件和传书网页从这里读“今日专注次数 / 分钟”。线程安全（传书网页在 HTTP 任务里读）。
 *
 * AJie focus record: pomodoro lengths, plus finished pomodoros and focus minutes per day (a small NVS
 * record keeping the last 14 days). Reading stats, home widgets and the web page read "focus count /
 * minutes today" from here. Thread-safe (the web page reads from the HTTP task).
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AJ_FOCUS_DAYS 14
/// 每几轮专注后长休息一次。/ A long break after this many focus rounds.
#define AJ_FOCUS_LONG_EVERY 4

/// 专注时长（分钟，15–60，默认 25）。/ Focus length in minutes (15–60, default 25).
int ajie_focus_len_min(void);
/// 短休息（分钟，3–15，默认 5）。/ Short break in minutes (3–15, default 5).
int ajie_focus_break_min(void);
/// 长休息（分钟）：短休息的 3 倍，限在 15–30。/ Long break: 3x the short break, kept within 15–30.
int ajie_focus_long_min(void);
/// 越界返回 false。/ False when out of range.
bool ajie_focus_set_len(int minutes);
bool ajie_focus_set_break(int minutes);

/// 记一个完成的番茄（minutes 为这轮专注的分钟）。/ Record one finished pomodoro of `minutes`.
void ajie_focus_record(int minutes);
/// 今日番茄数 / 分钟；时间未校准时只记累计，今日为 0。/ Today's count / minutes; 0 when the clock is unset.
int ajie_focus_today_count(void);
int ajie_focus_today_min(void);
/// 最近 7 天（含今天）的专注分钟。/ Focus minutes over the last 7 days including today.
int ajie_focus_week_min(void);
/// 累计番茄数 / 分钟。/ All-time count / minutes.
int ajie_focus_total_count(void);
int ajie_focus_total_min(void);
/// 第 back 天前（0 = 今天）的分钟，用于图表。/ Minutes `back` days ago (0 = today), for charts.
int ajie_focus_day_min(int back);

#ifdef __cplusplus
}
#endif
