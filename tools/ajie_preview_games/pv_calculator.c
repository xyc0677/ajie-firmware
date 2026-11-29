// 计算器预览场景。/ Calculator preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_calculator.c"
#include "pv_common.h"

static void keys(const calc_key_t* k, int n) {
    for (int i = 0; i < n; i++) calc_press(&s_c, k[i]);
}

void pv_calculator(const char* dir, const char* sfx) {
    const app_desc_t* a = &app_ajie_calculator;
    a->on_enter(&pv_ctx);
    calc_reset(&s_c);
    pv_shot(a, dir, "33-calc", sfx);
    const calc_key_t k1[] = { CK_1, CK_2, CK_3, CK_4, CK_DOT, CK_5, CK_MUL };
    keys(k1, 7);
    pv_shot(a, dir, "33b-calc-op", sfx);
    calc_reset(&s_c);
    const calc_key_t k2[] = { CK_2, CK_2, CK_DIV, CK_7, CK_EQ };
    keys(k2, 5);
    pv_shot(a, dir, "33c-calc-result", sfx);
    const calc_key_t k3[] = { CK_DIV, CK_0, CK_EQ };
    keys(k3, 3);
    pv_shot(a, dir, "33d-calc-error", sfx);
    calc_reset(&s_c);
    const calc_key_t k4[] = { CK_2, CK_0, CK_0, CK_SUB, CK_1, CK_5, CK_PCT };
    keys(k4, 7);
    pv_shot(a, dir, "33e-calc-percent", sfx);
    a->on_exit(&pv_ctx);
}
