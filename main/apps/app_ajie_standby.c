/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 待机：整屏表盘，左右滑换（底部圆点）：老黄历、随手写时钟、数字 / 表盘 / 日历时钟配今日诗词。
 * 老黄历上下滑看前后一天；随手写时钟点按黑白反转、上下滑换一种笔迹。每分钟 GL16 局刷，
 * 每十分钟整页刷一次；30 秒不碰屏就藏起标题和圆点（沉浸），再碰一下先恢复。停留时不自动休眠。
 * 交互与表盘设计移植自 CrossMux StandbyActivity（MIT，许可全文见 ui/ajie_sloppy.c）。
 *
 * AJie standby: full-screen faces switched by left/right swipes (dots at the bottom): almanac,
 * hand-drawn clock, and the digital / dial / calendar clocks with today's poem. On the almanac,
 * vertical swipes step days; on the hand-drawn clock a tap inverts and vertical swipes re-roll the
 * pen. Minute updates use a GL16 area refresh, a full page every ten minutes; after 30 s without a
 * touch the title and dots hide (immersive) and the next touch brings them back first. Idle sleep
 * is blocked while here. Interaction and faces are ported from CrossMux StandbyActivity (MIT; full
 * license text in ui/ajie_sloppy.c).
 *
 * 冻结：不做定时浅睡（现有睡眠接口只有按键 / 拿起唤醒，没有安全的定时唤醒）；render 只画图并记命中区。
 * Frozen: No timed light sleep (the sleep helpers only wake on key or pickup, with no safe timer wake);
 * render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_almanac_face.h"
#include "ajie_lunar.h"
#include "ajie_sloppy.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_random.h"
#include "read_pico_pmu.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define IMMERSIVE_MS 30000
#define FACE_TOP 56
#define FACE_BOTTOM 48
#define SLOPPY_R ((EpdRect){ 24, 110, AJ_W - 48, 860 })
#define CLOCK_Y 258
#define POEM_Y 578

typedef enum { F_ALMANAC = 0, F_SLOPPY, F_DIGITAL, F_DIAL, F_CALENDAR, F_COUNT } face_t;

static const char* const k_titles[F_COUNT] = { "老黄历", "随手写", "数字", "表盘", "日历" };

static int s_face;               // 当前表盘，离页后保留 / Current face, kept across visits
static bool s_invert;            // 随手写反白 / Hand-drawn face inverted
static bool s_immersive;
static int s_day_off;            // 老黄历相对今天的天数 / Almanac offset from today
static int64_t s_input_ms;
static int64_t s_check_ms;
static int s_last_minute = -2;
static int s_last_day = -1;
static int s_minute_pushes;
static EpdRect s_today_btn;
static aj_sloppy_style_t s_style;
static aj_sloppy_seeds_t s_seeds;  // 440 字节 / 440 bytes

static bool now_local(int* y, int* mo, int* d, int* wd, int* h, int* mi) {
    return aj_local_time(y, mo, d, wd, h, mi);
}

static void reroll(void) {
    uint32_t seed = esp_random();
    aj_sloppy_roll_style(seed, &s_style);
    aj_sloppy_prepare(seed, &s_style, &s_seeds);
}

static bool inverted(void) { return s_face == F_SLOPPY && s_invert; }

static void dots(uint8_t* fb, int count, int active, uint8_t ink) {
    const int gap = 22, y = AJ_H - 22;
    int x = AJ_W / 2 - (count - 1) * gap / 2;
    for (int i = 0; i < count; i++, x += gap) {
        if (i == active) aj_round_fill(fb, (EpdRect){ x - 12, y - 5, 24, 10 }, 5, ink);
        else aj_round_stroke(fb, (EpdRect){ x - 6, y - 6, 12, 12 }, 6, 2, ink);
    }
}

static void unsynced(uint8_t* fb, int y, bool inv) {
    aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_H2, "联网后自动对时", true, inv ? 15 : AJ_T_INK, inv ? 0 : 15);
}

static void draw_almanac(uint8_t* fb) {
    int y, mo, d, wd, h, mi;
    if (!now_local(&y, &mo, &d, &wd, &h, &mi)) { unsynced(fb, AJ_H / 2 - 30, false); return; }
    int yy, mm, dd;
    ajie_civil_from_days(ajie_days_from_civil(y, mo, d) + s_day_off, &yy, &mm, &dd);
    aj_almanac_face_draw(fb, (EpdRect){ 0, FACE_TOP, AJ_W, AJ_H - FACE_TOP - FACE_BOTTOM }, yy, mm, dd);
}

static void draw_sloppy(uint8_t* fb) {
    const bool inv = inverted();
    int y, mo, d, wd, h, mi;
    if (!now_local(&y, &mo, &d, &wd, &h, &mi)) { unsynced(fb, AJ_H / 2 - 30, inv); return; }
    char t[8];
    snprintf(t, sizeof(t), "%02d\n%02d", h, mi);
    aj_sloppy_draw(fb, &s_style, &s_seeds, t, SLOPPY_R, inv ? AJ_WHITE : AJ_INK);
    char line[64];
    aj_lunar_t l;
    if (ajie_lunar_from_solar(y, mo, d, &l))
        snprintf(line, sizeof(line), "%d月%d日  星期%s  %s", mo, d, aj_wday_names[wd], l.date_str);
    else snprintf(line, sizeof(line), "%d月%d日  星期%s", mo, d, aj_wday_names[wd]);
    aj_text_center_t(fb, AJ_W / 2, 1010, AJ_PX_H2, line, false, inv ? 15 : AJ_T_INK, inv ? 0 : 15);
}

static void draw_clock(uint8_t* fb, aj_clock_style_t style) {
    aj_w_clock(fb, (EpdRect){ AJ_MARGIN, CLOCK_Y, AJ_W - 2 * AJ_MARGIN, 240 }, style);
    EpdRect card = { AJ_MARGIN, POEM_Y, AJ_W - 2 * AJ_MARGIN, 380 };
    aj_card(fb, card);
    aj_text_t(fb, card.x + 28, card.y + 24, AJ_PX_TINY, "今日诗词", true, AJ_T_INK, 15);
    aj_w_poem(fb, (EpdRect){ card.x + 28, card.y + 72, card.width - 62, card.height - 96 }, AJ_WHITE);
}

static void standby_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    const bool inv = inverted();
    if (inv) aj_fill(fb, (EpdRect){ 0, 0, AJ_W, AJ_H }, AJ_INK);
    else ui_clear_page(fb);
    switch (s_face) {
        case F_ALMANAC: draw_almanac(fb); break;
        case F_SLOPPY: draw_sloppy(fb); break;
        case F_DIGITAL: draw_clock(fb, AJ_CLOCK_DIGITAL); break;
        case F_DIAL: draw_clock(fb, AJ_CLOCK_DIAL); break;
        default: draw_clock(fb, AJ_CLOCK_CALENDAR); break;
    }
    s_today_btn = (EpdRect){ 0 };
    if (s_immersive) return;
    aj_text_center_t(fb, AJ_W / 2, 12, AJ_PX_TINY, k_titles[s_face], true, inv ? 15 : AJ_T_INK, inv ? 0 : 15);
    if (s_face == F_ALMANAC && s_day_off) {
        s_today_btn = (EpdRect){ AJ_W - AJ_MARGIN - 120, 4, 120, 50 };
        aj_button(fb, s_today_btn, "今天", true);
    }
    dots(fb, F_COUNT, s_face, inv ? AJ_WHITE : AJ_INK);
}

static void standby_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    reroll();
    s_day_off = 0;
    s_immersive = false;
    s_input_ms = ctx->now_ms;
    s_check_ms = 0;
    s_last_minute = -2;
    s_last_day = -1;
    s_minute_pushes = 0;
}

static void standby_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static void step_day(int delta) {
    int y, mo, d, wd, h, mi;
    if (!now_local(&y, &mo, &d, &wd, &h, &mi)) return;
    int yy, mm, dd;
    ajie_civil_from_days(ajie_days_from_civil(y, mo, d) + s_day_off + delta, &yy, &mm, &dd);
    aj_lunar_t l;
    if (ajie_lunar_from_solar(yy, mm, dd, &l)) s_day_off += delta;  // 1900–2100 以外停住 / Stop at the range ends
}

static app_redraw_t standby_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    s_input_ms = ctx->now_ms;
    const bool act = ev->type == UI_GESTURE_TAP || ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R ||
                     ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D;
    if (!act) return APP_REDRAW_NONE;
    // 沉浸时第一下只把标题和圆点叫回来。/ In immersive mode the first touch only restores the chrome.
    if (s_immersive) { s_immersive = false; return APP_REDRAW_PAGE; }
    switch (ev->type) {
        case UI_GESTURE_SWIPE_L: s_face = (s_face + 1) % F_COUNT; return APP_REDRAW_PAGE;
        case UI_GESTURE_SWIPE_R: s_face = (s_face + F_COUNT - 1) % F_COUNT; return APP_REDRAW_PAGE;
        case UI_GESTURE_SWIPE_U:
        case UI_GESTURE_SWIPE_D:
            if (s_face == F_ALMANAC) { step_day(ev->type == UI_GESTURE_SWIPE_U ? 1 : -1); return APP_REDRAW_PAGE; }
            if (s_face == F_SLOPPY) { reroll(); return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        default: break;
    }
    if (s_today_btn.height && ui_rect_hit(s_today_btn, ev->x0, ev->y0)) { s_day_off = 0; return APP_REDRAW_PAGE; }
    if (s_face == F_SLOPPY) { s_invert = !s_invert; return APP_REDRAW_PAGE; }
    return APP_REDRAW_NONE;
}

static EpdRect standby_area(app_ctx_t* ctx) {
    (void)ctx;
    if (s_face == F_SLOPPY) return (EpdRect){ 0, 100, AJ_W, 980 };
    return (EpdRect){ 0, CLOCK_Y - 10, AJ_W, 260 };
}

// 进沉浸；每分钟更新时钟；跨天整页（老黄历只在停在今天时跟着换）。
// Enter immersive mode; update clocks each minute; repaint the page at midnight (the almanac only follows when on today).
static app_redraw_t standby_tick(app_ctx_t* ctx) {
    if (ctx->touch && ctx->touch->touched) return APP_REDRAW_NONE;
    if (!s_immersive && ctx->now_ms - s_input_ms >= IMMERSIVE_MS) { s_immersive = true; return APP_REDRAW_PAGE; }
    if (ctx->now_ms - s_check_ms < 1000) return APP_REDRAW_NONE;
    s_check_ms = ctx->now_ms;
    int y, mo, d, wd, h, mi;
    const bool ok = now_local(&y, &mo, &d, &wd, &h, &mi);
    const int minute = ok ? h * 60 + mi : -1, day = ok ? ajie_days_from_civil(y, mo, d) : -1;
    if (minute == s_last_minute) return APP_REDRAW_NONE;
    const bool first = s_last_minute == -2, day_changed = day != s_last_day;
    s_last_minute = minute;
    s_last_day = day;
    if (first) return APP_REDRAW_NONE;
    if (day_changed) return APP_REDRAW_PAGE;
    if (s_face == F_ALMANAC) return APP_REDRAW_NONE;
    if (read_pico_pmu_ready()) read_pico_pmu_poll();
    // 每十分钟交给主循环整页刷，按刷新设置定期清残影。/ Every ten minutes the loop repaints the page and cleans per setting.
    if (++s_minute_pushes % 10 == 0) return APP_REDRAW_PAGE;
    standby_render(ctx, ctx->fb);
    return APP_REDRAW_AREA;
}

// 时钟区 GL16 局刷，大字边缘平滑不闪。/ GL16 for the clock area: smooth edges, no flash.
static bool standby_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_GL16, standby_area(ctx)));
    return true;
}

const app_desc_t app_ajie_standby = {
    .title = "待机 Standby",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = standby_enter,
    .on_exit = standby_exit,
    .render = standby_render,
    .on_gesture = standby_gesture,
    .on_tick = standby_tick,
    .area_hint = standby_area,
    .present = standby_present,
};
