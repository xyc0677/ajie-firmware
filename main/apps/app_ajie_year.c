/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 年度阅读报告页：一张方块风格的纯黑白报告——今年读完几本（对年度目标的进度条）、总时长、读书天数、最长连续、
 * 每月柱状图、最爱的作者和分类、最长的一次阅读。“保存报告图”把这张报告（去掉状态栏和按钮）存成屏幕截图
 * （/sdcard/screenshots，传书网页「阅读 → 统计」里也能直接生成同样的报告图下载）。“目标”键在 6/12/24/36/52 本之间轮换。
 *
 * AJie year-in-reading page: a pure black-and-white blocks-style report - books finished against the year goal (progress
 * bar), total time, reading days, longest streak, a monthly bar chart, favourite author and category, and the longest
 * session. "Save report image" stores this report (without the status bar and buttons) as a screenshot
 * (/sdcard/screenshots; the transfer page's Reading > Stats also builds the same report image for download). The Goal
 * button cycles 6/12/24/36/52 books.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_i18n.h"
#include "ajie_common.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "ajie_year.h"
#include "app.h"
#include "esp_err.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

esp_err_t aj_rx_screenshot(const uint8_t* fb, char* out_name, size_t n);  // ajie_reader_extras.c

#define PX AJ_MARGIN
#define PY 132
#define PW (AJ_W - 2 * AJ_MARGIN)
#define PH 960
#define PAD 28

static aj_year_t s_y;
static bool s_clean;  ///< 存图时去掉状态栏和按钮 / While saving: no status bar or buttons
static char s_msg[96];

static EpdRect poster_rect(void) { return (EpdRect){ PX, PY, PW, PH }; }
static EpdRect goal_btn(void) { return (EpdRect){ PX, PY + PH + 18, (PW - 20) / 3, 84 }; }
static EpdRect save_btn(void) { return (EpdRect){ PX + (PW - 20) / 3 + 20, PY + PH + 18, PW - (PW - 20) / 3 - 20, 84 }; }

// 纯黑白进度条：黑框 + 实心填充。/ Pure black-and-white progress bar: a black frame with a solid fill.
static void bw_bar(uint8_t* fb, EpdRect r, int pct) {
    if (pct > 100) pct = 100;
    aj_fill(fb, r, AJ_INK);
    aj_fill(fb, (EpdRect){ r.x + 4, r.y + 4, r.width - 8, r.height - 8 }, AJ_WHITE);
    const int w = (r.width - 16) * pct / 100;
    if (w > 0) aj_fill(fb, (EpdRect){ r.x + 8, r.y + 8, w, r.height - 16 }, AJ_INK);
}

static void draw_months(uint8_t* fb, EpdRect r) {
    aj_text_t(fb, r.x, r.y, AJ_PX_SMALL, "每月阅读（分钟）", true, AJ_T_INK, 15);
    int peak = 0, pm = -1;
    for (int m = 0; m < 12; m++) if (s_y.month_min[m] > peak) { peak = s_y.month_min[m]; pm = m; }
    const int top = r.y + 64, h = r.height - 64 - 40, base = top + h;
    const int cw = r.width / 12, bw = cw - 10;
    for (int m = 0; m < 12; m++) {
        const int x = r.x + m * cw + 5;
        int bh = peak ? s_y.month_min[m] * h / peak : 0;
        if (s_y.month_min[m] > 0 && bh < 6) bh = 6;
        if (bh > 0) aj_fill(fb, (EpdRect){ x, base - bh, bw, bh }, AJ_INK);
        else aj_fill(fb, (EpdRect){ x, base - 3, bw, 3 }, AJ_INK);
        char t[8];
        snprintf(t, sizeof(t), "%d", m + 1);
        aj_text_center_t(fb, x + bw / 2, base + 12, AJ_PX_TINY, t, m == pm, AJ_T_INK, 15);
    }
    aj_fill(fb, (EpdRect){ r.x, base, r.width, 3 }, AJ_INK);
    if (pm >= 0) {
        char t[48];
        snprintf(t, sizeof(t), aj_tr("%d 月最多 · %d 分钟"), pm + 1, peak);
        aj_text_right_t(fb, r.x + r.width, r.y + 4, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    }
}

// 一行：粗标签 + 值。/ One row: a bold label and a value.
static int info_row(uint8_t* fb, int x, int y, int w, const char* k, const char* v, const char* sub) {
    aj_text_t(fb, x, y, AJ_PX_TINY, k, true, AJ_T_INK, 15);
    aj_text_fit_t(fb, x + 150, y - 6, w - 150, AJ_PX_BODY, v, true, AJ_T_INK, 15);
    if (sub && sub[0]) aj_text_fit_t(fb, x + 150, y + 34, w - 150, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
    return sub && sub[0] ? 78 : 58;
}

static void draw_poster(uint8_t* fb) {
    const EpdRect p = poster_rect();
    aj_fill(fb, p, AJ_INK);
    aj_fill(fb, (EpdRect){ p.x + 5, p.y + 5, p.width - 10, p.height - 10 }, AJ_WHITE);
    const int x = p.x + PAD, w = p.width - 2 * PAD;
    int y = p.y + PAD;
    if (!s_y.dated) {
        aj_text_center_t(fb, p.x + p.width / 2, p.y + p.height / 2 - 40, AJ_PX_H2, "联网对时后才能生成年度报告", true, AJ_T_INK, 15);
        return;
    }
    // 标题：黑底白字一条。/ Title: a black bar with white text.
    char t[64], v[32], u[32];
    aj_fill(fb, (EpdRect){ x, y, w, 68 }, AJ_INK);
    snprintf(t, sizeof(t), aj_tr("%d 年 · 阅读报告"), s_y.year);
    aj_text_t(fb, x + 24, y + 8, AJ_PX_H1, t, true, 15, 0);
    y += 68 + 18;
    // 今年读完几本 + 年度目标进度。/ Books finished this year against the goal.
    snprintf(v, sizeof(v), "%d", s_y.finished);
    aj_text_t(fb, x, y, 108, v, true, AJ_T_INK, 15);
    const int nx = x + aj_text_w(108, v, true) + 14;
    aj_text_t(fb, nx, y + 52, AJ_PX_H2, "本读完", true, AJ_T_INK, 15);
    snprintf(t, sizeof(t), aj_tr("年度目标 %d 本"), s_y.goal);
    aj_text_right_t(fb, x + w, y + 12, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
    const int pct = s_y.goal > 0 ? s_y.finished * 100 / s_y.goal : 0;
    snprintf(t, sizeof(t), s_y.finished >= s_y.goal ? aj_tr("目标达成") : aj_tr("完成 %d%%"), pct);
    aj_text_right_t(fb, x + w, y + 54, AJ_PX_SMALL, t, true, AJ_T_INK, 15);
    y += 112;
    bw_bar(fb, (EpdRect){ x, y, w, 32 }, pct);
    y += 32 + 20;
    // 三块数字。/ Three number blocks.
    const int bwid = (w - 2 * 14) / 3, bh = 114;
    const char* unit;
    aj_st_minutes(s_y.total_min, v, sizeof(v), &unit);
    aj_st_metric(fb, (EpdRect){ x, y, bwid, bh }, "总时长", v, unit, NULL);
    snprintf(u, sizeof(u), "%d", s_y.read_days);
    aj_st_metric(fb, (EpdRect){ x + bwid + 14, y, bwid, bh }, "读书天数", u, "天", NULL);
    snprintf(u, sizeof(u), "%d", s_y.best_streak);
    aj_st_metric(fb, (EpdRect){ x + 2 * (bwid + 14), y, bwid, bh }, "最长连续", u, "天", NULL);
    y += bh + 20;
    // 每月柱状图。/ Monthly bars.
    draw_months(fb, (EpdRect){ x, y, w, 222 });
    y += 222 + 16;
    aj_fill(fb, (EpdRect){ x, y, w, 4 }, AJ_INK);
    y += 18;
    // 最爱与最长。/ Favourites and the longest session.
    char sub[96];
    if (s_y.fav_author[0]) { snprintf(sub, sizeof(sub), aj_tr("读了 %d 分钟"), s_y.fav_author_min); y += info_row(fb, x, y, w, "最爱作者", s_y.fav_author, sub); }
    else y += info_row(fb, x, y, w, "最爱作者", "—", NULL);
    if (s_y.fav_cat[0]) { snprintf(sub, sizeof(sub), aj_tr("读了 %d 分钟"), s_y.fav_cat_min); y += info_row(fb, x, y, w, "最爱分类", s_y.fav_cat, sub); }
    else y += info_row(fb, x, y, w, "最爱分类", "—", NULL);
    if (s_y.longest_min > 0) {
        char d[24], line[48];
        aj_st_date(d, sizeof(d), s_y.longest_day, false);
        snprintf(line, sizeof(line), aj_tr("%d 分钟 · %s"), s_y.longest_min, d);
        info_row(fb, x, y, w, "最长一次", line, s_y.longest_title);
    } else info_row(fb, x, y, w, "最长一次", "—", NULL);
    aj_text_right_t(fb, p.x + p.width - PAD, p.y + p.height - PAD - 18, AJ_PX_TINY, "AJie · 小纸", true, AJ_T_INK, 15);
}

static void year_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    if (!s_clean) {
        aj_status_bar(fb, true);
        aj_header(fb, "年度阅读报告", true, NULL);
    }
    draw_poster(fb);
    if (s_clean) return;
    char g[32];
    snprintf(g, sizeof(g), aj_tr("目标 %d 本"), s_y.goal);
    aj_button(fb, goal_btn(), g, false);
    aj_button(fb, save_btn(), "保存报告图", true);
    if (s_msg[0]) ajie_toast_draw(fb, s_msg);
}

static void year_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    ajie_stats_books_load();
    ajie_year_compute(&s_y);
    s_msg[0] = 0;
    s_clean = false;
}

static void year_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t year_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (s_msg[0]) { s_msg[0] = 0; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(goal_btn(), ev->x0, ev->y0)) {
        ajie_stats_cycle_year_goal();
        s_y.goal = ajie_stats_year_goal();
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(save_btn(), ev->x0, ev->y0)) {
        if (!s_y.dated) { snprintf(s_msg, sizeof(s_msg), "联网对时后才能保存"); return APP_REDRAW_PAGE; }
        // 去掉状态栏和按钮再存，存完恢复。/ Save without the status bar and buttons, then restore.
        s_clean = true;
        year_render(ctx, ctx->fb);
        s_clean = false;
        char name[64] = "";
        const esp_err_t err = aj_rx_screenshot(ctx->fb, name, sizeof(name));
        if (err == ESP_OK) snprintf(s_msg, sizeof(s_msg), aj_tr("已保存：screenshots/%s"), name);
        else snprintf(s_msg, sizeof(s_msg), "保存失败，请检查存储卡");
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_year = {
    .title = "年度报告",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = year_enter,
    .on_exit = year_exit,
    .render = year_render,
    .on_gesture = year_gesture,
};
