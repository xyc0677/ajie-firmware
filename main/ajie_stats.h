/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读统计：按天记阅读时长（最近 53 周）、累计翻页、读完的书。数据存 NVS 命名空间 "ajstat"。
 * 时长按翻页推算：两次翻页间隔不超过 3 分钟就算在读，超过按 30 秒算。没对过时的时长先攒着，对时后记到当天。
 * 第二版加上：每日目标与目标连续、阅读次数（一次会话满 2 分钟才算）、逐书记录和逐日书目（存 TF 卡
 * /sdcard/.ajie/stats，没卡时留在内存）。
 *
 * AJie reading statistics: minutes per day (last 53 weeks), total page turns and finished books,
 * stored in NVS namespace "ajstat". Time is inferred from page turns: gaps up to 3 minutes count,
 * longer gaps count 30 s. Time read before the clock is set is held and added to the day it is set.
 * Version 2 adds the daily goal and goal streaks, sessions (a session counts from 2 minutes), per-book
 * records and a per-day book log (on the TF card in /sdcard/.ajie/stats, kept in RAM without a card).
 * 目标连续、会话门槛和剩余时间估算移植自 CrossMux（MIT）。
 * Goal streaks, the session threshold and the time-left estimate are ported from CrossMux (MIT).
 *
 * 冻结：只在主循环调用；NVS 最多每分钟写一次，离开阅读时补写。
 * Frozen: Main loop only; NVS is written at most once a minute, plus on leaving the reader.
 * 冻结：NVS 键 "b" 保持第一版布局（降级可读）；新计数放在键 "x"。
 * Frozen: NVS key "b" keeps the version-1 layout (downgrade-safe); new counters live in key "x".
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define AJ_STATS_DAYS 371  // 53 周 / 53 weeks
#define AJ_STATS_BOOKS_MAX 300
#define AJ_STATS_TITLE_MAX 80
/// 一次会话至少这么多秒才算一次阅读。/ Seconds a session needs to count as one reading session.
#define AJ_STATS_SESSION_MIN_SEC 120

typedef struct {
    int today_min;
    int week_min;        ///< 本周（周一起）/ This week, from Monday
    int month_min;
    uint32_t total_min;
    uint32_t pages;
    int finished;
    int streak;          ///< 连续阅读天数（含今天或昨天）/ Current streak, ending today or yesterday
    int best_streak;
    int days_read;       ///< 有记录的天数 / Days with reading
    bool dated;          ///< 时间已对过，按天数据可用 / Clock set; per-day data is usable
    // 第二版 / Version 2
    int goal_min;        ///< 每日目标分钟 / Daily goal in minutes
    bool goal_met;       ///< 今天达标 / Today's goal is met
    int goal_streak;     ///< 目标连续天数（含今天或昨天）/ Goal streak, ending today or yesterday
    int best_goal_streak;
    int goal_days;       ///< 累计达标天数 / Days the goal was met, all time
    int books_started;
    uint32_t sessions;   ///< 有效阅读次数 / Counted sessions
    int max_session_min; ///< 最长一次 / Longest session
} aj_stats_t;

/// 逐书记录（TF 卡 books.bin 的一条）。/ Per-book record (one entry of books.bin on the card).
typedef struct {
    uint32_t hash;          ///< 路径 FNV-1a / Path FNV-1a
    uint32_t total_sec;
    uint32_t last_session_sec;
    int32_t first_day;      ///< 自 1970-01-01 的天数，-1 未知 / Days since 1970-01-01, -1 unknown
    int32_t last_day;
    uint16_t sessions;
    uint8_t last_pct;
    uint8_t start_pct;      ///< 第一次打开时的进度 / Percent when first opened
    uint8_t finished;
    uint8_t reserved[3];
    char title[AJ_STATS_TITLE_MAX];
} aj_book_stat_t;

/// 一次会话（逐日书目日志的一条）。/ One session (an entry of the per-day book log).
typedef struct {
    int32_t day;
    uint32_t hash;
    uint32_t sec;
    uint32_t flags;         ///< bit0 有效会话 / bit0 counted session
} aj_session_t;

void ajie_stats_init(void);
/// 翻页时调用：path 当前书，pct 当前进度。/ Call on a page turn with the current book and percent.
void ajie_stats_on_page(int64_t now_ms, const char* path, int pct);
/// 阅读器打开一本书时调用（开始一次阅读会话）。/ Called when the reader opens a book (starts a session).
void ajie_stats_book_open(const char* path, const char* title, int pct);
/// 阅读器离开这本书时调用（结束会话；够最短时长才算一次有效阅读）。/ Called when the reader leaves the book (ends the session).
void ajie_stats_book_close(int64_t now_ms, int pct);
/// 写回 NVS（离开阅读、锁屏前调用）。/ Write back to NVS (on leaving the reader or before lock).
void ajie_stats_flush(void);
void ajie_stats_get(aj_stats_t* out);
/// 清空全部统计（每日目标保留，成就不动）。/ Clear all statistics (the daily goal stays; achievements untouched).
void ajie_stats_reset(void);
/// 往前第 days_ago 天的分钟数（0 为今天）；时间未对时返回 -1。/ Minutes `days_ago` days back (0 = today); -1 when undated.
int ajie_stats_day(int days_ago);
/// 今天是星期几（0 周日）；未对时返回 -1。/ Today's weekday (0 = Sunday); -1 when undated.
int ajie_stats_weekday(void);

/* ---- 日期 / Dates ---- */

/// 今天（自 1970-01-01 的天数）；未对时 -1。/ Today as days since 1970-01-01; -1 when undated.
int32_t ajie_stats_today(void);
/// 某天的分钟数；未对时或超出 53 周返回 -1。/ Minutes on an absolute day; -1 when undated or out of range.
int ajie_stats_minutes_on(int32_t day);
/// 某天是否达成当前每日目标。/ Whether the current daily goal was met on that day.
bool ajie_stats_goal_met_on(int32_t day);
int32_t ajie_stats_day_from_civil(int year, int mon, int mday);
/// wday 0 为周日；指针可为 NULL。/ wday 0 is Sunday; pointers may be NULL.
void ajie_stats_civil(int32_t day, int* year, int* mon, int* mday, int* wday);

/* ---- 每日目标 / Daily goal ---- */

/// 每日目标分钟数：15/30/45/60，默认 30。/ Daily goal minutes: 15/30/45/60, default 30.
int ajie_stats_goal_min(void);
/// 只接受 15/30/45/60。/ Accepts 15/30/45/60 only.
bool ajie_stats_set_goal_min(int minutes);
/// 在 15/30/45/60 之间轮换。/ Cycle through 15/30/45/60.
void ajie_stats_cycle_goal(void);

/* ---- 逐书与逐日 / Per book and per day ---- */

/// 进统计页时调用：没加载过就从 TF 卡读逐书记录（有文件读写）。/ Call on entering a stats page: load book records from the card once (file I/O).
void ajie_stats_books_load(void);
/// 按最近阅读排序。/ Sorted by last read, newest first.
int ajie_stats_book_count(void);
const aj_book_stat_t* ajie_stats_book_at(int index);
const aj_book_stat_t* ajie_stats_book_find(uint32_t hash);
uint32_t ajie_stats_path_hash(const char* path);
/// 预计剩余分钟：剩余进度 × 每 1% 平均用时；读完返回 0，数据不够返回 -1。
/// Estimated minutes left: remaining percent × average minutes per percent; 0 when finished, -1 without enough data.
int ajie_stats_book_eta_min(const aj_book_stat_t* b);
/// 遍历 [day_from, day_to] 的会话（卡上日志 + 内存里未落卡的）；返回条数。有文件读。
/// Visit sessions in [day_from, day_to] (card log plus entries not yet on the card); returns the count. Reads files.
int ajie_stats_sessions_scan(int32_t day_from, int32_t day_to, void (*cb)(const aj_session_t* s, void* user), void* user);

/* ---- 年度读书目标与逐书曲线 / Year goal and per-book curve ---- */

/// 年度读书目标（本数），默认 12。/ Reading goal for the year in books, default 12.
int ajie_stats_year_goal(void);
/// 1..99。/ 1..99.
bool ajie_stats_set_year_goal(int n);
/// 在 6/12/24/36/52 之间轮换。/ Cycle through 6/12/24/36/52.
void ajie_stats_cycle_year_goal(void);
/// 这本书最近 days（≤64）天里每天读的分钟，out[0] 最早、out[days-1] 今天；返回合计分钟，未对时返回 -1。读日志文件。
/// Minutes per day of this book over the last `days` (<= 64) days, out[0] oldest, out[days-1] today; the total, or -1 when undated. Reads the log file.
int ajie_stats_book_days(uint32_t hash, int days, uint16_t* out);
/// 读完日落在 year 里的书本数（逐书记录）；未对时返回 -1。/ Books finished in `year` (per-book records); -1 when undated.
int ajie_stats_year_finished(int year);

/* ---- 页面之间传参 / Passing a selection between pages ---- */

void ajie_stats_set_focus_book(uint32_t hash);
uint32_t ajie_stats_focus_book(void);
void ajie_stats_set_focus_day(int32_t day);
int32_t ajie_stats_focus_day(void);

/* ---- 统计页共用绘制（实现在 apps/app_ajie_stats_ui.c）/ Shared stats-page drawing (in apps/app_ajie_stats_ui.c) ---- */

#include "epdiy.h"

/// 指标卡：上小标签，下大数值加单位；sub 非空时在底部再写一行。/ Metric card: small label, big value and unit; optional bottom line.
void aj_st_metric(uint8_t* fb, EpdRect r, const char* label, const char* value, const char* unit, const char* sub);
/// 分钟换成卡片数值与单位：45 分钟 / 3.5 小时 / 120 小时。/ Minutes to a card value and unit.
void aj_st_minutes(int minutes, char* value, int n, const char** unit);
/// 书库里路径哈希为 hash 的书，没有返回 -1。/ Library index of the book with this path hash, -1 if absent.
int aj_st_library_index(uint32_t hash);
/// 画封面：在书库里用书库封面，否则生成封面。返回 true 表示封面还没处理好。
/// Draw a cover: the library cover when the book is there, else a generated one. True when the cover is still pending.
bool aj_st_cover(uint8_t* fb, EpdRect r, uint32_t hash, const char* title);
/// “11月28日”；with_year 时 “2026/11/28”。/ "11月28日", or "2026/11/28" with_year.
void aj_st_date(char* out, int n, int32_t day, bool with_year);
/// 圆形勾（达标标记）。dark = 黑底白勾。/ Round check badge; dark = white check on black.
void aj_st_check(uint8_t* fb, int cx, int cy, int r, bool dark);
/// 两个页签平分 r，选中的黑底。/ Two tabs splitting r; the selected one is black.
void aj_st_tabs(uint8_t* fb, EpdRect r, const char* a, const char* b, int selected);
/// 小箭头按钮（左 dir<0 / 右 dir>0），disabled 时只画细框。/ Small arrow button (left dir<0 / right dir>0); thin frame when disabled.
void aj_st_arrow(uint8_t* fb, EpdRect r, int dir, bool disabled);

/// AJie 多用户：切换前把当前用户的统计全部落盘（NVS + TF）。/ AJie users: flush everything before a switch.
void ajie_stats_user_flush(void);
/// AJie 多用户：切换后丢掉内存里的数据，按新用户重新加载（含成就）。/ AJie users: drop RAM state and reload for the new user.
void ajie_stats_reload(void);
