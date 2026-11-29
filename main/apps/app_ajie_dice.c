/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 摇骰子：骰子（1~5 颗，方块点数）、硬币、1~100 随机数、是 / 否 四种。摇一摇手机（加速度计）或点大卡片出结果：
 * 先用 DU 快闪几帧滚动画面，再整页落定，并响一声短蜂鸣。底部记最近 6 次结果。
 * 加速度计只在本页打开：进页存下原配置、改 50 Hz ±4 g，离页还原并让它睡下（与阅读器摇一摇同一套做法）。
 *
 * AJie dice: dice (1-5, block pips), coin, a 1-100 number and yes/no. Shake the device (accelerometer) or
 * tap the big card: a few DU frames of rolling faces, then the page settles with a short beep. The last six
 * results are listed at the bottom. The accelerometer is only on while this page is open: entering saves its
 * config and switches to 50 Hz +/-4 g, leaving restores it and puts it to sleep (as the reader's shake does).
 *
 * 冻结：render 只画图并记命中区；蜂鸣只在动作回调里响；抬手生效。
 * Frozen: render paints and records hit areas only; the buzzer only sounds in action callbacks; taps act on release.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_ui.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_random.h"
#include "read_pico_buzzer.h"
#include "read_pico_init.h"
#include "sc7a20h.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

enum { M_DICE, M_COIN, M_NUM, M_YESNO, M_COUNT };
static const char* const k_mode_name[M_COUNT] = { "骰子", "硬币", "数字", "是否" };

#define TAB_Y (AJ_BODY_TOP + 4)
#define TAB_H 72
#define CARD_Y (TAB_Y + TAB_H + 28)
#define CARD_H 620
#define HIST_N 6
#define SHAKE_MG 650
#define SHAKE_GAP_MS 900
#define FRAMES 4
#define FRAME_MS 110

static int s_mode, s_ndice = 2;
static uint8_t s_val[5];          // 骰子各面 / Dice faces
static int s_num;                 // 硬币 0/1、数字、是否 0/1 / Coin, number or yes/no
static bool s_have;               // 已经出过结果 / A result exists
static char s_hist[HIST_N][12];
static int s_nhist, s_anim;
static int64_t s_anim_ms, s_shake_ms, s_poll_ms;
static EpdRect s_tabs[M_COUNT], s_card, s_minus, s_plus;
// 加速度计 / Accelerometer
static bool s_sensor_on, s_sensor_saved;
static sc7a20h_sensor_config_t s_sensor_cfg;

/* ---- 加速度计 / Accelerometer ---- */

static void sensor_set(app_ctx_t* ctx, bool on) {
    if (!ctx->sensor_ready) return;
    if (on) {
        if (!s_sensor_saved) { s_sensor_cfg = *sc7a20h_get_config(ctx->acc); s_sensor_saved = true; }
        sc7a20h_sensor_config_t c = s_sensor_cfg;
        c.odr = SC7A20H_ODR_50;
        c.fs = SC7A20H_FS_4G;
        s_sensor_on = sc7a20h_apply_config(ctx->acc, &c) == ESP_OK;
    } else {
        if (s_sensor_saved) sc7a20h_apply_config(ctx->acc, &s_sensor_cfg);
        s_sensor_saved = false;
        read_pico_sensor_sleep(ctx->acc);
        s_sensor_on = false;
    }
}

/* ---- 结果 / Results ---- */

static void roll_values(void) {
    for (int i = 0; i < 5; i++) s_val[i] = (uint8_t)(1 + esp_random() % 6);
    s_num = s_mode == M_NUM ? 1 + (int)(esp_random() % 100) : (int)(esp_random() & 1);
}

static void result_text(char* out, size_t n) {
    if (s_mode == M_DICE) {
        int sum = 0;
        for (int i = 0; i < s_ndice; i++) sum += s_val[i];
        snprintf(out, n, "%d", sum);
    } else if (s_mode == M_COIN) snprintf(out, n, "%s", s_num ? "正面" : "反面");
    else if (s_mode == M_NUM) snprintf(out, n, "%d", s_num);
    else snprintf(out, n, "%s", s_num ? "是" : "否");
}

static void push_hist(void) {
    char t[12];
    result_text(t, sizeof(t));
    memmove(s_hist[1], s_hist[0], sizeof(s_hist[0]) * (HIST_N - 1));
    snprintf(s_hist[0], sizeof(s_hist[0]), "%s", t);
    if (s_nhist < HIST_N) s_nhist++;
}

/* ---- 绘制 / Drawing ---- */

static void pip(uint8_t* fb, int cx, int cy, int r, uint8_t ink) { aj_fill(fb, (EpdRect){ cx - r, cy - r, 2 * r, 2 * r }, ink); }

// 方块骰子：黑框白面方点；1 点用大方块。/ Block die: black frame, white face, square pips; a big block for one.
static void draw_die(uint8_t* fb, int x, int y, int s, int v) {
    aj_fill(fb, (EpdRect){ x + 8, y + 8, s, s }, AJ_INK);
    aj_fill(fb, (EpdRect){ x, y, s, s }, AJ_INK);
    aj_fill(fb, (EpdRect){ x + 6, y + 6, s - 12, s - 12 }, AJ_WHITE);
    const int a = x + s / 4, b = x + s / 2, c = x + 3 * s / 4, d = y + s / 4, e = y + s / 2, f = y + 3 * s / 4, r = s / 12;
    if (v == 1) { pip(fb, b, e, s / 7, AJ_INK); return; }
    if (v >= 4) { pip(fb, a, d, r, AJ_INK); pip(fb, c, f, r, AJ_INK); }
    if (v >= 2) { pip(fb, c, d, r, AJ_INK); pip(fb, a, f, r, AJ_INK); }
    if (v & 1) pip(fb, b, e, r, AJ_INK);
    if (v == 6) { pip(fb, a, e, r, AJ_INK); pip(fb, c, e, r, AJ_INK); }
}

static void draw_card_body(uint8_t* fb, bool rolling) {
    aj_card(fb, s_card);
    const int cx = s_card.x + (s_card.width - 6) / 2;
    if (!s_have && !rolling) {
        aj_icon(fb, cx - 32, s_card.y + 220, AJ_ICON_SHAKE, 64, AJ_INK, AJ_WHITE);
        aj_text_center_t(fb, cx, s_card.y + 310, AJ_PX_H2, "摇一摇", true, AJ_T_INK, 15);
        return;
    }
    char t[16];
    result_text(t, sizeof(t));
    if (s_mode == M_DICE) {
        const int n = s_ndice, s = n <= 2 ? 200 : n == 3 ? 160 : 150;
        const int per_row = n <= 3 ? n : (n + 1) / 2, rows = n <= 3 ? 1 : 2, gap = 30;
        const int top = s_card.y + (rows == 1 ? 120 : 50);
        for (int i = 0; i < n; i++) {
            const int row = i / per_row, in_row = row ? n - per_row : per_row, col = i % per_row;
            const int x0 = cx - (in_row * s + (in_row - 1) * gap) / 2;
            draw_die(fb, x0 + col * (s + gap), top + row * (s + gap), s, s_val[i]);
        }
        if (!rolling && n > 1) {
            char sum[24];
            snprintf(sum, sizeof(sum), "合计 %s", t);
            aj_text_center_t(fb, cx, s_card.y + s_card.height - 110, AJ_PX_H1, sum, true, AJ_T_INK, 15);
        }
        return;
    }
    if (s_mode == M_COIN) {
        // 硬币：正面黑底白字，反面白底黑框。/ Coin: heads white on black, tails black frame on white.
        const int d = 340, x = cx - d / 2, y = s_card.y + 90;
        for (int dy = 0; dy < d; dy++) {
            const int h = d / 2, yy = dy - h;
            int dx = 0;
            while ((dx + 1) * (dx + 1) + yy * yy <= h * h) dx++;
            aj_fill(fb, (EpdRect){ cx - dx, y + dy, 2 * dx + 1, 1 }, AJ_INK);
            if (!s_num || rolling) {
                int ix = 0;
                const int ih = h - 14;
                if (yy * yy <= ih * ih) {
                    while ((ix + 1) * (ix + 1) + yy * yy <= ih * ih) ix++;
                    aj_fill(fb, (EpdRect){ cx - ix, y + dy, 2 * ix + 1, 1 }, AJ_WHITE);
                }
            }
        }
        (void)x;
        if (!rolling) {
            aj_text_center_t(fb, cx, y + d / 2 - 40, 80, s_num ? "正" : "反", true, s_num ? 15 : AJ_T_INK, s_num ? 0 : 15);
            aj_text_center_t(fb, cx, s_card.y + s_card.height - 120, AJ_PX_H1, t, true, AJ_T_INK, 15);
        }
        return;
    }
    // 数字与是否：超大字。/ Number and yes/no: huge type.
    aj_text_center_t(fb, cx, s_card.y + (s_card.height - AJ_PX_HERO * 3 / 2) / 2, AJ_PX_HERO * 3 / 2, rolling ? "…" : t, true,
                     AJ_T_INK, 15);
}

static void dice_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "摇骰子", true, NULL);
    const int gap = 10, w = (AJ_W - 2 * AJ_MARGIN - (M_COUNT - 1) * gap) / M_COUNT;
    for (int i = 0; i < M_COUNT; i++) {
        s_tabs[i] = (EpdRect){ AJ_MARGIN + i * (w + gap), TAB_Y, w, TAB_H };
        if (i == s_mode) aj_fill(fb, s_tabs[i], AJ_INK);
        else aj_round_stroke(fb, s_tabs[i], 0, 3, AJ_INK);
        aj_text_center_t(fb, s_tabs[i].x + w / 2, TAB_Y + (TAB_H - AJ_PX_BODY) / 2 - 3, AJ_PX_BODY, k_mode_name[i], true,
                         i == s_mode ? 15 : AJ_T_INK, i == s_mode ? 0 : 15);
    }
    s_card = (EpdRect){ AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, CARD_H };
    draw_card_body(fb, false);
    int y = CARD_Y + CARD_H + 30;
    if (s_mode == M_DICE) {
        s_minus = (EpdRect){ AJ_MARGIN, y, 120, 84 };
        s_plus = (EpdRect){ AJ_W - AJ_MARGIN - 120, y, 120, 84 };
        aj_button(fb, s_minus, "−", false);
        aj_button(fb, s_plus, "+", false);
        char t[16];
        snprintf(t, sizeof(t), "%d 颗", s_ndice);
        aj_text_center_t(fb, AJ_W / 2, y + (84 - AJ_PX_H2) / 2 - 3, AJ_PX_H2, t, true, AJ_T_INK, 15);
        y += 110;
    } else s_minus = s_plus = (EpdRect){ 0 };
    if (s_nhist) {
        char line[96] = "最近";
        for (int i = 0; i < s_nhist; i++) {
            strncat(line, "  ", sizeof(line) - strlen(line) - 1);
            strncat(line, s_hist[i], sizeof(line) - strlen(line) - 1);
        }
        aj_text_fit_t(fb, AJ_MARGIN, y + 10, AJ_W - 2 * AJ_MARGIN, AJ_PX_BODY, line, false, AJ_T_INK, 15);
    }
}

/* ---- 操作 / Actions ---- */

static app_redraw_t start_roll(app_ctx_t* ctx) {
    if (s_anim) return APP_REDRAW_NONE;
    s_anim = FRAMES;
    s_anim_ms = ctx->now_ms - FRAME_MS;
    return APP_REDRAW_NONE;
}

static app_redraw_t dice_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (s_anim) return APP_REDRAW_NONE;
    for (int i = 0; i < M_COUNT; i++)
        if (ui_rect_hit(s_tabs[i], x, y) && i != s_mode) {
            s_mode = i;
            s_have = false;
            s_nhist = 0;
            return APP_REDRAW_PAGE;
        }
    if (ui_rect_hit(s_minus, x, y) && s_ndice > 1) { s_ndice--; s_have = false; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_plus, x, y) && s_ndice < 5) { s_ndice++; s_have = false; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_card, x, y)) return start_roll(ctx);
    return APP_REDRAW_NONE;
}

// 三键：左 / 右 = 上一个 / 下一个模式，中 = 掷。/ Keys: left / right = previous / next mode, middle = roll.
static app_redraw_t dice_key(app_ctx_t* ctx, int key) {
    if (key == UI_KEY_2) return start_roll(ctx);
    if (s_anim) return APP_REDRAW_NONE;
    s_mode = (s_mode + (key == UI_KEY_1 ? M_COUNT - 1 : 1)) % M_COUNT;
    s_have = false;
    s_nhist = 0;
    return APP_REDRAW_PAGE;
}

static app_redraw_t dice_tick(app_ctx_t* ctx) {
    if (s_anim) {
        if (ctx->now_ms - s_anim_ms < FRAME_MS) return APP_REDRAW_NONE;
        s_anim_ms = ctx->now_ms;
        roll_values();
        if (--s_anim > 0) {
            // 滚动帧：只重画卡片，DU 快推。/ Rolling frame: repaint the card only, fast DU push.
            ui_clear_rect_fast(ctx->fb, (EpdRect){ s_card.x, s_card.y, s_card.width, s_card.height });
            draw_card_body(ctx->fb, true);
            return APP_REDRAW_AREA;
        }
        s_have = true;
        push_hist();
        (void)read_pico_buzzer_tone(1800, 40);
        return APP_REDRAW_PAGE;
    }
    // 每 40 ms 看一次加速度：偏离 1 g 超过阈值算一次摇动。/ Every 40 ms: a deviation from 1 g beyond the threshold is a shake.
    if (!s_sensor_on || ctx->now_ms - s_poll_ms < 40) return APP_REDRAW_NONE;
    s_poll_ms = ctx->now_ms;
    sc7a20h_sample_t sm;
    if (sc7a20h_read(ctx->acc, &sm) != ESP_OK) return APP_REDRAW_NONE;
    const int mag2 = sm.x_mg * sm.x_mg + sm.y_mg * sm.y_mg + sm.z_mg * sm.z_mg;
    const int lo = 1000 - SHAKE_MG, hi = 1000 + SHAKE_MG;
    if ((mag2 < lo * lo || mag2 > hi * hi) && ctx->now_ms - s_shake_ms > SHAKE_GAP_MS) {
        s_shake_ms = ctx->now_ms;
        return start_roll(ctx);
    }
    return APP_REDRAW_NONE;
}

static EpdRect dice_area(app_ctx_t* ctx) { (void)ctx; return s_card; }

static bool dice_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_FOLLOW_WAVEFORM, MODE_DU, s_card));
    return true;
}

static void dice_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    s_anim = 0;
    s_shake_ms = ctx->now_ms;
    sensor_set(ctx, true);
}

static void dice_exit(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(true);
    s_anim = 0;
    sensor_set(ctx, false);
}

const app_desc_t app_ajie_dice = {
    .title = "摇骰子 Dice",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = dice_enter,
    .on_exit = dice_exit,
    .render = dice_render,
    .present = dice_present,
    .on_gesture = dice_gesture,
    .on_tick = dice_tick,
    .area_hint = dice_area,
    .owns_keys = true,
    .game_keys = true,
    .on_key = dice_key,
};
