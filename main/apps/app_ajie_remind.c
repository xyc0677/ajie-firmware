/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 日程提醒两页：
 * - 提醒列表（app_ajie_remind）：标题、下次时间、重复方式和开关；长按一行出“删除”。新增和修改在传书网页“效率”页。
 * - 提醒卡（app_ajie_alert）：到点由主循环切过来，大字时间 + 标题，蜂鸣器每 2 秒响一次、最多 30 秒（勿扰时不响），
 *   “知道了”或“10 分钟后”；被提醒叫醒的设备 1 分钟无操作就按原休眠方式睡回（在定时关机时段里则重新关机）。
 *   定时关机也走这张卡：30 秒倒数，可取消或立即关机。
 *
 * AJie reminder pages:
 * - Reminder list (app_ajie_remind): title, next time, repeat and switch; long-press a row for "删除".
 *   Adding and editing happen on the transfer page's "效率" tab.
 * - Alert card (app_ajie_alert): the main loop switches here when one is due; big time and title, a beep
 *   every 2 seconds for up to 30 seconds (silent during DND), "知道了" or "10 分钟后". A device the reminder
 *   woke goes back to sleep the usual way after a minute untouched (or powers off again inside the
 *   scheduled-off window). Scheduled power-off uses this card too: a 30-second countdown that can be
 *   cancelled or skipped.
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区；蜂鸣只在 on_tick 里。
 * Frozen: Taps act on release; render paints and records hit areas only; the buzzer sounds only in on_tick.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_alarm.h"
#include "ajie_prefs.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "app.h"
#include "display.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_buzzer.h"
#include "sleep.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

#define ROW_H 120
#define LIST_Y (AJ_BODY_TOP + 14)
#define ROWS 7

static const char* const k_repeat[AJ_REPEAT_COUNT] = { "不重复", "每天", "每周" };
static const char* const k_wday[7] = { "周四", "周五", "周六", "周日", "周一", "周二", "周三" };  // 1970-01-01 为周四 / Thursday

// “11-30 周一 14:30”。/ "11-30 Mon 14:30".
static void fmt_when(int32_t m, char* out, int n) {
    const int32_t days = m / 1440;
    int32_t z = days + 719468;
    const int32_t era = z / 146097, doe = z - era * 146097;
    const int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const int d = (int)(doy - (153 * mp + 2) / 5 + 1), mo = (int)(mp < 10 ? mp + 3 : mp - 9);
    snprintf(out, (size_t)n, "%02d-%02d %s %02d:%02d", mo, d, k_wday[days % 7], (int)(m % 1440 / 60), (int)(m % 60));
}

/* ---- 提醒列表 / Reminder list ---- */

static int s_page, s_sel = -1;
static EpdRect s_hit_del;
static char s_msg[48];

static int pages(void) {
    const int n = ajie_remind_count();
    return n ? (n + ROWS - 1) / ROWS : 1;
}

static void list_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    const int n = ajie_remind_count();
    char right[24];
    snprintf(right, sizeof(right), "%d / %d", n, AJ_REMIND_MAX);
    aj_header(fb, "提醒", true, n ? right : NULL);
    if (s_page >= pages()) s_page = pages() - 1;
    s_hit_del = (EpdRect){ 0 };
    int64_t now_s = 0;
    const bool dated = ajie_fx_now(&now_s);
    const int32_t now = (int32_t)(now_s / 60);
    if (!n) {
        EpdRect c = { AJ_MARGIN, LIST_Y + 120, AJ_W - 2 * AJ_MARGIN, 300 };
        aj_card(fb, c);
        aj_icon(fb, AJ_W / 2 - 32, c.y + 40, AJ_ICON_DIAL, 64, AJ_INK, AJ_WHITE);
        aj_text_center_t(fb, AJ_W / 2, c.y + 128, AJ_PX_H2, "还没有提醒", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, c.y + 190, AJ_PX_SMALL, "在传书网页「效率」里添加提醒", false, AJ_T_INK, 15);
    } else {
        const int first = s_page * ROWS, cnt = n - first < ROWS ? n - first : ROWS;
        EpdRect card = { AJ_MARGIN, LIST_Y, AJ_W - 2 * AJ_MARGIN, cnt * ROW_H };
        aj_card(fb, card);
        const int sh = aj_style() == 0 ? 6 : 0;
        for (int k = 0; k < cnt; k++) {
            aj_remind_t r;
            if (!ajie_remind_get(first + k, &r)) break;
            const int ry = card.y + k * ROW_H, xr = card.x + card.width - sh - 22;
            int tw = xr - 110 - (card.x + 26);
            if (first + k == s_sel) {
                s_hit_del = (EpdRect){ xr - 120, ry + (ROW_H - 64) / 2, 120, 64 };
                aj_fill(fb, s_hit_del, AJ_INK);
                aj_text_center_t(fb, s_hit_del.x + 60, s_hit_del.y + 14, AJ_PX_SMALL, "删除", true, 15, 0);
                tw -= 30;
            } else aj_switch(fb, xr, ry + ROW_H / 2, r.on);
            aj_text_fit_t(fb, card.x + 26, ry + 16, tw, AJ_PX_BODY, r.title, true, AJ_T_INK, 15);
            const int32_t next = dated ? ajie_remind_next(&r, now - 1) : r.at;
            char when[32], line[64];
            if (next < 0) snprintf(line, sizeof(line), "已过 · %s", k_repeat[r.repeat % AJ_REPEAT_COUNT]);
            else { fmt_when(next, when, sizeof(when)); snprintf(line, sizeof(line), "%s · %s", when, k_repeat[r.repeat % AJ_REPEAT_COUNT]); }
            aj_text_fit_t(fb, card.x + 26, ry + 68, tw, AJ_PX_TINY, line, false, AJ_T_INK, 15);
            if (k < cnt - 1) aj_fill(fb, (EpdRect){ card.x + 22, ry + ROW_H - 1, card.width - sh - 44, 2 }, AJ_INK);
        }
    }
    // 底部一行：勿扰与定时开关机的当前设定。/ Bottom line: current DND and schedule.
    char a[24], b[16], c2[16], line[96];
    ajie_fx_opt_label(AJ_FX_DND, ajie_fx_opt_current(AJ_FX_DND), a, sizeof(a));
    ajie_fx_opt_label(AJ_FX_OFF, ajie_fx_opt_current(AJ_FX_OFF), b, sizeof(b));
    ajie_fx_opt_label(AJ_FX_ON, ajie_fx_opt_current(AJ_FX_ON), c2, sizeof(c2));
    snprintf(line, sizeof(line), "勿扰 %s · 定时关机 %s · 开机 %s", a[0] ? a : "关闭", b[0] ? b : "关闭", c2[0] ? c2 : "关闭");
    aj_text_center_t(fb, AJ_W / 2, AJ_H - 104, AJ_PX_TINY, s_msg[0] ? s_msg : line, false, AJ_T_INK, 15);
    if (!dated && n) aj_text_center_t(fb, AJ_W / 2, AJ_H - 144, AJ_PX_TINY, "时间未校准，提醒暂不生效", true, AJ_T_INK, 15);
    aj_dots(fb, AJ_W / 2, AJ_H - 46, pages(), s_page);
}

static int row_at(int y) {
    if (y < LIST_Y) return -1;
    const int k = (y - LIST_Y) / ROW_H, i = s_page * ROWS + k;
    return k < ROWS && i < ajie_remind_count() ? i : -1;
}

static void list_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_sel = -1;
    s_msg[0] = 0;
}

static void list_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t list_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_U && s_page + 1 < pages()) { s_page++; s_sel = -1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_page > 0) { s_page--; s_sel = -1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type == UI_GESTURE_LONG_PRESS) {
        const int r = row_at(ev->y0);
        if (r < 0) return APP_REDRAW_NONE;
        s_sel = r;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    s_msg[0] = 0;
    if (s_hit_del.height && ui_rect_hit(s_hit_del, ev->x0, ev->y0)) {
        if (!ajie_remind_remove(s_sel)) snprintf(s_msg, sizeof(s_msg), "删除失败");
        s_sel = -1;
        return APP_REDRAW_PAGE;
    }
    if (s_sel >= 0) { s_sel = -1; return APP_REDRAW_PAGE; }
    const int r = row_at(ev->y0);
    aj_remind_t it;
    // 点整行切换开关。/ Tapping a row flips its switch.
    if (r >= 0 && ajie_remind_get(r, &it)) {
        if (!ajie_remind_set_on(r, !it.on)) snprintf(s_msg, sizeof(s_msg), "保存失败");
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

AJ_NAV_KEYS_V(remind, list_gesture)
AJ_NAV_POWER_V(remind, list_gesture, pages() > 1)

const app_desc_t app_ajie_remind = {
    .nav_keys = true,
    .on_key = remind_key,
    .wants_power_clicks = remind_pwant,
    .on_power_click = remind_pclick,
    .title = "提醒 Reminders",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = list_enter,
    .on_exit = list_exit,
    .render = list_render,
    .on_gesture = list_gesture,
};

/* ---- 提醒卡 / Alert card ---- */

#define RING_MS 30000
#define WOKE_IDLE_MS 60000
#define OFF_COUNTDOWN_S 30
#define CARD_Y (AJ_BODY_TOP + 40)
#define CARD_H 640

static uint32_t s_rev_shown;
static int64_t s_since_ms, s_touch_ms, s_last_beep_ms;
static bool s_ringing;
static int s_shown_left = -1;
static EpdRect s_hit_ok, s_hit_alt;

static int off_left(int64_t now) {
    const int l = OFF_COUNTDOWN_S - (int)((now - s_since_ms) / 1000);
    return l < 0 ? 0 : l;
}

static void alert_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char title[AJ_REMIND_TITLE];
    int32_t at = 0;
    const aj_alert_kind_t kind = ajie_alarm_pending(title, sizeof(title), &at, &s_rev_shown);
    const bool off = kind == AJ_ALERT_POWEROFF;
    aj_header(fb, off ? "定时关机" : "提醒", false, ajie_dnd_active() ? "勿扰中" : NULL);
    EpdRect c = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, CARD_H };
    aj_card_dark(fb, c);
    const int sh = aj_style() == 0 ? 6 : 0, cx = c.x + (c.width - sh) / 2;
    char t[32];
    snprintf(t, sizeof(t), "%02d:%02d", (int)(at % 1440 / 60), (int)(at % 60));
    aj_text_center_t(fb, cx, c.y + 60, AJ_PX_HERO + 30, t, true, 15, 0);
    aj_fill(fb, (EpdRect){ cx - 60, c.y + 280, 120, 6 }, AJ_WHITE);
    if (off) {
        const int left = off_left(ctx->now_ms);
        s_shown_left = left;
        snprintf(t, sizeof(t), "%d 秒后关机", left);
        aj_text_center_t(fb, cx, c.y + 336, AJ_PX_H1, t, true, 15, 0);
        char line[64], on[16];
        ajie_fx_opt_label(AJ_FX_ON, ajie_fx_opt_current(AJ_FX_ON), on, sizeof(on));
        if (ajie_sched_on_min() >= 0) snprintf(line, sizeof(line), "%s 自动开机", on);
        else snprintf(line, sizeof(line), "长按电源键 1 秒开机");
        aj_text_center_t(fb, cx, c.y + 440, AJ_PX_BODY, line, false, 15, 0);
    } else {
        // 一行放得下就居中。/ Center when it fits on one line.
        if (aj_text_w(AJ_PX_H1, title, true) <= c.width - sh - 80) aj_text_center_t(fb, cx, c.y + 336, AJ_PX_H1, title, true, 15, 0);
        else aj_text_wrap_t(fb, c.x + 40, c.y + 330, c.width - sh - 80, AJ_PX_H1, AJ_PX_H1 + 18, title, 4, true, 15, 0);
    }
    const int gap = 20, bw = (AJ_W - 2 * AJ_MARGIN - gap) / 2, by = CARD_Y + CARD_H + 60;
    s_hit_ok = (EpdRect){ AJ_MARGIN, by, bw, 110 };
    s_hit_alt = (EpdRect){ AJ_MARGIN + bw + gap, by, bw, 110 };
    aj_button(fb, s_hit_ok, off ? "立即关机" : "知道了", true);
    aj_button(fb, s_hit_alt, off ? "取消" : "10 分钟后", false);
}

static void alert_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    s_since_ms = s_touch_ms = ctx->now_ms;
    s_last_beep_ms = 0;
    s_ringing = true;
    ajie_alarm_pending(NULL, 0, NULL, &s_rev_shown);
}

static void alert_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    // 用按键离开也算处理过了。/ Leaving with a key counts as handled.
    if (ajie_alarm_pending(NULL, 0, NULL, NULL) == AJ_ALERT_POWEROFF) ajie_alarm_cancel_poweroff();
    else ajie_alarm_dismiss();
}

// 定时关机：画一张关机卡，写好闹钟后让 PMU 断电；只有失败才返回。/ Scheduled off: paint, arm, cut power; returns only on failure.
static void power_off_now(app_ctx_t* ctx) {
    ui_clear_page(ctx->fb);
    EpdRect c = { AJ_MARGIN, 380, AJ_W - 2 * AJ_MARGIN, 380 };
    aj_card_dark(ctx->fb, c);
    const int cx = c.x + (c.width - (aj_style() == 0 ? 6 : 0)) / 2;
    aj_icon(ctx->fb, cx - 32, c.y + 50, AJ_ICON_POWER, 64, AJ_WHITE, AJ_INK);
    aj_text_center_t(ctx->fb, cx, c.y + 150, AJ_PX_H1, "已定时关机", true, 15, 0);
    char on[16], line[48];
    ajie_fx_opt_label(AJ_FX_ON, ajie_fx_opt_current(AJ_FX_ON), on, sizeof(on));
    if (ajie_sched_on_min() >= 0) snprintf(line, sizeof(line), "%s 自动开机", on);
    else snprintf(line, sizeof(line), "长按电源键 1 秒开机");
    aj_text_center_t(ctx->fb, cx, c.y + 240, AJ_PX_BODY, line, false, 15, 0);
    guard_draw_result(ctx->hl, update_display_full(ctx->hl));
    ajie_stats_flush();
    ajie_alarm_dismiss();
    ajie_alarm_arm_host_sleep(true);
    (void)app_enter_host_sleep(APP_SLEEP_OFF);
}

static void beep_pair(void) {
    (void)read_pico_buzzer_tone(2000, 120);
    vTaskDelay(pdMS_TO_TICKS(80));
    (void)read_pico_buzzer_tone(2600, 160);
}

static app_redraw_t alert_tick(app_ctx_t* ctx) {
    uint32_t rev;
    const aj_alert_kind_t kind = ajie_alarm_pending(NULL, 0, NULL, &rev);
    if (kind == AJ_ALERT_NONE) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (rev != s_rev_shown) {
        // 又来一条：重新响。/ Another one arrived: ring again.
        s_since_ms = s_touch_ms = ctx->now_ms;
        s_ringing = true;
        return APP_REDRAW_PAGE;
    }
    const int64_t now = ctx->now_ms;
    if (ctx->touch && ctx->touch->touched) { s_touch_ms = now; s_ringing = false; return APP_REDRAW_NONE; }
    if (kind == AJ_ALERT_POWEROFF) {
        if (s_ringing && !ajie_dnd_active()) { s_ringing = false; beep_pair(); }
        const int left = off_left(now);
        if (left == 0) {
            power_off_now(ctx);
            // 下电失败才会回来。/ Only a failed power-down returns here.
            ctx->request_return = true;
            return APP_REDRAW_NONE;
        }
        if (left != s_shown_left && left % 5 == 0) return APP_REDRAW_PAGE;
        return APP_REDRAW_NONE;
    }
    if (s_ringing && now - s_since_ms < RING_MS) {
        if (now - s_last_beep_ms >= 2000) {
            s_last_beep_ms = now;
            if (!ajie_dnd_active()) beep_pair();
        }
    } else s_ringing = false;
    // 被叫醒的：一分钟没人理就睡回去（定时关机时段里直接关机）。/ Woken: back to sleep after a quiet minute (off inside the off window).
    if (ajie_alarm_woke() && now - s_touch_ms >= WOKE_IDLE_MS) {
        if (ajie_sched_off_window()) { power_off_now(ctx); ctx->request_return = true; return APP_REDRAW_NONE; }
        ajie_alarm_dismiss();
        ctx->request_return = true;
        ctx->request_lock = true;
        return APP_REDRAW_NONE;
    }
    // 醒着时：按自动休眠设置锁屏（本页不计空闲）。/ Awake: lock after the auto-sleep setting (this page blocks idle).
    const int mins = ajie_prefs_auto_sleep_min();
    if (!ajie_alarm_woke() && mins > 0 && now - s_touch_ms >= (int64_t)mins * 60000) {
        ajie_alarm_dismiss();
        ctx->request_return = true;
        ctx->request_lock = true;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t alert_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    s_touch_ms = ctx->now_ms;
    s_ringing = false;
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const aj_alert_kind_t kind = ajie_alarm_pending(NULL, 0, NULL, NULL);
    if (ui_rect_hit(s_hit_ok, ev->x0, ev->y0)) {
        if (kind == AJ_ALERT_POWEROFF) { power_off_now(ctx); ctx->request_return = true; return APP_REDRAW_NONE; }
        ajie_alarm_dismiss();
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    if (ui_rect_hit(s_hit_alt, ev->x0, ev->y0)) {
        if (kind == AJ_ALERT_POWEROFF) ajie_alarm_cancel_poweroff();
        else ajie_alarm_snooze(10);
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_alert = {
    .title = "提醒卡 Alert",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = alert_enter,
    .on_exit = alert_exit,
    .render = alert_render,
    .on_gesture = alert_gesture,
    .on_tick = alert_tick,
};
