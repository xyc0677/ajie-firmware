/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 状态卡片：GitHub（通知、我的 PR、待我审查；没填令牌时用“指派给我”的 issue 代替通知）和最多三张
 * “自定义 JSON 卡”（网址 + 字段路径，显示成大数字，快递、公交、服务器状态都能自己接）。停在本页不自动休眠，
 * 按设置定时刷新。
 *
 * AJie status cards: GitHub (notifications, my PRs, review requests; without a token, assigned issues
 * replace notifications) and up to three custom JSON cards (URL + field path shown as a big number, so
 * parcels, buses or server status can be wired up by the user). Idle sleep is blocked here and it
 * refreshes on the configured interval.
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区。/ Frozen: taps act on release; render only paints and records hit areas.
 */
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

static EpdRect s_btn;
static int64_t s_check_ms, s_try_ms;
static uint32_t s_seen;

static bool stale(void) {
    const uint32_t up = ajie_cards_get()->updated;
    int64_t now;
    if (!up || !aj_info_now(&now)) return true;
    return now - (int64_t)up >= (int64_t)aj_info_cards_min() * 60;
}

static void start_refresh(void) {
    if (ajn_busy()) return;
    if (aj_info_cards_configured()) ajn_begin(AJ_INFO_JOB_CARDS);
    else ajn_begin_setup(AJ_INFO_JOB_CARDS);
}

static void num_cell(uint8_t* fb, EpdRect c, const char* label, int v, bool more) {
    char t[16];
    if (v < 0) snprintf(t, sizeof(t), "—");
    else snprintf(t, sizeof(t), more ? "%d+" : "%d", v);
    aj_text_center_t(fb, c.x + c.width / 2, c.y, 96, t, true, AJ_T_INK, 15);
    aj_text_center_t(fb, c.x + c.width / 2, c.y + 112, AJ_PX_SMALL, label, true, AJ_T_INK, 15);
}

static int draw_github(uint8_t* fb, int y, const aj_cards_t* c) {
    const EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 260 };
    aj_card(fb, r);
    const int sh = 6, x = r.x + 24, w = r.width - 48 - sh;
    char t[64];
    snprintf(t, sizeof(t), "GitHub · %s", c->gh_user);
    aj_text_fit_t(fb, x, r.y + 18, w - 80, AJ_PX_BODY, t, true, AJ_T_INK, 15);
    if (!c->gh_ok) aj_text_right_t(fb, x + w, r.y + 24, AJ_PX_TINY, "过期", true, AJ_T_INK, 15);
    aj_fill(fb, (EpdRect){ x, r.y + 66, w, 3 }, AJ_INK);
    const int cw = w / 3, cy = r.y + 86;
    if (c->gh_token) num_cell(fb, (EpdRect){ x, cy, cw, 150 }, "通知", c->gh_notif, c->gh_more);
    else num_cell(fb, (EpdRect){ x, cy, cw, 150 }, "指派给我", c->gh_issue, false);
    num_cell(fb, (EpdRect){ x + cw, cy, cw, 150 }, "我的 PR", c->gh_pr, false);
    num_cell(fb, (EpdRect){ x + 2 * cw, cy, cw, 150 }, "待我审查", c->gh_review, false);
    aj_fill(fb, (EpdRect){ x + cw, cy + 10, 3, 130 }, AJ_INK);
    aj_fill(fb, (EpdRect){ x + 2 * cw, cy + 10, 3, 130 }, AJ_INK);
    return r.y + r.height + 18;
}

static int draw_json(uint8_t* fb, int y, int h, const aj_json_card_t* j) {
    const EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, h };
    aj_card(fb, r);
    const int sh = 6, x = r.x + 24, w = r.width - 48 - sh;
    aj_text_fit_t(fb, x, r.y + 18, w - 80, AJ_PX_BODY, j->name[0] ? j->name : "自定义", true, AJ_T_INK, 15);
    if (!j->ok) aj_text_right_t(fb, x + w, r.y + 24, AJ_PX_TINY, j->value[0] ? "过期" : "取不到", true, AJ_T_INK, 15);
    const char* v = j->value[0] ? j->value : "—";
    const int uw = j->unit[0] ? aj_text_w(AJ_PX_H2, j->unit, true) + 14 : 0;
    // 数字太长就降字号。/ Shrink long values.
    int px = h >= 230 ? 120 : 96;
    while (px > AJ_PX_H2 && aj_text_w(px, v, true) > w - uw) px -= 8;
    const int vy = r.y + 70 + (h - 70 - sh - px) / 2 - 8;
    aj_text_fit_t(fb, x, vy, w - uw, px, v, true, AJ_T_INK, 15);
    if (uw) aj_text_t(fb, x + aj_text_w(px, v, true) + 14, vy + px - AJ_PX_H2 - 4, AJ_PX_H2, j->unit, true, AJ_T_INK, 15);
    return r.y + r.height + 18;
}

static void status_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    const aj_cards_t* c = ajie_cards_get();
    char ago[32];
    aj_info_ago(c->updated, ago, sizeof(ago));
    aj_header(fb, "状态卡片", true, ago[0] ? ago : NULL);
    s_btn = (EpdRect){ AJ_MARGIN, BTN_Y, AJ_W - 2 * AJ_MARGIN, BTN_H };
    int nj = 0;
    for (int i = 0; i < AJ_CARD_JSON; i++) nj += c->cj[i].on;
    if (!c->gh_on && !nj) {
        aj_text_center_t(fb, AJ_W / 2, TOP + 160, AJ_PX_H2, aj_info_cards_configured() ? "还没有数据" : "还没有卡片", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, TOP + 230, AJ_PX_SMALL, "在传书网页「状态卡片」里填 GitHub 或 JSON 地址", false, AJ_T_INK, 15);
        aj_info_net_hint(fb, TOP + 300, NULL);
    } else {
        int y = TOP;
        if (c->gh_on) y = draw_github(fb, y, c);
        if (nj) {
            int h = (BTN_Y - 18 - y) / nj - 18;
            if (h > 300) h = 300;
            for (int i = 0; i < AJ_CARD_JSON; i++) if (c->cj[i].on) y = draw_json(fb, y, h, &c->cj[i]);
        }
    }
    const char* st = ajn_busy() || ajn_state() == AJN_FAIL || ajn_state() == AJN_NOWIFI ? ajn_status() : NULL;
    aj_button(fb, s_btn, st ? st : "立即更新", !ajn_busy());
}

static void status_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    s_check_ms = s_try_ms = ctx->now_ms;
    s_seen = ajie_cards_get()->updated;
    if (stale() || !aj_info_cards_configured()) start_refresh();
}

static void status_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    ajn_end();
}

static app_redraw_t status_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_btn, ev->x0, ev->y0) && !ajn_busy()) {
        if (ajn_state() == AJN_SETUP && aj_info_cards_configured()) ajn_run_now();
        else { ajn_end(); start_refresh(); }
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t status_tick(app_ctx_t* ctx) {
    app_redraw_t r = ajn_tick() ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    if (ajn_state() == AJN_SETUP && aj_info_cards_configured()) { ajn_run_now(); r = APP_REDRAW_PAGE; }
    if (ajie_cards_get()->updated != s_seen) { s_seen = ajie_cards_get()->updated; r = APP_REDRAW_PAGE; }
    if (ctx->now_ms - s_check_ms < 30000 || (ctx->touch && ctx->touch->touched)) return r;
    s_check_ms = ctx->now_ms;
    const bool failed = ajn_state() == AJN_FAIL || ajn_state() == AJN_NOWIFI;
    if (!ajn_busy() && ajn_state() != AJN_SETUP && aj_info_cards_configured() && stale() &&
        (!failed || ctx->now_ms - s_try_ms >= 15 * 60000)) {
        s_try_ms = ctx->now_ms;
        start_refresh();
        r = APP_REDRAW_PAGE;
    }
    return r;
}

const app_desc_t app_ajie_status = {
    .title = "状态卡片 Status",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = status_enter,
    .on_exit = status_exit,
    .render = status_render,
    .on_gesture = status_gesture,
    .on_tick = status_tick,
};
