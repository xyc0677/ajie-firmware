// 24 点预览场景与求解器自测。/ Make-24 preview scenes and solver self-test.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_24.c"
#include "pv_common.h"

static void set_cards(int a, int b, int c, int d) {
    s_card[0] = (uint8_t)a; s_card[1] = (uint8_t)b; s_card[2] = (uint8_t)c; s_card[3] = (uint8_t)d;
    reset_pos();
    s_won = s_gave_up = false;
    s_msg[0] = 0;
}

void pv_24(const char* dir, const char* sfx) {
    const app_desc_t* a = &app_ajie_24;
    s_started = false;
    a->on_enter(&pv_ctx);
    // 求解器：统计 1–13 四张牌组合有解比例，并核对几道名题。/ Solver: solvable ratio over 1-13 multisets, plus classics.
    int tot = 0, ok = 0;
    for (int i = 1; i <= 13; i++) for (int j = i; j <= 13; j++) for (int k = j; k <= 13; k++) for (int l = k; l <= 13; l++) {
        q_t v[4] = { { i, 1 }, { j, 1 }, { k, 1 }, { l, 1 } };
        char e[4][T24_EXPR];
        for (int m = 0; m < 4; m++) snprintf(e[m], T24_EXPR, "%d", (int)v[m].n);
        tot++;
        ok += solve(v, e, 4, NULL, 0, NULL);
    }
    printf("24: %d/%d multisets solvable (expected 1362/1820)\n", ok, tot);
    static const int k_classic[][4] = { { 3, 3, 8, 8 }, { 1, 5, 5, 5 }, { 4, 4, 7, 7 }, { 3, 7, 3, 7 } };
    for (int t = 0; t < 4; t++) {
        set_cards(k_classic[t][0], k_classic[t][1], k_classic[t][2], k_classic[t][3]);
        answer(pv_ctx.now_ms);
        printf("24: %d %d %d %d -> %s\n", k_classic[t][0], k_classic[t][1], k_classic[t][2], k_classic[t][3], s_msg);
    }
    set_cards(3, 8, 3, 8);
    s_streak = 4; s_best = 9; s_total = 37;
    pv_shot(a, dir, "41-24", sfx);
    // 8 ÷ 3：选牌、选符号、合并。/ 8 ÷ 3: pick, operator, merge.
    pv_tap(a, pv_cx(s_card_r[1]), pv_cy(s_card_r[1]));
    pv_tap(a, pv_cx(s_op_r[OP_DIV]), pv_cy(s_op_r[OP_DIV]));
    pv_raw(dir, "41b-24-pick", sfx);
    pv_tap(a, pv_cx(s_card_r[0]), pv_cy(s_card_r[0]));
    pv_tap(a, pv_cx(s_btn[2]), pv_cy(s_btn[2]));
    pv_shot(a, dir, "41c-24-merged-hint", sfx);
    // 3 - 8/3 = 1/3；8 ÷ 1/3 = 24。/ Finish: 3 - 8/3, then 8 ÷ 1/3.
    pv_tap(a, pv_cx(s_card_r[2]), pv_cy(s_card_r[2]));
    pv_tap(a, pv_cx(s_op_r[OP_SUB]), pv_cy(s_op_r[OP_SUB]));
    pv_tap(a, pv_cx(s_card_r[0]), pv_cy(s_card_r[0]));
    pv_shot(a, dir, "41d-24-third", sfx);
    pv_tap(a, pv_cx(s_card_r[3]), pv_cy(s_card_r[3]));
    pv_tap(a, pv_cx(s_op_r[OP_DIV]), pv_cy(s_op_r[OP_DIV]));
    pv_tap(a, pv_cx(s_card_r[0]), pv_cy(s_card_r[0]));
    printf("24: won=%d streak=%u\n", s_won, s_streak);
    pv_shot(a, dir, "41e-24-won", sfx);
    deal(pv_ctx.now_ms);
    pv_tap(a, pv_cx(s_btn[3]), pv_cy(s_btn[3]));
    pv_shot(a, dir, "41f-24-answer", sfx);
    a->on_exit(&pv_ctx);
}
