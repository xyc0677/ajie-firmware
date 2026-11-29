/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 习惯打卡数据：最多 8 个习惯，每个有每日目标次数（1 = 打勾型，>1 = 计数型如喝水 8 杯），
 * 按天记录次数（最近 400 天）。存 TF 卡 /sdcard/.ajie/habits.json；无卡时存 NVS（只留最近 35 天）。
 * 所有接口持锁，可在 HTTP 任务里调用。连续天数、完成率的算法思路参考 Loop Habit Tracker（GPL-3.0，
 * 只参考思路，代码为自写）。
 *
 * AJie habit data: up to 8 habits, each with a daily goal (1 = check, >1 = counter such as 8 glasses of
 * water), counts kept per day for the last 400 days. Stored in /sdcard/.ajie/habits.json, or NVS without a
 * card (last 35 days only). Every call holds the lock and is safe from the HTTP task. Streak and completion
 * ideas follow Loop Habit Tracker (GPL-3.0, ideas only; the code is written here).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define AJ_HABIT_MAX 8
#define AJ_HABIT_NAME 40
#define AJ_HABIT_DAYS 400

typedef struct {
    char name[AJ_HABIT_NAME];
    uint8_t goal;  ///< 每日目标次数 1..20 / Daily goal 1..20
} aj_habit_t;

typedef struct { const char* name; uint8_t goal; } aj_habit_preset_t;

/// 预设习惯（设备上挑选用）。/ Preset habits for picking on the device.
const aj_habit_preset_t* ajie_habit_presets(int* n);

int ajie_habits_count(void);
bool ajie_habits_get(int i, aj_habit_t* out);
/// 某天（days_ago 天前）的次数；未对时返回 0。/ Count on the day days_ago back; 0 when unset.
int ajie_habits_value(int i, int days_ago);
/// 今天加减一次（0..目标×2），立即保存。未对时返回 false。/ Add or remove one today and save; false when the clock is unset.
bool ajie_habits_tap(int i, int delta);
/// 替换习惯列表，同名的保留历史。/ Replace the list; same-named habits keep their history.
void ajie_habits_set_list(const aj_habit_t* list, int n);
/// 当前连续完成天数（今天没完成不打断，从昨天算起），best 返回最长。/ Current streak (today may still be open) and best.
int ajie_habits_streak(int i, int* best);
/// 本月到今天的完成率（0..100）与完成天数。/ This month's completion rate up to today and done days.
int ajie_habits_month_rate(int i, int y, int m, int* done_days);
/// 今天完成了几个习惯。/ How many habits are done today.
int ajie_habits_done_today(void);

/// 网页用 JSON：{"items":[{"name","goal","today","streak","best","rate","log":[最近 35 天，[0] 今天]}],"presets":[...]}。
/// JSON for the web page.
char* ajie_habits_to_json(void);
/// {"items":[{"name","goal"}]}（1..8 项）或 {"tap":下标,"delta":±1}。/ Replace the list or tap.
esp_err_t ajie_habits_from_json(const char* json);
/// AJie 多用户：换用户后丢掉缓存。/ AJie users: drop the cache after a user switch.
void ajie_habits_reload(void);
