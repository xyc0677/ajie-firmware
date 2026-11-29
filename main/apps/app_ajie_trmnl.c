/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie TRMNL 兼容模式：把设备当 TRMNL 屏。按服务器给的间隔联网拉 /api/display，下载图片整屏显示
 * （800×480 横图默认转 90° 铺满竖屏），拉完就断网，期间主循环空闲。点一下屏幕弹出信息卡（设备 ID、服务器、
 * 下次刷新、立即刷新），30 秒后自动收起。还没有图时直接显示信息卡，方便在服务器上登记本机 MAC。
 *
 * AJie TRMNL compatibility mode: the device acts as a TRMNL screen. On the server's interval it goes
 * online, calls /api/display, downloads the image and shows it full screen (800x480 landscape images
 * are turned 90 degrees to fill the portrait panel by default), then drops Wi-Fi; the main loop idles
 * in between. A tap opens an info card (device ID, server, next refresh, refresh now) that closes
 * after 30 s. Without an image the info card shows directly so the MAC can be registered on the server.
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区。/ Frozen: taps act on release; render only paints and records hit areas.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_httpx.h"
#include "ajie_info_cfg.h"
#include "ajie_info_net.h"
#include "ajie_info_ui.h"
#include "ajie_trmnl.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define OVERLAY_MS 30000
#define RETRY_MS (5 * 60000)

static bool s_overlay;
static int64_t s_overlay_ms, s_next_ms;
static EpdRect s_btn_now, s_btn_back, s_card;

static void schedule(app_ctx_t* ctx, bool ok) {
    const int64_t gap = ok ? (int64_t)ajie_trmnl_refresh_s() * 1000 : RETRY_MS;
    s_next_ms = ctx->now_ms + gap;
}

static void start(void) {
    if (ajn_busy()) return;
    if (aj_info_trmnl_configured()) ajn_begin(AJ_INFO_JOB_TRMNL);
    else ajn_begin_setup(AJ_INFO_JOB_TRMNL);
}

static void draw_info(uint8_t* fb, EpdRect c, int64_t now_ms) {
    aj_fill(fb, c, AJ_WHITE);
    aj_card(fb, c);
    const int sh = 6, x = c.x + 28, w = c.width - 56 - sh;
    int y = c.y + 24;
    aj_text_t(fb, x, y, AJ_PX_H2, "TRMNL 兼容模式", true, AJ_T_INK, 15);
    y += 70;
    char t[96], id[24];
    ajie_trmnl_device_id(id, sizeof(id));
    aj_text_t(fb, x, y, AJ_PX_TINY, "设备 ID（MAC）", false, AJ_T_INK, 15);
    aj_text_t(fb, x, y + 34, AJ_PX_BODY, id, true, AJ_T_INK, 15);
    y += 90;
    char server[168], host[64] = "";
    aj_info_cfg_str("tr_url", server, sizeof(server));
    ajx_host(server, host, sizeof(host));
    aj_text_t(fb, x, y, AJ_PX_TINY, "服务器", false, AJ_T_INK, 15);
    aj_text_fit_t(fb, x, y + 34, w, AJ_PX_BODY, host[0] ? host : "未设置", true, AJ_T_INK, 15);
    y += 90;
    if (aj_info_trmnl_configured()) {
        const int64_t left = (s_next_ms - now_ms) / 1000;
        if (ajn_busy()) snprintf(t, sizeof(t), "%s", ajn_status());
        else if (left > 0) snprintf(t, sizeof(t), "%lld 分钟后刷新 · 间隔 %d 分钟", (long long)(left + 59) / 60, (ajie_trmnl_refresh_s() + 59) / 60);
        else snprintf(t, sizeof(t), "即将刷新");
        aj_text_fit_t(fb, x, y, w, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
        y += 48;
    }
    if (ajie_trmnl_msg()[0]) { aj_text_wrap(fb, x, y, w, AJ_PX_SMALL, 40, ajie_trmnl_msg(), 2, true); y += 88; }
    if (!aj_info_trmnl_configured()) {
        aj_text_wrap(fb, x, y, w, AJ_PX_SMALL, 40, "在传书网页「TRMNL」里填服务器地址和设备密钥（BYOS 服务器也可只填地址，用上面的 MAC 登记）", 3, false);
        y += 132;
        const char* url = ajn_url();
        if (url[0]) { aj_text_fit_t(fb, x, y, w, AJ_PX_H2, url, true, AJ_T_INK, 15); y += 64; }
        else if (ajn_status()) { aj_text_fit_t(fb, x, y, w, AJ_PX_SMALL, ajn_status(), false, AJ_T_INK, 15); y += 48; }
    } else if (ajn_state() == AJN_FAIL || ajn_state() == AJN_NOWIFI) {
        aj_text_fit_t(fb, x, y, w, AJ_PX_SMALL, ajn_status(), false, AJ_T_INK, 15);
        y += 48;
    }
    const int bw = (w - 20) / 2, by = c.y + c.height - sh - 24 - 84;
    s_btn_now = (EpdRect){ x, by, bw, 84 };
    s_btn_back = (EpdRect){ x + bw + 20, by, bw, 84 };
    aj_button(fb, s_btn_now, ajn_busy() ? "刷新中…" : "立即刷新", !ajn_busy());
    aj_button(fb, s_btn_back, "返回", false);
}

static void trmnl_render(app_ctx_t* ctx, uint8_t* fb) {
    const uint8_t* frame = ajie_trmnl_frame();
    s_card = (EpdRect){ 0 };
    if (frame) aj_blit_gray(fb, 0, 0, AJ_W, AJ_H, frame, AJ_W);
    else ui_clear_page(fb);
    if (!frame || s_overlay) {
        // 卡片高度按内容算。/ Card height follows its content.
        const bool cfg = aj_info_trmnl_configured(), fail = ajn_state() == AJN_FAIL || ajn_state() == AJN_NOWIFI;
        const int h = 274 + (cfg ? 48 : 0) + (ajie_trmnl_msg()[0] ? 88 : 0) + (!cfg ? 196 : fail ? 48 : 0) + 140;
        s_card = (EpdRect){ AJ_MARGIN, frame ? (AJ_H - h) / 2 : 200, AJ_W - 2 * AJ_MARGIN, h };
        draw_info(fb, s_card, ctx->now_ms);
    }
}

static void trmnl_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    s_overlay = false;
    ajie_trmnl_load_cache();
    // 进页先拉一次，之后按服务器的间隔。/ Fetch on entry, then on the server's interval.
    s_next_ms = ctx->now_ms;
    start();
}

static void trmnl_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    ajn_end();
    ajie_trmnl_release();
}

static app_redraw_t trmnl_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (!s_card.height) { s_overlay = true; s_overlay_ms = ctx->now_ms; return APP_REDRAW_PAGE; }
    s_overlay_ms = ctx->now_ms;
    if (ui_rect_hit(s_btn_back, ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_btn_now, ev->x0, ev->y0) && !ajn_busy()) {
        if (ajn_state() == AJN_SETUP && aj_info_trmnl_configured()) ajn_run_now();
        else { ajn_end(); start(); }
        return APP_REDRAW_PAGE;
    }
    if (ajie_trmnl_frame() && !ui_rect_hit(s_card, ev->x0, ev->y0)) { s_overlay = false; return APP_REDRAW_PAGE; }
    return APP_REDRAW_NONE;
}

static app_redraw_t trmnl_tick(app_ctx_t* ctx) {
    app_redraw_t r = APP_REDRAW_NONE;
    const ajn_state_t before = ajn_state();
    if (ajn_tick()) {
        // 正在显示图片时，联网状态变化不必重刷。/ While an image is up, network state changes need no repaint.
        if (s_overlay || !ajie_trmnl_frame()) r = APP_REDRAW_PAGE;
        const ajn_state_t now = ajn_state();
        if (before == AJN_FETCH && (now == AJN_DONE || now == AJN_FAIL)) schedule(ctx, now == AJN_DONE);
        else if (now == AJN_FAIL) schedule(ctx, false);
    }
    if (ajn_state() == AJN_SETUP && aj_info_trmnl_configured()) { ajn_run_now(); r = APP_REDRAW_PAGE; }
    // 新图整屏 GC16 刷，清残影。/ A new image gets a full GC16 refresh to clear ghosting.
    if (ajie_trmnl_take_new()) { s_overlay = false; return APP_REDRAW_CLEAN; }
    if (s_overlay && ctx->now_ms - s_overlay_ms >= OVERLAY_MS && !(ctx->touch && ctx->touch->touched)) {
        s_overlay = false;
        return APP_REDRAW_PAGE;
    }
    if (!ajn_busy() && ajn_state() != AJN_SETUP && aj_info_trmnl_configured() && ctx->now_ms >= s_next_ms) {
        // 先挪下次时间，失败或成功再按结果改。/ Push the next time first; the result adjusts it.
        s_next_ms = ctx->now_ms + RETRY_MS;
        start();
        if (s_overlay || !ajie_trmnl_frame()) r = APP_REDRAW_PAGE;
    }
    return r;
}

const app_desc_t app_ajie_trmnl = {
    .title = "TRMNL",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = trmnl_enter,
    .on_exit = trmnl_exit,
    .render = trmnl_render,
    .on_gesture = trmnl_gesture,
    .on_tick = trmnl_tick,
};
