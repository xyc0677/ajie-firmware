/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 倒数日：最近的一项做成黑底大卡，其余每项一张卡片（大号天数、名称、日期与农历）。
 * 一屏放不下就上下滑分页。增改在传书网页里做，设备上只看和删：点卡片右上角删除，再点一次确认。
 * 网页改了列表或者过了零点，页面自己重画。
 *
 * AJie countdowns: the nearest entry is a large dark card, every other entry a card with big day
 * count, name, date and lunar date. Swipe up/down to page. Adding and editing happen on the transfer
 * web page; the device only shows and deletes: tap a card's corner delete, then tap again to confirm.
 * The page redraws itself when the web page changes the list or the date rolls over.
 *
 * 冻结：删除要连点两次确认；点按在抬手时生效；render 只画图并记命中区。
 * Frozen: Delete needs a second tap; taps act on release; render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_countdown.h"
#include "ajie_lunar.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

#define HERO_H 260
#define CARD_H 150
#define GAP 18
#define BOTTOM (AJ_H - 70)

static int s_page, s_pages;
static int s_first[AJ_COUNT_MAX + 2];  // 每页第一项的显示序号 / First display slot of each page
static int s_order[AJ_COUNT_MAX];
static int s_n;
static int s_confirm = -1;  // 待确认删除的存储下标 / Storage index awaiting delete confirmation
static EpdRect s_del_hit[AJ_COUNT_MAX];
static int s_del_idx[AJ_COUNT_MAX];
static int s_del_n;
static uint32_t s_rev;
static int s_day = -1;
static int64_t s_check_ms;

static int today_key(void) {
    int y, m, d, wd, h, mi;
    return aj_local_time(&y, &m, &d, &wd, &h, &mi) ? y * 400 + m * 32 + d : -1;
}

static void reload(void) {
    s_n = ajie_countdown_sorted(s_order, AJ_COUNT_MAX);
    s_rev = ajie_countdown_revision();
    s_day = today_key();
    // 分页：第一页第一项是大卡。/ Paginate; the first slot of page one is the hero card.
    int page = 0, y = AJ_BODY_TOP + 10;
    s_first[0] = 0;
    for (int i = 0; i < s_n; i++) {
        const int h = i == 0 ? HERO_H : CARD_H;
        if (y + h > BOTTOM) {
            s_first[++page] = i;
            y = AJ_BODY_TOP + 10;
        }
        y += h + GAP;
    }
    s_pages = page + 1;
    s_first[s_pages] = s_n;
    if (s_page >= s_pages) s_page = s_pages - 1;
    if (s_confirm >= s_n) s_confirm = -1;
}

// 目标日的公历、星期与农历。/ Target date, weekday and lunar date.
static void target_line(const aj_count_entry_t* e, const aj_count_eval_t* r, char* out, size_t n) {
    char label[48];
    ajie_countdown_date_label(e, label, sizeof(label));
    if (r->kind == AJ_COUNT_UNKNOWN) { snprintf(out, n, "%s", label); return; }
    const int wd = ((ajie_days_from_civil(r->y, r->m, r->d) + 4) % 7 + 7) % 7;
    aj_lunar_t l;
    if (ajie_lunar_from_solar(r->y, r->m, r->d, &l))
        snprintf(out, n, "%04d-%02d-%02d 周%s · %s", r->y, r->m, r->d, aj_wday_names[wd], l.date_str);
    else snprintf(out, n, "%04d-%02d-%02d 周%s", r->y, r->m, r->d, aj_wday_names[wd]);
}

static void days_text(const aj_count_eval_t* r, char* num, size_t nn, const char** tag) {
    if (r->kind == AJ_COUNT_UNKNOWN) { snprintf(num, nn, "—"); *tag = "未对时"; return; }
    if (r->kind == AJ_COUNT_UNTIL && r->days == 0) { snprintf(num, nn, "今天"); *tag = "就是"; return; }
    snprintf(num, nn, "%d", r->days);
    *tag = r->kind == AJ_COUNT_UNTIL ? "还有" : "已经";
}

static void del_button(uint8_t* fb, int xr, int y, int store_idx, bool dark) {
    const bool confirm = s_confirm == store_idx;
    EpdRect hit;
    if (confirm) {
        const int w = aj_text_w(AJ_PX_TINY, "确认删除", true) + 28;
        EpdRect b = { xr - w, y, w, 48 };
        aj_round_fill(fb, b, 10, dark ? AJ_WHITE : AJ_INK);
        aj_text_center_t(fb, b.x + w / 2, b.y + 9, AJ_PX_TINY, "确认删除", true, dark ? 0 : 15, dark ? 15 : 0);
        hit = (EpdRect){ b.x - 10, b.y - 10, b.width + 20, b.height + 20 };
    } else {
        aj_icon(fb, xr - 40, y + 4, AJ_ICON_TRASH, 40, dark ? AJ_WHITE : AJ_INK, dark ? AJ_INK : AJ_WHITE);
        hit = (EpdRect){ xr - 64, y - 12, 76, 72 };
    }
    if (s_del_n < AJ_COUNT_MAX) {
        s_del_hit[s_del_n] = hit;
        s_del_idx[s_del_n++] = store_idx;
    }
}

static void draw_hero(uint8_t* fb, int y, int store_idx, const aj_count_entry_t* e) {
    EpdRect c = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, HERO_H };
    aj_card_dark(fb, c);
    const int sh = aj_style() == 0 ? 6 : 0;
    const aj_count_eval_t r = ajie_countdown_eval(e);
    char num[16], line[96];
    const char* tag;
    days_text(&r, num, sizeof(num), &tag);
    const int x = c.x + 32, xr = c.x + c.width - sh - 24;
    aj_text_fit_t(fb, x, c.y + 26, xr - 80 - x, AJ_PX_H2, e->name, true, 15, 0);
    aj_text_t(fb, x, c.y + 86, AJ_PX_SMALL, tag, false, 11, 0);
    const int big = 120;
    const int tx = x + aj_text_w(AJ_PX_SMALL, tag, false) + 14;
    aj_text_t(fb, tx, c.y + 70, big, num, true, 15, 0);
    if (r.kind != AJ_COUNT_UNKNOWN && !(r.kind == AJ_COUNT_UNTIL && r.days == 0))
        aj_text_t(fb, tx + aj_text_w(big, num, true) + 12, c.y + 70 + big - AJ_PX_H2 - 18, AJ_PX_H2, "天", false, 15, 0);
    target_line(e, &r, line, sizeof(line));
    aj_text_fit_t(fb, x, c.y + HERO_H - sh - 52, xr - x, AJ_PX_TINY, line, false, 11, 0);
    if (r.years > 0) {
        char yr[24];
        snprintf(yr, sizeof(yr), "%d 周年", r.years);
        aj_text_right_t(fb, xr, c.y + 92, AJ_PX_SMALL, yr, true, 15, 0);
    }
    del_button(fb, xr, c.y + 22, store_idx, true);
}

static void draw_card(uint8_t* fb, int y, int store_idx, const aj_count_entry_t* e) {
    EpdRect c = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, CARD_H };
    aj_card(fb, c);
    const int sh = aj_style() == 0 ? 6 : 0;
    const aj_count_eval_t r = ajie_countdown_eval(e);
    char num[16], line[96];
    const char* tag;
    days_text(&r, num, sizeof(num), &tag);
    // 左边天数块，右边名称与日期。/ Day count on the left, name and date on the right.
    const int lw = 196, x = c.x + 24;
    const int big = r.kind == AJ_COUNT_UNKNOWN || (r.kind == AJ_COUNT_UNTIL && r.days == 0) ? 60 : strlen(num) > 4 ? 56 : 72;
    aj_text_t(fb, x, c.y + 20, AJ_PX_TINY, tag, false, AJ_T_SUB, 15);
    aj_text_t(fb, x, c.y + 54, big, num, true, AJ_T_INK, 15);
    if (r.kind != AJ_COUNT_UNKNOWN && !(r.kind == AJ_COUNT_UNTIL && r.days == 0))
        aj_text_t(fb, x + aj_text_w(big, num, true) + 6, c.y + 54 + big - AJ_PX_TINY - 10, AJ_PX_TINY, "天", false, AJ_T_SUB, 15);
    aj_fill(fb, (EpdRect){ c.x + lw, c.y + 24, 2, CARD_H - sh - 48 }, AJ_INK);
    const int nx = c.x + lw + 24, xr = c.x + c.width - sh - 20;
    aj_text_fit_t(fb, nx, c.y + 26, xr - 64 - nx, AJ_PX_BODY + 4, e->name, true, AJ_T_INK, 15);
    target_line(e, &r, line, sizeof(line));
    aj_text_fit_t(fb, nx, c.y + 82, xr - nx, AJ_PX_TINY, line, false, AJ_T_SUB, 15);
    if (r.years > 0) {
        char yr[24];
        snprintf(yr, sizeof(yr), "%d 周年", r.years);
        aj_text_t(fb, nx, c.y + 82 + 32, AJ_PX_TINY, yr, false, AJ_T_SUB, 15);
    }
    del_button(fb, xr, c.y + 18, store_idx, false);
}

static void countdown_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char right[16];
    snprintf(right, sizeof(right), "%d / %d", s_n, AJ_COUNT_MAX);
    aj_header(fb, "倒数日", true, s_n ? right : NULL);
    s_del_n = 0;
    if (!s_n) {
        aj_icon(fb, (AJ_W - 64) / 2, 470, AJ_ICON_COUNTDOWN, 64, AJ_INK, AJ_WHITE);
        aj_text_center_t(fb, AJ_W / 2, 570, AJ_PX_H2, "还没有倒数日", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, 636, AJ_PX_SMALL, "在传书网页里添加", false, AJ_T_SUB, 15);
        return;
    }
    int y = AJ_BODY_TOP + 10;
    for (int i = s_first[s_page]; i < s_first[s_page + 1]; i++) {
        aj_count_entry_t e;
        if (!ajie_countdown_get(s_order[i], &e)) continue;
        if (i == 0) { draw_hero(fb, y, s_order[i], &e); y += HERO_H + GAP; }
        else { draw_card(fb, y, s_order[i], &e); y += CARD_H + GAP; }
    }
    if (s_pages > 1) aj_dots(fb, AJ_W / 2, AJ_H - 46, s_pages, s_page);
}

static void countdown_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    s_confirm = -1;
    s_page = 0;
    s_check_ms = ctx->now_ms;
    reload();
}

static void countdown_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t countdown_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_U && s_page + 1 < s_pages) { s_page++; s_confirm = -1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_page > 0) { s_page--; s_confirm = -1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int i = 0; i < s_del_n; i++) {
        if (!ui_rect_hit(s_del_hit[i], ev->x0, ev->y0)) continue;
        if (s_confirm == s_del_idx[i]) {
            ajie_countdown_delete(s_del_idx[i]);
            s_confirm = -1;
            reload();
        } else {
            s_confirm = s_del_idx[i];
        }
        return APP_REDRAW_PAGE;
    }
    if (s_confirm >= 0) { s_confirm = -1; return APP_REDRAW_PAGE; }
    return APP_REDRAW_NONE;
}

// 网页改了列表或日期翻篇就重画。/ Redraw when the web page edits the list or the date changes.
static app_redraw_t countdown_tick(app_ctx_t* ctx) {
    if (ctx->now_ms - s_check_ms < 1000 || (ctx->touch && ctx->touch->touched)) return APP_REDRAW_NONE;
    s_check_ms = ctx->now_ms;
    if (ajie_countdown_revision() == s_rev && today_key() == s_day) return APP_REDRAW_NONE;
    s_confirm = -1;
    reload();
    return APP_REDRAW_PAGE;
}

AJ_NAV_KEYS_V(countdown, countdown_gesture)
AJ_NAV_POWER_V(countdown, countdown_gesture, s_pages > 1)

const app_desc_t app_ajie_countdown = {
    .nav_keys = true,
    .on_key = countdown_key,
    .wants_power_clicks = countdown_pwant,
    .on_power_click = countdown_pclick,
    .title = "倒数日 Countdown",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = countdown_enter,
    .on_exit = countdown_exit,
    .render = countdown_render,
    .on_gesture = countdown_gesture,
    .on_tick = countdown_tick,
};
