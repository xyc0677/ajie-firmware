// 画板预览场景：画一个笑脸、存 PNG。/ Sketch preview: draw a smiley and save a PNG.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include <math.h>
#include "app_ajie_sketch.c"
#include "pv_common.h"

static void stroke(const app_desc_t* a, const int* xy, int n) {
    app_ctx_t* c = pv_ctx();
    cst836u_touch_t* t = pv_touch();
    pv_gesture(a, UI_GESTURE_PRESS, xy[0], xy[1], xy[0], xy[1]);
    for (int i = 1; i < n; i++) {
        t->touched = true; t->x = (uint16_t)xy[2 * i]; t->y = (uint16_t)xy[2 * i + 1];
        c->now_ms += 16;
        a->on_tick(c);
    }
    t->touched = false;
    a->on_tick(c);
}

static void arc(const app_desc_t* a, int cx, int cy, int r, int a0, int a1) {
    int xy[400], n = 0;
    for (int d = a0; d <= a1 && n < 200; d += 4) {
        xy[2 * n] = cx + (int)(r * cos(d * M_PI / 180));
        xy[2 * n + 1] = cy + (int)(r * sin(d * M_PI / 180));
        n++;
    }
    stroke(a, xy, n);
}

void pv_sketch(void) {
    const app_desc_t* a = &app_ajie_sketch;
    a->on_enter(pv_ctx());
    pv_shot(a, "20-sketch-empty");
    arc(a, 342, 600, 260, 0, 360);
    s_pen = 2;
    arc(a, 250, 520, 30, 0, 360);
    arc(a, 434, 520, 30, 0, 360);
    s_pen = 0;
    arc(a, 342, 640, 150, 20, 160);
    pv_raw("20b-sketch-live");
    pv_tap(a, pv_cx(s_btn[B_SAVE]), pv_cy(s_btn[B_SAVE]));
    pv_shot(a, "20c-sketch-saved");
    pv_tap(a, pv_cx(s_btn[B_ERASE]), pv_cy(s_btn[B_ERASE]));
    arc(a, 342, 600, 260, -30, 30);
    pv_shot(a, "20d-sketch-eraser");
    a->on_exit(pv_ctx());
}
