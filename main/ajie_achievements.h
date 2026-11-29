/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * Achievement table and wording ported from CrossMux AchievementsStore (MIT).
 *
 * AJie 阅读成就：开始的书、读完的书、阅读次数、累计时长、达标天数、目标连续、单次时长七类，共 58 项。
 * 解锁标记与解锁日期存 NVS 命名空间 "ajach"；进度从 ajie_stats 现算。新解锁的进待弹队列，界面取走后画一次弹窗。
 * 成就表与中文措辞移植自 CrossMux（MIT）；书签类 4 项因 AJie 没有书签功能未移植。
 *
 * AJie reading achievements: books started, books finished, sessions, total time, goal days, goal
 * streak and single-session length, 58 in all. Unlock flags and days live in NVS namespace "ajach";
 * progress is computed from ajie_stats. New unlocks enter a popup queue the UI takes and shows once.
 * The table and Chinese wording are ported from CrossMux (MIT); its 4 bookmark achievements are
 * dropped because AJie has no bookmarks.
 *
 * 冻结：只在主循环调用；已解锁的不会因统计清空而撤回。
 * Frozen: Main loop only; unlocked achievements are not revoked when statistics are cleared.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define AJ_ACH_COUNT 58

typedef enum {
    AJ_ACH_BOOKS_STARTED = 0,
    AJ_ACH_BOOKS_FINISHED,
    AJ_ACH_SESSIONS,
    AJ_ACH_TOTAL_MIN,
    AJ_ACH_GOAL_DAYS,
    AJ_ACH_GOAL_STREAK,
    AJ_ACH_SESSION_MIN,
} aj_ach_metric_t;

/// ajie_stats_init 里调用：读 NVS；第一次用时把已经达成的静默解锁（不弹窗）。
/// Called from ajie_stats_init: load NVS; on first use, silently unlock what is already met (no popups).
void ajie_achievements_init(void);
/// 每次会话结束、当天达标时调用（ajie_stats 已调）；返回本次新解锁几项。
/// Call after each session and when today's goal is met (ajie_stats already does); returns how many were unlocked now.
int ajie_achievements_check(void);
/// 清掉全部解锁记录。/ Clear all unlock records.
void ajie_achievements_reset(void);

const char* ajie_achievement_title(int index);
void ajie_achievement_desc(int index, char* out, int n);
aj_ach_metric_t ajie_achievement_metric(int index);
bool ajie_achievement_unlocked(int index);
/// 解锁那天（自 1970-01-01 的天数），未知 -1。/ Unlock day (days since 1970-01-01), -1 unknown.
int32_t ajie_achievement_unlock_day(int index);
/// 当前进度与目标（同一单位）。/ Current progress and target (same unit).
void ajie_achievement_progress(int index, uint32_t* current, uint32_t* target);
int ajie_achievements_unlocked_count(void);

/* ---- 弹窗 / Popup ---- */

/// 解锁弹窗开关（默认开）。/ Unlock popup switch (default on).
bool ajie_achievements_popup_enabled(void);
void ajie_achievements_set_popup_enabled(bool on);
/// 有没有待弹的。/ Whether unlocks are waiting.
bool ajie_achievement_popup_pending(void);
/// 取走全部待弹的，变成“正在显示”；没有返回 false。/ Take all waiting unlocks as the showing popup; false if none.
bool ajie_achievement_popup_take(void);
/// 正在显示弹窗。/ A popup is showing.
bool ajie_achievement_popup_showing(void);
/// 关掉正在显示的弹窗。/ Dismiss the showing popup.
void ajie_achievement_popup_dismiss(void);
/// 正在显示的几项（最多 max），返回总数。/ The showing unlocks (up to max); returns the total.
int ajie_achievement_popup_items(int* out, int max);
/// 在 fb 上画弹窗卡片（实现在 apps/app_ajie_achievements.c）；没有正在显示的返回 false。
/// Draw the popup card over fb (implemented in apps/app_ajie_achievements.c); false when nothing is showing.
bool ajie_achievement_popup_draw(uint8_t* fb);
