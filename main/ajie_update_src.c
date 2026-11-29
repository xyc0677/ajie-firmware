/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 见 ajie_update_src.h。/ See ajie_update_src.h.
 */
#include "ajie_update_src.h"

#include <string.h>

static bool http_url(const char* u) {
    return u && (!strncmp(u, "https://", 8) || !strncmp(u, "http://", 7)) && strlen(u) < AJ_UPD_URL_MAX;
}

int ajie_upd_manifest_candidates(const char* url, const char* default_url, const char* fb1, const char* fb2,
                                 const char* out[3]) {
    int n = 0;
    if (!url || !url[0]) return 0;
    out[n++] = url;
    if (default_url && !strcmp(url, default_url)) {
        if (fb1 && fb1[0]) out[n++] = fb1;
        if (fb2 && fb2[0]) out[n++] = fb2;
    }
    return n;
}

int ajie_upd_parse_mirrors(const cJSON* part, const char* primary, char urls[][AJ_UPD_URL_MAX], int max) {
    int n = 0;
    const cJSON* arr = part ? cJSON_GetObjectItemCaseSensitive(part, "mirrors") : NULL;
    if (!cJSON_IsArray(arr)) return 0;
    const cJSON* it;
    cJSON_ArrayForEach(it, arr) {
        if (n >= max) break;
        if (!cJSON_IsString(it) || !http_url(it->valuestring)) continue;
        if (primary && !strcmp(primary, it->valuestring)) continue;
        bool dup = false;
        for (int i = 0; i < n; i++) if (!strcmp(urls[i], it->valuestring)) dup = true;
        if (dup) continue;
        strncpy(urls[n], it->valuestring, AJ_UPD_URL_MAX - 1);
        urls[n][AJ_UPD_URL_MAX - 1] = 0;
        n++;
    }
    return n;
}

aj_src_result_t ajie_upd_try_sources(const char* primary, char mirrors[][AJ_UPD_URL_MAX], int n_mirrors,
                                     ajie_upd_try_fn fn, void* user, int* tried) {
    aj_src_result_t r = AJ_SRC_RETRY;
    int count = 0;
    for (int i = 0; i <= n_mirrors; i++) {
        const char* url = i == 0 ? primary : mirrors[i - 1];
        if (!url || !url[0]) continue;
        count++;
        r = fn(url, i, user);
        if (r != AJ_SRC_RETRY) break;
    }
    if (tried) *tried = count;
    return r;
}
