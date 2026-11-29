// 扫雷预览场景。/ Minesweeper preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_minesweeper.c"
#include "pv_common.h"

static void tap_cell(int r, int c) {
    const int s = cell_px();
    pv_tap(&app_ajie_minesweeper, board_x() + c * s + s / 2, BOARD_Y + r * s + s / 2);
}

void pv_minesweeper(const char* dir, const char* sfx) {
    const app_desc_t* a = &app_ajie_minesweeper;
    s_started = false;
    memset(s_best, 0, sizeof(s_best));
    a->on_enter(&pv_ctx);
    new_game(0);
    s_flag_mode = false;
    pv_shot(a, dir, "30-mines-9-new", sfx);
    tap_cell(4, 4);
    pv_ctx.now_ms += 37000;
    pv_tap(a, pv_cx(s_mode_btn[1]), pv_cy(s_mode_btn[1]));
    for (int i = 0, k = 0; i < 81 && k < 3; i++)
        if ((s_b.cell[i] & MS_MINE) && !(s_b.cell[i] & MS_OPEN)) { tap_cell(i / 9, i % 9); k++; }
    pv_shot(a, dir, "30b-mines-9-play", sfx);
    // 计时框局刷。/ Clock box partial update.
    pv_ctx.now_ms += 1000;
    a->on_tick(&pv_ctx);
    pv_raw(dir, "30c-mines-9-tick", sfx);

    pv_tap(a, pv_cx(s_level_btn[2]), pv_cy(s_level_btn[2]));
    pv_tap(a, pv_cx(s_mode_btn[0]), pv_cy(s_mode_btn[0]));
    tap_cell(8, 8);
    for (int i = 0, k = 0; i < 256 && k < 12; i++)
        if ((s_b.cell[i] & MS_MINE) && !(s_b.cell[i] & MS_OPEN)) { ms_flag(&s_b, i / 16, i % 16); k += 3; }
    pv_shot(a, dir, "30d-mines-16-play", sfx);
    for (int i = 0; i < 256; i++)
        if ((s_b.cell[i] & MS_MINE) && !(s_b.cell[i] & MS_FLAG)) { tap_cell(i / 16, i % 16); break; }
    pv_shot(a, dir, "30e-mines-16-lost", sfx);

    pv_tap(a, pv_cx(s_level_btn[1]), pv_cy(s_level_btn[1]));
    tap_cell(6, 6);
    pv_ctx.now_ms += 83000;
    for (int i = 0; i < 144 && s_state == G_PLAY; i++)
        if (!(s_b.cell[i] & (MS_MINE | MS_OPEN))) tap_cell(i / 12, i % 12);
    pv_shot(a, dir, "30f-mines-12-won", sfx);
    a->on_exit(&pv_ctx);
}
