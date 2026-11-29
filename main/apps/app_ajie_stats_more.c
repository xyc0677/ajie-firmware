/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 更多统计：本周、本月、近 30 天日均三张卡，最近 7 天柱状图（虚线为每日目标，达标的柱子带勾），
 * 最近 12 个月柱状图（小时）。版式参考 CrossMux ReadingStatsExtendedActivity（MIT）。
 *
 * AJie more statistics: this week, this month and the 30-day daily average, bars for the last 7 days
 * (dashed line = daily goal, met days carry a check) and the last 12 months in hours. Layout after
 * CrossMux ReadingStatsExtendedActivity (MIT).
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

#define CARD_H 136

static int days_in_month(int y, int m) {
    static const int md[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return md[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
}

static void dashed(uint8_t* fb, int x, int y, int w) {
    for (int k = 0; k < w; k += 16) aj_fill(fb, (EpdRect){ x + k, y, k + 9 > w ? w - k : 9, 3 }, AJ_INK);
}

static void week_chart(uint8_t* fb, EpdRect r, int32_t t) {
    const int goal = ajie_stats_goal_min();
    int v[7], vmax = goal + goal / 4;
    for (int i = 0; i < 7; i++) {
        v[i] = ajie_stats_minutes_on(t - 6 + i);
        if (v[i] < 0) v[i] = 0;
        if (v[i] > vmax) vmax = v[i];
    }
    const int base = r.y + r.height - 40, hmax = r.height - 40 - 44;
    const int cw = r.width / 7, bw = cw * 11 / 20;
    aj_fill(fb, (EpdRect){ r.x, base, r.width, 3 }, AJ_INK);
    const int gy = base - goal * hmax / vmax;
    for (int i = 0; i < 7; i++) {
        const int x = r.x + i * cw + (cw - bw) / 2;
        int h = v[i] * hmax / vmax;
        if (v[i] > 0 && h < 8) h = 8;
        if (h > 0) aj_round_fill(fb, (EpdRect){ x, base - h, bw, h }, aj_style() == 0 ? 0 : 8, AJ_INK);
        char s[12];
        snprintf(s, sizeof(s), "%d", v[i]);
        int label_y = base - h - 32;
        if (v[i] >= goal) {
            aj_st_check(fb, x + bw / 2, base - h - 22, 14, false);
            label_y -= 32;
        }
        if (v[i] > 0) aj_text_center_t(fb, x + bw / 2, label_y, AJ_PX_TINY, s, false, AJ_T_INK, 15);
        int wd;
        ajie_stats_civil(t - 6 + i, NULL, NULL, NULL, &wd);
        aj_text_center_t(fb, x + bw / 2, base + 10, AJ_PX_TINY, i == 6 ? "今天" : aj_wday_names[wd], i == 6, AJ_T_INK, 15);
    }
    dashed(fb, r.x, gy, r.width);
}

static void months_chart(uint8_t* fb, EpdRect r, int32_t t) {
    int ty, tm, td;
    ajie_stats_civil(t, &ty, &tm, &td, NULL);
    int v[12], vmax = 60, mon[12];
    for (int i = 0; i < 12; i++) {
        int k = ty * 12 + (tm - 1) - (11 - i);
        int y = k / 12, m = k % 12 + 1;
        mon[i] = m;
        v[i] = 0;
        const int32_t d1 = ajie_stats_day_from_civil(y, m, 1);
        const int nd = i == 11 ? td : days_in_month(y, m);
        for (int d = 0; d < nd; d++) {
            int mm = ajie_stats_minutes_on(d1 + d);
            if (mm > 0) v[i] += mm;
        }
        if (v[i] > vmax) vmax = v[i];
    }
    const int base = r.y + r.height - 40, hmax = r.height - 40 - 40;
    const int cw = r.width / 12, bw = cw * 3 / 5;
    aj_fill(fb, (EpdRect){ r.x, base, r.width, 3 }, AJ_INK);
    for (int i = 0; i < 12; i++) {
        const int x = r.x + i * cw + (cw - bw) / 2;
        int h = v[i] * hmax / vmax;
        if (v[i] > 0 && h < 6) h = 6;
        if (h > 0) aj_round_fill(fb, (EpdRect){ x, base - h, bw, h }, aj_style() == 0 ? 0 : 6, AJ_INK);
        if (v[i] > 0) {
            char s[12];
            int tenths = (v[i] * 10 + 30) / 60;
            if (tenths >= 100 || tenths % 10 == 0) snprintf(s, sizeof(s), "%d", (tenths + 5) / 10);
            else snprintf(s, sizeof(s), "%d.%d", tenths / 10, tenths % 10);
            aj_text_center_t(fb, x + bw / 2, base - h - 32, AJ_PX_TINY, s, false, AJ_T_INK, 15);
        }
        char ml[12];
        snprintf(ml, sizeof(ml), "%d", mon[i]);
        aj_text_center_t(fb, x + bw / 2, base + 10, AJ_PX_TINY, ml, i == 11, AJ_T_INK, 15);
    }
}

static void more_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "更多统计", true, NULL);
    const int32_t t = ajie_stats_today();
    if (t < 0) {
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 40, AJ_PX_BODY, "联网对时后按天统计", false, AJ_T_INK, 15);
        return;
    }
    aj_stats_t st;
    ajie_stats_get(&st);
    int sum30 = 0;
    for (int i = 0; i < 30; i++) {
        int m = ajie_stats_minutes_on(t - i);
        if (m > 0) sum30 += m;
    }
    const int cw = (AJ_W - 2 * AJ_MARGIN - 28) / 3;
    int y = AJ_BODY_TOP + 14;
    char v[16];
    const char* u;
    aj_st_minutes(st.week_min, v, sizeof(v), &u);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN, y, cw, CARD_H }, "本周", v, u, NULL);
    aj_st_minutes(st.month_min, v, sizeof(v), &u);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN + cw + 14, y, cw, CARD_H }, "本月", v, u, NULL);
    snprintf(v, sizeof(v), "%d", (sum30 + 15) / 30);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN + 2 * (cw + 14), y, cw, CARD_H }, "近 30 天日均", v, "分钟", NULL);
    y += CARD_H + 28;
    char title[80];
    snprintf(title, sizeof(title), "最近 7 天（分钟，虚线为目标 %d）", st.goal_min);
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, title);
    week_chart(fb, (EpdRect){ AJ_MARGIN, y + 10, AJ_W - 2 * AJ_MARGIN, 370 }, t);
    y += 10 + 370 + 26;
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, "最近 12 个月（小时）");
    months_chart(fb, (EpdRect){ AJ_MARGIN, y + 10, AJ_W - 2 * AJ_MARGIN, AJ_H - 40 - y - 10 }, t);
}

static void more_enter(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(false); }
static void more_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t more_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) ctx->request_return = true;
    else if (ev->type == UI_GESTURE_TAP && ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) ctx->request_return = true;
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_stats_more = {
    .title = "更多统计",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = more_enter,
    .on_exit = more_exit,
    .render = more_render,
    .on_gesture = more_gesture,
};
