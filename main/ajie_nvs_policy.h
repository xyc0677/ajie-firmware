/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie NVS 的纯逻辑策略：余量护栏的档位、设置键迁移的步数。不依赖 ESP-IDF，主机测试直接包含它。
 * Pure NVS policy: the headroom guard tiers and the number of migration steps. No ESP-IDF dependency; host tests include it directly.
 */
#pragma once

#define AJ_NVS_LOW_PCT 15
#define AJ_NVS_CRIT_PCT 5

/// 余量护栏：返回 0 不用管，1 按常规淘汰旧进度记录，2 紧急（强制淘汰）。free_pct < 0 表示未知。
/// Headroom guard: 0 nothing, 1 prune old progress records, 2 urgent (forced prune). free_pct < 0 means unknown.
static inline int ajie_rel_nvs_plan(int free_pct) {
    return free_pct < 0 ? 0 : free_pct < AJ_NVS_CRIT_PCT ? 2 : free_pct < AJ_NVS_LOW_PCT ? 1 : 0;
}

/// 一次升级要经过的迁移步数（没有 schema 键按 1 算）。/ Migration steps in one upgrade (a missing schema key counts as 1).
static inline int ajie_nvs_schema_steps(int recorded, int current) {
    return recorded >= current ? 0 : current - (recorded < 1 ? 1 : recorded);
}
