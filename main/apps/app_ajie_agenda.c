/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 日程（日历挂屏）：订阅 1-3 个 ICS 日历，三种视图——议程（从某天往后列）、周（七行）、月（和万年历
 * 一样的格子，有日程的日子下面画小方块，点某天看当天详情）。点顶部标签切视图，左右滑翻天/周/月。
 * 停在本页不自动休眠，按设置每 N 小时联网刷新一次，过零点重画。没有订阅时保持联网并显示传书网页地址。
 *
 * AJie agenda (wall calendar): 1-3 ICS subscriptions shown three ways - an agenda list from a day
 * onwards, a week of seven rows, and a month grid like the perpetual calendar with small squares
 * under days that have events (tap a day for its details). Tabs switch views; horizontal swipes move
 * by day/week/month. Idle sleep is blocked here; it refreshes every N hours per the setting and
 * repaints after midnight. Without subscriptions it stays online and shows the transfer page address.
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区。/ Frozen: taps act on release; render only paints and records hit areas.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_agenda.h"
#include "ajie_info_cfg.h"
#include "ajie_info_net.h"
#include "ajie_info_ui.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

#define DAY 86400LL
#define TABS_Y (AJ_BODY_TOP + 6)
#define BODY_Y (TABS_Y + 72 + 18)
#define BTN_Y (AJ_H - 122)
#define BTN_H 84
#define M_TITLE_H 58
#define M_HEAD_H 40
#define M_ROW_H 88

typedef enum { V_LIST = 0, V_WEEK, V_MONTH, V_COUNT } view_t;

static view_t s_view;
static int64_t s_today = -1;   // 设备本地天号，-1 未对时 / Device-local day number; -1 before the clock is set
static int64_t s_day;          // 议程起点 / Agenda start
static int64_t s_week;         // 周一 / Monday of the shown week
static int s_my, s_mm;         // 月视图年月 / Month view year and month
static int64_t s_sel = -1;     // 月视图选中的日子 / Selected day in the month view
static EpdRect s_tabs[V_COUNT], s_btn, s_cells[42];
static int64_t s_cell_day[42];
static int64_t s_check_ms;
static uint32_t s_seen_updated;
static int64_t s_try_ms;        // 上次自动刷新 / Last automatic refresh

static int64_t monday(int64_t d) { return d - (aj_ics_wday(d) + 6) % 7; }

static void load_today(void) {
    int64_t now;
    s_today = aj_info_now_local(&now) ? aj_ics_floordiv(now, DAY) : -1;
}

static void go_today(void) {
    load_today();
    const int64_t t = s_today >= 0 ? s_today : 0;
    s_day = t;
    s_week = monday(t);
    int d;
    aj_ics_civil(t, &s_my, &s_mm, &d);
    s_sel = s_today;
}

static bool stale(void) {
    const uint32_t up = ajie_agenda_updated();
    int64_t now;
    if (!up || !aj_info_now(&now)) return true;
    return now - (int64_t)up >= (int64_t)aj_info_cal_hours() * 3600;
}

static void start_refresh(void) {
    if (ajn_busy()) return;
    if (aj_info_cal_configured()) ajn_begin(AJ_INFO_JOB_AGENDA);
    else ajn_begin_setup(AJ_INFO_JOB_AGENDA);
}

static void day_title(int64_t day, char* out, size_t cap) {
    int y, m, d;
    aj_ics_civil(day, &y, &m, &d);
    const char* rel = day == s_today ? " · 今天" : day == s_today + 1 ? " · 明天" : day == s_today - 1 ? " · 昨天" : "";
    snprintf(out, cap, "%d月%d日 星期%s%s", m, d, aj_wday_names[aj_ics_wday(day)], rel);
}

/* ---- 议程 / Agenda list ---- */

static int list_event(uint8_t* fb, int y, const aj_ics_event_t* e, int64_t day) {
    char t[24];
    ajie_agenda_time_text(e, day, false, t, sizeof(t));
    const int x = AJ_MARGIN, tw = 132;
    aj_text_t(fb, x, y + 4, AJ_PX_BODY, t, true, AJ_T_INK, 15);
    if (!e->all_day && e->end > e->start && e->start >= day * DAY && e->end <= (day + 1) * DAY) {
        const int64_t s = e->end - day * DAY;
        char end[16];
        snprintf(end, sizeof(end), "%02d:%02d", (int)(s / 3600), (int)(s % 3600 / 60));
        aj_text_t(fb, x, y + 46, AJ_PX_TINY, end, false, AJ_T_INK, 15);
    }
    aj_fill(fb, (EpdRect){ x + tw - 16, y + 6, 4, 34 }, AJ_INK);
    const int w = AJ_W - AJ_MARGIN - (x + tw);
    aj_text_fit_t(fb, x + tw, y + 2, w, AJ_PX_BODY, e->summary[0] ? e->summary : "（无标题）", true, AJ_T_INK, 15);
    if (e->location[0]) aj_text_fit_t(fb, x + tw, y + 46, w, AJ_PX_TINY, e->location, false, AJ_T_INK, 15);
    // 有结束时间或地点的占两行。/ Two lines when there is an end time or a location.
    const bool two = e->location[0] || (!e->all_day && e->end > e->start && e->start >= day * DAY && e->end <= (day + 1) * DAY);
    return y + (two ? 88 : 60);
}

static void draw_list(uint8_t* fb) {
    int y = BODY_Y;
    int n;
    const aj_ics_event_t* ev = ajie_agenda_events(&n);
    const int bottom = BTN_Y - 16;
    for (int64_t day = s_day; day < s_day + 21 && y < bottom - 60; day++) {
        int idx[32];
        const int k = ajie_agenda_on_day(day, idx, 32);
        if (!k && day != s_day) continue;
        char t[48];
        day_title(day, t, sizeof(t));
        aj_text_t(fb, AJ_MARGIN, y, AJ_PX_SMALL, t, true, AJ_T_INK, 15);
        aj_fill(fb, (EpdRect){ AJ_MARGIN, y + 42, AJ_W - 2 * AJ_MARGIN, 3 }, AJ_INK);
        y += 58;
        if (!k) { aj_text_t(fb, AJ_MARGIN, y, AJ_PX_BODY, "没有日程", false, AJ_T_INK, 15); y += 70; continue; }
        for (int i = 0; i < k && i < 32; i++) {
            if (y + 70 > bottom) {
                char more[40];
                snprintf(more, sizeof(more), "还有 %d 项…", k - i);
                aj_text_t(fb, AJ_MARGIN + 132, y, AJ_PX_SMALL, more, false, AJ_T_INK, 15);
                y = bottom;
                break;
            }
            y = list_event(fb, y, &ev[idx[i]], day);
        }
        y += 10;
    }
}

/* ---- 周 / Week ---- */

static void draw_week(uint8_t* fb) {
    int y0 = BODY_Y;
    int ya, ma, da, yb, mb, db;
    aj_ics_civil(s_week, &ya, &ma, &da);
    aj_ics_civil(s_week + 6, &yb, &mb, &db);
    char t[48];
    if (ma == mb) snprintf(t, sizeof(t), "%d月%d日-%d日", ma, da, db);
    else snprintf(t, sizeof(t), "%d月%d日-%d月%d日", ma, da, mb, db);
    aj_text_t(fb, AJ_MARGIN, y0, AJ_PX_H2, t, true, AJ_T_INK, 15);
    y0 += 64;
    const int rh = (BTN_Y - 16 - y0) / 7, lw = 112;
    int n;
    const aj_ics_event_t* ev = ajie_agenda_events(&n);
    for (int i = 0; i < 7; i++) {
        const int64_t day = s_week + i;
        const int y = y0 + i * rh;
        const bool today = day == s_today;
        const EpdRect lab = { AJ_MARGIN, y + 4, lw - 12, rh - 8 };
        if (today) aj_fill(fb, lab, AJ_INK);
        else aj_round_stroke(fb, lab, 0, 3, AJ_INK);
        int yy, mm, dd;
        aj_ics_civil(day, &yy, &mm, &dd);
        char d[12];
        snprintf(d, sizeof(d), "周%s", aj_wday_names[aj_ics_wday(day)]);
        aj_text_center_t(fb, lab.x + lab.width / 2, lab.y + 10, AJ_PX_SMALL, d, true, today ? 15 : 0, today ? 0 : 15);
        snprintf(d, sizeof(d), "%d", dd);
        aj_text_center_t(fb, lab.x + lab.width / 2, lab.y + 46, AJ_PX_H2, d, true, today ? 15 : 0, today ? 0 : 15);
        int idx[16];
        const int k = ajie_agenda_on_day(day, idx, 16);
        const int x = AJ_MARGIN + lw + 4, w = AJ_W - AJ_MARGIN - x;
        const int lines = (rh - 12) / 40;
        for (int j = 0; j < k && j < 16 && j < lines; j++) {
            const aj_ics_event_t* e = &ev[idx[j]];
            if (j == lines - 1 && k > lines) {
                snprintf(t, sizeof(t), "还有 %d 项", k - j);
                aj_text_t(fb, x, y + 8 + j * 40, AJ_PX_TINY, t, false, AJ_T_INK, 15);
                break;
            }
            char tt[24];
            ajie_agenda_time_text(e, day, false, tt, sizeof(tt));
            aj_text_t(fb, x, y + 8 + j * 40, AJ_PX_TINY, tt, true, AJ_T_INK, 15);
            aj_text_fit_t(fb, x + 92, y + 6 + j * 40, w - 92, AJ_PX_SMALL, e->summary[0] ? e->summary : "（无标题）", false, AJ_T_INK, 15);
        }
        if (!k) aj_text_t(fb, x, y + 12, AJ_PX_TINY, "—", false, AJ_T_INK, 15);
        if (i < 6) aj_hline(fb, x, y + rh - 1, w, AJ_INK);
    }
}

/* ---- 月 / Month ---- */

static int mdays(int y, int m) {
    static const int k[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return k[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
}

static void draw_month(uint8_t* fb) {
    int y = BODY_Y;
    char t[48];
    snprintf(t, sizeof(t), "%d年%d月", s_my, s_mm);
    aj_text_t(fb, AJ_MARGIN, y, AJ_PX_H2, t, true, AJ_T_INK, 15);
    y += M_TITLE_H;
    const int gw = AJ_W - 2 * AJ_MARGIN, cw = gw / 7, gx = AJ_MARGIN + (gw - cw * 7) / 2;
    static const char* const heads[7] = { "一", "二", "三", "四", "五", "六", "日" };
    for (int i = 0; i < 7; i++) aj_text_center_t(fb, gx + i * cw + cw / 2, y, AJ_PX_TINY, heads[i], true, AJ_T_INK, 15);
    y += M_HEAD_H;
    aj_fill(fb, (EpdRect){ AJ_MARGIN, y - 8, gw, 2 }, AJ_INK);
    const int64_t first = aj_ics_days(s_my, s_mm, 1);
    const int col0 = (aj_ics_wday(first) + 6) % 7, nd = mdays(s_my, s_mm);
    memset(s_cells, 0, sizeof(s_cells));
    for (int d = 1; d <= nd; d++) {
        const int i = col0 + d - 1;
        const int64_t day = first + d - 1;
        const EpdRect c = { gx + (i % 7) * cw, y + (i / 7) * M_ROW_H, cw, M_ROW_H };
        s_cells[i] = c;
        s_cell_day[i] = day;
        const bool today = day == s_today, sel = day == s_sel && !today;
        const EpdRect box = { c.x + 4, c.y + 4, c.width - 8, c.height - 8 };
        if (today) aj_fill(fb, box, AJ_INK);
        else if (sel) aj_round_stroke(fb, box, 0, 3, AJ_INK);
        snprintf(t, sizeof(t), "%d", d);
        aj_text_center_t(fb, c.x + cw / 2, c.y + 12, AJ_PX_BODY, t, true, today ? 15 : 0, today ? 0 : 15);
        const int k = ajie_agenda_on_day(day, NULL, 0);
        const int dots = k > 3 ? 3 : k, sz = 10, gap = 6;
        int x = c.x + cw / 2 - (dots * sz + (dots - 1) * gap) / 2;
        for (int j = 0; j < dots; j++, x += sz + gap) aj_fill(fb, (EpdRect){ x, c.y + 58, sz, sz }, today ? AJ_WHITE : AJ_INK);
        if (k > 3) aj_fill(fb, (EpdRect){ x - 2, c.y + 62, 6, 3 }, today ? AJ_WHITE : AJ_INK);
    }
    // 选中那天的详情 / Details of the selected day
    y += 6 * M_ROW_H + 12;
    const int64_t day = s_sel >= first && s_sel < first + nd ? s_sel : first;
    day_title(day, t, sizeof(t));
    aj_text_t(fb, AJ_MARGIN, y, AJ_PX_SMALL, t, true, AJ_T_INK, 15);
    y += 44;
    int idx[8];
    const int k = ajie_agenda_on_day(day, idx, 8);
    int n;
    const aj_ics_event_t* ev = ajie_agenda_events(&n);
    if (!k) aj_text_t(fb, AJ_MARGIN, y, AJ_PX_SMALL, "没有日程", false, AJ_T_INK, 15);
    for (int i = 0; i < k && i < 8; i++) {
        if (y + 40 > BTN_Y - 8) break;
        if (y + 80 > BTN_Y - 8 && i + 1 < k) {
            snprintf(t, sizeof(t), "还有 %d 项", k - i);
            aj_text_t(fb, AJ_MARGIN, y, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
            break;
        }
        char tt[24];
        ajie_agenda_time_text(&ev[idx[i]], day, true, tt, sizeof(tt));
        aj_text_t(fb, AJ_MARGIN, y, AJ_PX_SMALL, tt, true, AJ_T_INK, 15);
        const int tx = AJ_MARGIN + 200;
        aj_text_fit_t(fb, tx, y, AJ_W - AJ_MARGIN - tx, AJ_PX_SMALL, ev[idx[i]].summary[0] ? ev[idx[i]].summary : "（无标题）", false, AJ_T_INK, 15);
        y += 42;
    }
}

static void agenda_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char ago[32];
    aj_info_ago(ajie_agenda_updated(), ago, sizeof(ago));
    aj_header(fb, "日程", true, ago[0] ? ago : NULL);
    static const char* const tabs[V_COUNT] = { "议程", "周", "月" };
    aj_info_tabs(fb, TABS_Y, tabs, V_COUNT, s_view, s_tabs);
    int n;
    ajie_agenda_events(&n);
    s_btn = (EpdRect){ 0 };
    if (s_today < 0) {
        aj_text_center_t(fb, AJ_W / 2, BODY_Y + 200, AJ_PX_H2, "联网对时后显示日程", true, AJ_T_INK, 15);
        aj_info_net_hint(fb, BODY_Y + 280, NULL);
    } else if (!aj_info_cal_configured() && !ajie_agenda_updated()) {
        aj_text_center_t(fb, AJ_W / 2, BODY_Y + 120, AJ_PX_H2, "还没有订阅日历", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, BODY_Y + 190, AJ_PX_SMALL, "在传书网页「日程订阅」里粘贴 ICS 链接", false, AJ_T_INK, 15);
        aj_info_net_hint(fb, BODY_Y + 260, NULL);
        return;
    } else {
        switch (s_view) {
            case V_LIST: draw_list(fb); break;
            case V_WEEK: draw_week(fb); break;
            default: draw_month(fb); break;
        }
    }
    s_btn = (EpdRect){ AJ_MARGIN, BTN_Y, AJ_W - 2 * AJ_MARGIN, BTN_H };
    const char* st = ajn_busy() ? ajn_status() : ajn_state() == AJN_FAIL || ajn_state() == AJN_NOWIFI ? ajn_status() : NULL;
    aj_button(fb, s_btn, st ? st : "立即更新", !ajn_busy());
}

static void agenda_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    go_today();
    s_check_ms = ctx->now_ms;
    s_seen_updated = ajie_agenda_updated();
    s_try_ms = ctx->now_ms;
    if (stale() || !aj_info_cal_configured()) start_refresh();
}

static void agenda_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    ajn_end();
}

static void step(int dir) {
    switch (s_view) {
        case V_LIST: s_day += dir; break;
        case V_WEEK: s_week += 7 * dir; break;
        default: {
            int m = s_mm - 1 + dir;
            s_my += m < 0 ? -1 : m > 11 ? 1 : 0;
            s_mm = (m + 12) % 12 + 1;
            const int64_t first = aj_ics_days(s_my, s_mm, 1);
            s_sel = s_today >= first && s_today < first + mdays(s_my, s_mm) ? s_today : first;
            break;
        }
    }
}

static app_redraw_t agenda_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_L) { step(1); return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) { step(-1); return APP_REDRAW_PAGE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int i = 0; i < V_COUNT; i++) {
        if (ui_rect_hit(s_tabs[i], ev->x0, ev->y0)) {
            // 再点一次当前标签回到今天。/ Tapping the current tab again returns to today.
            if (s_view == (view_t)i) go_today();
            s_view = (view_t)i;
            return APP_REDRAW_PAGE;
        }
    }
    if (s_btn.height && ui_rect_hit(s_btn, ev->x0, ev->y0) && !ajn_busy()) {
        if (ajn_state() == AJN_SETUP && aj_info_cal_configured()) ajn_run_now();
        else { ajn_end(); start_refresh(); }
        return APP_REDRAW_PAGE;
    }
    if (s_view == V_MONTH) {
        for (int i = 0; i < 42; i++) {
            if (s_cells[i].height && ui_rect_hit(s_cells[i], ev->x0, ev->y0)) {
                if (s_sel == s_cell_day[i]) {
                    // 再点一次进议程。/ A second tap opens the agenda at that day.
                    s_day = s_sel;
                    s_view = V_LIST;
                } else s_sel = s_cell_day[i];
                return APP_REDRAW_PAGE;
            }
        }
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t agenda_tick(app_ctx_t* ctx) {
    app_redraw_t r = APP_REDRAW_NONE;
    if (ajn_tick()) r = APP_REDRAW_PAGE;
    // 网页里填好订阅后自动开始拉取。/ Start fetching once subscriptions are filled in on the web page.
    if (ajn_state() == AJN_SETUP && aj_info_cal_configured()) { ajn_run_now(); r = APP_REDRAW_PAGE; }
    if (ajie_agenda_updated() != s_seen_updated) { s_seen_updated = ajie_agenda_updated(); r = APP_REDRAW_PAGE; }
    if (ctx->now_ms - s_check_ms < 30000 || (ctx->touch && ctx->touch->touched)) return r;
    s_check_ms = ctx->now_ms;
    const int64_t old = s_today;
    load_today();
    if (s_today != old) {
        // 跨天：停在“今天”的视图跟着走。/ Midnight: views showing today follow along.
        if (s_day == old) s_day = s_today;
        if (s_week == monday(old)) s_week = monday(s_today);
        if (s_sel == old) s_sel = s_today;
        r = APP_REDRAW_PAGE;
    }
    // 失败后 15 分钟内不再自动重试，免得反复开关 Wi-Fi。/ After a failure wait 15 min before retrying automatically.
    const bool failed = ajn_state() == AJN_FAIL || ajn_state() == AJN_NOWIFI;
    if (!ajn_busy() && ajn_state() != AJN_SETUP && aj_info_cal_configured() && stale() &&
        (!failed || ctx->now_ms - s_try_ms >= 15 * 60000)) {
        s_try_ms = ctx->now_ms;
        start_refresh();
        r = APP_REDRAW_PAGE;
    }
    return r;
}

AJ_NAV_KEYS(agenda, agenda_gesture)
AJ_NAV_POWER(agenda, agenda_gesture, true)

const app_desc_t app_ajie_agenda = {
    .nav_keys = true,
    .on_key = agenda_key,
    .wants_power_clicks = agenda_pwant,
    .on_power_click = agenda_pclick,
    .title = "日程 Agenda",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = agenda_enter,
    .on_exit = agenda_exit,
    .render = agenda_render,
    .on_gesture = agenda_gesture,
    .on_tick = agenda_tick,
};
