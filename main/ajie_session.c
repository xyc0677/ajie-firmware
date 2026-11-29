/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 联网会话。见 ajie_session.h。/ AJie network session. See ajie_session.h.
 */
#include "ajie_session.h"

#include "ajie_reliability.h"
#include "ajie_subs.h"
#include "ajie_update.h"
#include "book_progress.h"
#include "book_store.h"
#include "esp_log.h"

static aj_net_state_t s_state;
static esp_err_t s_err;
static book_store_root_t s_root;
static bool s_web;  ///< 本次会话开了网页服务 / This session runs the web server

static uint64_t free_bytes(void* arg) { return book_store_free_bytes(arg); }

// AJie：后台会话（天气、同步、订阅、信息屏…）只连 Wi-Fi，不开网页服务（A11：省电，也不给同一局域网的人开放
// 文件管理和刷机入口）；只有要在手机上打开网页的页面用 ajie_session_begin_web。已在跑的会话不带网页而这次要，
// 就重开一次。/ AJie: background sessions (weather, sync, feeds, info screens...) join Wi-Fi only, without the web
// server (A11: saves power and keeps file management and flashing closed to the rest of the LAN); only pages that
// need the phone web page use ajie_session_begin_web. A running session without the web is restarted when needed.
static aj_net_state_t begin(bool web) {
    if (s_state == AJ_NET_CONNECTING || s_state == AJ_NET_READY) {
        if (!web || s_web) return s_state;
        ajie_session_end();
    }
    char ssid[33] = "";
    bool configured = false;
    read_pico_transfer_get_saved_wifi(ssid, &configured);
    if (!configured) return s_state = AJ_NET_NO_WIFI;
    s_err = book_store_upload_root(&s_root);
    if (s_err == ESP_OK) {
        read_pico_transfer_cfg_t cfg = { .mode = READ_PICO_TRANSFER_MODE_STA, .root_dir = s_root.path,
            .is_flash = s_root.is_flash, .file_limit = book_store_file_limit(&s_root),
            .free_bytes_cb = free_bytes, .free_bytes_ctx = &s_root, .file_changed_cb = book_progress_forget,
            .hooks = ajie_web_hooks(), .no_http = !web };
        s_err = read_pico_transfer_start(&cfg);
    }
    if (s_err != ESP_OK) ESP_LOGW("ajie_net", "start %s", esp_err_to_name(s_err));
    s_web = s_err == ESP_OK && web;
    return s_state = s_err == ESP_OK ? AJ_NET_CONNECTING : AJ_NET_FAILED;
}

aj_net_state_t ajie_session_begin(void) { return begin(false); }
aj_net_state_t ajie_session_begin_web(void) { return begin(true); }
bool ajie_session_has_web(void) { return s_web && (s_state == AJ_NET_CONNECTING || s_state == AJ_NET_READY); }

aj_net_state_t ajie_session_poll(void) {
    if (s_state != AJ_NET_CONNECTING && s_state != AJ_NET_READY) return s_state;
    read_pico_transfer_service_poll();
    read_pico_transfer_status_t st = {0};
    read_pico_transfer_get_status(&st);
    if (st.network_ready) {
        // 刚连上：订阅当天没更新过就在后台更新。/ Just online: run the daily feed update in the background if due.
        // 安全模式和低电量省电时不做自动更新。/ No automatic updates in safe mode or low-battery saving.
        if (s_state != AJ_NET_READY) {
            s_state = AJ_NET_READY;
            if (ajie_rel_auto_net_allowed()) ajie_subs_on_session(true);
            ajie_update_on_session(true);
        }
    }
    else if (st.state == READ_PICO_TRANSFER_ERROR) { s_err = st.last_error; s_state = AJ_NET_FAILED; }
    return s_state;
}

void ajie_session_end(void) {
    // 先让订阅后台任务收尾，再断网。/ Let the feed worker finish before the network goes down.
    if (s_state == AJ_NET_READY) { ajie_subs_on_session(false); ajie_update_on_session(false); }
    s_web = false;
    if (s_state == AJ_NET_CONNECTING || s_state == AJ_NET_READY || s_state == AJ_NET_FAILED) read_pico_transfer_stop();
    s_state = AJ_NET_OFF;
}

esp_err_t ajie_session_error(void) { return s_err; }
