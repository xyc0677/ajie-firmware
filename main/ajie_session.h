/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 联网会话：用已保存的 Wi-Fi 临时联网（复用传书组件），用完关掉。主循环调用。默认只连 Wi-Fi、不开网页服务；
 * 要让手机打开网页设置的页面用 ajie_session_begin_web。
 * AJie network session: join the saved Wi-Fi temporarily (reusing the transfer component) and shut it down
 * afterwards. Main loop only. By default Wi-Fi only, no web server; pages that need the phone web page use
 * ajie_session_begin_web.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "read_pico_transfer.h"

typedef enum { AJ_NET_OFF = 0, AJ_NET_NO_WIFI, AJ_NET_CONNECTING, AJ_NET_READY, AJ_NET_FAILED } aj_net_state_t;

/// 开始联网；没有保存的 Wi-Fi 返回 AJ_NET_NO_WIFI。/ Start; returns AJ_NET_NO_WIFI without saved Wi-Fi.
aj_net_state_t ajie_session_begin(void);
/// 同上，并开网页服务（手机扫码设置用）。/ Same, plus the web server (for phone setup by QR code).
aj_net_state_t ajie_session_begin_web(void);
/// 当前会话开着网页服务。/ The running session serves the web page.
bool ajie_session_has_web(void);
/// 每轮调用，返回当前状态。/ Call every tick; returns the state.
aj_net_state_t ajie_session_poll(void);
void ajie_session_end(void);
esp_err_t ajie_session_error(void);
/// 传书页和联网会话都要传给传书组件的设备回调。/ Device hooks passed to the transfer component.
const read_pico_transfer_hooks_t* ajie_web_hooks(void);
