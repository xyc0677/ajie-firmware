/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 灰阶条校准：用眼睛校一下这块屏的中间灰。每行左边是纯灰块（第 5~11 级），右边是 1 像素黑白交错的点阵
 * （平均亮度恰好是黑白的中间值）。点“和点阵看起来最接近”的那一行：
 *   纯灰块里越暗的一级就和点阵接近 → 这块屏的灰整体偏亮，图片要加深；越亮才接近 → 偏暗，要提亮。
 * 结果映射到设置里的“灰阶曲线”五档（不调整 / 轻微加深 / 加深 / 提亮 / 强加深）。这是肉眼校准的近似，不是仪器测量。
 *
 * AJie gray-ramp calibration: calibrate this panel's mid-tones by eye. Each row has a solid gray patch (level 5..11)
 * on the left and a one-pixel black/white interleave on the right (its average is exactly the black/white midpoint).
 * Tap the row whose patch looks closest to the interleave: a darker matching level means the panel's grays run
 * bright (deepen images), a brighter one means they run dark (lift images). The result maps onto the five "gray
 * curve" steps in settings. A by-eye approximation, not an instrument measurement.
 *
 * 冻结：render 只画图并记命中区。/ Frozen: render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define GC_FIRST 5
#define GC_LAST 11
#define GC_ROWS (GC_LAST - GC_FIRST + 1)
#define ROW_H 100
#define ROW_GAP 10

static const char* const k_names[5] = { "不调整", "轻微加深（默认）", "加深", "提亮", "强加深" };

static EpdRect s_row[GC_ROWS], s_reset;
static int s_sel = -1;  // 本次进页选过的一级 / the level picked in this visit
static char s_toast[64];

// 纯灰块越暗才接近点阵 → 面板的灰偏亮 → 加深。/ A darker matching patch means the panel runs bright, so deepen.
static int curve_for_level(int level) {
    if (level >= 10) return 3;  // 提亮
    if (level >= 8) return 0;   // 不调整
    if (level == 7) return 1;   // 轻微加深（默认）
    if (level == 6) return 2;   // 加深
    return 4;                   // 强加深
}

static void gc_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "灰阶条校准", true, NULL);
    int y = AJ_BODY_TOP + 8;
    aj_text_wrap_t(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 8,
                   "每行右边是黑白交错的细点阵，左边是纯灰块。点和点阵看起来最接近的那一行。", 3, false, AJ_T_INK, 15);
    y += 3 * (AJ_PX_SMALL + 8) + 16;
    for (int i = 0; i < GC_ROWS; i++) {
        const int level = GC_FIRST + i;
        const EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, ROW_H };
        s_row[i] = r;
        aj_fill(fb, r, AJ_WHITE);
        aj_card(fb, r);
        if (s_sel == level) aj_round_stroke(fb, r, 0, 5, AJ_INK);
        // 纯灰块与点阵紧挨着，接缝处看得最清楚。/ The patch and the interleave touch, so the seam shows the match best.
        const EpdRect g = { r.x + 18, r.y + 14, 190, r.height - 28 };
        const EpdRect d = { g.x + g.width, g.y, 190, g.height };
        aj_fill(fb, g, (uint8_t)(level << 4));
        aj_fill(fb, d, AJ_WHITE);
        aj_hatch(fb, d, 2, 1);  // (x+y)%2==0 的像素涂黑：1 像素棋盘 / a one-pixel checkerboard
        char t[24];
        snprintf(t, sizeof(t), "第 %d 级", level);
        aj_text_t(fb, d.x + d.width + 22, r.y + (r.height - AJ_PX_BODY) / 2 - 2, AJ_PX_BODY, t, true, AJ_T_INK, 15);
        y += ROW_H + ROW_GAP;
    }
    char cur[64];
    snprintf(cur, sizeof(cur), "当前灰阶曲线：%s", k_names[ajie_prefs_img_gamma() % 5]);
    aj_text_t(fb, AJ_MARGIN, y + 6, AJ_PX_BODY, cur, true, AJ_T_INK, 15);
    y += AJ_PX_BODY + 30;
    s_reset = (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 88 };
    aj_button(fb, s_reset, "恢复默认", false);
    if (s_toast[0]) {
        aj_text_t(fb, AJ_MARGIN, s_reset.y + s_reset.height + 18, AJ_PX_SMALL, s_toast, false, AJ_T_INK, 15);
    }
}

static void gc_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_sel = -1;
    s_toast[0] = 0;
}

static void gc_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t gc_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_reset, x, y)) {
        s_sel = -1;
        ajie_prefs_set_img_gamma(1);
        snprintf(s_toast, sizeof(s_toast), "已恢复为：%s", k_names[1]);
        return APP_REDRAW_PAGE;
    }
    for (int i = 0; i < GC_ROWS; i++) {
        if (!ui_rect_hit(s_row[i], x, y)) continue;
        const int level = GC_FIRST + i;
        const int curve = curve_for_level(level);
        s_sel = level;
        ajie_prefs_set_img_gamma(curve);
        snprintf(s_toast, sizeof(s_toast), "选了第 %d 级，灰阶曲线设为：%s", level, k_names[curve]);
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_graycal = {
    .title = "灰阶校准 Gray ramp",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = gc_enter,
    .on_exit = gc_exit,
    .render = gc_render,
    .on_gesture = gc_gesture,
};
