/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 可靠性：OTA 健康判定（运行满 60 秒且有过输入才确认新固件）、连续异常重启计数与安全模式、
 * coredump 转存到 TF 卡、NVS 余量监控、低电量策略、首页横幅与屏上提示卡。全部只在主循环任务里调用，
 * 网页回调（HTTP 任务）只读 ajie_rel_crash_json。
 *
 * AJie reliability: OTA health check (a new firmware is confirmed only after 60 s of uptime plus user input),
 * consecutive abnormal-reset counting and safe mode, coredump export to the TF card, NVS headroom monitoring,
 * the low-battery policy, the home banner and the on-screen notice card. Main-loop task only, except
 * ajie_rel_crash_json which the web hooks (HTTP task) call read-only.
 */
#pragma once

#include "ajie_nvs_policy.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "esp_err.h"

/// 连续几次异常重启进安全模式。/ Consecutive abnormal resets before safe mode.
#define AJ_REL_SAFE_AFTER 3

/// 开机调用一次（NVS 初始化之后、字体初始化之前）：读重启原因、更新崩溃计数、判定安全模式、
/// 记下 OTA 是否待确认、检查 coredump。/ Call once at boot (after NVS init, before fonts): reset reason,
/// crash counter, safe-mode decision, OTA pending state, coredump check.
void ajie_rel_boot(void);

/// 安全模式：不自动联网、不自动开书、用内置字体。/ Safe mode: no automatic network, no automatic book, built-in fonts.
bool ajie_rel_safe_mode(void);
/// 后台/自动联网是否允许（安全模式或低电量省电时不允许）。/ Whether background/automatic networking is allowed.
bool ajie_rel_auto_net_allowed(void);
/// 低电量省电生效中（≤10%、未充电、开关打开）。/ Low-battery saving is active (≤10%, not charging, switch on).
bool ajie_rel_low_power(void);
/// 低电量“精简”档（≤20%、未充电、开关打开）：整屏刷新间隔拉长、不做借机整屏整理与静置整理、降低 PMU 轮询频率。
/// / Lean tier (<=20%, not charging, switch on): longer full-refresh interval, no opportunistic whole-screen settle or idle settle, slower PMU polling.
bool ajie_rel_lean(void);
/// 主循环每轮告诉这里现在是不是在读书，剩余时间估算按读书/待机分开算。/ The loop tells whether a book is being read; the time-left estimate is kept separately for reading and standby.
void ajie_rel_set_reading(bool reading);
/// 按最近的放电斜率估算剩余使用分钟数；数据不足返回 -1。/ Minutes of use left from the recent discharge slope; -1 when there is not enough data.
int ajie_rel_est_minutes(bool reading);
/// 自动休眠分钟数：省电时最多 2 分钟。/ Auto-sleep minutes: at most 2 while saving power.
int ajie_rel_auto_sleep_min(void);

/// 设置“低电量省电”开关（默认开）。/ The "low-battery saver" switch (default on).
bool ajie_rel_lowbat_saver(void);
void ajie_rel_set_lowbat_saver(bool on);

/* ---- 主循环钩子 / Main-loop hooks ---- */

/// 首帧上屏之后调一次。/ Call once after the first frame is on screen.
void ajie_rel_ui_ready(void);
/// 有一次用户输入（按下）。/ One user input (press).
void ajie_rel_note_input(void);
/// 首页整页上屏一次，ok 为刷新成功。/ The home page was presented in full once; ok when the refresh succeeded.
void ajie_rel_note_home(bool ok);
/// 主机将要下电（锁屏软睡/关机/重启）：已正常运行一段时间就先确认 OTA，免得被回滚。
/// The host is about to lose power (soft-sleep lock/off/restart): confirm the OTA first if the boot has been healthy.
void ajie_rel_before_power_down(void);

typedef enum {
    AJ_REL_NONE = 0,
    AJ_REL_NOTICE,    ///< 新提示卡要显示 / A new notice card should be shown
    AJ_REL_SHUTDOWN,  ///< 电量过低，保存后关机 / Battery critical: save and power off
} aj_rel_action_t;
/// 每轮调用；pmu_free 为当前页没有独占 PMU。/ Call every tick; pmu_free when no page owns the PMU.
aj_rel_action_t ajie_rel_tick(int64_t now_ms, bool pmu_free);

/* ---- 提示卡 / Notice card ---- */

bool ajie_rel_notice_showing(void);
void ajie_rel_notice_dismiss(void);
/// 把提示卡画进 fb 并返回它的区域（没有提示返回空矩形）。/ Paint the card into fb and return its area (empty when none).
EpdRect ajie_rel_notice_draw(uint8_t* fb);

/// 低电量关机画面（整屏）。/ The low-battery power-off screen (full frame).
void ajie_rel_draw_shutdown(uint8_t* fb);

/* ---- 首页横幅 / Home banner ---- */

/// 安全模式或有新固件时在状态栏位置画横幅，画了返回 true。/ Paint the banner over the status bar in safe mode or
/// when an update is available; true when painted.
bool ajie_rel_home_banner(uint8_t* fb);
/// 点到横幅返回要进的页，否则 NULL。/ The page to open when the banner is hit, else NULL.
const app_desc_t* ajie_rel_home_banner_hit(int x, int y);

/* ---- 诊断 / Diagnostics ---- */

/// 最近一次崩溃时间（本地时间文本），没有记录返回 false。/ Local time of the latest crash; false when none.
bool ajie_rel_last_crash(char* out, size_t n);
/// 连续异常重启次数。/ Consecutive abnormal resets.
int ajie_rel_crash_count(void);
/// 主 NVS 剩余条目百分比（-1 未知）。/ Free entries left in the main NVS, percent (-1 unknown).
int ajie_rel_nvs_free_pct(void);
/// nvs_ext 分区余量百分比，没有该分区返回 -1；低于 15% 时日志告警。/ nvs_ext headroom percent, -1 when absent; warns below 15%.
int ajie_rel_nvs_ext_free_pct(void);
/// 写 NVS 前调用：余量紧张就先淘汰低价值数据（旧书进度）。限频 5 秒；非主任务只记一笔，由主循环处理，所以任何线程都能调。
/// Call before an NVS write: when headroom is tight, evict low-value data (old reading progress) first. Rate-limited to 5 s;
/// from another task it only leaves a request the main loop serves, so any task may call it.
void ajie_rel_nvs_guard(void);
/// 立刻清理低价值数据（旧书进度，有卡时先归档到 TF），返回清掉的记录数。设置写入遇到“存储满”时、以及设置里的“清理存储空间”用它。
/// Clean low-value data now (old reading progress, archived to the card first when present); returns the records removed.
/// Used when a setting write hits "storage full" and by the "Clean storage" button.
int ajie_rel_nvs_cleanup(void);
/// 当前固件还在等确认（未满足健康条件）。/ The running firmware still awaits confirmation.
bool ajie_rel_ota_pending(void);
/// 网页用：最近崩溃报告 JSON（malloc，调用方 free）。HTTP 任务可调。
/// For the web: the latest crash report as JSON (malloc'd, caller frees). Safe from the HTTP task.
char* ajie_rel_crash_json(void);
/// 把诊断信息（版本、重启原因、崩溃摘要、NVS、内存）写到 /sdcard/.ajie/crash/diag-*.txt，结果文字写进 msg。
/// Write diagnostics to /sdcard/.ajie/crash/diag-*.txt; the outcome text goes to msg.
esp_err_t ajie_rel_export_logs(char* msg, size_t n);
/// 退出安全模式：计数清零后重启。/ Leave safe mode: clear the counter and restart.
void ajie_rel_exit_safe_mode(void);
/// 安全模式里的“恢复默认设置”：AJie 偏好与字体回到默认。/ Safe mode "restore defaults": AJie prefs and fonts.
void ajie_rel_restore_defaults(void);

/// 诊断/安全模式页与固件更新页。/ The diagnostics/safe-mode page and the firmware update page.
extern const app_desc_t app_ajie_safe;
extern const app_desc_t app_ajie_update;
