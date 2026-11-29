// 华容道预览场景。/ Klotski preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_klotski.c"
#include "pv_common.h"

static void tap_rc(int r, int c) { pv_tap(&app_ajie_klotski, BX + c * CELL + CELL / 2, BY + r * CELL + CELL / 2); }

// 打印解码后的布局，对照源数据。/ Print a decoded layout to compare with the source data.
static void dump_level(int idx) {
    open_level(idx);
    uint8_t g[20];
    kl_grid(g, -1);
    printf("klotski %s:\n", k_levels[idx].name);
    for (int r = 0; r < KL_ROWS; r++) {
        printf("  ");
        for (int c = 0; c < KL_COLS; c++) printf("%c", g[r * 4 + c] ? "CVHS"[s_p[g[r * 4 + c] - 1].t] : '.');
        printf("\n");
    }
}

void pv_klotski(const char* dir, const char* sfx) {
    const app_desc_t* a = &app_ajie_klotski;
    s_started = false;
    memset(s_best, 0, sizeof(s_best));
    s_cur = 0;
    a->on_enter(&pv_ctx);
    pv_shot(a, dir, "40-klotski", sfx);
    // 横刀立马：点兵 (3,1) 选中，再点 (4,1) 下移。/ Select the soldier at (3,1), then tap (4,1).
    tap_rc(3, 1);
    pv_raw(dir, "40b-klotski-select", sfx);
    tap_rc(4, 1);
    pv_raw(dir, "40c-klotski-moved", sfx);
    printf("klotski steps=%u hist=%d area=%dx%d\n", s_steps, s_hist_n, s_area.width, s_area.height);
    // 未选中时点空格：唯一能进的块直接走。/ Tap an empty cell with nothing selected.
    s_sel = -1;
    tap_rc(3, 1);
    printf("klotski auto-move steps=%u msg=%s\n", s_steps, s_msg);
    pv_shot(a, dir, "40d-klotski-play", sfx);
    // 构造过关：曹操放到出口。/ Force a win: Cao at the exit.
    open_level(28);
    for (int i = 0; i < KL_PIECES; i++) if (s_p[i].t == T_CAO) { s_p[i].r = 3; s_p[i].c = 1; }
    s_won = true; s_steps = 23; s_best[28] = 23;
    pv_shot(a, dir, "40e-klotski-won", sfx);
    for (int i = 0; i < KL_LEVELS; i += 4) s_best[i] = (uint16_t)(k_levels[i].min_steps + 5);
    s_cur = 3;
    s_won = false;
    open_level(3);
    pv_tap(a, pv_cx(s_pick_btn), pv_cy(s_pick_btn));
    pv_shot(a, dir, "40f-klotski-pick", sfx);
    pv_gesture(a, UI_GESTURE_SWIPE_R, 300, 600);
    pv_shot(a, dir, "40g-klotski-pick-last", sfx);
    s_view = V_PLAY;
    dump_level(0);
    dump_level(28);
    a->on_exit(&pv_ctx);
}
