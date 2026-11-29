/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 秒表：开始 / 暂停 / 继续、计次 / 复位，最多 60 次计次，标出最快和最慢。为省电，运行时只每秒
 * GL16 局刷时间那一小块（只到秒），按下时整页刷新并显示到百分之一秒。计时用 esp_timer，离开本页仍在走。
 * 交互参考 AOSP DeskClock 的秒表（Apache-2.0，只参考交互，代码为自写）。
 *
 * AJie stopwatch: start / pause / resume, lap / reset, up to 60 laps with the fastest and slowest
 * marked. To save power it only GL16-refreshes the small time area once a second while running (to the
 * second); a press repaints the page with hundredths. Timing uses esp_timer and keeps running off-page.
 * Interaction follows AOSP DeskClock's stopwatch (Apache-2.0; ideas only, code written here).
 *
 * 冻结：render 只画图并记命中区。/ Frozen: render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_timer.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

#define LAP_MAX 60
#define DISP (EpdRect){ AJ_MARGIN, AJ_BODY_TOP + 16, AJ_W - 2 * AJ_MARGIN, 250 }

static bool s_run;
static int64_t s_t0_us, s_acc_ms;  // 本段起点、此前累计 / Segment start and earlier total
static int32_t s_laps[LAP_MAX];   // 每次计次时的总时长 / Total time at each lap
static int s_nlaps;
static int s_last_sec = -1, s_ticks;
static EpdRect s_left, s_right;

static int64_t elapsed_ms(void) { return s_acc_ms + (s_run ? (esp_timer_get_time() - s_t0_us) / 1000 : 0); }

static void fmt(int64_t ms, bool hundredths, char* out, size_t cap) {
    const int64_t s = ms / 1000;
    const int h = (int)(s / 3600), m = (int)(s / 60 % 60), sec = (int)(s % 60), cs = (int)(ms / 10 % 100);
    if (h) snprintf(out, cap, hundredths ? "%d:%02d:%02d.%02d" : "%d:%02d:%02d", h, m, sec, cs);
    else snprintf(out, cap, hundredths ? "%02d:%02d.%02d" : "%02d:%02d", m, sec, cs);
}

static void draw_time(uint8_t* fb) {
    const EpdRect d = DISP;
    aj_fill(fb, d, AJ_WHITE);
    aj_card(fb, d);
    const int sh = aj_style() == 0 ? 6 : 0;
    char t[24];
    const int64_t ms = elapsed_ms();
    fmt(ms, !s_run, t, sizeof(t));
    int px = AJ_PX_HERO;
    while (px > 60 && aj_text_w(px, t, true) > d.width - sh - 40) px -= 6;
    aj_text_center_t(fb, d.x + (d.width - sh) / 2, d.y + (d.height - sh - px) / 2 - 10, px, t, true, AJ_T_INK, 15);
    aj_text_t(fb, d.x + 24, d.y + 18, AJ_PX_TINY, s_run ? "计时中" : ms ? "已暂停" : "准备", true, AJ_T_INK, 15);
}

static void sw_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "秒表", true, NULL);
    draw_time(fb);
    const EpdRect d = DISP;
    const int by = d.y + d.height + 26, bw = (AJ_W - 2 * AJ_MARGIN - 24) / 2;
    s_left = (EpdRect){ AJ_MARGIN, by, bw, 120 };
    s_right = (EpdRect){ AJ_MARGIN + bw + 24, by, bw, 120 };
    const bool idle = !s_run && elapsed_ms() == 0;
    aj_button(fb, s_left, s_run ? "计次" : "复位", false);
    aj_button(fb, s_right, s_run ? "暂停" : idle ? "开始" : "继续", true);
    if (!s_nlaps) return;
    // 计次列表：新的在上；只有两次以上才标最快最慢。/ Laps, newest first; fastest/slowest once there are two.
    int fast = 0, slow = 0;
    for (int i = 1; i < s_nlaps; i++) {
        const int32_t li = s_laps[i] - s_laps[i - 1];
        if (li < s_laps[fast] - (fast ? s_laps[fast - 1] : 0)) fast = i;
        if (li > s_laps[slow] - (slow ? s_laps[slow - 1] : 0)) slow = i;
    }
    int y = by + 150;
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, "计次") + 8;
    for (int i = s_nlaps - 1; i >= 0 && y + 70 < AJ_H; i--) {
        char a[24], b[24], n[24];
        fmt(s_laps[i] - (i ? s_laps[i - 1] : 0), true, a, sizeof(a));
        fmt(s_laps[i], true, b, sizeof(b));
        snprintf(n, sizeof(n), "计次 %d", i + 1);
        const bool tag = s_nlaps >= 2 && (i == fast || i == slow);
        aj_text_t(fb, AJ_MARGIN, y + 14, AJ_PX_SMALL, n, false, AJ_T_INK, 15);
        if (tag) {
            const char* tg = i == fast ? "最快" : "最慢";
            const int tw = aj_text_w(AJ_PX_TINY, tg, true) + 16;
            aj_fill(fb, (EpdRect){ AJ_MARGIN + 130, y + 14, tw, 34 }, AJ_INK);
            aj_text_t(fb, AJ_MARGIN + 138, y + 17, AJ_PX_TINY, tg, true, 15, 0);
        }
        aj_text_t(fb, AJ_MARGIN + 250, y + 10, AJ_PX_BODY, a, true, AJ_T_INK, 15);
        aj_text_right_t(fb, AJ_W - AJ_MARGIN, y + 14, AJ_PX_SMALL, b, false, AJ_T_INK, 15);
        aj_hline(fb, AJ_MARGIN, y + 66, AJ_W - 2 * AJ_MARGIN, AJ_INK);
        y += 70;
    }
}

static void sw_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_last_sec = -1;
}

static void sw_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t sw_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_right, x, y)) {
        if (s_run) { s_acc_ms = elapsed_ms(); s_run = false; }
        else { s_t0_us = esp_timer_get_time(); s_run = true; }
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_left, x, y)) {
        if (s_run) { if (s_nlaps < LAP_MAX) s_laps[s_nlaps++] = (int32_t)elapsed_ms(); }
        else { s_acc_ms = 0; s_nlaps = 0; }
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

// 运行时每秒只局刷时间块；每 10 分钟交给主循环整页刷一次清残影。
// While running, refresh only the time block each second; every 10 minutes let the loop repaint the page.
static app_redraw_t sw_tick(app_ctx_t* ctx) {
    if (!s_run) return APP_REDRAW_NONE;
    const int sec = (int)(elapsed_ms() / 1000);
    if (sec == s_last_sec) return APP_REDRAW_NONE;
    s_last_sec = sec;
    if (++s_ticks % 600 == 0) return APP_REDRAW_PAGE;
    draw_time(ctx->fb);
    return APP_REDRAW_AREA;
}

static EpdRect sw_area(app_ctx_t* ctx) { (void)ctx; return DISP; }

static bool sw_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_GL16, sw_area(ctx)));
    return true;
}

// 实体键：左 = 计次/清零，中 = 开始/暂停，右 = 全局（返回）；电源键单击 = 开始/暂停，双击 = 计次/清零。
// Hardware keys: left = lap/reset, middle = start/pause, right = global (back); power click = start/pause, double = lap/reset.
static app_redraw_t sw_key(app_ctx_t* ctx, int key) {
    if (key == UI_KEY_1) return AJ_TAP_RECT(sw_gesture, ctx, s_left);
    if (key == UI_KEY_2) return AJ_TAP_RECT(sw_gesture, ctx, s_right);
    return APP_REDRAW_NONE;
}
static bool sw_pwant(void) { return ajie_prefs_pwr_turn(); }
static app_redraw_t sw_pclick(app_ctx_t* ctx, int dir) {
    return dir > 0 ? AJ_TAP_RECT(sw_gesture, ctx, s_right) : AJ_TAP_RECT(sw_gesture, ctx, s_left);
}

const app_desc_t app_ajie_stopwatch = {
    .nav_keys = true,
    .on_key = sw_key,
    .wants_power_clicks = sw_pwant,
    .on_power_click = sw_pclick,
    .title = "秒表 Stopwatch",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = sw_enter,
    .on_exit = sw_exit,
    .render = sw_render,
    .on_gesture = sw_gesture,
    .on_tick = sw_tick,
    .area_hint = sw_area,
    .present = sw_present,
};
