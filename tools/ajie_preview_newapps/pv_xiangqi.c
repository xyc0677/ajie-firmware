// 象棋预览场景与规则自测。/ Xiangqi preview scenes and rule self-tests.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include <time.h>
#include "app_ajie_xiangqi.c"
#include "pv_common.h"

static int count_legal(int side) {
    mlist_t l;
    gen(side, &l);
    int n = 0;
    for (int i = 0; i < l.n; i++) n += legal(l.m[i], side);
    return n;
}

static long perft(int side, int d) {
    if (!d) return 1;
    mlist_t l;
    gen(side, &l);
    long n = 0;
    for (int i = 0; i < l.n; i++) {
        make(l.m[i]);
        if (!in_check(side)) n += perft(-side, d - 1);
        unmake(l.m[i]);
    }
    return n;
}

void pv_xiangqi(void) {
    const app_desc_t* a = &app_ajie_xiangqi;
    a->on_enter(pv_ctx());
    reset_board();
    printf("xiangqi legal moves at start: %d (expect 44)\n", count_legal(1));
    printf("xiangqi perft(3) = %ld (expect 79666)\n", perft(1, 3));
    pv_shot(a, "30-xiangqi-start");
    // 炮二平五：选中右炮再点中路。/ Central cannon: select the right cannon, tap the center file.
    pv_tap(a, sq_x(7 * 9 + 7), sq_y(7 * 9 + 7));
    pv_shot(a, "30b-xiangqi-selected");
    pv_tap(a, sq_x(7 * 9 + 4), sq_y(7 * 9 + 4));
    pv_shot(a, "30c-xiangqi-thinking");
    for (int lv = 0; lv < 3; lv++) {
        s_level = lv;
        clock_t t0 = clock();
        mv_t m;
        ai_pick(-1, &m);
        printf("xiangqi level %d: nodes %u, %.0f ms host, move %d->%d\n", lv, s_nodes,
               (clock() - t0) * 1000.0 / CLOCKS_PER_SEC, m.from, m.to);
    }
    s_level = 1;
    a->on_tick(pv_ctx());
    pv_shot(a, "30d-xiangqi-reply");
    // 几步后的局面：随手互走 10 步。/ A position after ten more plies of self-play.
    for (int k = 0; k < 10 && !s_result; k++) {
        mv_t m;
        s_level = 0;
        if (ai_pick(s_side, &m)) push_move(m);
    }
    s_level = 1;
    pv_shot(a, "30e-xiangqi-midgame");
    a->on_exit(pv_ctx());
}
