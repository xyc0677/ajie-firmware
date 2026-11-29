// 摇骰子预览场景。/ Dice preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_dice.c"
#include "pv_common.h"

static void run_roll(const app_desc_t* a, const char* mid) {
    app_ctx_t* c = pv_ctx();
    for (int k = 0; k < 10 && (s_anim || k == 0); k++) {
        c->now_ms += 200;
        if (a->on_tick(c) == APP_REDRAW_AREA && mid && k == 1) pv_raw(mid);
    }
}

void pv_dice(void) {
    const app_desc_t* a = &app_ajie_dice;
    app_ctx_t* c = pv_ctx();
    c->sensor_ready = true;
    a->on_enter(c);
    pv_shot(a, "60-dice-idle");
    // 摇一下：加速度突变。/ A shake: a jump in acceleration.
    host_acc = (sc7a20h_sample_t){ .x_mg = 1500, .y_mg = 400, .z_mg = 900 };
    c->now_ms += 2000;
    a->on_tick(c);
    host_acc = (sc7a20h_sample_t){ .z_mg = 1000 };
    run_roll(a, "60b-dice-rolling");
    pv_shot(a, "60c-dice-2");
    for (int k = 0; k < 3; k++) pv_tap(a, pv_cx(s_plus), pv_cy(s_plus));
    pv_tap(a, pv_cx(s_card), pv_cy(s_card));
    run_roll(a, NULL);
    pv_shot(a, "60d-dice-5");
    pv_tap(a, pv_cx(s_tabs[M_COIN]), pv_cy(s_tabs[M_COIN]));
    for (int k = 0; k < 3; k++) { pv_tap(a, pv_cx(s_card), pv_cy(s_card)); run_roll(a, NULL); }
    pv_shot(a, "60e-dice-coin");
    pv_tap(a, pv_cx(s_tabs[M_NUM]), pv_cy(s_tabs[M_NUM]));
    pv_tap(a, pv_cx(s_card), pv_cy(s_card));
    run_roll(a, NULL);
    pv_shot(a, "60f-dice-number");
    pv_tap(a, pv_cx(s_tabs[M_YESNO]), pv_cy(s_tabs[M_YESNO]));
    pv_tap(a, pv_cx(s_card), pv_cy(s_card));
    run_roll(a, NULL);
    pv_shot(a, "60g-dice-yesno");
    a->on_exit(c);
}
