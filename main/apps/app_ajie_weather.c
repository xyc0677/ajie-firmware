/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 天气页：大卡片显示当前天气和三天预报。进页时数据超过一小时就自动联网刷新，刷新完断网。
 * 还没设城市时也联网，并显示传书网页地址，让用户去网页填城市。
 *
 * AJie weather page: a large card with current weather and a three-day forecast. Entering the page
 * refreshes over Wi-Fi when the data is older than an hour, then disconnects. Without a city it still
 * connects and shows the transfer page address so the city can be set there.
 */
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "ajie_common.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "ajie_weather.h"
#include "ajie_widgets.h"
#include "app.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_transfer.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

typedef enum { W_IDLE, W_CONNECT, W_FETCH, W_DONE, W_FAIL, W_NOWIFI } wstate_t;

static wstate_t s_st;
static bool s_refreshing;
static char s_url[64];
static EpdRect s_btn;

static bool stale(void) {
    const aj_weather_t* w = ajie_weather_get();
    if (!w->valid) return true;
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec < 1700000000 || (uint32_t)tv.tv_sec - w->updated > 3600;
}

static void start(void) {
    // 没设城市时要在手机网页里填，才开网页服务。/ The web server only when the city must be set from the phone.
    aj_net_state_t n = ajie_weather_city()[0] ? ajie_session_begin() : ajie_session_begin_web();
    s_st = n == AJ_NET_NO_WIFI ? W_NOWIFI : n == AJ_NET_FAILED ? W_FAIL : W_CONNECT;
}

static void weather_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    const aj_weather_t* w = ajie_weather_get();
    char right[32] = "";
    if (w->valid) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        long ago = (long)tv.tv_sec - (long)w->updated;
        if (tv.tv_sec > 1700000000 && ago >= 0) {
            if (ago < 3600) snprintf(right, sizeof(right), "%ld 分钟前更新", ago / 60);
            else if (ago < 86400) snprintf(right, sizeof(right), "%ld 小时前更新", ago / 3600);
            else snprintf(right, sizeof(right), "%ld 天前更新", ago / 86400);
        }
    }
    aj_header(fb, "天气", true, right[0] ? right : NULL);
    EpdRect card = { AJ_MARGIN, AJ_BODY_TOP + 10, AJ_W - 2 * AJ_MARGIN, 470 };
    aj_card(fb, card);
    aj_w_weather(fb, (EpdRect){ card.x + 24, card.y + 24, card.width - 60, card.height - 40 });

    int y = card.y + card.height + 40;
    const char* status = NULL;
    switch (s_st) {
        case W_CONNECT: status = "正在连接 Wi-Fi…"; break;
        case W_FETCH: status = "正在更新天气…"; break;
        case W_FAIL: status = "更新失败，稍后再试"; break;
        case W_NOWIFI: status = "还没有连过 Wi-Fi，先在「传书」里连接"; break;
        default: break;
    }
    if (status) aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_SMALL, status, false, AJ_T_SUB, 15);
    if (!ajie_weather_city()[0]) {
        aj_text_center_t(fb, AJ_W / 2, y + 60, AJ_PX_BODY, "用手机打开下面的地址设置城市", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, y + 120, AJ_PX_H2, s_url[0] ? s_url : "连接中…", true, AJ_T_INK, 15);
    }
    s_btn = (EpdRect){ AJ_MARGIN, AJ_H - 190, AJ_W - 2 * AJ_MARGIN, 96 };
    aj_button(fb, s_btn, s_st == W_CONNECT || s_st == W_FETCH ? "更新中…" : "立即更新", s_st != W_CONNECT && s_st != W_FETCH);
}

static void weather_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_st = W_IDLE;
    s_url[0] = 0;
    s_refreshing = false;
    if (stale() || !ajie_weather_city()[0]) start();
}

static void weather_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    // 正在刷新就等它结束再断网（最多约 25 秒）。/ Wait for a running refresh before disconnecting (about 25 s max).
    for (int i = 0; i < 250 && ajie_weather_busy(); i++) vTaskDelay(pdMS_TO_TICKS(100));
    ajie_session_end();
}

static app_redraw_t weather_tick(app_ctx_t* ctx) {
    (void)ctx;
    if (s_st == W_CONNECT) {
        aj_net_state_t n = ajie_session_poll();
        if (n == AJ_NET_FAILED) { s_st = W_FAIL; ajie_session_end(); return APP_REDRAW_PAGE; }
        if (n == AJ_NET_READY) {
            read_pico_transfer_status_t st = {0};
            read_pico_transfer_get_status(&st);
            snprintf(s_url, sizeof(s_url), "%s", st.url);
            if (ajie_weather_city()[0]) {
                ajie_weather_refresh_async();
                s_refreshing = true;
                s_st = W_FETCH;
            } else s_st = W_IDLE;
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    if (s_st == W_FETCH && s_refreshing && !ajie_weather_busy()) {
        s_refreshing = false;
        s_st = ajie_weather_get()->valid && !stale() ? W_DONE : W_FAIL;
        ajie_session_end();
        return APP_REDRAW_PAGE;
    }
    // 没城市时保持联网，等网页设好城市后天气数据到来。/ Without a city stay online until the web sets one.
    if (s_st == W_IDLE && s_url[0] && ajie_weather_city()[0] && !ajie_weather_busy()) {
        if (ajie_weather_get()->valid) { ajie_session_end(); s_st = W_DONE; return APP_REDRAW_PAGE; }
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t weather_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_btn, ev->x0, ev->y0) && s_st != W_CONNECT && s_st != W_FETCH) {
        start();
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_weather = {
    .title = "天气 Weather",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = weather_enter,
    .on_exit = weather_exit,
    .render = weather_render,
    .on_gesture = weather_gesture,
    .on_tick = weather_tick,
};
