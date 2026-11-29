/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 设置键的版本迁移框架。每个设置命名空间里有一个 "schema" 键（u8），记录这批键按第几版规则写的。
 * 缺省值变了、键换了名字时，在这里加一版迁移：老用户明确改过的值保留，没改过的按“老缺省”固定下来，
 * 全新设备直接用新缺省。“换键让默认生效”的做法不再散落在各处。
 *
 * Version migration framework for AJie setting keys. Every settings namespace carries a "schema" key (u8) that
 * records which rule set wrote its keys. When a default changes or a key is renamed, add one migration step here:
 * values the user changed explicitly are kept, values the user never touched are frozen at the old default, and a
 * brand-new device simply uses the new default. This replaces the scattered "rename the key so the default takes
 * effect" habit.
 */
#pragma once

#include <stdbool.h>

#include "ajie_nvs_policy.h"
#include "nvs.h"

#define AJ_SCHEMA_KEY "schema"

/// 迁移函数：from 是命名空间里记录的版本（没有该键 = 1），to = from + 1；existing 为 true 表示这个命名空间里
/// 已经有用户写过的值（老设备），false 表示全新（可以直接用新缺省）。h 已用读写方式打开，函数不用 commit。
/// Migration step: from is the recorded version (a missing key means 1), to = from + 1; existing is true when the
/// namespace already holds values the user wrote (an old device), false for a fresh one. h is open read-write; no commit needed.
typedef void (*ajie_nvs_migrate_fn)(nvs_handle_t h, int from, int to, bool existing);

/// 把命名空间升到 current：逐版调用 fn，最后写回 schema 并 commit。fn 可以为 NULL（只登记版本）。
/// 返回迁移前的版本（1 = 旧设备没有 schema 键）。
/// Bring a namespace up to current: call fn once per version step, then store schema and commit. fn may be NULL
/// (only records the version). Returns the version before the run (1 = an old device without a schema key).
int ajie_nvs_schema_run(nvs_handle_t h, int current, ajie_nvs_migrate_fn fn, bool existing);
