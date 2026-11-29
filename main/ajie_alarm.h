/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 日程提醒、夜间勿扰与定时开关机。
 * - 提醒：最多 16 条（标题、本地日期时间、不重复/每天/每周），整表一个 NVS blob，网页整表替换。
 * - 主循环每轮调 ajie_alarm_poll()：到点（宽限 30 分钟）就挂起一张提醒卡，由提醒卡页面响铃显示。
 * - 浅睡：sleep.c 用 ajie_alarm_light_sleep_us() 设定时唤醒；软睡/关机：ajie_alarm_arm_host_sleep()
 *   把最近的提醒（关机时还有定时开机）写进 PMU RTC 闹钟，到点 PMU 拉起主机（wake_reason=6）。
 * - 勿扰时段内提醒不响铃、也不为它唤醒；首页时钟不每分钟局刷。
 * 时间一律用 PMU RTC + 本地时区（与状态栏一致）；时间未校准时什么都不做。
 * PMU 的 I2C 只在主循环（睡前）访问；提醒表读写持锁，可在 HTTP 任务里调用。
 *
 * AJie reminders, night do-not-disturb and scheduled power off/on.
 * - Reminders: up to 16 (title, local date/time, once/daily/weekly), one NVS blob, replaced whole by the web page.
 * - The main loop calls ajie_alarm_poll() every tick; when one is due (30-minute grace) an alert is
 *   queued and the alert page rings and shows it.
 * - Light sleep: sleep.c arms a timer wake from ajie_alarm_light_sleep_us(); soft sleep / off:
 *   ajie_alarm_arm_host_sleep() writes the nearest reminder (and the scheduled power-on when powering
 *   off) into the PMU RTC alarm, which powers the host up (wake_reason=6).
 * - Inside the DND window reminders stay silent and do not wake the device; the home clock does not tick.
 * Time is the PMU RTC plus the local zone (as the status bar); nothing happens while the clock is unset.
 * PMU I2C is touched only from the main loop (before sleep); the reminder list is locked and safe from the HTTP task.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AJ_REMIND_MAX 16
#define AJ_REMIND_TITLE 49  ///< 48 字节 + NUL（约 16 个汉字）/ 48 bytes + NUL (about 16 CJK chars)

typedef enum { AJ_REPEAT_NONE = 0, AJ_REPEAT_DAILY, AJ_REPEAT_WEEKLY, AJ_REPEAT_COUNT } aj_repeat_t;

typedef struct {
    char title[AJ_REMIND_TITLE];
    uint8_t repeat;  ///< aj_repeat_t
    uint8_t on;
    int32_t at;      ///< 首次时刻：本地时间自 1970 起的分钟 / First time: local minutes since 1970
} aj_remind_t;

/* ---- 时间 / Time ---- */

/// 当前本地时间（自 1970 起的秒，已加时区）；时钟未校准返回 false。/ Local seconds since 1970; false when unset.
bool ajie_fx_now(int64_t* local_sec);

/* ---- 提醒表 / Reminder list ---- */

int ajie_remind_count(void);
bool ajie_remind_get(int i, aj_remind_t* out);
bool ajie_remind_set_on(int i, bool on);
bool ajie_remind_remove(int i);
/// 晚于 after_min 的下一次时刻（本地分钟），没有返回 -1。/ Next time after after_min (local minutes), -1 if none.
int32_t ajie_remind_next(const aj_remind_t* r, int32_t after_min);
/// {"items":[{"title","date":"YYYY-MM-DD","time":"HH:MM","repeat":0|1|2,"on":bool}]}；malloc 分配。
char* ajie_remind_to_json(void);
/// 整表替换（同上格式）；格式错返回 ESP_ERR_INVALID_ARG。/ Replace the whole list; bad shape gives ESP_ERR_INVALID_ARG.
esp_err_t ajie_remind_from_json(const char* json);

/* ---- 勿扰与定时开关机 / DND and scheduled power ---- */

/// 时刻都用“一天中的分钟”，-1 表示关闭。/ All times are minutes of the day; -1 means off.
int ajie_dnd_start(void);
int ajie_dnd_end(void);
/// 现在是否在勿扰时段。/ Whether now is inside the DND window.
bool ajie_dnd_active(void);
int ajie_sched_off_min(void);
int ajie_sched_on_min(void);

/// 设置项（设备设置页与网页共用的选项表）。/ Setting options shared by the settings page and the web page.
typedef enum { AJ_FX_FOCUS = 0, AJ_FX_BREAK, AJ_FX_DND, AJ_FX_OFF, AJ_FX_ON, AJ_FX_COUNT } aj_fx_opt_t;
int ajie_fx_opt_count(aj_fx_opt_t k);
void ajie_fx_opt_label(aj_fx_opt_t k, int i, char* out, int n);
/// 当前选项下标，-1 为非预设值。/ Current option index; -1 for a non-preset value.
int ajie_fx_opt_current(aj_fx_opt_t k);
void ajie_fx_opt_set(aj_fx_opt_t k, int i);

/* ---- 运行时 / Runtime ---- */

typedef enum { AJ_ALERT_NONE = 0, AJ_ALERT_REMIND, AJ_ALERT_POWEROFF } aj_alert_kind_t;

/// 主循环每轮调用（内部每秒最多算一次）；返回挂起中的提醒卡种类。/ Call every loop tick (computes at most once a second); returns the pending alert kind.
aj_alert_kind_t ajie_alarm_poll(void);
/// 取挂起的提醒卡：标题与时刻（本地分钟）。revision 每次新提醒加一。/ Peek the pending alert; revision bumps per alert.
aj_alert_kind_t ajie_alarm_pending(char* title, int n, int32_t* at_min, uint32_t* revision);
/// 关掉提醒卡。/ Dismiss the alert.
void ajie_alarm_dismiss(void);
/// minutes 分钟后再响一次。/ Ring again in `minutes`.
void ajie_alarm_snooze(int minutes);
/// 取消这次定时关机（只取消今天这一次）。/ Cancel tonight's scheduled power-off.
void ajie_alarm_cancel_poweroff(void);
/// 这张卡是不是把设备叫醒的（开机来自 PMU 闹钟，或浅睡定时唤醒）。/ Whether this alert woke the device.
bool ajie_alarm_woke(void);
/// sleep.c：浅睡被定时器叫醒时调用。/ sleep.c: call when light sleep woke on the timer.
void ajie_alarm_note_wake(void);
/// 浅睡前：到下一个事件的微秒数，0 表示无需定时唤醒。/ Before light sleep: microseconds to the next event, 0 for none.
uint64_t ajie_alarm_light_sleep_us(void);
/// 软睡/关机前：把下一个事件写进 PMU 闹钟（没有则关闭闹钟）。/ Before soft sleep / off: arm the PMU alarm (or clear it).
void ajie_alarm_arm_host_sleep(bool power_off);
/// 现在是否在“定时关机 ~ 定时开机”时段内。/ Whether now is between scheduled off and on.
bool ajie_sched_off_window(void);

/* ---- 网页设置 / Web settings ---- */

/// 往设置 items 数组（cJSON*）追加“效率”组。/ Append the "效率" group to the settings items array (cJSON*).
void ajie_alarm_settings_items(void* items);
/// 应用网页改动（cJSON* root）；未知键忽略。/ Apply web changes (cJSON* root); unknown keys are ignored.
esp_err_t ajie_alarm_settings_apply(const void* root);

#ifdef __cplusplus
}
#endif
