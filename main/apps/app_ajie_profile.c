/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * Profile scoring ported from CrossMux ReadingProfileActivity buildReadingProfileSummary (MIT).
 *
 * AJie 阅读档案：最近 7 天按习惯、稳定性、投入度、深度四轴打分，画成菱形雷达图加综合得分；
 * 上滑看每一轴的指标。评分公式移植自 CrossMux（MIT）。页码在 ctx->leaf。
 *
 * AJie reading profile: the last 7 days scored on habit, stability, engagement and depth, drawn as a
 * diamond radar with a total score; swipe up for each axis's metrics. Scoring ported from CrossMux
 * (MIT). The page lives in ctx->leaf.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define LAST_DAYS 7
#define RADAR_CX (AJ_W / 2)
#define RADAR_CY (AJ_BODY_TOP + 300)
#define RADAR_R 200

typedef struct {
    int total;
    int habit, stability, engagement, depth;
    int days_read, goal_days, goal_run, best_share;
    int sessions, per_day_tenths;
    int under10, mid, over30;
} profile_t;

static profile_t s_p;
static struct { int sessions, under10, mid, over30; } s_acc;

static int round_div(int a, int b) { return b > 0 ? (a + b / 2) / b : 0; }
static int clamp100(int v) { return v < 0 ? 0 : v > 100 ? 100 : v; }

static void count_session(const aj_session_t* e, void* user) {
    (void)user;
    if (!(e->flags & 1)) return;
    s_acc.sessions++;
    if (e->sec < 10 * 60) s_acc.under10++;
    else if (e->sec < 30 * 60) s_acc.mid++;
    else s_acc.over30++;
}

// 照 CrossMux buildReadingProfileSummary 算分。/ Scores as in CrossMux buildReadingProfileSummary.
static void build(void) {
    memset(&s_p, 0, sizeof(s_p));
    const int32_t t = ajie_stats_today();
    if (t < 0) return;
    const int goal = ajie_stats_goal_min();
    int mins[LAST_DAYS], week = 0, maxday = 0, run = 0;
    for (int i = 0; i < LAST_DAYS; i++) {
        int m = ajie_stats_minutes_on(t - (LAST_DAYS - 1) + i);
        mins[i] = m > 0 ? m : 0;
        week += mins[i];
        if (mins[i] > maxday) maxday = mins[i];
        if (mins[i] > 0) {
            s_p.days_read++;
            if (mins[i] >= goal) {
                s_p.goal_days++;
                if (++run > s_p.goal_run) s_p.goal_run = run;
            } else run = 0;
        } else run = 0;
    }
    if (week > 0) s_p.best_share = round_div(maxday * 100, week);
    memset(&s_acc, 0, sizeof(s_acc));
    ajie_stats_sessions_scan(t - (LAST_DAYS - 1), t, count_session, NULL);
    // 没有会话日志（老数据）时每个阅读日算一次。/ Without a session log (old data) count one session per reading day.
    if (s_acc.sessions == 0 && s_p.days_read > 0)
        for (int i = 0; i < LAST_DAYS; i++) {
            if (!mins[i]) continue;
            s_acc.sessions++;
            if (mins[i] < 10) s_acc.under10++;
            else if (mins[i] < 30) s_acc.mid++;
            else s_acc.over30++;
        }
    s_p.sessions = s_acc.sessions;
    if (s_p.days_read > 0) s_p.per_day_tenths = round_div(s_p.sessions * 10, s_p.days_read);
    if (s_p.sessions > 0) {
        s_p.under10 = round_div(s_acc.under10 * 100, s_p.sessions);
        s_p.mid = round_div(s_acc.mid * 100, s_p.sessions);
        if (s_p.under10 + s_p.mid > 100) {
            if (s_p.mid >= s_p.under10) s_p.mid = 100 - s_p.under10;
            else s_p.under10 = 100 - s_p.mid;
        }
        s_p.over30 = clamp100(100 - s_p.under10 - s_p.mid);
    }
    s_p.habit = clamp100(round_div(s_p.days_read * 65 + s_p.goal_days * 35, LAST_DAYS));
    const int streak_score = s_p.goal_days > 0 ? round_div(s_p.goal_run * 100, s_p.goal_days) : 0;
    int balance = 0;
    if (s_p.days_read > 1 && week > 0) {
        const double best = (double)maxday / week, ideal = 1.0 / s_p.days_read;
        balance = clamp100((int)((1.0 - (best - ideal) / (1.0 - ideal)) * 100.0 + 0.5));
    }
    s_p.stability = clamp100((streak_score + balance + 1) / 2);
    const int sessions_score = s_p.sessions * 10 > 100 ? 100 : s_p.sessions * 10;
    int per_day_score = s_p.days_read > 0 ? round_div(s_p.sessions * 100, s_p.days_read * 3) : 0;
    if (per_day_score > 100) per_day_score = 100;
    s_p.engagement = clamp100((sessions_score * 60 + per_day_score * 40 + 50) / 100);
    s_p.depth = clamp100(round_div(s_p.mid * 50 + s_p.over30 * 100, 100));
    s_p.total = clamp100((s_p.habit + s_p.stability + s_p.engagement + s_p.depth + 2) / 4);
}

/* ---- 雷达 / Radar ---- */

static void diamond(uint8_t* fb, int r, int w, uint8_t ink) {
    aj_line(fb, RADAR_CX, RADAR_CY - r, RADAR_CX + r, RADAR_CY, w, ink);
    aj_line(fb, RADAR_CX + r, RADAR_CY, RADAR_CX, RADAR_CY + r, w, ink);
    aj_line(fb, RADAR_CX, RADAR_CY + r, RADAR_CX - r, RADAR_CY, w, ink);
    aj_line(fb, RADAR_CX - r, RADAR_CY, RADAR_CX, RADAR_CY - r, w, ink);
}

// 扫描线填四边形。/ Scanline-fill a quadrilateral.
static void fill_quad(uint8_t* fb, const int* xs, const int* ys, uint8_t gray) {
    int y0 = ys[0], y1 = ys[0];
    for (int i = 1; i < 4; i++) { if (ys[i] < y0) y0 = ys[i]; if (ys[i] > y1) y1 = ys[i]; }
    for (int y = y0; y <= y1; y++) {
        int nx[4], n = 0;
        for (int i = 0, j = 3; i < 4; j = i++) {
            if ((ys[i] < y && ys[j] >= y) || (ys[j] < y && ys[i] >= y))
                nx[n++] = xs[i] + (y - ys[i]) * (xs[j] - xs[i]) / (ys[j] - ys[i]);
        }
        for (int a = 1; a < n; a++)
            for (int b = a; b > 0 && nx[b] < nx[b - 1]; b--) { int tmp = nx[b]; nx[b] = nx[b - 1]; nx[b - 1] = tmp; }
        for (int k = 0; k + 1 < n; k += 2) aj_fill(fb, (EpdRect){ nx[k], y, nx[k + 1] - nx[k] + 1, 1 }, gray);
    }
}

static void axis_label(uint8_t* fb, int x, int y, const char* name, int score, int align) {
    char s[12];
    snprintf(s, sizeof(s), "%d", score);
    const int nw = aj_text_w(AJ_PX_SMALL, name, true), sw = aj_text_w(AJ_PX_H2, s, true);
    const int w = nw > sw ? nw : sw;
    int lx = align < 0 ? x - w : align > 0 ? x : x - w / 2;
    aj_text_center_t(fb, lx + w / 2, y, AJ_PX_H2, s, true, AJ_T_INK, 15);
    aj_text_center_t(fb, lx + w / 2, y + AJ_PX_H2 + 4, AJ_PX_SMALL, name, false, AJ_T_INK, 15);
}

static void radar(uint8_t* fb) {
    for (int k = 1; k <= 3; k++) diamond(fb, RADAR_R * k / 4, 2, AJ_LINE);
    aj_line(fb, RADAR_CX, RADAR_CY - RADAR_R, RADAR_CX, RADAR_CY + RADAR_R, 2, AJ_LINE);
    aj_line(fb, RADAR_CX - RADAR_R, RADAR_CY, RADAR_CX + RADAR_R, RADAR_CY, 2, AJ_LINE);
    // 上习惯、右稳定性、下投入度、左深度。/ Top habit, right stability, bottom engagement, left depth.
    const int sc[4] = { s_p.habit, s_p.stability, s_p.engagement, s_p.depth };
    int r[4];
    for (int i = 0; i < 4; i++) r[i] = 6 + (RADAR_R - 6) * sc[i] / 100;
    const int xs[4] = { RADAR_CX, RADAR_CX + r[1], RADAR_CX, RADAR_CX - r[3] };
    const int ys[4] = { RADAR_CY - r[0], RADAR_CY, RADAR_CY + r[2], RADAR_CY };
    fill_quad(fb, xs, ys, 0x70);
    for (int i = 0; i < 4; i++) aj_line(fb, xs[i], ys[i], xs[(i + 1) % 4], ys[(i + 1) % 4], 5, AJ_INK);
    for (int i = 0; i < 4; i++) aj_round_fill(fb, (EpdRect){ xs[i] - 9, ys[i] - 9, 18, 18 }, 9, AJ_INK);
    diamond(fb, RADAR_R, 3, AJ_INK);
    axis_label(fb, RADAR_CX, RADAR_CY - RADAR_R - 94, "习惯", s_p.habit, 0);
    axis_label(fb, RADAR_CX, RADAR_CY + RADAR_R + 12, "投入度", s_p.engagement, 0);
    axis_label(fb, RADAR_CX + RADAR_R + 14, RADAR_CY - 44, "稳定性", s_p.stability, 1);
    axis_label(fb, RADAR_CX - RADAR_R - 14, RADAR_CY - 44, "深度", s_p.depth, -1);
}

/* ---- 页面 / Pages ---- */

static void page_overview(uint8_t* fb) {
    radar(fb);
    const int sh = aj_style() == 0 ? 6 : 0;
    EpdRect tc = { AJ_MARGIN, RADAR_CY + RADAR_R + 108, AJ_W - 2 * AJ_MARGIN, 124 };
    aj_card_dark(fb, tc);
    aj_text_t(fb, tc.x + 28, tc.y + 22, AJ_PX_SMALL, "综合得分", false, 15, 0);
    aj_text_t(fb, tc.x + 28, tc.y + 60, AJ_PX_TINY, "最近 7 天", false, 15, 0);
    char s[12];
    snprintf(s, sizeof(s), "%d", s_p.total);
    const int uw = aj_text_w(AJ_PX_BODY, "/ 100", false);
    aj_text_right_t(fb, tc.x + tc.width - sh - 28, tc.y + 52, AJ_PX_BODY, "/ 100", false, 15, 0);
    aj_text_right_t(fb, tc.x + tc.width - sh - 40 - uw, tc.y + 12, 80, s, true, 15, 0);
    const int cw = (AJ_W - 2 * AJ_MARGIN - 16) / 2, ch = 112;
    static const char* const names[4] = { "习惯", "稳定性", "投入度", "深度" };
    const int sc[4] = { s_p.habit, s_p.stability, s_p.engagement, s_p.depth };
    for (int i = 0; i < 4; i++) {
        EpdRect r = { AJ_MARGIN + (i % 2) * (cw + 16), tc.y + tc.height + 22 + (i / 2) * (ch + 16), cw, ch };
        aj_card(fb, r);
        aj_text_t(fb, r.x + 20, r.y + 18, AJ_PX_SMALL, names[i], false, AJ_T_INK, 15);
        char v[12];
        snprintf(v, sizeof(v), "%d", sc[i]);
        aj_text_right_t(fb, r.x + r.width - sh - 20, r.y + 8, AJ_PX_H2, v, true, AJ_T_INK, 15);
        aj_progress(fb, (EpdRect){ r.x + 20, r.y + r.height - sh - 34, r.width - sh - 40, 14 }, sc[i], AJ_LINE);
    }
}

static int section(uint8_t* fb, int y, const char* name, int score, int n, const char* const* labels, const char* const* values) {
    char t[32];
    snprintf(t, sizeof(t), "%s  %d", name, score);
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, t);
    const int gap = 14, cw = (AJ_W - 2 * AJ_MARGIN - (n - 1) * gap) / n;
    for (int i = 0; i < n; i++) aj_st_metric(fb, (EpdRect){ AJ_MARGIN + i * (cw + gap), y + 4, cw, 124 }, labels[i], values[i], "", NULL);
    return y + 4 + 124 + 30;
}

static void page_details(uint8_t* fb) {
    char a[32], b[32], c[32];
    int y = AJ_BODY_TOP + 14;
    snprintf(a, sizeof(a), "%d/7", s_p.days_read);
    snprintf(b, sizeof(b), "%d/7", s_p.goal_days);
    y = section(fb, y, "习惯", s_p.habit, 2, (const char* const[]){ "阅读天数", "达成目标" }, (const char* const[]){ a, b });
    snprintf(a, sizeof(a), "%d 天", s_p.goal_run);
    snprintf(b, sizeof(b), "%d%%", s_p.best_share);
    y = section(fb, y, "稳定性", s_p.stability, 2, (const char* const[]){ "目标连续", "最高单日占比" }, (const char* const[]){ a, b });
    snprintf(a, sizeof(a), "%d", s_p.sessions);
    if (s_p.per_day_tenths % 10) snprintf(b, sizeof(b), "%d.%d", s_p.per_day_tenths / 10, s_p.per_day_tenths % 10);
    else snprintf(b, sizeof(b), "%d", s_p.per_day_tenths / 10);
    y = section(fb, y, "投入度", s_p.engagement, 2, (const char* const[]){ "阅读次数", "每个阅读日" }, (const char* const[]){ a, b });
    snprintf(a, sizeof(a), "%d%%", s_p.under10);
    snprintf(b, sizeof(b), "%d%%", s_p.mid);
    snprintf(c, sizeof(c), "%d%%", s_p.over30);
    section(fb, y, "深度", s_p.depth, 3, (const char* const[]){ "不到 10 分钟", "10-29 分钟", "30 分钟以上" }, (const char* const[]){ a, b, c });
}

static void profile_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "阅读档案", true, NULL);
    if (ajie_stats_today() < 0) {
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 40, AJ_PX_BODY, "联网对时后按天统计", false, AJ_T_INK, 15);
        return;
    }
    if (ctx->leaf < 0 || ctx->leaf > 1) ctx->leaf = 0;
    if (ctx->leaf == 0) page_overview(fb);
    else page_details(fb);
    aj_dots(fb, AJ_W / 2, AJ_H - 46, 2, ctx->leaf);
}

static void profile_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    build();
    ctx->leaf = 0;
}

static void profile_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t profile_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type == UI_GESTURE_SWIPE_U && ctx->leaf == 0) { ctx->leaf = 1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && ctx->leaf == 1) { ctx->leaf = 0; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_TAP && ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) ctx->request_return = true;
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_profile = {
    .title = "阅读档案",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = profile_enter,
    .on_exit = profile_exit,
    .render = profile_render,
    .on_gesture = profile_gesture,
};
