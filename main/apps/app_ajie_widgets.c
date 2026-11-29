/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 小组件页（首页往右滑进入）：四页，上下滑切换，右边竖排页点。首页已经有大时钟，这里不再放时钟。
 * 第一页：今日目标环、阅读统计、热力图、今日诗词；第二页：天气与倒数日、月历、本周柱状图；
 * 第三页：世界时钟、日出日落、月相；第四页：时间进度、节气节日、设备、下一个成就。
 * 点组件进对应页面（统计、天气、倒数日、万年历、存储卡、成就）。
 *
 * AJie widgets page (swipe right from home): four pages switched by vertical swipes, with vertical
 * page dots on the right. Home already has the big clock, so there is none here. Page one: today's
 * goal ring, reading stats, heatmap, today's poem. Page two: weather and countdown, calendar, weekly
 * bars. Page three: world clock, sunrise and sunset, moon phase. Page four: time progress, terms and
 * festivals, device, next achievement. Tapping a widget opens its page (statistics, weather,
 * countdowns, calendar, storage, achievements).
 */
#include <math.h>
#include <stdio.h>

#include "ajie_common.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "ajie_widgets_extra.h"
#include "app.h"
#include "read_pico_pmu.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define PAGES 4

extern const app_desc_t app_ajie_calendar;
extern const app_desc_t app_ajie_achievements;

static int s_page;
typedef struct { EpdRect r; const app_desc_t* app; } whit_t;
static whit_t s_hits[8];
static int s_hit_n;
static int s_last_minute = -1;
static int64_t s_last_ms;

static EpdRect card(uint8_t* fb, int y, int h) {
    EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, h };
    aj_card(fb, r);
    return r;
}

static void hit(EpdRect r, const app_desc_t* app) {
    if (s_hit_n < (int)(sizeof(s_hits) / sizeof(s_hits[0]))) s_hits[s_hit_n++] = (whit_t){ r, app };
}

// 组件内容区：卡片内缩 28px（右下多留投影）。/ Widget content area: 28px inset (extra for the shadow).
static EpdRect inner(EpdRect c) { return (EpdRect){ c.x + 28, c.y + 24, c.width - 62, c.height - 52 }; }

// 右边竖排页点：当前页是竖条。/ Vertical page dots on the right; the current page is a tall bar.
static void vdots(uint8_t* fb, int x, int cy, int n, int active) {
    const int gap = 24;
    int y = cy - (n - 1) * gap / 2;
    for (int i = 0; i < n; i++, y += gap) {
        if (i == active) aj_fill(fb, (EpdRect){ x - 5, y - 12, 10, 24 }, AJ_INK);
        else aj_round_stroke(fb, (EpdRect){ x - 6, y - 6, 12, 12 }, 0, 2, AJ_INK);
    }
}

static void title(uint8_t* fb, EpdRect c, const char* t) {
    aj_text_t(fb, c.x + 28, c.y + 22, AJ_PX_TINY, t, false, AJ_T_HINT, 15);
}

// 进度环：从 12 点顺时针，pct 0–100。/ Progress ring clockwise from 12 o'clock, pct 0-100.
static void ring(uint8_t* fb, int cx, int cy, int r, int w, int pct) {
    const float lim = (pct > 100 ? 100 : pct) * 0.01f * 6.2831853f;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            const int d2 = dx * dx + dy * dy;
            if (d2 > r * r || d2 < (r - w) * (r - w)) continue;
            float a = atan2f((float)dx, (float)-dy);
            if (a < 0) a += 6.2831853f;
            const bool on = a <= lim;
            // 未完成部分只画细的内沿线，保持纯黑白。/ The unfinished part is a thin inner line, black and white only.
            if (on || d2 < (r - w + 3) * (r - w + 3)) aj_fill(fb, (EpdRect){ cx + dx, cy + dy, 1, 1 }, AJ_INK);
        }
    }
}

static void goal_card(uint8_t* fb, EpdRect c) {
    aj_stats_t st;
    ajie_stats_get(&st);
    const int goal = st.goal_min > 0 ? st.goal_min : 30;
    const int pct = st.today_min * 100 / goal;
    const int rr = 86, cx = c.x + c.width - 40 - rr, cy = c.y + c.height / 2 + 2;
    ring(fb, cx, cy, rr, 16, pct);
    char v[16];
    snprintf(v, sizeof(v), "%d%%", pct > 999 ? 999 : pct);
    aj_text_center_t(fb, cx, cy - AJ_PX_H2 / 2 - 4, AJ_PX_H2, v, true, AJ_T_INK, 15);
    title(fb, c, st.goal_met ? "今日目标 · 已达成" : "今日目标");
    snprintf(v, sizeof(v), "%d", st.today_min);
    aj_text_t(fb, c.x + 28, c.y + 62, 96, v, true, AJ_T_INK, 15);
    char u[32];
    snprintf(u, sizeof(u), "/ %d 分钟", goal);
    aj_text_t(fb, c.x + 40 + aj_text_w(96, v, true), c.y + 62 + 96 - AJ_PX_BODY - 10, AJ_PX_BODY, u, false, AJ_T_INK, 15);
    char line[64];
    if (st.goal_streak > 0) snprintf(line, sizeof(line), "目标连续 %d 天 · 阅读连续 %d 天", st.goal_streak, st.streak);
    else snprintf(line, sizeof(line), "阅读连续 %d 天 · 最长 %d 天", st.streak, st.best_streak);
    aj_text_t(fb, c.x + 28, c.y + c.height - 28 - AJ_PX_TINY, AJ_PX_TINY, line, false, AJ_T_INK, 15);
}

static void widgets_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    s_hit_n = 0;
    if (s_page == 0) {
        EpdRect g = card(fb, 72, 250);
        goal_card(fb, g);
        EpdRect c = card(fb, 342, 150);
        aj_w_stats_strip(fb, (EpdRect){ c.x + 28, c.y + 26, c.width - 56, 110 }, AJ_WHITE);
        EpdRect h = card(fb, 512, 300);
        title(fb, h, "最近 20 周");
        aj_w_heatmap(fb, (EpdRect){ h.x + 24, h.y + 56, h.width - 48, 230 }, 20, AJ_WHITE);
        hit((EpdRect){ g.x, g.y, g.width, h.y + h.height - g.y }, &app_ajie_stats);
        EpdRect p = card(fb, 832, 304);
        title(fb, p, "今日诗词");
        aj_w_poem(fb, (EpdRect){ p.x + 28, p.y + 66, p.width - 56, p.height - 80 }, AJ_WHITE);
    } else if (s_page == 1) {
        EpdRect w = card(fb, 72, 196);
        aj_w_weather(fb, (EpdRect){ w.x + 24, w.y + 24, w.width - 54, w.height - 40 });
        EpdRect k = card(fb, 288, 170);
        aj_w_countdown(fb, (EpdRect){ k.x + 28, k.y + 14, k.width - 62, k.height - 30 });
        hit(w, &app_ajie_weather);
        hit(k, &app_ajie_countdown);
        EpdRect c = card(fb, 478, 460);
        aj_w_calendar(fb, (EpdRect){ c.x + 28, c.y + 24, c.width - 56, c.height - 36 }, AJ_WHITE);
        EpdRect b = card(fb, 958, 216);
        title(fb, b, "最近 7 天（分钟）");
        aj_w_week_bars(fb, (EpdRect){ b.x + 20, b.y + 56, b.width - 40, b.height - 70 }, AJ_WHITE);
        hit(b, &app_ajie_stats);
    } else if (s_page == 2) {
        EpdRect w = card(fb, 72, 330);
        aj_w_world_clock(fb, inner(w));
        EpdRect s = card(fb, 422, 330);
        aj_w_sun(fb, inner(s));
        hit(s, &app_ajie_weather);
        EpdRect m = card(fb, 772, 330);
        aj_w_moon(fb, inner(m));
        hit(m, &app_ajie_calendar);
    } else {
        EpdRect p = card(fb, 72, 270);
        aj_w_time_progress(fb, inner(p));
        hit(p, &app_ajie_calendar);
        EpdRect t = card(fb, 362, 260);
        aj_w_terms(fb, inner(t));
        hit(t, &app_ajie_calendar);
        EpdRect d = card(fb, 642, 240);
        aj_w_device(fb, inner(d));
        hit(d, &app_sd);
        EpdRect a = card(fb, 902, 262);
        aj_w_next_achievement(fb, inner(a));
        hit(a, &app_ajie_achievements);
    }
    vdots(fb, AJ_W - 16, AJ_H / 2, PAGES, s_page);
    aj_dots(fb, AJ_W / 2, AJ_H - 26, 3, 0);  // 小组件 · 首页 · 书架 / widgets · home · shelf
    aj_text_right_t(fb, AJ_W - AJ_MARGIN, AJ_H - 40, AJ_PX_TINY - 2, s_page + 1 < PAGES ? "上滑更多" : "下滑返回", false, AJ_T_INK, 15);
}

static void widgets_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (read_pico_pmu_ready()) read_pico_pmu_refresh();
    s_last_minute = -1;
}

static void widgets_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t widgets_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_L) { ctx->request_app = &app_ajie_home; return APP_REDRAW_NONE; }
    if (ev->type == UI_GESTURE_SWIPE_U && s_page + 1 < PAGES) { s_page++; s_last_minute = -1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_page > 0) { s_page--; s_last_minute = -1; return APP_REDRAW_PAGE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    for (int i = 0; i < s_hit_n; i++) {
        if (ui_rect_hit(s_hits[i].r, ev->x0, ev->y0)) { ctx->request_app = s_hits[i].app; break; }
    }
    return APP_REDRAW_NONE;
}

// 第一页（今日分钟数）和第三页（世界时钟）跨分钟重画。/ Pages one (today's minutes) and three (world clock) redraw when the minute changes.
static app_redraw_t widgets_tick(app_ctx_t* ctx) {
    if ((s_page != 0 && s_page != 2) || ctx->now_ms - s_last_ms < 5000 || (ctx->touch && ctx->touch->touched)) return APP_REDRAW_NONE;
    s_last_ms = ctx->now_ms;
    int y, mo, d, wd, h, mi;
    int m = aj_local_time(&y, &mo, &d, &wd, &h, &mi) ? h * 60 + mi : -1;
    if (m == s_last_minute) return APP_REDRAW_NONE;
    bool first = s_last_minute == -1;
    s_last_minute = m;
    return first ? APP_REDRAW_NONE : APP_REDRAW_PAGE;
}

AJ_NAV_KEYS_V(widgets, widgets_gesture)
AJ_NAV_POWER_V(widgets, widgets_gesture, true)

const app_desc_t app_ajie_widgets = {
    .nav_keys = true,
    .on_key = widgets_key,
    .wants_power_clicks = widgets_pwant,
    .on_power_click = widgets_pclick,
    .title = "小组件 Widgets",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = widgets_enter,
    .on_exit = widgets_exit,
    .render = widgets_render,
    .on_gesture = widgets_gesture,
    .on_tick = widgets_tick,
};
