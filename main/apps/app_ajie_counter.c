/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 计数器：最多 6 组计数，顶部方块标签切换，“+”加一组；大按钮 +1，下面 −1、重置、删除。
 * 点 +1 / −1 只局刷数字卡；数值存 NVS（停手 2 秒后写，离开时也写）。
 *
 * AJie counter: up to 6 counters switched by block tabs on top, "+" adds one; a big +1 button with
 * −1, reset and delete below. +1 / −1 refresh only the number card; values go to NVS (2 s after the
 * last tap, and on leaving).
 *
 * 冻结：render 只画图并记命中区。/ Frozen: render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_life.h"
#include "ajie_ui.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

#define CNT_MAX 6
#define CARD (EpdRect){ AJ_MARGIN, AJ_BODY_TOP + 110, AJ_W - 2 * AJ_MARGIN, 300 }

typedef struct { uint8_t ver, n, cur, pad; int32_t v[CNT_MAX]; } cnt_blob_t;

static cnt_blob_t s_c;
static bool s_loaded, s_dirty;
static int64_t s_dirty_ms;
static EpdRect s_tab[CNT_MAX + 1], s_plus, s_minus, s_reset, s_del;

static void load(void) {
    if (s_loaded) return;
    s_loaded = true;
    size_t n = sizeof(s_c);
    if (!aj_life_nvs_get("counter", &s_c, &n) || n != sizeof(s_c) || s_c.ver != 1 || s_c.n < 1 || s_c.n > CNT_MAX) {
        memset(&s_c, 0, sizeof(s_c));
        s_c.ver = 1;
        s_c.n = 1;
    }
    if (s_c.cur >= s_c.n) s_c.cur = 0;
}

static void save(void) {
    if (!s_dirty) return;
    s_dirty = false;
    aj_life_nvs_set("counter", &s_c, sizeof(s_c));
}

static void draw_card(uint8_t* fb) {
    const EpdRect c = CARD;
    aj_fill(fb, c, AJ_WHITE);
    aj_card(fb, c);
    const int sh = aj_style() == 0 ? 6 : 0;
    char t[24];
    snprintf(t, sizeof(t), "计数 %d", s_c.cur + 1);
    aj_text_t(fb, c.x + 24, c.y + 18, AJ_PX_SMALL, t, true, AJ_T_INK, 15);
    snprintf(t, sizeof(t), "%ld", (long)s_c.v[s_c.cur]);
    int px = 200;
    while (px > 60 && aj_text_w(px, t, true) > c.width - sh - 60) px -= 10;
    aj_text_center_t(fb, c.x + (c.width - sh) / 2, c.y + (c.height - sh - px) / 2 + 14, px, t, true, AJ_T_INK, 15);
}

static void cnt_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    load();
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "计数器", true, NULL);
    const int tw = (AJ_W - 2 * AJ_MARGIN - CNT_MAX * 12) / (CNT_MAX + 1), ty = AJ_BODY_TOP + 12;
    for (int i = 0; i <= CNT_MAX; i++) s_tab[i] = (EpdRect){ 0 };
    for (int i = 0; i < s_c.n; i++) {
        s_tab[i] = (EpdRect){ AJ_MARGIN + i * (tw + 12), ty, tw, 76 };
        char lab[4];
        snprintf(lab, sizeof(lab), "%d", i + 1);
        aj_button(fb, s_tab[i], lab, i == s_c.cur);
    }
    if (s_c.n < CNT_MAX) {
        s_tab[CNT_MAX] = (EpdRect){ AJ_MARGIN + s_c.n * (tw + 12), ty, tw, 76 };
        aj_button(fb, s_tab[CNT_MAX], "+", false);
    }
    draw_card(fb);
    const EpdRect c = CARD;
    s_plus = (EpdRect){ AJ_MARGIN, c.y + c.height + 30, AJ_W - 2 * AJ_MARGIN, 380 };
    aj_button(fb, s_plus, "", true);
    const int sh = aj_style() == 0 ? 6 : 0;
    aj_text_center_t(fb, s_plus.x + (s_plus.width - sh) / 2, s_plus.y + (s_plus.height - sh) / 2 - 80, 150, "+1", true, 15, 0);
    const int bw = (AJ_W - 2 * AJ_MARGIN - 2 * 20) / 3, by = s_plus.y + s_plus.height + 26;
    s_minus = (EpdRect){ AJ_MARGIN, by, bw, 110 };
    s_reset = (EpdRect){ AJ_MARGIN + bw + 20, by, bw, 110 };
    s_del = s_c.n > 1 ? (EpdRect){ AJ_MARGIN + 2 * (bw + 20), by, bw, 110 } : (EpdRect){ 0 };
    aj_button(fb, s_minus, "−1", false);
    aj_button(fb, s_reset, "重置", false);
    if (s_c.n > 1) aj_button(fb, s_del, "删除", false);
}

static void cnt_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    load();
}

static void cnt_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    save();
}

static app_redraw_t changed(app_ctx_t* ctx, bool page) {
    s_dirty = true;
    s_dirty_ms = ctx->now_ms;
    if (page) return APP_REDRAW_PAGE;
    draw_card(ctx->fb);
    return APP_REDRAW_AREA;
}

static app_redraw_t cnt_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    int32_t* v = &s_c.v[s_c.cur];
    if (ui_rect_hit(s_plus, x, y)) { if (*v < 999999999) (*v)++; return changed(ctx, false); }
    if (ui_rect_hit(s_minus, x, y)) { if (*v > -99999999) (*v)--; return changed(ctx, false); }
    if (ui_rect_hit(s_reset, x, y)) { *v = 0; return changed(ctx, false); }
    if (s_c.n > 1 && ui_rect_hit(s_del, x, y)) {
        memmove(&s_c.v[s_c.cur], &s_c.v[s_c.cur + 1], sizeof(int32_t) * (size_t)(CNT_MAX - s_c.cur - 1));
        s_c.n--;
        if (s_c.cur >= s_c.n) s_c.cur = s_c.n - 1;
        return changed(ctx, true);
    }
    for (int i = 0; i <= CNT_MAX; i++) {
        if (!ui_rect_hit(s_tab[i], x, y)) continue;
        if (i == CNT_MAX) { s_c.v[s_c.n] = 0; s_c.cur = s_c.n++; }
        else s_c.cur = (uint8_t)i;
        return changed(ctx, true);
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t cnt_tick(app_ctx_t* ctx) {
    if (s_dirty && ctx->now_ms - s_dirty_ms > 2000) save();
    return APP_REDRAW_NONE;
}

static EpdRect cnt_area(app_ctx_t* ctx) { (void)ctx; return CARD; }

static bool cnt_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_GL16, cnt_area(ctx)));
    return true;
}

// 实体键：左 = 减一，中 = 加一，右 = 全局（返回）；电源键单击 = 加一，双击 = 减一。
// Hardware keys: left = -1, middle = +1, right = global (back); power click = +1, double = -1.
static app_redraw_t cnt_key(app_ctx_t* ctx, int key) {
    if (key == UI_KEY_1) return AJ_TAP_RECT(cnt_gesture, ctx, s_minus);
    if (key == UI_KEY_2) return AJ_TAP_RECT(cnt_gesture, ctx, s_plus);
    return APP_REDRAW_NONE;
}
static bool cnt_pwant(void) { return ajie_prefs_pwr_turn(); }
static app_redraw_t cnt_pclick(app_ctx_t* ctx, int dir) {
    return dir > 0 ? AJ_TAP_RECT(cnt_gesture, ctx, s_plus) : AJ_TAP_RECT(cnt_gesture, ctx, s_minus);
}

const app_desc_t app_ajie_counter = {
    .nav_keys = true,
    .on_key = cnt_key,
    .wants_power_clicks = cnt_pwant,
    .on_power_click = cnt_pclick,
    .title = "计数器 Counter",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = cnt_enter,
    .on_exit = cnt_exit,
    .render = cnt_render,
    .on_gesture = cnt_gesture,
    .on_tick = cnt_tick,
    .area_hint = cnt_area,
    .present = cnt_present,
};
