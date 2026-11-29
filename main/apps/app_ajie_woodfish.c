/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 计数与闲置存盘规则移植自 CrossMux（MIT 许可）的 WoodfishActivity。
 * Counting and idle checkpoint rules ported from CrossMux (MIT License) WoodfishActivity.
 *
 * AJie 电子木鱼：按下木鱼即“功德 +1”，飘字与总功德只用 DU 局刷上方那一条；停手后 GL16 局刷同一块清掉飘字。
 * 总功德是饱和的 uint32，没有清零；停手满 60 秒或离页才写 NVS（命名空间 "ajwoodfish"）。
 * 敲击声可开关（默认开），在按下回调里响 18 ms，不进 render。
 *
 * AJie electronic woodfish: pressing the fish adds one merit; the floating text and the total are pushed
 * with DU on the strip above only, and the same strip is pushed with GL16 after the taps stop to clear
 * the floating text. The total is a saturating uint32 with no reset; it is written to NVS (namespace
 * "ajwoodfish") only after 60 s idle or on exit. The knock sound can be toggled (on by default) and
 * plays for 18 ms in the press callback, never in render.
 *
 * 冻结：按下即敲，不等抬手；空白处、木槌与底部按钮不算敲击；render 只画图并记命中区。
 * Frozen: A knock fires on press, not release; whitespace, the mallet and the bottom button are not
 * knocks; render paints and records hit areas only.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "nvs.h"
#include "read_pico_buzzer.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define WF_NS "ajwoodfish"
#define WF_IDLE_SAVE_MS 60000
#define WF_SETTLE_MS 900
#define WF_TONE_HZ 900
#define WF_TONE_MS 18

#define CARD_Y (AJ_BODY_TOP + 12)
#define CARD_H 200
#define FLOAT_Y (CARD_Y + CARD_H + 10)
#define FLOAT_H 96
#define STRIP_Y (CARD_Y - 4)
#define STRIP_H (FLOAT_Y + FLOAT_H - STRIP_Y)
#define FISH_CX (AJ_W / 2)
#define FISH_CY 812
#define FISH_RX 226
#define FISH_RY 172
#define SOUND_Y 1104

static uint32_t s_total;
static bool s_loaded, s_dirty, s_sound = true, s_float, s_settle;
static int s_combo;
static int64_t s_last_ms;
static EpdRect s_fish_hit, s_sound_btn;

/* ---- 存档 / Save ---- */

static void wf_load(void) {
    nvs_handle_t h;
    if (nvs_open(WF_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint32_t v[2];
    size_t n = sizeof(v);
    // 存总数与它的反码，读出不配对就当没有。/ Store the total and its complement; a mismatch reads as none.
    if (nvs_get_blob(h, "merit", v, &n) == ESP_OK && n == sizeof(v) && v[1] == ~v[0]) s_total = v[0];
    uint8_t snd = 1;
    if (nvs_get_u8(h, "sound", &snd) == ESP_OK) s_sound = snd != 0;
    nvs_close(h);
}

static void wf_save(void) {
    nvs_handle_t h;
    if (nvs_open(WF_NS, NVS_READWRITE, &h) != ESP_OK) return;
    const uint32_t v[2] = { s_total, ~s_total };
    if (nvs_set_blob(h, "merit", v, sizeof(v)) == ESP_OK && nvs_set_u8(h, "sound", s_sound ? 1 : 0) == ESP_OK &&
        nvs_commit(h) == ESP_OK)
        s_dirty = false;
    nvs_close(h);
}

// 敲一下：饱和加一，记下时刻。/ One knock: saturating increment and timestamp.
static void wf_knock(int64_t now) {
    if (s_total != UINT32_MAX) {
        s_total++;
        s_dirty = true;
    }
    s_last_ms = now;
}

// 闲置满 60 秒才落盘。/ Checkpoint only after 60 s idle.
static bool wf_should_save(int64_t now) { return s_dirty && now - s_last_ms >= WF_IDLE_SAVE_MS; }

/* ---- 绘制 / Drawing ---- */

static void fill_ellipse(uint8_t* fb, int cx, int cy, int rx, int ry, uint8_t ink) {
    for (int dy = -ry; dy <= ry; dy++) {
        // dx = rx * sqrt(1 - (dy/ry)^2)，整数逼近。/ Integer approximation of rx * sqrt(1 - (dy/ry)^2).
        const int64_t lim = (int64_t)rx * rx * ((int64_t)ry * ry - (int64_t)dy * dy);
        int dx = 0;
        while ((int64_t)(dx + 1) * (dx + 1) * ry * ry <= lim) dx++;
        aj_fill(fb, (EpdRect){ cx - dx, cy + dy, 2 * dx + 1, 1 }, ink);
    }
}

// 粗线：沿线段盖圆点。/ Thick line by stamping discs along the segment.
static void thick_line(uint8_t* fb, int x0, int y0, int x1, int y1, int rad, uint8_t ink) {
    const int dx = x1 - x0, dy = y1 - y0;
    int steps = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
    steps = steps / 2 + 1;
    for (int i = 0; i <= steps; i++) fill_ellipse(fb, x0 + dx * i / steps, y0 + dy * i / steps, rad, rad, ink);
}

// 木鱼：圆身、鱼口长缝、两道木纹、顶钮、垫子和斜放的木槌。
// Woodfish: round body, long mouth slot, two grain arcs, top knob, cushion and a resting mallet.
static void draw_fish(uint8_t* fb) {
    const int cx = FISH_CX, cy = FISH_CY, rx = FISH_RX, ry = FISH_RY;
    const bool blocks = aj_style() == 0;
    // 垫子。/ Cushion.
    EpdRect pad = { cx - rx - 10, cy + ry - 30, 2 * rx + 20, 70 };
    aj_round_fill(fb, pad, blocks ? 0 : 35, AJ_INK);
    aj_round_fill(fb, (EpdRect){ pad.x + 6, pad.y + 6, pad.width - 12, pad.height - 12 }, blocks ? 0 : 29, AJ_WHITE);
    for (int x = pad.x + 30; x < pad.x + pad.width - 30; x += 36) aj_fill(fb, (EpdRect){ x, pad.y + 30, 18, 6 }, AJ_INK);
    // 身子：黑底白芯得到粗轮廓。/ Body: black ellipse with a white core for a thick outline.
    fill_ellipse(fb, cx, cy, rx, ry, AJ_INK);
    fill_ellipse(fb, cx, cy, rx - 9, ry - 9, AJ_WHITE);
    // 顶钮。/ Top knob.
    aj_round_fill(fb, (EpdRect){ cx - 46, cy - ry - 26, 92, 44 }, blocks ? 0 : 20, AJ_INK);
    aj_round_fill(fb, (EpdRect){ cx - 37, cy - ry - 17, 74, 30 }, blocks ? 0 : 14, AJ_WHITE);
    fill_ellipse(fb, cx, cy, rx - 9, ry - 9, AJ_WHITE);
    fill_ellipse(fb, cx, cy - ry + 2, 34, 8, AJ_INK);
    // 木纹两道弧（上半圆弧）。/ Two grain arcs (upper arcs).
    for (int k = 0; k < 2; k++) {
        const float arx = (float)(rx - 50 - k * 42), ary = (float)(ry - 46 - k * 34);
        for (int a = -56; a <= 56; a += 2) {
            const float t = (float)a * 3.14159265f / 180.0f;
            fill_ellipse(fb, cx + (int)(arx * sinf(t)), cy - 24 - (int)(ary * cosf(t)), 4, 4, AJ_INK);
        }
    }
    // 鱼口：横向长缝，两端圆头。/ Mouth: a long horizontal slot with round ends.
    fill_ellipse(fb, cx, cy + 58, rx - 52, 30, AJ_INK);
    fill_ellipse(fb, cx, cy + 50, rx - 70, 12, AJ_WHITE);
    // 鱼眼。/ Eyes.
    fill_ellipse(fb, cx - rx + 64, cy - 6, 18, 18, AJ_INK);
    fill_ellipse(fb, cx - rx + 64, cy - 6, 7, 7, AJ_WHITE);
    fill_ellipse(fb, cx + rx - 64, cy - 6, 18, 18, AJ_INK);
    fill_ellipse(fb, cx + rx - 64, cy - 6, 7, 7, AJ_WHITE);
    // 木槌：斜杆 + 圆头。/ Mallet: slanted stick and round head.
    const int hx = cx + rx - 30, hy = cy - ry - 44;
    thick_line(fb, hx + 30, hy - 26, hx + 104, hy - 92, 9, AJ_INK);
    fill_ellipse(fb, hx, hy, 42, 34, AJ_INK);
    fill_ellipse(fb, hx, hy, 33, 25, AJ_WHITE);
    fill_ellipse(fb, hx - 10, hy - 8, 8, 6, AJ_INK);
    s_fish_hit = (EpdRect){ cx - rx, cy - ry - 26, 2 * rx, 2 * ry + 26 };
}

static void draw_strip(uint8_t* fb) {
    EpdRect c = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, CARD_H };
    aj_card(fb, c);
    const int sh = aj_style() == 0 ? 6 : 0, cx = c.x + (c.width - sh) / 2;
    aj_text_center_t(fb, cx, c.y + 22, AJ_PX_SMALL, "功德", true, AJ_T_INK, 15);
    char t[16];
    snprintf(t, sizeof(t), "%lu", (unsigned long)s_total);
    const int len = (int)strlen(t), px = len <= 6 ? 104 : len <= 8 ? 88 : 72;
    aj_text_center_t(fb, cx, c.y + 64 + (104 - px) / 2, px, t, true, AJ_T_INK, 15);
    if (s_float) {
        // 连敲时飘字逐级上移。/ Rapid knocks lift the floating text step by step.
        const int lift = (s_combo % 4) * 10;
        aj_text_center_t(fb, AJ_W / 2, FLOAT_Y + FLOAT_H - AJ_PX_H1 - 12 - lift, AJ_PX_H1, "功德 +1", true, AJ_T_INK, 15);
    }
}

static void wf_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "电子木鱼", true, NULL);
    draw_strip(fb);
    draw_fish(fb);
    s_sound_btn = (EpdRect){ (AJ_W - 300) / 2, SOUND_Y, 300, 92 };
    aj_button(fb, s_sound_btn, s_sound ? "敲击声 开" : "敲击声 关", s_sound);
}

static EpdRect strip_rect(void) { return (EpdRect){ 0, STRIP_Y, AJ_W, STRIP_H }; }

static void repaint_strip(app_ctx_t* ctx) {
    ui_clear_rect_fast(ctx->fb, strip_rect());
    draw_strip(ctx->fb);
}

/* ---- 操作 / Actions ---- */

static app_redraw_t do_knock(app_ctx_t* ctx) {
    s_combo = s_float && ctx->now_ms - s_last_ms < WF_SETTLE_MS ? s_combo + 1 : 0;
    wf_knock(ctx->now_ms);
    if (s_sound) (void)read_pico_buzzer_tone(WF_TONE_HZ, WF_TONE_MS);
    s_float = true;
    s_settle = false;
    repaint_strip(ctx);
    return APP_REDRAW_AREA;
}

// 三键：中 = 敲一下，左 / 右 = 切换敲击声。/ Keys: middle = knock, left / right = toggle the knock sound.
static app_redraw_t wf_key(app_ctx_t* ctx, int key) {
    if (key == UI_KEY_2) return do_knock(ctx);
    s_sound = !s_sound;
    s_dirty = true;
    wf_save();
    return APP_REDRAW_PAGE;
}

static app_redraw_t wf_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int x = ev->x0, y = ev->y0;
    if (ev->type == UI_GESTURE_PRESS) {
        if (!ui_rect_hit(s_fish_hit, x, y)) return APP_REDRAW_NONE;
        return do_knock(ctx);
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_sound_btn, x, y)) {
        s_sound = !s_sound;
        s_dirty = true;
        wf_save();
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t wf_tick(app_ctx_t* ctx) {
    if (ctx->touch && ctx->touch->touched) return APP_REDRAW_NONE;
    if (wf_should_save(ctx->now_ms)) wf_save();
    if (s_float && ctx->now_ms - s_last_ms >= WF_SETTLE_MS) {
        // 定稿：收掉飘字，同一块用 GL16 清残影。/ Settle: drop the floating text and clean the same strip with GL16.
        s_float = false;
        s_settle = true;
        repaint_strip(ctx);
        return APP_REDRAW_AREA;
    }
    return APP_REDRAW_NONE;
}

static EpdRect wf_area(app_ctx_t* ctx) {
    (void)ctx;
    return strip_rect();
}

// 敲击用 DU 求快，定稿用 GL16。/ Knocks use DU for speed; the settle uses GL16.
static bool wf_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    const enum EpdDrawMode mode = s_settle ? MODE_GL16 : APP_DYNAMIC_REFRESH_MODE;
    s_settle = false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, mode, strip_rect()));
    return true;
}

static void wf_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    if (!s_loaded) {
        s_loaded = true;
        wf_load();
    }
    s_float = s_settle = false;
    s_last_ms = ctx->now_ms;
}

static void wf_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    if (s_dirty) wf_save();
}

const app_desc_t app_ajie_woodfish = {
    .title = "电子木鱼 Woodfish",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = wf_enter,
    .on_exit = wf_exit,
    .render = wf_render,
    .present = wf_present,
    .on_gesture = wf_gesture,
    .on_tick = wf_tick,
    .area_hint = wf_area,
    .owns_keys = true,
    .game_keys = true,
    .on_key = wf_key,
};
