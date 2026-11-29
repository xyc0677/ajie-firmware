/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 成就页：两个页签“待解锁（N）/ 已完成（N）”，每行名称、说明、进度条与进度；待解锁按接近程度排，
 * 已完成按解锁日期排。上下滑翻页，页签与页码记在 ctx->leaf（页签 × 100 + 页）。也实现解锁弹窗卡片。
 * 版式参考 CrossMux AchievementsActivity（MIT）。
 *
 * AJie achievements: two tabs, pending (N) and completed (N); each row has a title, description,
 * progress bar and count. Pending sorts by closeness, completed by unlock day. Swipe up/down to page;
 * tab and page live in ctx->leaf (tab × 100 + page). Also draws the unlock popup card. Layout after
 * CrossMux AchievementsActivity (MIT).
 */
#include <stdio.h>
#include <string.h>

#include "ajie_achievements.h"
#include "ajie_common.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define TABS_Y (AJ_BODY_TOP + 14)
#define TABS_H 80
#define LIST_Y (TABS_Y + TABS_H + 24)
#define ROW_H 116
#define ROW_GAP 14
#define PER_PAGE 6

static uint8_t s_order[AJ_ACH_COUNT];
static int s_count[2];

// 待解锁按进度比例从高到低，已完成按解锁日从近到远。/ Pending by progress ratio, completed by unlock day, newest first.
static void build(void) {
    int np = 0, nc = 0;
    uint8_t pend[AJ_ACH_COUNT], done[AJ_ACH_COUNT];
    uint32_t ratio[AJ_ACH_COUNT];
    for (int i = 0; i < AJ_ACH_COUNT; i++) {
        if (ajie_achievement_unlocked(i)) { done[nc++] = (uint8_t)i; continue; }
        uint32_t c, t;
        ajie_achievement_progress(i, &c, &t);
        ratio[i] = t ? c * 1000u / t : 0;
        pend[np++] = (uint8_t)i;
    }
    for (int a = 1; a < np; a++)
        for (int b = a; b > 0 && ratio[pend[b]] > ratio[pend[b - 1]]; b--) { uint8_t x = pend[b]; pend[b] = pend[b - 1]; pend[b - 1] = x; }
    for (int a = 1; a < nc; a++)
        for (int b = a; b > 0 && ajie_achievement_unlock_day(done[b]) > ajie_achievement_unlock_day(done[b - 1]); b--) {
            uint8_t x = done[b]; done[b] = done[b - 1]; done[b - 1] = x;
        }
    memcpy(s_order, pend, (size_t)np);
    memcpy(s_order + np, done, (size_t)nc);
    s_count[0] = np;
    s_count[1] = nc;
}

static int tab_of(app_ctx_t* ctx) { return ctx->leaf / 100 == 1 ? 1 : 0; }
static int pages_of(int tab) { return s_count[tab] ? (s_count[tab] + PER_PAGE - 1) / PER_PAGE : 1; }

static int page_of(app_ctx_t* ctx) {
    int p = ctx->leaf % 100;
    return p >= 0 && p < pages_of(tab_of(ctx)) ? p : 0;
}

// 进度文字：时长类换成小时或分钟。/ Progress text; durations in hours or minutes.
static void progress_text(int i, char* out, int n) {
    uint32_t c, t;
    ajie_achievement_progress(i, &c, &t);
    aj_ach_metric_t m = ajie_achievement_metric(i);
    if (m == AJ_ACH_TOTAL_MIN && t >= 60) {
        unsigned ct = (c * 10 + 30) / 60;
        if (ct % 10) snprintf(out, (size_t)n, "%u.%u/%u 小时", ct / 10, ct % 10, (unsigned)(t / 60));
        else snprintf(out, (size_t)n, "%u/%u 小时", ct / 10, (unsigned)(t / 60));
    } else if (m == AJ_ACH_TOTAL_MIN || m == AJ_ACH_SESSION_MIN) {
        snprintf(out, (size_t)n, "%u/%u 分钟", (unsigned)c, (unsigned)t);
    } else {
        snprintf(out, (size_t)n, "%u/%u", (unsigned)c, (unsigned)t);
    }
}

static void row(uint8_t* fb, EpdRect r, int i) {
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    const int x = r.x + 22, w = r.width - sh - 44;
    const bool done = ajie_achievement_unlocked(i);
    char right[32], desc[64];
    if (done) aj_st_date(right, sizeof(right), ajie_achievement_unlock_day(i), false);
    else progress_text(i, right, sizeof(right));
    const int rw = aj_text_w(AJ_PX_TINY, right, false);
    aj_text_fit_t(fb, x, r.y + 14, w - (done ? 60 : 0), AJ_PX_BODY, ajie_achievement_title(i), true, AJ_T_INK, 15);
    ajie_achievement_desc(i, desc, sizeof(desc));
    aj_text_fit_t(fb, x, r.y + 54, w, AJ_PX_TINY, desc, false, AJ_T_INK, 15);
    if (done) {
        aj_st_check(fb, r.x + r.width - sh - 42, r.y + 34, 18, false);
        aj_text_right_t(fb, x + w, r.y + 54, AJ_PX_TINY, right, false, AJ_T_INK, 15);
    } else {
        uint32_t c, t;
        ajie_achievement_progress(i, &c, &t);
        aj_progress(fb, (EpdRect){ x, r.y + 88, w - rw - 20, 12 }, t ? (int)(c * 100 / t) : 0, AJ_LINE);
        aj_text_right_t(fb, x + w, r.y + 80, AJ_PX_TINY, right, false, AJ_T_INK, 15);
    }
}

static void ach_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char note[32], a[48], b[48];
    snprintf(note, sizeof(note), "%d / %d", s_count[1], AJ_ACH_COUNT);
    aj_header(fb, "成就", true, note);
    const int tab = tab_of(ctx), page = page_of(ctx);
    snprintf(a, sizeof(a), "待解锁（%d）", s_count[0]);
    snprintf(b, sizeof(b), "已完成（%d）", s_count[1]);
    aj_st_tabs(fb, (EpdRect){ AJ_MARGIN, TABS_Y, AJ_W - 2 * AJ_MARGIN, TABS_H }, a, b, tab);
    if (s_count[tab] == 0) {
        aj_text_center_t(fb, AJ_W / 2, LIST_Y + 120, AJ_PX_BODY, tab ? "还没有完成的成就" : "全部成就都已完成", false, AJ_T_INK, 15);
        return;
    }
    const uint8_t* list = s_order + (tab ? s_count[0] : 0);
    for (int k = 0; k < PER_PAGE; k++) {
        int j = page * PER_PAGE + k;
        if (j >= s_count[tab]) break;
        row(fb, (EpdRect){ AJ_MARGIN, LIST_Y + k * (ROW_H + ROW_GAP), AJ_W - 2 * AJ_MARGIN, ROW_H }, list[j]);
    }
    aj_dots(fb, AJ_W / 2, AJ_H - 46, pages_of(tab), page);
}

static void ach_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    build();
    ctx->leaf = 0;
}

static void ach_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t ach_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int tab = tab_of(ctx), page = page_of(ctx);
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type == UI_GESTURE_SWIPE_U && page + 1 < pages_of(tab)) { ctx->leaf = tab * 100 + page + 1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && page > 0) { ctx->leaf = tab * 100 + page - 1; return APP_REDRAW_PAGE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->y0 >= TABS_Y && ev->y0 < TABS_Y + TABS_H) {
        int t = ev->x0 < AJ_W / 2 ? 0 : 1;
        if (t != tab) { ctx->leaf = t * 100; return APP_REDRAW_PAGE; }
    }
    return APP_REDRAW_NONE;
}

AJ_NAV_KEYS_V(achievements, ach_gesture)

const app_desc_t app_ajie_achievements = {
    .nav_keys = true,
    .on_key = achievements_key,
    .title = "成就",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = ach_enter,
    .on_exit = ach_exit,
    .render = ach_render,
    .on_gesture = ach_gesture,
};

/* ---- 解锁弹窗 / Unlock popup ---- */

bool ajie_achievement_popup_draw(uint8_t* fb) {
    int items[3];
    const int n = ajie_achievement_popup_items(items, 3);
    if (n == 0) return false;
    const int shown = n < 3 ? n : 3;
    const int sh = aj_style() == 0 ? 6 : 0;
    const int item_h = 100, band = 96;
    const int h = band + 24 + shown * item_h + (n > shown ? 44 : 0) + 64 + sh;
    EpdRect r = { AJ_MARGIN, (AJ_H - h) / 2, AJ_W - 2 * AJ_MARGIN, h };
    // 外圈留白，压住底下的页面内容。/ A white margin around the card hides the page underneath.
    aj_fill(fb, (EpdRect){ r.x - 16, r.y - 16, r.width + 32, r.height + 32 }, AJ_WHITE);
    aj_card(fb, r);
    aj_card_dark(fb, (EpdRect){ r.x, r.y, r.width, band + sh });
    aj_st_check(fb, r.x + 60, r.y + band / 2, 26, true);
    aj_text_t(fb, r.x + 104, r.y + (band - AJ_PX_H2) / 2 - 4, AJ_PX_H2, "解锁成就", true, 15, 0);
    int y = r.y + band + 24;
    for (int k = 0; k < shown; k++) {
        char desc[64];
        ajie_achievement_desc(items[k], desc, sizeof(desc));
        aj_text_fit_t(fb, r.x + 32, y, r.width - sh - 64, AJ_PX_H2, ajie_achievement_title(items[k]), true, AJ_T_INK, 15);
        aj_text_fit_t(fb, r.x + 32, y + 52, r.width - sh - 64, AJ_PX_TINY, desc, false, AJ_T_INK, 15);
        y += item_h;
    }
    if (n > shown) {
        char more[32];
        snprintf(more, sizeof(more), "另有 %d 项", n - shown);
        aj_text_t(fb, r.x + 32, y, AJ_PX_SMALL, more, true, AJ_T_INK, 15);
        y += 44;
    }
    aj_text_center_t(fb, r.x + (r.width - sh) / 2, r.y + r.height - sh - 52, AJ_PX_TINY, "轻点继续", false, AJ_T_INK, 15);
    return true;
}
