// 俄罗斯方块预览场景。/ Tetris preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_tetris.c"
#include "pv_common.h"

static void press(int b) { pv_gesture(&app_ajie_tetris, UI_GESTURE_PRESS, pv_cx(s_ctrl[b]), pv_cy(s_ctrl[b])); }

void pv_tetris(const char* dir, const char* sfx) {
    const app_desc_t* a = &app_ajie_tetris;
    s_started = false;
    a->on_enter(&pv_ctx);
    pv_shot(a, dir, "42-tetris-start", sfx);
    pv_tap(a, pv_cx(s_again_btn), pv_cy(s_again_btn));
    // 摆几行，留一个缺口给 I。/ Fill rows with a gap for an I piece.
    for (int r = 16; r < 20; r++) for (int c = 0; c < TT_COLS; c++) s_board[r][c] = c != 9;
    s_board[15][0] = s_board[15][1] = s_board[14][0] = 1;
    s_type = 0; s_rot = 0; s_x = 3; s_y = -1; s_next = 2;
    s_score = 1200; s_lines = 11;
    pv_shot(a, dir, "42b-tetris-play", sfx);
    press(B_ROT);
    for (int i = 0; i < 4; i++) press(B_RIGHT);
    pv_ctx.now_ms += 2000;
    a->on_tick(&pv_ctx);
    printf("tetris rot=%d x=%d y=%d area=%d,%d %dx%d\n", s_rot, s_x, s_y, s_area.x, s_area.y, s_area.width, s_area.height);
    pv_raw(dir, "42c-tetris-moved", sfx);
    press(B_DROP);
    printf("tetris lines=%u score=%lu gl16=%d area=%dx%d\n", s_lines, (unsigned long)s_score, s_gl16, s_area.width, s_area.height);
    pv_raw(dir, "42d-tetris-cleared", sfx);
    pv_shot(a, dir, "42e-tetris-after", sfx);
    // 堆满触发结束。/ Stack up until game over.
    for (int i = 0; i < 40 && s_state == G_PLAY; i++) press(B_DROP);
    printf("tetris over=%d best=%lu\n", s_state == G_OVER, (unsigned long)s_best);
    pv_shot(a, dir, "42f-tetris-over", sfx);
    a->on_exit(&pv_ctx);
}
