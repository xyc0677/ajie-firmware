/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 系统扩展（核心，不画界面）：
 *   - 偏好（按用户，NVS 命名空间 "ajsysx"）：屏幕常亮、拿起唤醒灵敏度、双指长按截屏、夜间充电同步、面板磁贴、
 *     Calibre 地址与密码。
 *   - 通知中心：提醒、更新、低电量、充满、同步结果、截屏、USB/Calibre 传书等事件进下拉面板的通知列表（内存里，
 *     最多 24 条，重启清空）。
 *   - 全局截屏：面板磁贴、电源菜单或双指长按 1.2 秒，存到 /sdcard/screenshots（16 级灰度 BMP），网页可看可下载。
 *   - 夜间充电同步：充电 + 已存 Wi-Fi + 时段内 + 今天没跑过 → 联网跑订阅、KOReader 进度、WebDAV 备份、检查更新。
 * 主循环每轮调一次 ajie_sysx_tick；这里只在主循环里改状态，后台任务只碰自己的结果字段。
 *
 * AJie system extras (core, no drawing):
 *   - Preferences (per user, NVS namespace "ajsysx"): keep-awake, pickup sensitivity, two-finger screenshot,
 *     night charging sync, panel tiles, Calibre address and password.
 *   - Notification center: reminders, updates, low battery, fully charged, sync results, screenshots, USB/Calibre
 *     transfers go into the panel's list (in RAM, up to 24, cleared on reboot).
 *   - Global screenshot: panel tile, power menu or a 1.2 s two-finger hold, saved to /sdcard/screenshots
 *     (16-gray BMP), viewable and downloadable from the web page.
 *   - Night charging sync: charging + saved Wi-Fi + in window + not yet today -> go online for feeds, KOReader
 *     progress, WebDAV backup and an update check.
 * The main loop calls ajie_sysx_tick every tick; state changes only there, the worker only touches its result.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 偏好 / Preferences ---- */

typedef enum { AJ_AWAKE_OFF = 0, AJ_AWAKE_CHARGING, AJ_AWAKE_ALWAYS, AJ_AWAKE_COUNT } aj_awake_t;
typedef enum { AJ_NSYNC_OFF = 0, AJ_NSYNC_NIGHT, AJ_NSYNC_CHARGING, AJ_NSYNC_COUNT } aj_nsync_t;
typedef enum { AJ_PICKUP_HIGH = 0, AJ_PICKUP_MID, AJ_PICKUP_LOW, AJ_PICKUP_COUNT } aj_pickup_t;

/// 换用户后重读。/ Reload after a user switch.
void ajie_sysx_reload(void);
aj_awake_t ajie_sysx_awake_mode(void);
void ajie_sysx_set_awake_mode(aj_awake_t m);
const char* ajie_sysx_awake_name(aj_awake_t m);
/// 现在要不要阻止自动休眠（常亮设置 + 充电状态，或夜间同步进行中）。/ Block idle sleep now (setting + charging, or sync running).
bool ajie_sysx_keep_awake(void);
aj_pickup_t ajie_sysx_pickup_level(void);
void ajie_sysx_set_pickup_level(aj_pickup_t l);
const char* ajie_sysx_pickup_name(aj_pickup_t l);
/// 浅睡拿起唤醒的阈值（mg）和持续次数，sleep.c 用。/ Pickup-wake threshold (mg) and duration, for sleep.c.
void ajie_sysx_pickup_cfg(uint16_t* ths_mg, uint8_t* duration);
bool ajie_sysx_shot_gesture(void);
void ajie_sysx_set_shot_gesture(bool on);
aj_nsync_t ajie_sysx_nsync_mode(void);
void ajie_sysx_set_nsync_mode(aj_nsync_t m);
const char* ajie_sysx_nsync_name(aj_nsync_t m);

/* ---- 面板磁贴 / Panel tiles ---- */

typedef enum {
    AJ_TILE_FULL = 0, AJ_TILE_LOCK, AJ_TILE_SHELF, AJ_TILE_WEREAD, AJ_TILE_TRANSFER, AJ_TILE_SETTINGS,
    AJ_TILE_SHOT, AJ_TILE_AWAKE, AJ_TILE_USB, AJ_TILE_CALIBRE, AJ_TILE_NOTIFY, AJ_TILE_POWER, AJ_TILE_SYNC,
    AJ_TILE_NIGHT,  // 夜间模式（反色）/ night mode (invert)
    AJ_TILE_COUNT,
} aj_tile_t;
#define AJ_TILE_MAX 9
/// 当前用户选的磁贴（按顺序），返回个数；默认是原来的六个。/ The user's tiles in order; defaults to the original six.
int ajie_sysx_tiles(uint8_t out[AJ_TILE_MAX]);
void ajie_sysx_set_tiles(const uint8_t* ids, int n);
void ajie_sysx_tiles_reset(void);

/* ---- 通知 / Notifications ---- */

typedef enum { AJ_NOTE_INFO = 0, AJ_NOTE_REMIND, AJ_NOTE_UPDATE, AJ_NOTE_BATTERY, AJ_NOTE_SYNC, AJ_NOTE_SHOT, AJ_NOTE_TRANSFER } aj_note_kind_t;
#define AJ_NOTE_TEXT 128
typedef struct {
    uint8_t kind;
    uint8_t hour, min;  ///< 本地时间；未对时为 0xFF / Local time; 0xFF when unset
    char text[AJ_NOTE_TEXT];
} aj_note_t;
#define AJ_NOTE_MAX 24
void ajie_notify_post(aj_note_kind_t kind, const char* text);
int ajie_notify_count(void);
/// i = 0 是最新一条。/ i = 0 is the newest.
bool ajie_notify_get(int i, aj_note_t* out);
void ajie_notify_remove(int i);
void ajie_notify_clear(void);
int ajie_notify_unread(void);
void ajie_notify_mark_read(void);
const char* ajie_notify_kind_name(aj_note_kind_t k);

/* ---- 截屏 / Screenshot ---- */

/// 稍后（回到原页后）截一张。/ Take a screenshot shortly (after returning to the page).
void ajie_sysx_request_shot(void);
/// 截屏目录里的文件数（网页与设置页用）。/ Files in the screenshot folder.
int ajie_sysx_shot_count(void);

/* ---- 夜间同步 / Night sync ---- */

/// 立即开始一次同步（不看时段与充电）；已在跑返回 false。/ Start a sync now (ignores window and charging).
bool ajie_sysx_sync_now(void);
bool ajie_sysx_sync_running(void);
/// 上次结果一行字。/ One line about the last result.
void ajie_sysx_sync_status(char* out, size_t n);

/* ---- 主循环 / Main loop ---- */

/// 主循环每轮调用（切页请求处理之后）。/ Called each main-loop tick (after page requests are applied).
void ajie_sysx_tick(app_ctx_t* ctx, const app_desc_t* current, bool menu_open);

/* ---- 传书网页 / Web page ---- */

/// 设置项与修改（cJSON*，避免头文件依赖）。/ Settings items and changes (cJSON*, avoiding a header dependency).
void ajie_sysx_settings_items(void* items);
int ajie_sysx_settings_apply(const void* root);
/// /ajie?k=shots|shot_<id>|notify；不认识返回 NULL。/ Returns NULL for unknown names.
char* ajie_sysx_ext_get(const char* name);
/// /ajie?k=shot_del {name} 删截屏；/ajie?k=notify_clear。不认识返回 ESP_ERR_NOT_FOUND。
int ajie_sysx_ext_set(const char* name, const char* json);

/* ---- Calibre 偏好 / Calibre preferences ---- */

/// 手动指定的 Calibre 地址（"host" 或 "host:port"，空 = 自动发现）。/ Manual Calibre address (empty = discover).
void ajie_sysx_calibre_host(char* out, size_t n);
/// Calibre 无线设备密码（空 = 无密码）。/ Calibre wireless device password (empty = none).
void ajie_sysx_calibre_pass(char* out, size_t n);

/* ---- 页面 / Pages (app_ajie_sysx.c) ---- */

extern const app_desc_t app_ajie_sysx;     ///< 系统功能设置 / System features
extern const app_desc_t app_ajie_tiles;    ///< 面板磁贴编辑 / Panel tile editor
extern const app_desc_t app_ajie_notify;   ///< 通知中心 / Notifications
extern const app_desc_t app_ajie_power;    ///< 电源菜单 / Power menu
extern const app_desc_t app_ajie_usbmsc;   ///< USB 传书 / USB transfer
extern const app_desc_t app_ajie_calibre;  ///< Calibre 无线连接 / Calibre wireless

/// 下拉面板用：第 slot 个磁贴的图标、文字、是否隐藏，点了做什么（返回 true 表示面板要重画）。
/// For the panel: tile icon, label, hidden, action (true when the panel should redraw).
int ajie_panel_tile_count(void);
void ajie_panel_tile_info(int slot, int* icon, char* label, size_t n);
bool ajie_panel_tile_hidden(int slot);
bool ajie_panel_tile_activate(app_ctx_t* ctx, int slot);

#ifdef __cplusplus
}
#endif
