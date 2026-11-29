/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 月度阅读热力图：7×6 月历格按当天时长分深浅，达成每日目标的格子带勾；左右滑或点箭头换月（最远 53 周），
 * 下面四张卡：本月合计、阅读天数、最佳一天、连续天数。点某天看当天读了哪些书。月份偏移记在 ctx->leaf。
 * 版式参考 CrossMux ReadingHeatmapActivity（MIT）。
 *
 * AJie monthly reading heatmap: a 7×6 calendar shaded by minutes read, with a check on days that met
 * the daily goal; swipe left/right or tap the arrows to change month (up to 53 weeks back). Four cards
 * below: month total, days read, best day, current streak. Tap a day for the books read that day. The
 * month offset lives in ctx->leaf. Layout after CrossMux ReadingHeatmapActivity (MIT).
 */
#include <stdio.h>

#include "ajie_common.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

extern const app_desc_t app_ajie_day;

#define NAV_Y (AJ_BODY_TOP + 18)
#define NAV_H 72
#define HEAD_Y (NAV_Y + NAV_H + 22)
#define GRID_Y (HEAD_Y + 38)
#define CELL_W 80
#define CELL_H 78
#define CELL_GAP 8
#define LEGEND_Y (GRID_Y + 6 * (CELL_H + CELL_GAP) + 10)
#define CARDS_Y (LEGEND_Y + 50)
#define CARD_H 128

static const EpdRect k_prev = { AJ_MARGIN, NAV_Y, 84, NAV_H };
static const EpdRect k_next = { AJ_W - AJ_MARGIN - 84, NAV_Y, 84, NAV_H };

static int days_in_month(int y, int m) {
    static const int md[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return md[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
}

// 往前 off 个月的年月。/ Year and month `off` months back.
static void month_of(int off, int* y, int* m) {
    int ty, tm;
    ajie_stats_civil(ajie_stats_today(), &ty, &tm, NULL, NULL);
    int k = ty * 12 + (tm - 1) - off;
    *y = k / 12;
    *m = k % 12 + 1;
}

// 最远能看几个月前：那个月的最后一天还在 53 周里。/ Furthest month back whose last day is still in the 53-week window.
static int max_offset(void) {
    int32_t t = ajie_stats_today();
    if (t < 0) return 0;
    int off = 0;
    for (;;) {
        int y, m;
        month_of(off + 1, &y, &m);
        if (ajie_stats_day_from_civil(y, m, days_in_month(y, m)) <= t - AJ_STATS_DAYS) break;
        off++;
    }
    return off;
}

static int heat_gray(int minutes) {
    if (minutes <= 0) return -1;
    if (minutes < 15) return 0xA0;
    if (minutes < 30) return 0x70;
    if (minutes < 60) return 0x40;
    return 0x00;
}

// 本月第 d 天所在格子。/ Cell of day d this month.
static EpdRect cell_rect(int first_col, int d) {
    int idx = first_col + d - 1;
    return (EpdRect){ AJ_MARGIN + (idx % 7) * (CELL_W + CELL_GAP), GRID_Y + (idx / 7) * (CELL_H + CELL_GAP), CELL_W, CELL_H };
}

static int first_col_of(int y, int m) {
    int wd;
    ajie_stats_civil(ajie_stats_day_from_civil(y, m, 1), NULL, NULL, NULL, &wd);
    return (wd + 6) % 7;  // 周一为第一列 / Monday first
}

static void legend(uint8_t* fb) {
    const uint8_t lg[5] = { 0, 0xA0, 0x70, 0x40, 0x00 };
    int x = AJ_MARGIN;
    aj_text_t(fb, x, LEGEND_Y, AJ_PX_TINY, "少", false, AJ_T_INK, 15);
    x += 36;
    for (int i = 0; i < 5; i++) {
        EpdRect c = { x + i * 34, LEGEND_Y + 2, 26, 26 };
        if (i == 0) aj_round_stroke(fb, c, 3, 2, AJ_LINE);
        else aj_round_fill(fb, c, 3, lg[i]);
    }
    aj_text_t(fb, x + 5 * 34 + 6, LEGEND_Y, AJ_PX_TINY, "多", false, AJ_T_INK, 15);
    char goal[32];
    snprintf(goal, sizeof(goal), "达成 %d 分钟目标", ajie_stats_goal_min());
    const int gw = aj_text_w(AJ_PX_TINY, goal, false);
    aj_text_t(fb, AJ_W - AJ_MARGIN - gw, LEGEND_Y, AJ_PX_TINY, goal, false, AJ_T_INK, 15);
    aj_st_check(fb, AJ_W - AJ_MARGIN - gw - 26, LEGEND_Y + 15, 13, false);
}

static void heat_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "阅读热力图", true, NULL);
    const int32_t t = ajie_stats_today();
    if (t < 0) {
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 40, AJ_PX_BODY, "联网对时后按天统计", false, AJ_T_INK, 15);
        return;
    }
    const int maxo = max_offset();
    if (ctx->leaf < 0 || ctx->leaf > maxo) ctx->leaf = 0;
    int y, m;
    month_of(ctx->leaf, &y, &m);
    char title[48];
    snprintf(title, sizeof(title), "%d 年 %d 月", y, m);
    aj_st_arrow(fb, k_prev, -1, ctx->leaf >= maxo);
    aj_st_arrow(fb, k_next, 1, ctx->leaf == 0);
    aj_text_center_t(fb, AJ_W / 2, NAV_Y + (NAV_H - AJ_PX_H2) / 2 - 4, AJ_PX_H2, title, true, AJ_T_INK, 15);
    static const char* const heads[7] = { "一", "二", "三", "四", "五", "六", "日" };
    for (int i = 0; i < 7; i++)
        aj_text_center_t(fb, AJ_MARGIN + i * (CELL_W + CELL_GAP) + CELL_W / 2, HEAD_Y, AJ_PX_TINY, heads[i], true, AJ_T_INK, 15);

    const int fc = first_col_of(y, m), nd = days_in_month(y, m);
    const int32_t d1 = ajie_stats_day_from_civil(y, m, 1);
    int total = 0, days = 0, best = 0, best_d = 0;
    for (int d = 1; d <= nd; d++) {
        const int32_t day = d1 + d - 1;
        EpdRect c = cell_rect(fc, d);
        const int mins = ajie_stats_minutes_on(day);
        char num[16];
        snprintf(num, sizeof(num), "%d", d % 100);
        if (day > t) {
            aj_text_t(fb, c.x + 10, c.y + 8, AJ_PX_TINY, num, false, AJ_T_INK, 15);
            continue;
        }
        const int g = heat_gray(mins);
        if (g < 0) aj_round_stroke(fb, c, 6, 2, AJ_LINE);
        else aj_round_fill(fb, c, 6, (uint8_t)g);
        const bool light_text = g >= 0 && g <= 0x70;
        aj_text_t(fb, c.x + 10, c.y + 8, AJ_PX_TINY, num, day == t, light_text ? 15 : AJ_T_INK, g >= 0 ? g >> 4 : 15);
        if (mins >= ajie_stats_goal_min()) aj_st_check(fb, c.x + c.width - 20, c.y + c.height - 20, 13, light_text);
        if (day == t) aj_round_stroke(fb, (EpdRect){ c.x - 4, c.y - 4, c.width + 8, c.height + 8 }, 9, 3, AJ_INK);
        if (mins > 0) {
            total += mins;
            days++;
            if (mins > best) { best = mins; best_d = d; }
        }
    }
    legend(fb);

    aj_stats_t st;
    ajie_stats_get(&st);
    const int cw = (AJ_W - 2 * AJ_MARGIN - 16) / 2;
    char v[16], unit[32];
    const char* u;
    aj_st_minutes(total, v, sizeof(v), &u);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN, CARDS_Y, cw, CARD_H }, "本月合计", v, u, NULL);
    snprintf(v, sizeof(v), "%d", days);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN + cw + 16, CARDS_Y, cw, CARD_H }, "阅读天数", v, "天", NULL);
    aj_st_minutes(best, v, sizeof(v), &u);
    if (best_d) snprintf(unit, sizeof(unit), "%s · %d日", u, best_d);
    else snprintf(unit, sizeof(unit), "%s", u);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN, CARDS_Y + CARD_H + 16, cw, CARD_H }, "最佳一天", v, unit, NULL);
    snprintf(v, sizeof(v), "%d", st.streak);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN + cw + 16, CARDS_Y + CARD_H + 16, cw, CARD_H }, "连续天数", v, "天", NULL);
}

static void heat_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    ajie_stats_books_load();
    ctx->leaf = 0;
}

static void heat_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t heat_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int maxo = max_offset();
    if (ev->type == UI_GESTURE_SWIPE_R) {
        if (ctx->leaf < maxo) { ctx->leaf++; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ev->type == UI_GESTURE_SWIPE_L) {
        if (ctx->leaf > 0) { ctx->leaf--; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(k_prev, ev->x0, ev->y0)) {
        if (ctx->leaf < maxo) { ctx->leaf++; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ui_rect_hit(k_next, ev->x0, ev->y0)) {
        if (ctx->leaf > 0) { ctx->leaf--; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    const int32_t t = ajie_stats_today();
    if (t < 0) return APP_REDRAW_NONE;
    int y, m;
    month_of(ctx->leaf, &y, &m);
    const int fc = first_col_of(y, m), nd = days_in_month(y, m);
    for (int d = 1; d <= nd; d++) {
        EpdRect c = cell_rect(fc, d);
        if (!ui_rect_hit((EpdRect){ c.x - CELL_GAP / 2, c.y - CELL_GAP / 2, c.width + CELL_GAP, c.height + CELL_GAP }, ev->x0, ev->y0)) continue;
        const int32_t day = ajie_stats_day_from_civil(y, m, d);
        if (day > t || ajie_stats_minutes_on(day) < 0) return APP_REDRAW_NONE;
        ajie_stats_set_focus_day(day);
        ctx->request_app = &app_ajie_day;
        return APP_REDRAW_NONE;
    }
    return APP_REDRAW_NONE;
}

AJ_NAV_KEYS(heat, heat_gesture)
AJ_NAV_POWER(heat, heat_gesture, max_offset() > 0)

const app_desc_t app_ajie_heatmap = {
    .nav_keys = true,
    .on_key = heat_key,
    .wants_power_clicks = heat_pwant,
    .on_power_click = heat_pclick,
    .title = "阅读热力图",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = heat_enter,
    .on_exit = heat_exit,
    .render = heat_render,
    .on_gesture = heat_gesture,
};
