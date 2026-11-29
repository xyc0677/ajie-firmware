/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie NVS 护栏与键迁移的主机测试（纯逻辑）。/ Host test of the NVS guard tiers and the schema step count (pure logic).
 */
#include <assert.h>
#include <stdio.h>

#include "ajie_nvs_policy.h"

int main(void) {
    // 余量护栏档位 / Guard tiers
    assert(ajie_rel_nvs_plan(-1) == 0);    // 未知不动 / unknown: do nothing
    assert(ajie_rel_nvs_plan(100) == 0);
    assert(ajie_rel_nvs_plan(AJ_NVS_LOW_PCT) == 0);
    assert(ajie_rel_nvs_plan(AJ_NVS_LOW_PCT - 1) == 1);
    assert(ajie_rel_nvs_plan(AJ_NVS_CRIT_PCT) == 1);
    assert(ajie_rel_nvs_plan(AJ_NVS_CRIT_PCT - 1) == 2);
    assert(ajie_rel_nvs_plan(0) == 2);
    // 档位随余量单调变严 / tiers only get stricter as headroom shrinks
    int prev = 0;
    for (int f = 100; f >= 0; f--) {
        const int p = ajie_rel_nvs_plan(f);
        assert(p >= prev);
        prev = p;
    }
    // 迁移步数：没有 schema 键按 1 算 / migration steps: a missing key counts as 1
    assert(ajie_nvs_schema_steps(1, 2) == 1);
    assert(ajie_nvs_schema_steps(0, 2) == 1);
    assert(ajie_nvs_schema_steps(2, 2) == 0);
    assert(ajie_nvs_schema_steps(3, 2) == 0);
    assert(ajie_nvs_schema_steps(1, 4) == 3);
    puts("ajie_nvs_guard_host_test: OK");
    return 0;
}
