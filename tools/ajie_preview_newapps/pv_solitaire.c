// 纸牌接龙预览场景与规则自测。/ Solitaire preview scenes and rule self-tests.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_solitaire.c"
#include "pv_common.h"

void pv_solitaire(void) {
    const app_desc_t* a = &app_ajie_solitaire;
    a->on_enter(pv_ctx());
    deal();
    if (!state_ok()) printf("FAIL solitaire deal state\n");
    pv_shot(a, "40-solitaire-deal");
    for (int k = 0; k < 3; k++) pv_tap(a, pv_cx(top_rect(0)), pv_cy(top_rect(0)));
    // 选最右列最后一张。/ Select the last card of the rightmost column.
    EpdRect r = col_rect(6);
    pv_tap(a, pv_cx(r), card_y(6, 6) + 60);
    pv_shot(a, "40b-solitaire-selected");
    // 乱点一阵：每列底牌自动找去处，翻牌堆。/ Play a while: auto-move column tops and draw cards.
    for (int round = 0; round < 60; round++) {
        for (int c = 0; c < 7; c++) {
            if (!s_g.ntab[c]) continue;
            const int i = s_g.ndown[c] < s_g.ntab[c] ? s_g.ndown[c] : s_g.ntab[c] - 1;
            auto_move(c, i);
        }
        auto_move(7, 0);
        draw_stock();
        if (!state_ok()) { printf("FAIL solitaire state round %d\n", round); break; }
    }
    s_sel_src = -1;
    pv_shot(a, "40c-solitaire-played");
    // 胜利画面：全部放进收牌区。/ Win screen: everything home.
    memset(&s_g, 0, sizeof(s_g));
    for (int f = 0; f < 4; f++) s_g.found[f] = 13;
    s_g.moves = 187;
    if (!state_ok()) printf("FAIL solitaire won state\n");
    pv_shot(a, "40d-solitaire-won");
    deal();
    a->on_exit(pv_ctx());
}
