/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 信息屏联网：四个应用（日程、行情、状态卡片、TRMNL）共用的后台任务和页面联网会话。
 * 页面进页时 ajn_begin()，主循环每轮 ajn_tick()，连上就起后台任务拉数据，拉完断网。同一时间只有一个
 * 页面在前台，所以会话是单例。传书网页里的“立即更新”在已联网时直接起后台任务。
 *
 * AJie info-screen networking: the background job and page network session shared by the four apps
 * (agenda, market, status cards, TRMNL). A page calls ajn_begin() on entry and ajn_tick() every loop;
 * once online a worker task fetches, then Wi-Fi is dropped. Only one page is in front at a time, so
 * the session is a singleton. "Update now" on the transfer page starts the worker directly when online.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
    AJ_INFO_JOB_AGENDA = 0,
    AJ_INFO_JOB_MARKET,
    AJ_INFO_JOB_CARDS,
    AJ_INFO_JOB_TRMNL,
    AJ_INFO_JOB_COUNT,
} aj_info_job_t;

/// AJN_SETUP：已联网、等用户在传书网页里填设置。/ AJN_SETUP: online, waiting for settings on the transfer page.
typedef enum { AJN_IDLE = 0, AJN_CONNECT, AJN_FETCH, AJN_DONE, AJN_FAIL, AJN_NOWIFI, AJN_SETUP } ajn_state_t;

/// 已联网时起后台任务跑一项；在跑或没联网返回 false。/ Start a job in a worker when online; false when busy or offline.
bool ajie_info_job_async(int job);
bool ajie_info_job_busy(void);
/// 上一次任务的结果。/ Result of the last job.
esp_err_t ajie_info_job_result(void);

/// 页面会话：联网，连上后跑 job，跑完断网。/ Page session: connect, run the job, disconnect.
void ajn_begin(aj_info_job_t job);
/// 只联网不拉取，保持在线给传书网页填设置（AJN_SETUP）。/ Connect and stay online for the settings page (AJN_SETUP).
void ajn_begin_setup(aj_info_job_t job);
/// AJN_SETUP 时开始拉取。/ Start the fetch while in AJN_SETUP.
void ajn_run_now(void);
/// 联网后的传书网页地址（未联网为空串）。/ Transfer page URL once online (empty otherwise).
const char* ajn_url(void);
/// 每轮调用；状态变了返回 true（该重画）。/ Call every tick; true when the state changed.
bool ajn_tick(void);
ajn_state_t ajn_state(void);
/// 正在连接或拉取。/ Connecting or fetching.
bool ajn_busy(void);
/// 离页：等任务结束再断网。/ Leaving: wait for the job, then disconnect.
void ajn_end(void);
/// 当前状态的一句提示，空闲时为 NULL。/ One-line status text, NULL when idle.
const char* ajn_status(void);

/// 各项的阻塞拉取（工作任务里调用）。/ Blocking fetches (worker task only).
esp_err_t ajie_agenda_fetch(void);
esp_err_t ajie_market_fetch(void);
esp_err_t ajie_cards_fetch(void);
esp_err_t ajie_trmnl_fetch(void);
/// TRMNL 服务器或密钥改了：忘掉缓存的文件名。/ TRMNL server or key changed: forget the cached filename.
void ajie_info_trmnl_reset(void);
