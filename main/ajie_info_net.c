/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 信息屏联网。见 ajie_info_net.h。/ AJie info-screen networking. See ajie_info_net.h.
 */
#include "ajie_info_net.h"

#include "ajie_net.h"
#include "ajie_reliability.h"
#include "ajie_session.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_transfer.h"

#include <stdio.h>

static const char* TAG = "ajie_info";

static volatile bool s_busy;
static volatile esp_err_t s_result = ESP_OK;
static ajn_state_t s_st;
static aj_info_job_t s_job;
static bool s_setup;
static char s_url[64];

static esp_err_t run(int job) {
    switch (job) {
        case AJ_INFO_JOB_AGENDA: return ajie_agenda_fetch();
        case AJ_INFO_JOB_MARKET: return ajie_market_fetch();
        case AJ_INFO_JOB_CARDS: return ajie_cards_fetch();
        case AJ_INFO_JOB_TRMNL: return ajie_trmnl_fetch();
        default: return ESP_ERR_INVALID_ARG;
    }
}

static void task(void* arg) {
    const int job = (int)(intptr_t)arg;
    s_result = run(job);
    if (s_result != ESP_OK) ESP_LOGW(TAG, "job %d: %s", job, esp_err_to_name(s_result));
    s_busy = false;
    vTaskDelete(NULL);
}

bool ajie_info_job_async(int job) {
    if (s_busy || job < 0 || job >= AJ_INFO_JOB_COUNT || !ajie_net_online()) return false;
    s_busy = true;
    // 和天气一样 8 KB 栈（TLS 握手要用）。/ 8 KB stack like the weather task (TLS handshakes need it).
    if (xTaskCreate(task, "ajie_info", 8192, (void*)(intptr_t)job, 3, NULL) != pdPASS) { s_busy = false; return false; }
    return true;
}

bool ajie_info_job_busy(void) { return s_busy; }
esp_err_t ajie_info_job_result(void) { return s_result; }

// AJie：设置模式要手机打开网页，开网页服务；定时刷新只连 Wi-Fi，安全模式或低电量省电时不自动联网。
// AJie: setup needs the phone web page, so it serves the web; timed refreshes join Wi-Fi only and are skipped in
// safe mode or low-battery saving.
static void begin(aj_info_job_t job, bool setup) {
    s_job = job;
    s_setup = setup;
    if (!setup && !ajie_rel_auto_net_allowed()) { s_st = AJN_FAIL; return; }
    const aj_net_state_t n = setup ? ajie_session_begin_web() : ajie_session_begin();
    s_st = n == AJ_NET_NO_WIFI ? AJN_NOWIFI : n == AJ_NET_FAILED ? AJN_FAIL : AJN_CONNECT;
    if (s_st != AJN_CONNECT) ajie_session_end();
}

void ajn_begin_setup(aj_info_job_t job) { begin(job, true); }

void ajn_run_now(void) {
    if (s_st != AJN_SETUP) return;
    if (ajie_info_job_async(s_job)) s_st = AJN_FETCH;
}

const char* ajn_url(void) { return s_url; }

void ajn_begin(aj_info_job_t job) { begin(job, false); }

bool ajn_tick(void) {
    if (s_st == AJN_CONNECT) {
        const aj_net_state_t n = ajie_session_poll();
        if (n == AJ_NET_FAILED) { s_st = AJN_FAIL; ajie_session_end(); return true; }
        if (n != AJ_NET_READY) return false;
        read_pico_transfer_status_t st = { 0 };
        read_pico_transfer_get_status(&st);
        snprintf(s_url, sizeof(s_url), "%s", st.url);
        if (s_setup) { s_st = AJN_SETUP; return true; }
        if (!ajie_info_job_async(s_job)) {
            // 网页那边刚好在跑别的任务：等它跑完再来。/ The web page started another job; wait for it.
            if (s_busy) return false;
            s_st = AJN_FAIL;
            ajie_session_end();
            return true;
        }
        s_st = AJN_FETCH;
        return true;
    }
    if (s_st == AJN_FETCH && !s_busy) {
        s_st = s_result == ESP_OK ? AJN_DONE : AJN_FAIL;
        ajie_session_end();
        s_url[0] = 0;
        return true;
    }
    return false;
}

ajn_state_t ajn_state(void) { return s_st; }
bool ajn_busy(void) { return s_st == AJN_CONNECT || s_st == AJN_FETCH; }


void ajn_end(void) {
    // 正在拉取就等它结束（最多约 30 秒）再断网。/ Wait for a running fetch (about 30 s max) before disconnecting.
    for (int i = 0; i < 300 && s_busy; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_st == AJN_CONNECT || s_st == AJN_FETCH || s_st == AJN_SETUP) ajie_session_end();
    s_st = AJN_IDLE;
    s_url[0] = 0;
}

const char* ajn_status(void) {
    switch (s_st) {
        case AJN_CONNECT: return "正在连接 Wi-Fi…";
        case AJN_FETCH: return "正在更新…";
        case AJN_FAIL: return "更新失败，稍后再试";
        case AJN_NOWIFI: return "还没有连过 Wi-Fi，先在「传书」里连接";
        case AJN_SETUP: return "用手机打开下面的地址填写设置";
        default: return NULL;
    }
}
