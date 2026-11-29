/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 行情看板：关注列表里的股票、指数、汇率、加密货币，每个一张方块卡片：名称、现价、涨跌（三角 + 百分比，
 * 跌时反白）、纯黑迷你折线。四个以内单列宽卡，多了两列。只显示，不交易。停在本页不自动休眠，按设置定时刷新。
 *
 * AJie market board: each stock, index, FX pair or coin in the watch list gets a block card with its
 * name, price, change (triangle and percent, inverted when down) and a solid black sparkline. Up to four
 * use wide single-column cards, more use two columns. Display only, never trading. Idle sleep is
 * blocked here and it refreshes on the configured interval.
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区。/ Frozen: taps act on release; render only paints and records hit areas.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ajie_info_cfg.h"
#include "ajie_info_data.h"
#include "ajie_info_net.h"
#include "ajie_info_ui.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define TOP (AJ_BODY_TOP + 10)
#define BTN_Y (AJ_H - 122)
#define BTN_H 84
#define FOOT_Y (BTN_Y - 40)

static EpdRect s_btn;
static int64_t s_check_ms, s_try_ms;
static uint32_t s_seen;

static bool stale(void) {
    const uint32_t up = ajie_market_updated();
    int64_t now;
    if (!up || !aj_info_now(&now)) return true;
    return now - (int64_t)up >= (int64_t)aj_info_market_min() * 60;
}

static void start_refresh(void) {
    if (ajn_busy()) return;
    if (aj_info_market_configured()) ajn_begin(AJ_INFO_JOB_MARKET);
    else ajn_begin_setup(AJ_INFO_JOB_MARKET);
}

static void change_badge(uint8_t* fb, int x, int y, int px, const aj_quote_t* q) {
    char t[24];
    const bool up = q->chg_pct >= 0;
    snprintf(t, sizeof(t), "%+.2f%%", (double)q->chg_pct);
    const int tw = aj_text_w(px, t, true), h = px + 16, w = tw + px + 26;
    if (!up) aj_fill(fb, (EpdRect){ x, y, w, h }, AJ_INK);
    else aj_round_stroke(fb, (EpdRect){ x, y, w, h }, 0, 3, AJ_INK);
    const int cx = x + 10 + px / 3, cy = y + h / 2;
    if (up) aj_info_tri(fb, cx, cy, px * 2 / 3, true);
    else {
        // 反白的三角：先画黑底再画白三角。/ Inverted triangle: white on the black badge.
        const int s = px * 2 / 3, hh = s * 7 / 8;
        for (int i = 0; i < hh; i++) {
            const int half = (i * s / 2) / (hh ? hh : 1);
            aj_fill(fb, (EpdRect){ cx - half, cy + hh / 2 - i, 2 * half + 1, 1 }, AJ_WHITE);
        }
    }
    aj_text_t(fb, x + px + 16, y + 8, px, t, true, up ? AJ_T_INK : 15, up ? 15 : 0);
}

static void draw_card(uint8_t* fb, EpdRect r, const aj_quote_t* q, bool wide) {
    aj_card(fb, r);
    const int sh = 6, x = r.x + 22, w = r.width - 44 - sh;
    char price[24];
    aj_market_fmt_price(q->price, price, sizeof(price));
    if (wide) {
        const int sw = 230, tw = w - sw - 10;
        aj_text_fit_t(fb, x, r.y + 16, tw, AJ_PX_BODY, q->name, true, AJ_T_INK, 15);
        aj_text_fit_t(fb, x, r.y + 60, tw, AJ_PX_H1, price, true, AJ_T_INK, 15);
        change_badge(fb, x, r.y + 132, AJ_PX_SMALL, q);
        char sub[40];
        snprintf(sub, sizeof(sub), "%s%s%s", q->sym, q->cur[0] ? " · " : "", q->cur);
        char pct[16];
        snprintf(pct, sizeof(pct), "%+.2f%%", (double)q->chg_pct);
        const int bx = x + aj_text_w(AJ_PX_SMALL, pct, true) + AJ_PX_SMALL + 26 + 14;
        if (bx < x + tw) aj_text_fit_t(fb, bx, r.y + 144, x + tw - bx, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
        aj_info_spark(fb, (EpdRect){ r.x + r.width - sw - sh - 16, r.y + 20, sw, r.height - 40 - sh }, q->pts, q->npts);
    } else {
        aj_text_fit_t(fb, x, r.y + 14, w, AJ_PX_SMALL, q->name, true, AJ_T_INK, 15);
        aj_text_fit_t(fb, x, r.y + 52, w, AJ_PX_H2, price, true, AJ_T_INK, 15);
        change_badge(fb, x, r.y + 104, AJ_PX_TINY, q);
        aj_info_spark(fb, (EpdRect){ x - 4, r.y + 150, w + 8, r.height - 160 - sh }, q->pts, q->npts);
    }
    if (!q->ok) aj_text_right_t(fb, r.x + r.width - sh - 18, r.y + 18, AJ_PX_TINY, "过期", true, AJ_T_INK, 15);
}

static void market_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char ago[32];
    aj_info_ago(ajie_market_updated(), ago, sizeof(ago));
    aj_header(fb, "行情", true, ago[0] ? ago : NULL);
    int n;
    const aj_quote_t* q = ajie_market_quotes(&n);
    s_btn = (EpdRect){ AJ_MARGIN, BTN_Y, AJ_W - 2 * AJ_MARGIN, BTN_H };
    if (!n) {
        aj_text_center_t(fb, AJ_W / 2, TOP + 160, AJ_PX_H2, aj_info_market_configured() ? "还没有数据" : "还没有关注列表", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, TOP + 230, AJ_PX_SMALL, "在传书网页「行情看板」里填代码", false, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, TOP + 276, AJ_PX_TINY, "例如 ^GSPC,AAPL,600519.SS,USD/CNY,BTC", false, AJ_T_INK, 15);
        aj_info_net_hint(fb, TOP + 340, NULL);
    } else {
        const int gap = 16, avail = FOOT_Y - 8 - TOP;
        const bool wide = n <= 4;
        const int cols = wide ? 1 : 2, rows = wide ? (n < 3 ? 3 : n) : (n + 1) / 2;
        const int cw = (AJ_W - 2 * AJ_MARGIN - (cols - 1) * gap) / cols;
        int ch = (avail - (rows - 1) * gap) / rows;
        if (ch > 260) ch = 260;
        for (int i = 0; i < n; i++) {
            const EpdRect r = { AJ_MARGIN + (i % cols) * (cw + gap), TOP + (i / cols) * (ch + gap), cw, ch };
            draw_card(fb, r, &q[i], wide);
        }
        aj_text_center_t(fb, AJ_W / 2, FOOT_Y, AJ_PX_TINY, "仅供参考 · Yahoo / Twelve Data / Frankfurter / CoinGecko", false, AJ_T_INK, 15);
    }
    const char* st = ajn_busy() || ajn_state() == AJN_FAIL || ajn_state() == AJN_NOWIFI ? ajn_status() : NULL;
    aj_button(fb, s_btn, st ? st : "立即更新", !ajn_busy());
}

static void market_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    s_check_ms = s_try_ms = ctx->now_ms;
    s_seen = ajie_market_updated();
    if (stale() || !aj_info_market_configured()) start_refresh();
}

static void market_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    ajn_end();
}

static app_redraw_t market_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_btn, ev->x0, ev->y0) && !ajn_busy()) {
        if (ajn_state() == AJN_SETUP && aj_info_market_configured()) ajn_run_now();
        else { ajn_end(); start_refresh(); }
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t market_tick(app_ctx_t* ctx) {
    app_redraw_t r = ajn_tick() ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    if (ajn_state() == AJN_SETUP && aj_info_market_configured()) { ajn_run_now(); r = APP_REDRAW_PAGE; }
    if (ajie_market_updated() != s_seen) { s_seen = ajie_market_updated(); r = APP_REDRAW_PAGE; }
    if (ctx->now_ms - s_check_ms < 30000 || (ctx->touch && ctx->touch->touched)) return r;
    s_check_ms = ctx->now_ms;
    const bool failed = ajn_state() == AJN_FAIL || ajn_state() == AJN_NOWIFI;
    if (!ajn_busy() && ajn_state() != AJN_SETUP && aj_info_market_configured() && stale() &&
        (!failed || ctx->now_ms - s_try_ms >= 15 * 60000)) {
        s_try_ms = ctx->now_ms;
        start_refresh();
        r = APP_REDRAW_PAGE;
    }
    // 每 10 分钟重画一次，“几分钟前更新”跟着走。/ Repaint every 10 minutes so the age text stays right.
    static int64_t s_paint_ms;
    if (ctx->now_ms - s_paint_ms >= 600000) { s_paint_ms = ctx->now_ms; if (!r) r = APP_REDRAW_PAGE; }
    return r;
}

const app_desc_t app_ajie_market = {
    .title = "行情 Market",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = market_enter,
    .on_exit = market_exit,
    .render = market_render,
    .on_gesture = market_gesture,
    .on_tick = market_tick,
};
