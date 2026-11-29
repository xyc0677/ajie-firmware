/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 极简 ICS（RFC 5545）解析：只取 VEVENT 的 DTSTART/DTEND/DURATION/SUMMARY/LOCATION/UID/RRULE/
 * EXDATE/RECURRENCE-ID/STATUS，以及 VTIMEZONE 的标准/夏令时规则。重复规则支持 DAILY/WEEKLY/MONTHLY/YEARLY
 * 加 INTERVAL/COUNT/UNTIL/BYDAY/BYMONTHDAY/BYMONTH 常见组合。按物理行喂进来（自己处理折行），结束时把落在
 * 窗口里的实例展开成“设备本地秒”。纯 C，不碰硬件，主机可测。大块内存走 PSRAM。
 *
 * AJie minimal ICS (RFC 5545) parser: VEVENT DTSTART/DTEND/DURATION/SUMMARY/LOCATION/UID/RRULE/EXDATE/
 * RECURRENCE-ID/STATUS plus VTIMEZONE standard/daylight rules. Recurrence covers DAILY/WEEKLY/MONTHLY/
 * YEARLY with the common INTERVAL/COUNT/UNTIL/BYDAY/BYMONTHDAY/BYMONTH combinations. Feed physical
 * lines (unfolding is handled here); finishing expands the instances inside the window into
 * device-local seconds. Plain C with no hardware access, host-testable. Large buffers live in PSRAM.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define AJ_ICS_SUMMARY_MAX 80
#define AJ_ICS_LOCATION_MAX 48

typedef struct {
    int64_t start;   ///< 设备本地秒（UTC + 设备时区）；全天事件为当天 00:00 / Device-local seconds; all-day = 00:00
    int64_t end;     ///< 结束（不含）/ End (exclusive)
    uint8_t all_day;
    uint8_t cal;     ///< 第几个订阅 / Which subscription
    char summary[AJ_ICS_SUMMARY_MAX];
    char location[AJ_ICS_LOCATION_MAX];
} aj_ics_event_t;

typedef struct {
    aj_ics_event_t* ev;   ///< 调用方分配 / Caller-allocated
    int n, cap;
    bool overflow;        ///< 放不下时丢掉了一些 / Some instances were dropped for lack of room
    int64_t win_lo, win_hi;  ///< 设备本地秒窗口 [lo, hi) / Device-local window
    int dev_off_min;      ///< 设备时区（分钟）/ Device zone offset in minutes
    uint8_t cal;          ///< 写进事件的订阅号 / Subscription index written to events
} aj_ics_out_t;

typedef struct aj_ics_parser aj_ics_parser_t;

/// 新建解析器（PSRAM），失败返回 NULL。/ New parser (PSRAM); NULL on failure.
aj_ics_parser_t* aj_ics_new(aj_ics_out_t* out);
/// 喂一行物理行（不含换行，可带 \r）。/ Feed one physical line (without newline; a trailing \r is fine).
void aj_ics_line(aj_ics_parser_t* p, const char* line);
/// 喂一段原始字节（任意切分）。/ Feed raw bytes split anywhere.
void aj_ics_feed(aj_ics_parser_t* p, const char* data, int len);
/// 收尾：处理最后一行并展开重复事件。返回解析到的 VEVENT 数。/ Finish: flush and expand; returns VEVENTs seen.
int aj_ics_finish(aj_ics_parser_t* p);
void aj_ics_free(aj_ics_parser_t* p);

/// 按开始时间排序（全天事件排在同一天的前面）。/ Sort by start (all-day first within a day).
void aj_ics_sort(aj_ics_event_t* ev, int n);

/// 公历日期 <-> 1970 起天数。/ Civil date <-> days since 1970.
int64_t aj_ics_days(int y, int m, int d);
void aj_ics_civil(int64_t days, int* y, int* m, int* d);
/// 星期（0 = 周日）。/ Weekday (0 = Sunday).
int aj_ics_wday(int64_t days);
/// 向下取整除法（负数也对）。/ Floor division that handles negatives.
int64_t aj_ics_floordiv(int64_t a, int64_t b);
