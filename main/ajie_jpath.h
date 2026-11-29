/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 极简 JSON 路径（JSONPath 的常用子集）：$.a.b[0].c、a.b.0.c、[-1] 取末项、['键']、.length 取个数。
 * 给“自定义 JSON 卡”用，纯 C + cJSON，主机可测。
 *
 * AJie minimal JSON path (a common JSONPath subset): $.a.b[0].c, a.b.0.c, [-1] for the last item,
 * ['key'], .length for a count. Used by the custom JSON card; plain C + cJSON, host-testable.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"

/// 按路径取节点；路径为空返回根；找不到返回 NULL。/ Node at path; empty path is the root; NULL when missing.
const cJSON* aj_jpath_get(const cJSON* root, const char* path);
/// 取值并转成显示文字：数字去掉多余小数，布尔为 是/否，数组/对象为个数。找不到或为 null 返回 false。
/// Value as display text: trimmed numbers, 是/否 for booleans, a count for arrays/objects. False when missing or null.
bool aj_jpath_text(const cJSON* root, const char* path, char* out, size_t cap);
