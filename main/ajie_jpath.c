/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 极简 JSON 路径。见 ajie_jpath.h。/ AJie minimal JSON path. See ajie_jpath.h.
 */
#include "ajie_jpath.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const cJSON* step_index(const cJSON* cur, long idx) {
    if (!cJSON_IsArray(cur)) return NULL;
    const int n = cJSON_GetArraySize(cur);
    if (idx < 0) idx += n;
    return idx >= 0 && idx < n ? cJSON_GetArrayItem(cur, (int)idx) : NULL;
}

static bool all_digits(const char* s, size_t n) {
    if (!n) return false;
    for (size_t i = 0; i < n; i++) if ((s[i] < '0' || s[i] > '9') && !(i == 0 && s[i] == '-' && n > 1)) return false;
    return true;
}

const cJSON* aj_jpath_get(const cJSON* root, const char* path) {
    const cJSON* cur = root;
    const char* p = path ? path : "";
    while (*p == ' ') p++;
    if (*p == '$') p++;
    char key[64];
    while (cur && *p) {
        if (*p == '.') { p++; continue; }
        if (*p == '[') {
            p++;
            if (*p == '\'' || *p == '"') {
                const char q = *p++;
                size_t n = 0;
                while (p[n] && p[n] != q) n++;
                if (!p[n] || n >= sizeof(key)) return NULL;
                memcpy(key, p, n);
                key[n] = 0;
                p += n + 1;
                if (*p != ']') return NULL;
                p++;
                cur = cJSON_GetObjectItemCaseSensitive(cur, key);
            } else {
                char* end;
                const long idx = strtol(p, &end, 10);
                if (end == p || *end != ']') return NULL;
                p = end + 1;
                cur = step_index(cur, idx);
            }
            continue;
        }
        size_t n = 0;
        while (p[n] && p[n] != '.' && p[n] != '[') n++;
        if (n >= sizeof(key)) return NULL;
        memcpy(key, p, n);
        key[n] = 0;
        p += n;
        if (cJSON_IsArray(cur) && all_digits(key, n)) cur = step_index(cur, strtol(key, NULL, 10));
        else if ((cJSON_IsArray(cur) || cJSON_IsObject(cur)) && !strcmp(key, "length") && !cJSON_GetObjectItemCaseSensitive(cur, key)) {
            // .length 留给调用方当计数用：返回容器本身并结束。/ .length: return the container and stop; callers count it.
            return *p ? NULL : cur;
        } else cur = cJSON_GetObjectItemCaseSensitive(cur, key);
    }
    return cur;
}

static void fmt_num(double v, char* out, size_t cap) {
    if (fabs(v) < 1e15 && v == floor(v)) { snprintf(out, cap, "%.0f", v); return; }
    snprintf(out, cap, fabs(v) >= 100 ? "%.1f" : "%.2f", v);
    // 去掉末尾的 0。/ Trim trailing zeros.
    char* dot = strchr(out, '.');
    if (!dot) return;
    char* e = out + strlen(out) - 1;
    while (e > dot && *e == '0') *e-- = 0;
    if (e == dot) *e = 0;
}

bool aj_jpath_text(const cJSON* root, const char* path, char* out, size_t cap) {
    if (!cap) return false;
    out[0] = 0;
    const cJSON* v = aj_jpath_get(root, path);
    if (!v || cJSON_IsNull(v)) return false;
    if (cJSON_IsNumber(v)) fmt_num(v->valuedouble, out, cap);
    else if (cJSON_IsString(v)) snprintf(out, cap, "%s", v->valuestring);
    else if (cJSON_IsBool(v)) snprintf(out, cap, "%s", cJSON_IsTrue(v) ? "是" : "否");
    else snprintf(out, cap, "%d", cJSON_GetArraySize(v));
    return true;
}
