// 数织预览场景与生成自测。/ Nonogram preview scenes and generator self-test.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include <time.h>
#include "app_ajie_nonogram.c"
#include "pv_common.h"

void pv_nonogram(void) {
    const app_desc_t* a = &app_ajie_nonogram;
    a->on_enter(pv_ctx());
    for (int si = 0; si < 4; si++) {
        s_size_i = (uint8_t)si;
        clock_t t0 = clock();
        int ok = 0;
        for (int k = 0; k < 10; k++) { generate(); ok += logic_solvable(); }
        printf("nonogram %d: %d/10 logic-solvable, %.1f ms each (host)\n", k_sizes[si], ok,
               (clock() - t0) * 100.0 / CLOCKS_PER_SEC);
    }
    s_size_i = 2;
    generate();
    pv_shot(a, "50-nonogram-10");
    // 填一半答案，另打几个叉。/ Fill half the answer and cross a few cells.
    for (int r = 0; r < s_n / 2; r++)
        for (int c = 0; c < s_n; c++) s_mark[r][c] = s_sol[r][c] ? FILL : (c % 3 == 0 ? CROSS : EMPTY);
    pv_shot(a, "50b-nonogram-progress");
    // 拖动：按住第 6 行第 0 格往右拖。/ Drag along row 6.
    app_ctx_t* cx = pv_ctx();
    pv_gesture(a, UI_GESTURE_PRESS, s_gx + 5, s_gy + 6 * s_cell + 5, s_gx + 5, s_gy + 6 * s_cell + 5);
    for (int c = 1; c < 5; c++) {
        pv_touch()->touched = true;
        pv_touch()->x = (uint16_t)(s_gx + c * s_cell + 5);
        pv_touch()->y = (uint16_t)(s_gy + 6 * s_cell + 5);
        a->on_tick(cx);
    }
    pv_touch()->touched = false;
    a->on_tick(cx);
    pv_raw("50c-nonogram-drag");
    for (int r = 0; r < s_n; r++)
        for (int c = 0; c < s_n; c++) s_mark[r][c] = s_sol[r][c];
    if (!solved()) printf("FAIL nonogram solved check\n");
    s_done = true;
    pv_shot(a, "50d-nonogram-done");
    s_size_i = 3;
    generate();
    pv_shot(a, "50e-nonogram-12");
    s_size_i = 0;
    generate();
    pv_shot(a, "50f-nonogram-5");
    a->on_exit(pv_ctx());
}
