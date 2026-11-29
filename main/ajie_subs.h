/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 内容订阅：RSS/Atom 源每天排成一本 EPUB（/sdcard/books/订阅/“源名 日期.epub”，保留最近 N 期）、
 * 稍后读（手机推网址或文字，存成 /sdcard/books/稍后读/ 下的 EPUB）、每日一篇（从当天新文章里按日期挑一篇，
 * 存成 /sdcard/.ajie/subs/daily.txt）、微信读书笔记同步（见 ajie_wrnotes.h）。
 * 网络活在一个后台任务里；界面只读状态。配置存 TF 卡 /sdcard/.ajie/subs/subs.json，由传书网页“订阅”页编辑。
 * 自动更新：开了“每天自动更新”时，设备经 ajie_session 联网（任何联网页面）且当天还没更新过就在后台更新一次。
 * 参考 KOReader newsdownloader（AGPL，只看思路）与 Calibre 新闻抓取（GPL，只看思路），代码为自写。
 *
 * AJie content subscriptions: each RSS/Atom feed becomes one EPUB per day (/sdcard/books/订阅/"name date.epub",
 * keeping the last N issues), read-later (the phone pushes a URL or text, stored as an EPUB under
 * /sdcard/books/稍后读/), a daily article (picked by date from the day's new articles, stored as
 * /sdcard/.ajie/subs/daily.txt) and WeRead notes sync (see ajie_wrnotes.h). Networking lives in one background
 * task; pages only read the status. The config lives on the card (/sdcard/.ajie/subs/subs.json) and is edited
 * on the transfer page's "订阅" tab. Auto update: with "daily auto update" on, the first ajie_session (any
 * network page) of a day that has not been updated yet runs an update in the background.
 * Ideas from KOReader newsdownloader (AGPL) and Calibre's news fetching (GPL), ideas only; the code is new.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define AJ_SUBS_FEEDS 16
#define AJ_SUBS_NAME_MAX 48
#define AJ_SUBS_URL_MAX 384
#define AJ_SUBS_BOOKS_DIR "/sdcard/books/订阅"
#define AJ_LATER_DIR "/sdcard/books/稍后读"

typedef struct {
    char name[AJ_SUBS_NAME_MAX];
    char url[AJ_SUBS_URL_MAX];
    uint8_t max;    ///< 每期最多篇数 / Articles per issue
    bool full;      ///< 抓原文全文 / Fetch the full article
    bool img;       ///< 下载插图 / Download images
} aj_sub_feed_t;

typedef struct {
    uint8_t keep;          ///< 每个源保留几期 / Issues kept per feed
    bool auto_update;      ///< 每天自动更新 / Daily auto update
    bool later_img;        ///< 稍后读带插图 / Images for read-later
    uint8_t count;
    aj_sub_feed_t feeds[AJ_SUBS_FEEDS];
} aj_subs_cfg_t;

enum { AJ_JOB_FEEDS = 1, AJ_JOB_LATER = 2, AJ_JOB_NOTES = 4 };

typedef struct {
    bool running;
    int job;           ///< 正在做的 AJ_JOB_* / Job bits being run
    int done, total;   ///< 进度（篇或本）/ Progress (articles or books)
    int articles;      ///< 本次新文章数 / New articles this run
    int books;         ///< 本次生成的书（或笔记）数 / Books (or note files) written this run
    int failed;        ///< 失败的源 / 网址数 / Failed feeds or URLs
    esp_err_t err;     ///< 最后结果 / Last result
    char msg[96];      ///< 当前步骤 / Current step
    uint32_t last_day; ///< 上次成功更新的日期 YYYYMMDD / Last successful update, YYYYMMDD
} aj_subs_status_t;

/// 开机调用一次：读配置，记下上次更新日期。/ Call once at boot: read the config and the last update day.
void ajie_subs_init(void);
/// 读配置（没有则给默认值，返回 false）。cfg 很大，放 PSRAM。/ Load the config (defaults and false when none). Large: PSRAM.
bool ajie_subs_load(aj_subs_cfg_t* cfg);
esp_err_t ajie_subs_save(const aj_subs_cfg_t* cfg);
/// 配置摘要（不读卡）。/ Cached config summary (no card access).
int ajie_subs_feed_count(void);
bool ajie_subs_auto(void);
void ajie_subs_set_auto(bool on);

/// 在后台任务里跑一组工作（需已联网）。已在跑返回 ESP_ERR_INVALID_STATE。
/// Run jobs in the background task (network must be up). ESP_ERR_INVALID_STATE while one runs.
esp_err_t ajie_subs_start(int jobs);
void ajie_subs_cancel(void);
/// 取消并最多等 ms 毫秒让任务退出。/ Cancel and wait up to ms for the task to exit.
void ajie_subs_cancel_wait(int ms);
bool ajie_subs_busy(void);
void ajie_subs_status(aj_subs_status_t* out);
/// 今天还没更新且开了自动更新、有订阅源、时间已校准。/ Auto update is on, feeds exist, the clock is set and today is not done.
bool ajie_subs_due(void);
/// 联网会话通知（ajie_session 调用）：up=true 时检查自动更新。/ Session hook (from ajie_session): checks auto update when up.
void ajie_subs_on_session(bool up);
/// 稍后读队列里待抓取的网址数。/ URLs waiting in the read-later queue.
int ajie_later_pending(void);
/// 生成的书变了（书架要重扫），取后清零。/ Generated books changed (shelf must rescan); cleared on read.
bool ajie_subs_take_changed(void);

/* ---- 每日一篇 / Daily article ---- */

#define AJ_DAILY_PATH "/sdcard/.ajie/subs/daily.txt"

typedef struct {
    bool valid;
    uint32_t day;        ///< YYYYMMDD
    char title[120];
    char source[64];
    char excerpt[480];
} aj_daily_t;

/// 读每日一篇摘要（有缓存，按文件变化重读）。/ Daily article summary (cached; reread when the file changes).
const aj_daily_t* ajie_daily_get(void);

/* ---- 传书网页扩展（/ajie?k=）/ Transfer-page extension (/ajie?k=) ---- */

/// 认识的名字：subs、subs_run、later、wrnotes、wrnote_<n>。不认识返回 NULL / ESP_ERR_NOT_FOUND。
/// Known names: subs, subs_run, later, wrnotes, wrnote_<n>. Unknown ones return NULL / ESP_ERR_NOT_FOUND.
char* ajie_subs_ext_get(const char* name);
esp_err_t ajie_subs_ext_set(const char* name, const char* json, size_t len);

/// 今天（本地时区）YYYYMMDD，时间未校准返回 0。/ Today (local) as YYYYMMDD, 0 when the clock is not set.
uint32_t ajie_subs_today(void);
