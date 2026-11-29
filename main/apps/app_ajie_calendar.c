/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 万年历：月历格子里公历日期下面写农历（有节日、节气时写节日、节气），今天黑底，选中的日子黑框。
 * 左右滑换月，上下滑换年，点“今天”回到本月。点某天，底部详情卡显示农历全称、干支、节气或节日。
 *
 * AJie perpetual calendar: each cell shows the solar day with the lunar day below (festival or
 * solar term instead when present); today is filled black and the selected day framed. Swipe
 * left/right for months, up/down for years; "今天" returns to this month. Tapping a day fills the
 * detail card with the full lunar date, sexagenary pillars and term or festival.
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区。
 * Frozen: Taps act on release; render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_lunar.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

#define TITLE_Y (AJ_BODY_TOP + 8)
#define HEAD_Y (TITLE_Y + 78)
#define GRID_Y (HEAD_Y + 44)
#define ROW_H 104
#define DETAIL_Y (GRID_Y + 6 * ROW_H + 20)

static int s_y = 2026, s_m = 1;  // 显示的年月 / Shown month
static int s_sel_d;              // 选中的日子（0 = 无）/ Selected day (0 = none)
static int s_ty, s_tm, s_td;     // 今天（未对时为 0）/ Today (0 when time is unset)
static EpdRect s_today_btn;
static EpdRect s_cells[32];
static int s_last_day = -1;
static int64_t s_check_ms;

static int month_days(int y, int m) {
    static const int k[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return k[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
}

static int weekday(int y, int m, int d) { return ((ajie_days_from_civil(y, m, d) + 4) % 7 + 7) % 7; }

static bool load_today(void) {
    int wd, h, mi;
    if (aj_local_time(&s_ty, &s_tm, &s_td, &wd, &h, &mi)) return true;
    s_ty = s_tm = s_td = 0;
    return false;
}

static bool is_today(int d) { return s_ty == s_y && s_tm == s_m && s_td == d; }

static void draw_detail(uint8_t* fb) {
    EpdRect c = { AJ_MARGIN, DETAIL_Y, AJ_W - 2 * AJ_MARGIN, AJ_H - 40 - DETAIL_Y };
    aj_card(fb, c);
    const int sh = aj_style() == 0 ? 6 : 0;
    const int x = c.x + 28, w = c.width - sh - 56;
    const int d = s_sel_d ? s_sel_d : (s_ty == s_y && s_tm == s_m ? s_td : 1);
    aj_lunar_t l;
    char t[96], a[8], b[8], e[8];
    snprintf(t, sizeof(t), "%d月%d日  星期%s", s_m, d, aj_wday_names[weekday(s_y, s_m, d)]);
    aj_text_t(fb, x, c.y + 22, AJ_PX_H2, t, true, AJ_T_INK, 15);
    if (is_today(d)) aj_text_right_t(fb, x + w, c.y + 32, AJ_PX_SMALL, "今天", true, AJ_T_INK, 15);
    if (!ajie_lunar_from_solar(s_y, s_m, d, &l)) {
        aj_text_t(fb, x, c.y + 84, AJ_PX_SMALL, "超出农历范围", false, AJ_T_SUB, 15);
        return;
    }
    snprintf(t, sizeof(t), "农历%s · %s", l.date_str, l.year_str);
    aj_text_fit_t(fb, x, c.y + 82, w, AJ_PX_BODY, t, false, AJ_T_INK, 15);
    ajie_lunar_gz_name(l.gz_year, a, sizeof(a));
    ajie_lunar_gz_name(l.gz_month, b, sizeof(b));
    ajie_lunar_gz_name(l.gz_day, e, sizeof(e));
    snprintf(t, sizeof(t), "%s年 %s月 %s日", a, b, e);
    aj_text_fit_t(fb, x, c.y + 128, w, AJ_PX_SMALL, t, false, AJ_T_SUB, 15);
    // 节日 / 节气，没有就写距下一个节气几天。/ Festival or term; otherwise days to the next term.
    if (l.festival && l.term_name) snprintf(t, sizeof(t), "%s · %s", l.festival, l.term_name);
    else if (l.festival) snprintf(t, sizeof(t), "%s", l.festival);
    else if (l.term_name) snprintf(t, sizeof(t), "今日%s", l.term_name);
    else {
        const int today = ajie_days_from_civil(s_y, s_m, d);
        t[0] = 0;
        for (int k = 0; k < 4 && !t[0]; k++) {
            int yy = s_y, idx = (s_m - 1) * 2 + k;
            if (idx > 23) { idx -= 24; yy++; }
            int td = ajie_lunar_term_day(yy, idx);
            int dn = td ? ajie_days_from_civil(yy, idx / 2 + 1, td) : 0;
            if (td && dn > today) snprintf(t, sizeof(t), "距%s还有 %d 天", ajie_lunar_term_name(idx), dn - today);
        }
    }
    aj_text_fit_t(fb, x, c.y + 172, w, AJ_PX_SMALL, t, l.festival != NULL || l.term_name != NULL, AJ_T_INK, 15);
}

static void calendar_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "万年历", true, NULL);
    char t[32];
    snprintf(t, sizeof(t), "%d年%d月", s_y, s_m);
    aj_text_t(fb, AJ_MARGIN, TITLE_Y + 8, AJ_PX_H1, t, true, AJ_T_INK, 15);
    s_today_btn = (EpdRect){ 0 };
    if (s_ty && (s_ty != s_y || s_tm != s_m || (s_sel_d && s_sel_d != s_td))) {
        s_today_btn = (EpdRect){ AJ_W - AJ_MARGIN - 140, TITLE_Y + 2, 140, 70 };
        aj_button(fb, s_today_btn, "今天", false);
    } else if (s_y >= AJ_LUNAR_MIN_YEAR && s_y <= AJ_LUNAR_MAX_YEAR) {
        aj_lunar_t l;
        if (ajie_lunar_from_solar(s_y, s_m, 15, &l) || ajie_lunar_from_solar(s_y, s_m, 28, &l))
            aj_text_right_t(fb, AJ_W - AJ_MARGIN, TITLE_Y + 28, AJ_PX_SMALL, l.year_str, false, AJ_T_SUB, 15);
    }
    const int gw = AJ_W - 2 * AJ_MARGIN, cw = gw / 7, gx = AJ_MARGIN + (gw - cw * 7) / 2;
    static const char* const heads[7] = { "一", "二", "三", "四", "五", "六", "日" };
    for (int i = 0; i < 7; i++)
        aj_text_center_t(fb, gx + i * cw + cw / 2, HEAD_Y, AJ_PX_TINY, heads[i], true, i >= 5 ? AJ_T_INK : AJ_T_SUB, 15);
    aj_fill(fb, (EpdRect){ AJ_MARGIN, GRID_Y - 8, gw, 2 }, AJ_INK);
    const int first_col = (weekday(s_y, s_m, 1) + 6) % 7;
    const int days = month_days(s_y, s_m);
    memset(s_cells, 0, sizeof(s_cells));
    for (int d = 1; d <= days; d++) {
        const int idx = first_col + d - 1;
        EpdRect cell = { gx + (idx % 7) * cw, GRID_Y + (idx / 7) * ROW_H, cw, ROW_H };
        s_cells[d] = cell;
        const bool today = is_today(d), sel = s_sel_d == d && !today;
        EpdRect box = { cell.x + 4, cell.y + 4, cell.width - 8, cell.height - 8 };
        if (today) aj_round_fill(fb, box, 14, AJ_INK);
        else if (sel) aj_round_stroke(fb, box, 14, 3, AJ_INK);
        char n[8];
        snprintf(n, sizeof(n), "%d", d);
        const int ink = today ? 15 : AJ_T_INK, bg = today ? 0 : 15;
        aj_text_center_t(fb, cell.x + cw / 2, cell.y + 16, AJ_PX_H2, n, true, ink, bg);
        aj_lunar_t l;
        if (ajie_lunar_from_solar(s_y, s_m, d, &l)) {
            const char* lab = ajie_lunar_cell_label(&l);
            const bool special = l.festival || l.term_name || l.day == 1;
            aj_text_center_t(fb, cell.x + cw / 2, cell.y + 64, AJ_PX_TINY, lab, special, today ? 15 : special ? AJ_T_INK : AJ_T_SUB, bg);
        }
    }
    draw_detail(fb);
}

static void go_month(int delta) {
    int m = s_m - 1 + delta;
    int y = s_y + (m < 0 ? (m - 11) / 12 : m / 12);
    m = ((m % 12) + 12) % 12 + 1;
    if (y < AJ_LUNAR_MIN_YEAR || (y == AJ_LUNAR_MIN_YEAR && m < 2) || y > AJ_LUNAR_MAX_YEAR) return;
    s_y = y;
    s_m = m;
    s_sel_d = 0;
}

static void go_today(void) {
    if (load_today()) { s_y = s_ty; s_m = s_tm; }
    s_sel_d = 0;
}

static void calendar_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    go_today();
    s_last_day = s_td;
    s_check_ms = ctx->now_ms;
}

static void calendar_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t calendar_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    switch (ev->type) {
        case UI_GESTURE_SWIPE_L: go_month(1); return APP_REDRAW_PAGE;
        case UI_GESTURE_SWIPE_R: go_month(-1); return APP_REDRAW_PAGE;
        case UI_GESTURE_SWIPE_U: go_month(12); return APP_REDRAW_PAGE;
        case UI_GESTURE_SWIPE_D: go_month(-12); return APP_REDRAW_PAGE;
        case UI_GESTURE_TAP: break;
        default: return APP_REDRAW_NONE;
    }
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (s_today_btn.height && ui_rect_hit(s_today_btn, ev->x0, ev->y0)) { go_today(); return APP_REDRAW_PAGE; }
    for (int d = 1; d <= 31; d++) {
        if (s_cells[d].height && ui_rect_hit(s_cells[d], ev->x0, ev->y0)) {
            if (s_sel_d == d) return APP_REDRAW_NONE;
            s_sel_d = d;
            return APP_REDRAW_PAGE;
        }
    }
    return APP_REDRAW_NONE;
}

// 过了零点把“今天”挪过去。/ Move the today mark after midnight.
static app_redraw_t calendar_tick(app_ctx_t* ctx) {
    if (ctx->now_ms - s_check_ms < 30000 || (ctx->touch && ctx->touch->touched)) return APP_REDRAW_NONE;
    s_check_ms = ctx->now_ms;
    load_today();
    if (s_td == s_last_day) return APP_REDRAW_NONE;
    s_last_day = s_td;
    return APP_REDRAW_PAGE;
}

AJ_NAV_KEYS(calendar, calendar_gesture)
AJ_NAV_POWER(calendar, calendar_gesture, true)

const app_desc_t app_ajie_calendar = {
    .nav_keys = true,
    .on_key = calendar_key,
    .wants_power_clicks = calendar_pwant,
    .on_power_click = calendar_pclick,
    .title = "万年历 Calendar",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = calendar_enter,
    .on_exit = calendar_exit,
    .render = calendar_render,
    .on_gesture = calendar_gesture,
    .on_tick = calendar_tick,
};
