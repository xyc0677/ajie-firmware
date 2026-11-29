/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 倒数日 / 纪念日：最多 12 项 {名称、日期、农历、每年重复}，整表存 NVS 命名空间 "ajcount"。
 * 设备页只读和删除；网页用 JSON 整表读写。列表有互斥锁，可在 HTTP 任务里调用（只碰内存和 NVS）。
 *
 * AJie countdowns / anniversaries: up to 12 entries {name, date, lunar, yearly}, stored as one blob
 * in NVS namespace "ajcount". The device page lists and deletes; the web page reads and replaces the
 * whole list as JSON. The list is mutex-protected and safe to call from the HTTP task (memory and NVS only).
 *
 * JSON：{"items":[{"name":"生日","date":"2027-03-05","lunar":false,"yearly":true}, ...]}
 * lunar=true 时月日按农历解释（可选 "leap":true 表示闰月），年份是起始年；yearly=true 每年重复。
 * JSON: lunar=true reads month/day as lunar (optional "leap":true for a leap month) and the year as
 * the start year; yearly=true repeats every year.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AJ_COUNT_MAX 12
#define AJ_COUNT_NAME_MAX 24  ///< 名称最多字节数（UTF-8，不含结尾 0）/ Max name bytes (UTF-8, without NUL)

typedef struct {
    char name[AJ_COUNT_NAME_MAX + 1];
    uint16_t year;   ///< 公历年或农历年（起始年）/ Gregorian or lunar (start) year
    uint8_t month;   ///< 1..12（农历时为农历月）/ Lunar month when lunar
    uint8_t day;     ///< 1..31（农历 1..30）
    bool lunar;
    bool leap;       ///< 农历闰月（只对不重复的项生效）/ Lunar leap month (non-yearly entries only)
    bool yearly;
} aj_count_entry_t;

typedef enum {
    AJ_COUNT_UNKNOWN = 0,  ///< 未对时或日期无效 / Time unset or invalid date
    AJ_COUNT_UNTIL,        ///< 还有 days 天（0 = 就是今天）/ days to go (0 = today)
    AJ_COUNT_SINCE,        ///< 已经 days 天 / days since
} aj_count_kind_t;

typedef struct {
    aj_count_kind_t kind;
    int days;
    int y, m, d;  ///< 目标公历日期（下一次或那一天）/ Target Gregorian date (next occurrence or the day)
    int years;    ///< 每年重复：第几个周年（目标年 − 起始年，<=0 表示无）/ Yearly: anniversary number, <=0 for none
} aj_count_eval_t;

/// 从 NVS 读入；首次访问也会自动调用。/ Load from NVS; also runs lazily on first access.
void ajie_countdown_init(void);
int ajie_countdown_count(void);
bool ajie_countdown_get(int index, aj_count_entry_t* out);
/// 校验后追加并保存；满了返回 ESP_ERR_NO_MEM。/ Validate, append and save; ESP_ERR_NO_MEM when full.
esp_err_t ajie_countdown_add(const aj_count_entry_t* e);
esp_err_t ajie_countdown_delete(int index);
/// 每次列表变化加一，页面据此重画。/ Bumped on every change so pages can redraw.
uint32_t ajie_countdown_revision(void);

/// 按“今天”计算；未对时返回 AJ_COUNT_UNKNOWN。/ Evaluate against today; AJ_COUNT_UNKNOWN when time is unset.
aj_count_eval_t ajie_countdown_eval(const aj_count_entry_t* e);
/// 按指定的今天计算（测试用）。/ Evaluate against a given today (for tests).
aj_count_eval_t ajie_countdown_eval_on(const aj_count_entry_t* e, int ty, int tm, int td);
/// 显示顺序：即将到来的按天数升序，其后是已过去的（按天数升序），未对时保持原序。返回个数。
/// Display order: upcoming by days ascending, then past ones by days ascending; stored order when time is unset.
int ajie_countdown_sorted(int* idx, int max);
/// 日期标签，例如 "2027-03-05" 或 "农历 八月十五"、"每年 03-05"。/ Date label for display.
void ajie_countdown_date_label(const aj_count_entry_t* e, char* out, int n);

/// 整表转 JSON，调用方 free()；失败返回 NULL。/ Whole list as JSON; caller frees; NULL on failure.
char* ajie_countdown_to_json(void);
/// 用 JSON 整表替换并保存；格式不对返回 ESP_ERR_INVALID_ARG 且不改动。
/// Replace the whole list from JSON and save; ESP_ERR_INVALID_ARG leaves it untouched.
esp_err_t ajie_countdown_from_json(const char* json);

/// 校验并规整一项（名称截到 24 字节的字符边界）。/ Validate and normalize one entry (name cut on a UTF-8 boundary).
bool ajie_countdown_normalize(aj_count_entry_t* e);

#ifdef __cplusplus
}
#endif
