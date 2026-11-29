/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 番茄钟：专注 / 短休息循环（默认 25 / 5 分钟，可设 15–60 / 3–15），每 4 轮专注后一次长休息；
 * 另有倒计时（5/10/15/25/45/60 分钟）。大字只显示剩余分钟，每分钟用 GL16 局刷一次计时卡（省电，不每秒刷）；
 * 到点蜂鸣三声（夜间勿扰时不响），专注结束自动进入休息，并把这个番茄记进 ajie_focus（按天统计）。
 * 停在本页不计空闲自动休眠；没在计时时页面按“自动休眠”设置自己请求锁屏，效果与空闲休眠一致。
 * 参考了常见墨水屏番茄钟（大号剩余分钟 + 轮次方块 + 分钟级刷新）的做法。
 *
 * AJie pomodoro: focus / short-break cycles (25 / 5 minutes by default, settable 15–60 / 3–15) with a
 * long break after every 4 focus rounds, plus a countdown (5/10/15/25/45/60 minutes). The big digits show
 * whole minutes left and the timer card is pushed with GL16 once a minute (saving power, no per-second
 * refresh); the buzzer beeps three times at the end (silent during night DND), a focus round moves on to
 * its break by itself and is recorded in ajie_focus (per-day stats).
 * Idle auto-sleep is blocked on this page; while nothing runs, the page requests the lock itself after
 * the auto-sleep setting, matching idle sleep. Follows common e-ink pomodoro designs (big minutes left,
 * round squares, minute-level refresh).
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区；蜂鸣只在 on_tick 里。
 * Frozen: Taps act on release; render paints and records hit areas only; the buzzer sounds only in on_tick.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_alarm.h"
#include "ajie_focus.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_buzzer.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

#define CARD_Y 296
#define CARD_H 420
#define PRESET_Y (CARD_Y + CARD_H + 30)

typedef enum { M_POMODORO = 0, M_COUNTDOWN } mode_t_;
typedef enum { P_FOCUS = 0, P_BREAK, P_LONG } phase_t;
typedef enum { S_IDLE = 0, S_RUNNING, S_PAUSED, S_DONE } state_t;

static const int k_presets[6] = { 5, 10, 15, 25, 45, 60 };

static mode_t_ s_mode;
static phase_t s_phase;
static state_t s_state;
static int s_preset = 3;     // 倒计时预设下标 / Countdown preset index
static int64_t s_end_ms;     // 运行时的结束时刻 / End time while running
static int64_t s_left_ms;    // 暂停或未开始时的剩余 / Remaining while paused or idle
static int s_round;          // 本轮循环里完成的专注次数 / Focus rounds finished in this cycle
static int s_shown_min = -1; // 上次显示的分钟 / Minutes last drawn
static int64_t s_touch_ms;   // 最近一次操作 / Last interaction
static bool s_beep;          // 待响铃 / Beep pending

static EpdRect s_hit_mode[2], s_hit_preset[6], s_hit_start, s_hit_reset, s_hit_len, s_hit_brk;

static int total_min(void) {
    if (s_mode == M_COUNTDOWN) return k_presets[s_preset];
    return s_phase == P_FOCUS ? ajie_focus_len_min() : s_phase == P_LONG ? ajie_focus_long_min() : ajie_focus_break_min();
}

static void reset_timer(void) {
    s_state = S_IDLE;
    s_left_ms = (int64_t)total_min() * 60000;
}

static int64_t left_ms(int64_t now) {
    if (s_state == S_RUNNING) {
        int64_t l = s_end_ms - now;
        return l < 0 ? 0 : l;
    }
    return s_left_ms;
}

// 剩余分钟向上取整，最后不到一分钟显示 1。/ Whole minutes left rounded up; the last partial minute shows 1.
static int left_min(int64_t now) { return (int)((left_ms(now) + 59999) / 60000); }

static const char* phase_label(void) {
    if (s_state == S_DONE) return s_mode == M_POMODORO ? "休息结束" : "时间到";
    if (s_mode == M_COUNTDOWN) return "倒计时";
    return s_phase == P_FOCUS ? "专注" : s_phase == P_LONG ? "长休息" : "休息";
}

/* ---- 绘制 / Drawing ---- */

static void draw_card(uint8_t* fb, int64_t now) {
    EpdRect c = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, CARD_H };
    const bool dark = s_state == S_RUNNING;
    if (dark) aj_card_dark(fb, c);
    else aj_card(fb, c);
    const int sh = aj_style() == 0 ? 6 : 0;
    const int ink = dark ? 15 : AJ_T_INK, bg = dark ? 0 : 15;
    const int cx = c.x + (c.width - sh) / 2;
    aj_text_center_t(fb, cx, c.y + 34, AJ_PX_H2, phase_label(), true, ink, bg);
    char v[16];
    if (s_state == S_DONE) snprintf(v, sizeof(v), "0");
    else snprintf(v, sizeof(v), "%d", left_min(now));
    const int big = 220;
    const int vw = aj_text_w(big, v, true);
    const int uw = aj_text_w(AJ_PX_H2, "分钟", false);
    const int x0 = cx - (vw + 16 + uw) / 2;
    aj_text_t(fb, x0, c.y + 96, big, v, true, ink, bg);
    aj_text_t(fb, x0 + vw + 16, c.y + 96 + big - AJ_PX_H2 - 30, AJ_PX_H2, "分钟", false, ink, bg);
    // 进度条与今日统计。/ Progress bar and today's tally.
    const int64_t total = (int64_t)total_min() * 60000;
    int pct = s_state == S_DONE ? 100 : (int)((total - left_ms(now)) * 100 / (total ? total : 1));
    EpdRect bar = { c.x + 48, c.y + CARD_H - 96, c.width - sh - 96, 14 };
    const uint8_t fg = dark ? AJ_WHITE : AJ_INK;
    aj_round_stroke(fb, (EpdRect){ bar.x - 3, bar.y - 3, bar.width + 6, bar.height + 6 }, 10, 2, fg);
    aj_round_fill(fb, (EpdRect){ bar.x, bar.y, bar.width * pct / 100, bar.height }, 7, fg);
    char line[64];
    if (s_mode == M_POMODORO) snprintf(line, sizeof(line), "今日 %d 个番茄 · 专注 %d 分钟", ajie_focus_today_count(), ajie_focus_today_min());
    else snprintf(line, sizeof(line), "共 %d 分钟", total_min());
    aj_text_center_t(fb, cx, c.y + CARD_H - 66, AJ_PX_SMALL, line, false, ink, bg);
}

static void timer_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "番茄钟", true, ajie_dnd_active() ? "勿扰中" : NULL);
    const int gap = 20, bw = (AJ_W - 2 * AJ_MARGIN - gap) / 2, by = AJ_BODY_TOP + 20;
    static const char* const k_modes[2] = { "番茄钟", "倒计时" };
    for (int i = 0; i < 2; i++) {
        s_hit_mode[i] = (EpdRect){ AJ_MARGIN + i * (bw + gap), by, bw, 84 };
        aj_button(fb, s_hit_mode[i], k_modes[i], s_mode == (mode_t_)i);
    }
    s_shown_min = left_min(ctx->now_ms);
    draw_card(fb, ctx->now_ms);
    memset(s_hit_preset, 0, sizeof(s_hit_preset));
    s_hit_len = s_hit_brk = (EpdRect){ 0 };
    if (s_mode == M_COUNTDOWN) {
        const int pw = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3, ph = 84;
        for (int i = 0; i < 6; i++) {
            EpdRect r = { AJ_MARGIN + (i % 3) * (pw + gap), PRESET_Y + (i / 3) * (ph + gap), pw, ph };
            char t[16];
            snprintf(t, sizeof(t), "%d 分钟", k_presets[i]);
            aj_button(fb, r, t, i == s_preset);
            if (s_state != S_RUNNING) s_hit_preset[i] = r;
        }
    } else {
        // 一轮四个方块：实心为已完成的专注；长休息时四格全满。/ Four squares per cycle; all four during the long break.
        const int n = AJ_FOCUS_LONG_EVERY, sz = 56, sg = 28, w = n * sz + (n - 1) * sg;
        const int x0 = (AJ_W - w) / 2, y0 = PRESET_Y + 10;
        const int filled = s_phase == P_LONG ? n : s_round % n;
        for (int i = 0; i < n; i++) {
            EpdRect r = { x0 + i * (sz + sg), y0, sz, sz };
            if (i < filled) aj_round_fill(fb, r, 12, AJ_INK);
            else aj_round_stroke(fb, r, 12, 3, AJ_INK);
        }
        char t[64];
        snprintf(t, sizeof(t), "每 %d 轮长休息 %d 分钟", n, ajie_focus_long_min());
        aj_text_center_t(fb, AJ_W / 2, y0 + sz + 22, AJ_PX_SMALL, t, false, AJ_T_SUB, 15);
        // 时长按钮：不在计时时点一下换下一档。/ Length buttons: tap to step while not running.
        const int ly = y0 + sz + 74;
        s_hit_len = (EpdRect){ AJ_MARGIN, ly, bw, 76 };
        s_hit_brk = (EpdRect){ AJ_MARGIN + bw + gap, ly, bw, 76 };
        snprintf(t, sizeof(t), "专注 %d 分", ajie_focus_len_min());
        aj_button(fb, s_hit_len, t, false);
        snprintf(t, sizeof(t), "休息 %d 分", ajie_focus_break_min());
        aj_button(fb, s_hit_brk, t, false);
        if (s_state == S_RUNNING) s_hit_len = s_hit_brk = (EpdRect){ 0 };
    }
    const int ay = AJ_H - 60 - 96;
    s_hit_start = (EpdRect){ AJ_MARGIN, ay, bw, 96 };
    s_hit_reset = (EpdRect){ AJ_MARGIN + bw + gap, ay, bw, 96 };
    const char* go = s_state == S_RUNNING ? "暂停" : s_state == S_PAUSED ? "继续" : s_state == S_DONE ? "再来一次" : "开始";
    if (s_state == S_DONE && s_mode == M_POMODORO) go = "开始专注";
    aj_button(fb, s_hit_start, go, true);
    aj_button(fb, s_hit_reset, "重置", false);
}

/* ---- 操作 / Actions ---- */

static void start(int64_t now) {
    if (s_state == S_DONE || s_state == S_IDLE) {
        if (s_state == S_DONE) reset_timer();
        s_left_ms = (int64_t)total_min() * 60000;
    }
    s_end_ms = now + s_left_ms;
    s_state = S_RUNNING;
}

static void toggle(int64_t now) {
    if (s_state == S_RUNNING) {
        s_left_ms = left_ms(now);
        s_state = S_PAUSED;
    } else {
        start(now);
    }
}

// 时长换下一档。/ Step a length to the next option.
static void step_opt(aj_fx_opt_t k) {
    const int n = ajie_fx_opt_count(k), cur = ajie_fx_opt_current(k);
    ajie_fx_opt_set(k, cur < 0 ? 0 : (cur + 1) % n);
    if (s_state != S_RUNNING && s_state != S_PAUSED) reset_timer();
}

static app_redraw_t timer_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    s_touch_ms = ctx->now_ms;
    if (ev->type == UI_GESTURE_SWIPE_R && s_state != S_RUNNING) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int i = 0; i < 2; i++) {
        if (ui_rect_hit(s_hit_mode[i], x, y) && s_mode != (mode_t_)i) {
            s_mode = (mode_t_)i;
            s_phase = P_FOCUS;
            reset_timer();
            return APP_REDRAW_PAGE;
        }
    }
    for (int i = 0; i < 6; i++) {
        if (s_hit_preset[i].height && ui_rect_hit(s_hit_preset[i], x, y)) {
            s_preset = i;
            reset_timer();
            return APP_REDRAW_PAGE;
        }
    }
    if (s_hit_len.height && ui_rect_hit(s_hit_len, x, y)) { step_opt(AJ_FX_FOCUS); return APP_REDRAW_PAGE; }
    if (s_hit_brk.height && ui_rect_hit(s_hit_brk, x, y)) { step_opt(AJ_FX_BREAK); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_hit_start, x, y)) { toggle(ctx->now_ms); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_hit_reset, x, y)) {
        if (s_mode == M_POMODORO) { s_phase = P_FOCUS; s_round = 0; }
        reset_timer();
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static void beep3(void) {
    for (int i = 0; i < 3; i++) {
        (void)read_pico_buzzer_tone(2400, 160);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
}

static app_redraw_t timer_tick(app_ctx_t* ctx) {
    if (s_beep) {
        s_beep = false;
        if (!ajie_dnd_active()) beep3();
    }
    if (s_state != S_RUNNING) {
        // 不在计时：按自动休眠设置自己锁屏。/ Not running: lock after the auto-sleep setting.
        const int mins = ajie_prefs_auto_sleep_min();
        if (mins > 0 && ctx->now_ms - s_touch_ms >= (int64_t)mins * 60000) {
            s_touch_ms = ctx->now_ms;
            ctx->request_lock = true;
        }
        return APP_REDRAW_NONE;
    }
    if (ctx->touch && ctx->touch->touched) return APP_REDRAW_NONE;
    if (left_ms(ctx->now_ms) == 0) {
        s_beep = true;  // 先刷屏，下一轮再响。/ Present first, beep next tick.
        s_touch_ms = ctx->now_ms;
        if (s_mode == M_POMODORO && s_phase == P_FOCUS) {
            ajie_focus_record(ajie_focus_len_min());
            s_round++;
            s_phase = s_round % AJ_FOCUS_LONG_EVERY == 0 ? P_LONG : P_BREAK;
            s_left_ms = (int64_t)total_min() * 60000;
            s_end_ms = ctx->now_ms + s_left_ms;  // 休息自动开始 / The break starts by itself
        } else {
            if (s_mode == M_POMODORO) {
                if (s_phase == P_LONG) s_round = 0;
                s_phase = P_FOCUS;
            }
            s_state = S_DONE;
            s_left_ms = 0;
        }
        return APP_REDRAW_PAGE;
    }
    if (left_min(ctx->now_ms) == s_shown_min) return APP_REDRAW_NONE;
    s_shown_min = left_min(ctx->now_ms);
    ui_clear_rect_fast(ctx->fb, (EpdRect){ 0, CARD_Y, AJ_W, CARD_H });
    draw_card(ctx->fb, ctx->now_ms);
    return APP_REDRAW_AREA;
}

static EpdRect timer_area(app_ctx_t* ctx) {
    (void)ctx;
    return (EpdRect){ 0, CARD_Y, AJ_W, CARD_H };
}

// 计时卡用 GL16 局刷，大字边缘不起锯齿。/ GL16 for the timer card so big digits stay smooth.
static bool timer_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_GL16, timer_area(ctx)));
    return true;
}

static void timer_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    s_touch_ms = ctx->now_ms;
    if (s_state == S_IDLE) reset_timer();
}

static void timer_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t timer_key(app_ctx_t* ctx, int key) {
    s_touch_ms = ctx->now_ms;
    if (key != UI_KEY_1) return APP_REDRAW_NONE;
    toggle(ctx->now_ms);  // KEY1：开始 / 暂停。/ KEY1 starts or pauses.
    return APP_REDRAW_PAGE;
}
// 电源键单击 = 开始 / 暂停；双击 = 重置（不在计时时）。/ Power key: click starts/pauses; double click resets (when stopped).
static bool timer_pwant(void) { return ajie_prefs_pwr_turn(); }
static app_redraw_t timer_pclick(app_ctx_t* ctx, int dir) {
    s_touch_ms = ctx->now_ms;
    if (dir > 0) { toggle(ctx->now_ms); return APP_REDRAW_PAGE; }
    if (s_state == S_RUNNING) return APP_REDRAW_NONE;
    if (s_mode == M_POMODORO) { s_phase = P_FOCUS; s_round = 0; }
    reset_timer();
    return APP_REDRAW_PAGE;
}

const app_desc_t app_ajie_timer = {
    .title = "番茄钟 Pomodoro",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = timer_enter,
    .on_exit = timer_exit,
    .render = timer_render,
    .present = timer_present,
    .on_gesture = timer_gesture,
    .nav_keys = true,
    .on_key = timer_key,
    .wants_power_clicks = timer_pwant,
    .on_power_click = timer_pclick,
    .on_tick = timer_tick,
    .area_hint = timer_area,
};
