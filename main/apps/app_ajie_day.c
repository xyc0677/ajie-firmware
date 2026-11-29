/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 某一天的阅读：总时长、书籍数、阅读次数，读得最多的一本，以及当天读过的书（按时长排）。
 * 点一本看书籍统计。上下滑翻页（页码在 ctx->leaf）。版式参考 CrossMux ReadingDayDetailActivity（MIT）。
 *
 * AJie reading on one day: total time, books, sessions, the most-read book and every book read that
 * day by time. Tap one for its statistics. Swipe up/down to page (page in ctx->leaf). Layout after
 * CrossMux ReadingDayDetailActivity (MIT).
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

extern const app_desc_t app_ajie_stats_book;

#define DAY_BOOKS 24
#define CARD_H 136
#define TOP_H 84
#define ROW_H 118
#define COVER_W 64
#define COVER_H 90
#define FIRST_ROWS 5
#define MORE_ROWS 7

static struct { uint32_t hash, sec; } s_rows[DAY_BOOKS];
static int s_n, s_sessions;
static bool s_cover_pending;

static void collect(const aj_session_t* e, void* user) {
    (void)user;
    s_sessions += (e->flags & 1) ? 1 : 0;
    for (int i = 0; i < s_n; i++)
        if (s_rows[i].hash == e->hash) { s_rows[i].sec += e->sec; return; }
    if (s_n < DAY_BOOKS) { s_rows[s_n].hash = e->hash; s_rows[s_n].sec = e->sec; s_n++; }
}

static void load(void) {
    s_n = s_sessions = 0;
    int32_t day = ajie_stats_focus_day();
    if (day < 0) return;
    ajie_stats_sessions_scan(day, day, collect, NULL);
    // 按时长从多到少。/ Most time first.
    for (int i = 1; i < s_n; i++)
        for (int j = i; j > 0 && s_rows[j].sec > s_rows[j - 1].sec; j--) {
            uint32_t h = s_rows[j].hash, s = s_rows[j].sec;
            s_rows[j] = s_rows[j - 1];
            s_rows[j - 1].hash = h;
            s_rows[j - 1].sec = s;
        }
}

static const char* title_of(uint32_t k) {
    const aj_book_stat_t* b = ajie_stats_book_find(k);
    return b && b->title[0] ? b->title : "未知书籍";
}

static int page_count(void) { return s_n <= FIRST_ROWS ? 1 : 1 + (s_n - FIRST_ROWS + MORE_ROWS - 1) / MORE_ROWS; }

static int list_top(int page) {
    return page == 0 ? AJ_BODY_TOP + 14 + CARD_H + 20 + TOP_H + 24 : AJ_BODY_TOP + 14;
}

static int title_h(void) { return aj_style() == 0 ? 54 : AJ_PX_SMALL + 20; }

static void page_range(int page, int* first, int* count) {
    *first = page == 0 ? 0 : FIRST_ROWS + (page - 1) * MORE_ROWS;
    *count = page == 0 ? FIRST_ROWS : MORE_ROWS;
}

static void day_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    s_cover_pending = false;
    const int32_t day = ajie_stats_focus_day();
    char date[64] = "";
    if (day >= 0) {
        int y, m, d, wd;
        ajie_stats_civil(day, &y, &m, &d, &wd);
        snprintf(date, sizeof(date), "%d月%d日 周%s", m, d, aj_wday_names[wd]);
    }
    aj_header(fb, "阅读日", true, date);
    if (ctx->leaf < 0 || ctx->leaf >= page_count()) ctx->leaf = 0;
    const int page = ctx->leaf;
    const int mins = day >= 0 ? ajie_stats_minutes_on(day) : -1;
    if (page == 0) {
        const int cw = (AJ_W - 2 * AJ_MARGIN - 28) / 3;
        const int y = AJ_BODY_TOP + 14;
        char v[16];
        const char* u;
        aj_st_minutes(mins, v, sizeof(v), &u);
        aj_st_metric(fb, (EpdRect){ AJ_MARGIN, y, cw, CARD_H }, "总时长", v, u, NULL);
        snprintf(v, sizeof(v), "%d", s_n);
        aj_st_metric(fb, (EpdRect){ AJ_MARGIN + cw + 14, y, cw, CARD_H }, "阅读书籍", v, "本", NULL);
        snprintf(v, sizeof(v), "%d", s_sessions);
        aj_st_metric(fb, (EpdRect){ AJ_MARGIN + 2 * (cw + 14), y, cw, CARD_H }, "阅读次数", v, "次", NULL);
        EpdRect top = { AJ_MARGIN, y + CARD_H + 20, AJ_W - 2 * AJ_MARGIN, TOP_H };
        aj_card_dark(fb, top);
        const int sh = aj_style() == 0 ? 6 : 0;
        const int ty = top.y + (top.height - sh - AJ_PX_BODY) / 2 - 4;
        aj_text_t(fb, top.x + 24, ty + 4, AJ_PX_SMALL, "读得最多", false, 15, 0);
        if (s_n) {
            char t[32];
            aj_fmt_minutes(t, sizeof(t), (int)(s_rows[0].sec / 60));
            const int tw = aj_text_w(AJ_PX_SMALL, t, false);
            aj_text_right_t(fb, top.x + top.width - sh - 24, ty + 4, AJ_PX_SMALL, t, false, 15, 0);
            const int x = top.x + 24 + aj_text_w(AJ_PX_SMALL, "读得最多", false) + 24;
            aj_text_fit_t(fb, x, ty, top.x + top.width - sh - 48 - tw - x, AJ_PX_BODY, title_of(s_rows[0].hash), true, 15, 0);
        } else {
            aj_text_right_t(fb, top.x + top.width - sh - 24, ty + 4, AJ_PX_SMALL, "—", false, 15, 0);
        }
    }
    int y = list_top(page);
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, "当天书目");
    if (s_n == 0) {
        aj_text_center_t(fb, AJ_W / 2, y + 60, AJ_PX_BODY, mins > 0 ? "这一天没有书目记录" : "这一天没有阅读记录", false, AJ_T_INK, 15);
        return;
    }
    uint32_t total = 0;
    for (int i = 0; i < s_n; i++) total += s_rows[i].sec;
    int first, count;
    page_range(page, &first, &count);
    for (int i = 0; i < count && first + i < s_n; i++) {
        const int k = first + i, ry = y + i * ROW_H;
        const char* title = title_of(s_rows[k].hash);
        if (aj_st_cover(fb, (EpdRect){ AJ_MARGIN, ry + (ROW_H - COVER_H) / 2, COVER_W, COVER_H }, s_rows[k].hash, title))
            s_cover_pending = true;
        const int x = AJ_MARGIN + COVER_W + 22, w = AJ_W - AJ_MARGIN - 40 - x;
        aj_text_fit_t(fb, x, ry + 16, w, AJ_PX_BODY, title, true, AJ_T_INK, 15);
        char t[32], line[48];
        aj_fmt_minutes(t, sizeof(t), (int)((s_rows[k].sec + 30) / 60));
        const int share = total ? (int)(s_rows[k].sec * 100 / total) : 0;
        snprintf(line, sizeof(line), "%s  ·  %d%%", t, share);
        aj_text_t(fb, x, ry + 58, AJ_PX_TINY, line, false, AJ_T_INK, 15);
        aj_progress(fb, (EpdRect){ x, ry + 92, w, 10 }, share, AJ_LINE);
        aj_icon(fb, AJ_W - AJ_MARGIN - 30, ry + ROW_H / 2 - 20, AJ_ICON_CHEVRON, 40, AJ_INK, AJ_WHITE);
        if (i < count - 1 && k < s_n - 1) aj_fill(fb, (EpdRect){ x, ry + ROW_H - 1, AJ_W - AJ_MARGIN - x, 2 }, AJ_INK);
    }
    aj_dots(fb, AJ_W / 2, AJ_H - 46, page_count(), page);
}

static void day_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    ajie_stats_books_load();
    load();
    ctx->leaf = 0;
}

static void day_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t day_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type == UI_GESTURE_SWIPE_U && ctx->leaf + 1 < page_count()) { ctx->leaf++; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && ctx->leaf > 0) { ctx->leaf--; return APP_REDRAW_PAGE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    int first, count;
    page_range(ctx->leaf, &first, &count);
    const int y = list_top(ctx->leaf) + title_h();
    if (ev->y0 < y || ev->y0 >= y + count * ROW_H) return APP_REDRAW_NONE;
    const int k = first + (ev->y0 - y) / ROW_H;
    if (k < s_n && ajie_stats_book_find(s_rows[k].hash)) {
        ajie_stats_set_focus_book(s_rows[k].hash);
        ctx->request_app = &app_ajie_stats_book;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t day_tick(app_ctx_t* ctx) {
    if (!s_cover_pending) return APP_REDRAW_NONE;
    int first, count;
    page_range(ctx->leaf, &first, &count);
    for (int i = 0; i < count && first + i < s_n; i++) {
        int idx = aj_st_library_index(s_rows[first + i].hash);
        if (idx >= 0 && ajie_cover_prepare(idx)) return APP_REDRAW_PAGE;
    }
    s_cover_pending = false;
    return APP_REDRAW_NONE;
}

AJ_NAV_KEYS_V(day, day_gesture)
AJ_NAV_POWER_V(day, day_gesture, page_count() > 1)

const app_desc_t app_ajie_day = {
    .nav_keys = true,
    .on_key = day_key,
    .wants_power_clicks = day_pwant,
    .on_power_click = day_pclick,
    .title = "阅读日",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = day_enter,
    .on_exit = day_exit,
    .render = day_render,
    .on_gesture = day_gesture,
    .on_tick = day_tick,
};
