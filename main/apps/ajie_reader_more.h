/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读二期的偏好与小逻辑：竖排、简繁转换、生词释义、屏幕方向（含重力自动转屏的去抖）、
 * 阅读计划（“N 天读完”，按剩余进度算今天目标）。偏好存 NVS 命名空间 "ajread2"，计划每本一条 "ajplan"。
 * AJie reading phase 2 preferences and small logic: vertical text, Chinese conversion, glosses, screen orientation
 * (with the debounce for gravity auto-rotation) and reading plans ("finish in N days", today's goal from the
 * remaining progress). Preferences live in NVS namespace "ajread2", one plan per book in "ajplan".
 *
 * 冻结：不画屏，只在主循环调用；方向判定与计划算术是纯函数，主机可测。
 * Frozen: never draws, main loop only; orientation and plan arithmetic are pure and host-testable.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- 偏好 / Preferences ---- */
/// 屏幕方向：0 竖屏，1 横屏（顺时针 90°），2 倒置 180°，3 横屏（逆时针 270°），4 自动（重力）。
/// Orientation: 0 portrait, 1 landscape (90 degrees clockwise), 2 inverted, 3 landscape (270), 4 auto (gravity).
enum { AJ_RM_ROT_0 = 0, AJ_RM_ROT_90, AJ_RM_ROT_180, AJ_RM_ROT_270, AJ_RM_ROT_AUTO, AJ_RM_ROT_COUNT };
void aj_more_load(void);
bool aj_more_vertical(void);
void aj_more_set_vertical(bool on);
int aj_more_zh(void);              ///< aj_zh_mode_t
void aj_more_cycle_zh(void);
bool aj_more_gloss(void);
void aj_more_set_gloss(bool on);
int aj_more_rot(void);             ///< AJ_RM_ROT_*
void aj_more_cycle_rot(void);
const char* aj_more_rot_name(int rot);
/// 漫画：从右往左（日漫）、自动裁白边。/ Comics: right to left (manga), automatic white-border crop.
bool aj_more_comic_rtl(void);
void aj_more_set_comic_rtl(bool on);
bool aj_more_comic_crop(void);
void aj_more_set_comic_crop(bool on);

/* ---- 重力转屏去抖 / Gravity rotation debounce ---- */
typedef struct {
    int stable;          ///< 当前采用的方向 0..3 / Orientation in use
    int candidate;       ///< 候选方向，-1 无 / Candidate, -1 none
    int64_t since_ms;    ///< 候选出现时刻 / When the candidate appeared
} aj_orient_t;
/// 由加速度（mg，传感器原始轴）给出屏幕方向 0..3；不够明确（平放、斜放）返回 -1。
/// 轴向映射在这里改：竖拿时重力沿 -Y 记为 0（真机核对）。
/// Screen orientation 0..3 from acceleration (mg, raw sensor axes); -1 when ambiguous (flat or diagonal). The axis
/// mapping lives here: gravity along -Y while upright is 0 (verify on the device).
int aj_orient_from_accel(int x_mg, int y_mg, int z_mg);
/// 喂一次读数；方向连续 hold_ms 不变才采用，返回 true 表示 stable 变了。
/// Feed one reading; a new orientation is adopted after hold_ms unchanged; true when stable changed.
bool aj_orient_feed(aj_orient_t* o, int sample, int64_t now_ms, int hold_ms);

/* ---- 阅读计划 / Reading plan ---- */
typedef struct {
    bool active;
    int days_left;       ///< 含今天 / Including today
    int goal_pct;        ///< 今天要读的百分比（至少 1）/ Percent to read today (at least 1)
    int done_pct;        ///< 今天已读 / Read today
    bool late;           ///< 计划期已过 / Past the plan's end
} aj_plan_today_t;
/// 设计划：days 天读完，0 取消。pct 当前进度。/ Set a plan to finish in `days`, 0 clears; pct is the current progress.
void aj_plan_set(const char* path, int days, int pct);
/// 书被删时清掉它的阅读计划条目。/ Drop a book's reading-plan entry when it is deleted.
void aj_plan_forget(const char* path);
/// 已设的总天数（0 没设）。/ Planned total days (0 when none).
int aj_plan_days(const char* path);
/// 算今天的目标；跨天时把“今天起点进度”记下来（每天写一次 NVS）。/ Today's goal; on a new day the day-start progress
/// is recorded (one NVS write per day).
bool aj_plan_today(const char* path, int pct, aj_plan_today_t* out);
/// 首页和页脚用的一句：“今日 2/5% · 剩 12 天”。没有计划返回 false。/ One line for home and the footer.
bool aj_plan_line(const char* path, int pct, char* buf, size_t n);
/// 纯算术（主机可测）：从起点进度、剩余天数和现在进度算今天目标。/ Pure arithmetic (host-testable).
void aj_plan_calc(int day_start_pct, int days_left, int pct, aj_plan_today_t* out);
/// 天数选项循环：关 → 7 → 14 → 30 → 60 → 关。/ Day options: off, 7, 14, 30, 60.
int aj_plan_next_days(int days);
