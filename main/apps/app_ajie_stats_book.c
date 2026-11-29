/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 单本书的阅读统计：封面、当前进度、六张卡（阅读时长、阅读次数、预计剩余、上次阅读、首次、最近），
 * 书在书库里时可以继续阅读。剩余时间 = 剩余进度 × 每 1% 平均用时。版式参考 CrossMux ReadingStatsDetailActivity（MIT）。
 *
 * AJie per-book statistics: cover, current progress and six cards (time, sessions, time left, last
 * session, first and last day); continue reading when the book is in the library. Time left =
 * remaining percent × average minutes per percent. Layout after CrossMux ReadingStatsDetailActivity (MIT).
 */
#include <stdio.h>

#include "ajie_i18n.h"
#include "ajie_common.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define BIG_W 180
#define BIG_H 252
#define CARD_H 136
#define GAP 16

static bool s_pending;

static EpdRect cover_rect(void) { return (EpdRect){ AJ_MARGIN, AJ_BODY_TOP + 20, BIG_W, BIG_H }; }

static EpdRect open_rect(void) {
    return (EpdRect){ AJ_MARGIN, AJ_BODY_TOP + 20 + BIG_H + 30 + 3 * CARD_H + 2 * GAP + 32, AJ_W - 2 * AJ_MARGIN, 92 };
}

static void card(uint8_t* fb, int col, int row, const char* label, const char* value, const char* unit) {
    const int w = (AJ_W - 2 * AJ_MARGIN - GAP) / 2;
    const int y = AJ_BODY_TOP + 20 + BIG_H + 30 + row * (CARD_H + GAP);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN + col * (w + GAP), y, w, CARD_H }, label, value, unit, NULL);
}

// 近 30 天每天读这本书的分钟：纯黑白柱状图，最高的一天标在右上。
// Minutes on this book per day over the last 30 days: a pure black-and-white bar chart; the peak is noted top right.
#define CURVE_DAYS 30
static void draw_curve(uint8_t* fb, uint32_t hash, int y) {
    uint16_t m[CURVE_DAYS] = {0};
    const int total = ajie_stats_book_days(hash, CURVE_DAYS, m);
    aj_text_t(fb, AJ_MARGIN, y, AJ_PX_SMALL, "近 30 天", true, AJ_T_INK, 15);
    if (total < 0) { aj_text_right_t(fb, AJ_W - AJ_MARGIN, y + 4, AJ_PX_TINY, "时间未对，暂无曲线", false, AJ_T_INK, 15); return; }
    int peak = 0;
    for (int i = 0; i < CURVE_DAYS; i++) if (m[i] > peak) peak = m[i];
    char t[48];
    snprintf(t, sizeof(t), aj_tr("共 %d 分钟 · 最多一天 %d 分"), total, peak);
    aj_text_right_t(fb, AJ_W - AJ_MARGIN, y + 4, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    const int x0 = AJ_MARGIN, w = AJ_W - 2 * AJ_MARGIN, top = y + 44, h = 84, base = top + h;
    const int step = w / CURVE_DAYS;
    for (int i = 0; i < CURVE_DAYS; i++) {
        const int bh = peak ? (m[i] * h + peak - 1) / peak : 0;
        const int bx = x0 + i * step + 2;
        if (bh > 0) aj_fill(fb, (EpdRect){ bx, base - bh, step - 4, bh }, AJ_INK);
        else aj_fill(fb, (EpdRect){ bx, base - 3, step - 4, 3 }, AJ_INK);
    }
    aj_fill(fb, (EpdRect){ x0, base, w, 3 }, AJ_INK);
}

static void book_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "书籍统计", true, NULL);
    s_pending = false;
    const aj_book_stat_t* b = ajie_stats_book_find(ajie_stats_focus_book());
    if (!b) {
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 40, AJ_PX_BODY, "没有这本书的记录", false, AJ_T_INK, 15);
        return;
    }
    EpdRect cv = cover_rect();
    s_pending = aj_st_cover(fb, cv, b->hash, b->title);
    const int x = cv.x + cv.width + 30, w = AJ_W - AJ_MARGIN - x;
    int y = aj_text_wrap_t(fb, x, cv.y + 4, w, AJ_PX_H2, AJ_PX_H2 + 12, b->title, 2, true, AJ_T_INK, 15);
    const int lib = aj_st_library_index(b->hash);
    const aj_book_t* lb = lib >= 0 ? ajie_library_at(lib) : NULL;
    if (lb && lb->author[0]) aj_text_fit_t(fb, x, y + 4, w, AJ_PX_SMALL, lb->author, false, AJ_T_INK, 15);
    const int pct = b->finished ? 100 : b->last_pct;
    char v[32];
    snprintf(v, sizeof(v), "%d%%", pct);
    aj_text_t(fb, x, cv.y + cv.height - 132, 72, v, true, AJ_T_INK, 15);
    if (b->finished) aj_text_t(fb, x + aj_text_w(72, v, true) + 16, cv.y + cv.height - 96, AJ_PX_SMALL, "已读完", true, AJ_T_INK, 15);
    aj_progress(fb, (EpdRect){ x, cv.y + cv.height - 28, w, 20 }, pct, AJ_LINE);

    const char* unit;
    aj_st_minutes((int)(b->total_sec / 60), v, sizeof(v), &unit);
    card(fb, 0, 0, "阅读时长", v, unit);
    snprintf(v, sizeof(v), "%u", (unsigned)b->sessions);
    card(fb, 1, 0, "阅读次数", v, "次");
    int eta = ajie_stats_book_eta_min(b);
    if (eta == 0) { snprintf(v, sizeof(v), "已读完"); unit = ""; }
    else aj_st_minutes(eta, v, sizeof(v), &unit);
    card(fb, 0, 1, "预计剩余", v, unit);
    if (b->sessions) aj_st_minutes((int)(b->last_session_sec / 60), v, sizeof(v), &unit);
    else { snprintf(v, sizeof(v), "—"); unit = ""; }
    card(fb, 1, 1, "上次阅读", v, unit);
    aj_st_date(v, sizeof(v), b->first_day, true);
    card(fb, 0, 2, "首次阅读", v, "");
    aj_st_date(v, sizeof(v), b->last_day, true);
    card(fb, 1, 2, "最后阅读", v, "");
    if (lb) aj_button(fb, open_rect(), b->finished ? "重新打开" : "继续阅读", true);
    draw_curve(fb, b->hash, open_rect().y + open_rect().height + 22);
}

static void book_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    ajie_stats_books_load();
}

static void book_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t book_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    const aj_book_stat_t* b = ajie_stats_book_find(ajie_stats_focus_book());
    int lib = b ? aj_st_library_index(b->hash) : -1;
    if (lib >= 0 && (ui_rect_hit(open_rect(), ev->x0, ev->y0) || ui_rect_hit(cover_rect(), ev->x0, ev->y0)))
        ajie_open_book_from(ctx, ajie_library_at(lib), cover_rect());
    return APP_REDRAW_NONE;
}

static app_redraw_t book_tick(app_ctx_t* ctx) {
    (void)ctx;
    if (!s_pending) return APP_REDRAW_NONE;
    s_pending = false;
    const aj_book_stat_t* b = ajie_stats_book_find(ajie_stats_focus_book());
    int lib = b ? aj_st_library_index(b->hash) : -1;
    return lib >= 0 && ajie_cover_prepare(lib) ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
}

const app_desc_t app_ajie_stats_book = {
    .title = "书籍统计",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = book_enter,
    .on_exit = book_exit,
    .render = book_render,
    .on_gesture = book_gesture,
    .on_tick = book_tick,
};
