/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 见 ajie_update_src.h。/ See ajie_update_src.h.
 */
#include "ajie_update_src.h"

#include <stdio.h>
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

/* ---- 签名消息 / Signature message ---- */

typedef struct {
    char* out;
    size_t cap, len;
    bool bad;
} sig_buf_t;

static void sig_add(sig_buf_t* b, const char* key, const char* val) {
    if (b->bad) return;
    const int n = snprintf(b->out + b->len, b->cap - b->len, "%s=%s\n", key, val ? val : "");
    if (n < 0 || (size_t)n >= b->cap - b->len) b->bad = true;
    else b->len += (size_t)n;
}

static const char* jstr(const cJSON* o, const char* k) {
    const cJSON* v = o ? cJSON_GetObjectItemCaseSensitive((cJSON*)o, k) : NULL;
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

static void sig_add_num(sig_buf_t* b, const char* key, const cJSON* o, const char* k) {
    const cJSON* v = o ? cJSON_GetObjectItemCaseSensitive((cJSON*)o, k) : NULL;
    char t[32];
    snprintf(t, sizeof(t), "%lld", cJSON_IsNumber(v) ? (long long)v->valuedouble : 0LL);
    sig_add(b, key, t);
}

size_t ajie_upd_sig_message(const cJSON* j, char* out, size_t cap) {
    if (!j || !out || cap < 32 || !cJSON_IsObject(j)) return 0;
    sig_buf_t b = { out, cap, 0, false };
    const int n = snprintf(out, cap, "AJIE-UPDATE-V1\n");
    if (n < 0 || (size_t)n >= cap) return 0;
    b.len = (size_t)n;
    const cJSON* app = cJSON_GetObjectItemCaseSensitive((cJSON*)j, "app");
    const cJSON* assets = cJSON_GetObjectItemCaseSensitive((cJSON*)j, "assets");
    sig_add(&b, "version", jstr(j, "version"));
    sig_add(&b, "min_version", jstr(j, "min_version"));
    sig_add(&b, "published", jstr(j, "published"));
    sig_add(&b, "bootloader_changed", cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive((cJSON*)j, "bootloader_changed")) ? "1" : "0");
    sig_add(&b, "app.url", jstr(app, "url"));
    sig_add(&b, "app.sha256", jstr(app, "sha256"));
    sig_add_num(&b, "app.size", app, "size");
    sig_add(&b, "assets.url", jstr(assets, "url"));
    sig_add(&b, "assets.sha256", jstr(assets, "sha256"));
    sig_add_num(&b, "assets.size", assets, "size");
    sig_add(&b, "assets.tag", jstr(assets, "tag"));
    sig_add(&b, "notes", jstr(j, "notes"));  // 最后一项 / last field
    if (b.bad) {
        out[0] = 0;
        return 0;
    }
    return b.len;
}

bool ajie_upd_hex_decode(const char* hex, uint8_t* out, size_t n) {
    if (!hex || strlen(hex) != 2 * n) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            const char c = hex[2 * i + (size_t)k];
            unsigned d;
            if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
            else return false;
            v = v * 16 + d;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}
