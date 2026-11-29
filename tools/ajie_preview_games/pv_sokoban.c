// 推箱子预览场景。/ Sokoban preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_sokoban.c"
#include "pv_common.h"

static void play(const char* moves) {
    for (; *moves; moves++) {
        const int d = *moves == 'u' ? 0 : *moves == 'd' ? 1 : *moves == 'l' ? 2 : 3;
        step(d);
    }
}

void pv_sokoban(const char* dir, const char* sfx) {
    const app_desc_t* a = &app_ajie_sokoban;
    s_started = false;
    memset(s_solved, 0, sizeof(s_solved));
    s_cur = 0;
    a->on_enter(&pv_ctx);
    open_level(2);
    play("ruullluld");
    pv_shot(a, dir, "31-sokoban", sfx);
    // 最大的一关。/ The largest level.
    int big = 0, best = 0;
    for (int i = 0; i < SK_LEVELS; i++) {
        sk_load(&s_b, i);
        if (s_b.rows * s_b.cols > best) { best = s_b.rows * s_b.cols; big = i; }
    }
    open_level(big);
    pv_shot(a, dir, "31b-sokoban-largest", sfx);
    open_level(0);
    play("dlurrrdlullddruluruuldrddrruldluu");
    pv_shot(a, dir, "31c-sokoban-won", sfx);
    for (int i = 0; i < 23; i += 3) s_solved[i / 8] |= (uint8_t)(1u << (i % 8));
    s_cur = 7;
    pv_tap(a, pv_cx(s_pick_btn), pv_cy(s_pick_btn));
    pv_shot(a, dir, "31d-sokoban-pick", sfx);
    pv_gesture(a, UI_GESTURE_SWIPE_R, 300, 600);
    pv_shot(a, dir, "31e-sokoban-pick-last", sfx);
    a->on_exit(&pv_ctx);
}
