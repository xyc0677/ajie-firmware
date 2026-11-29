/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 的 KOReader 进度同步（kosync 协议：/users/auth、/users/create、PUT /syncs/progress、
 * GET /syncs/progress/:document）。书籍标识算法（局部 MD5）与对比思路参考 CrossMux lib/KOReaderSync（MIT）。
 * 进度只按全书百分比交换；EPUB 附带一个章节级 xpointer，KOReader 那边能跳到对应章节开头。
 *
 * 两部分：
 * 1. 阻塞的协议函数（ajie_kosync_auth/pull/push…），只能在工作任务里调，网络由调用方先连好；
 * 2. 阅读器用的后台引擎：阅读器在开书/合书/每轮/离页时调四个钩子，引擎在主循环里自己连 Wi-Fi（不开传书网页服务）、
 *    在工作任务里拉取和上传，拉到比本机新的远端进度就交给阅读器提示跳转。合书时没网的上传先记在 NVS，下次有网补传。
 *
 * AJie KOReader progress sync (kosync: /users/auth, /users/create, PUT /syncs/progress,
 * GET /syncs/progress/:document). The document id (partial MD5) and comparison follow CrossMux
 * lib/KOReaderSync (MIT). Progress is exchanged as a whole-book percentage; EPUB also carries a
 * chapter-level xpointer so KOReader lands at the chapter start.
 *
 * Two parts:
 * 1. Blocking protocol calls (ajie_kosync_auth/pull/push…) for worker tasks, with the network already up;
 * 2. A background engine for the reader: the reader calls four hooks (open/close/tick/exit); the engine
 *    brings Wi-Fi up from the main loop (without the transfer web server), pulls and pushes in a worker,
 *    and hands a newer remote position to the reader to offer a jump. Pushes that miss the network are
 *    kept in NVS and retried next time.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "book_progress.h"
#include "esp_err.h"

typedef struct {
    int pct;            ///< 0..100
    float percentage;   ///< 0..1 原值 / raw value
    char device[32];
    char device_id[48];
    int64_t timestamp;
    bool ours;          ///< 是本机上传的 / Uploaded by this device
} aj_kosync_remote_t;

/* ---- 协议（工作任务）/ Protocol (worker tasks) ---- */

/// 书籍标识（按设置选局部 MD5 或文件名 MD5）。/ Document id per the setting (partial or filename MD5).
bool ajie_kosync_doc_id(const char* path, char out[33]);
/// 校验账号。ESP_ERR_INVALID_STATE = 账号或密码错；ESP_ERR_NOT_SUPPORTED = 没填账号。
/// Check the account. INVALID_STATE = wrong credentials; NOT_SUPPORTED = no account configured.
esp_err_t ajie_kosync_auth(void);
/// 注册账号；ESP_ERR_INVALID_STATE = 用户名已存在。/ Register; INVALID_STATE = user exists.
esp_err_t ajie_kosync_register(void);
/// 拉远端进度；没有记录返回 ESP_ERR_NOT_FOUND。/ Pull the remote position; NOT_FOUND when none.
esp_err_t ajie_kosync_pull(const char* path, aj_kosync_remote_t* out);
/// 上传本机进度（chapter 用来生成 EPUB 的 xpointer）。/ Push local progress (chapter builds the EPUB xpointer).
esp_err_t ajie_kosync_push(const char* path, int pct, int chapter);
/// 补传 NVS 里攒下的进度，返回成功条数。/ Push the progress queued in NVS; returns how many succeeded.
int ajie_kosync_flush_pending(void);
/// 攒着没传的条数。/ Number of queued pushes.
int ajie_kosync_pending_count(void);

/// 遍历书根里有进度的书。/ Visit every book in the roots that has saved progress.
typedef void (*aj_book_visit_t)(const char* path, const book_progress_t* p, void* user);
int ajie_books_with_progress(aj_book_visit_t visit, void* user, volatile bool* cancel);

/* ---- 阅读器钩子（主循环）/ Reader hooks (main loop) ---- */

/// 开书成功后调（local_pct 为本机进度）：排一次拉取。/ After a book opens: queue a pull.
void ajie_kosync_book_opened(const char* path, int local_pct);
/// 合书（回书架或离开阅读器）时调：排一次上传，进度没变就不传。/ On close: queue a push unless unchanged.
void ajie_kosync_book_closed(const char* path, int pct, int chapter);
/// 阅读器 on_tick 每轮调：驱动联网和后台任务；返回 true 表示有远端进度等着提示（可用 take_remote 取）。
/// Call from the reader's on_tick: drives Wi-Fi and the worker; true when a remote position awaits.
bool ajie_kosync_reader_tick(void);
/// 阅读器 on_exit 调：取消后台任务、关掉自己开的 Wi-Fi（最多等 3 秒）。/ From the reader's on_exit: cancel and stop own Wi-Fi.
void ajie_kosync_reader_exit(void);
/// 取走等着提示的远端进度（取后清空）；path 必须是当前这本。/ Take the pending remote position for this path.
bool ajie_kosync_take_remote(const char* path, aj_kosync_remote_t* out);
/// 引擎是否在联网 / 传输（阅读器可画个小标记）。/ Whether the engine is online or busy.
bool ajie_kosync_busy(void);

/// 百分比换算成章节与章内千分比（按当前打开书的章节字节偏移）；阅读器加载该章后按 permille × 章内文本长度定位。
/// Map a percentage to a chapter and a per-mille within it, using the open book's chapter byte offsets.
bool ajie_kosync_locate(int pct, size_t* chapter, uint16_t* permille);
