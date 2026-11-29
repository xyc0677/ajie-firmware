// 应用宫格预览场景。/ Apps grid preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_apps.c"
#include "pv_common.h"
#include <stdio.h>

void pv_apps(void) {
    const app_desc_t* a = &app_ajie_apps;
    a->on_enter(pv_ctx());
    pv_shot(a, "10-apps-freq-default");
    for (int c = 1; c < CAT_COUNT; c++) {
        pv_tap(a, pv_cx(tab_rect(c)), pv_cy(tab_rect(c)));
        char n[40];
        snprintf(n, sizeof(n), "1%d-apps-%s", c, k_cat_names[c]);
        pv_shot(a, n);
    }
    // 打开几次应用，再固定一个。/ Open a few apps, then pin one.
    pv_tap(a, pv_cx(tab_rect(CAT_GAME)), pv_cy(tab_rect(CAT_GAME)));
    for (int k = 0; k < 5; k++) pv_tap(a, pv_cx(tile_rect(3)), pv_cy(tile_rect(3)));
    for (int k = 0; k < 3; k++) pv_tap(a, pv_cx(tile_rect(0)), pv_cy(tile_rect(0)));
    pv_tap(a, pv_cx(tile_rect(5)), pv_cy(tile_rect(5)));
    pv_gesture(a, UI_GESTURE_SWIPE_L, 300, 600, 100, 600);  // 游戏 -> 工具 / Games -> Tools
    pv_gesture(a, UI_GESTURE_LONG_PRESS, pv_cx(tile_rect(2)), pv_cy(tile_rect(2)), pv_cx(tile_rect(2)), pv_cy(tile_rect(2)));
    pv_shot(a, "19-apps-tools-pinned-note");
    pv_tap(a, pv_cx(tab_rect(CAT_FREQ)), pv_cy(tab_rect(CAT_FREQ)));
    pv_shot(a, "19b-apps-freq-used");
    if (s_vis[0] >= TILES || strcmp(k_tiles[s_vis[0]].label, "节拍器")) printf("FAIL pinned first\n");
    if (strcmp(k_tiles[s_vis[1]].label, "象棋")) printf("FAIL most used second: %s\n", k_tiles[s_vis[1]].label);
    a->on_exit(pv_ctx());
}
