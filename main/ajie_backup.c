/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 完整备份与恢复。见 ajie_backup.h。/ AJie full backup and restore. See ajie_backup.h.
 *
 * 格式 / Format:
 * {"format":"ajie-backup","version":1,"created":"2026-11-28 19:05","secrets":false,
 *  "nvs":{"<命名空间>":{"<键>":{"t":"u8|i8|u16|i16|u32|i32|u64|i64|str|blob","v":数字|"字符串"|"base64"}}},
 *  "files":[{"p":"/sdcard/.ajie/x.json","e":"t|b","d":"文本或 base64"}]}
 * 生成时手写 JSON 到 PSRAM（进度可能有几百条，不建 cJSON 树占内部内存）。
 * Written by hand into PSRAM while building (hundreds of progress records; no cJSON tree in internal RAM).
 */
#include "ajie_backup.h"

#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_httpx.h"
#include "ajie_sync_cfg.h"
#include "ajie_ui.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char* TAG = "ajie_backup";

#define FILE_MAX (512u * 1024u)
#define TOTAL_MAX (3u * 1024u * 1024u - 64u * 1024u)
#define NS_MAX 32

/* ---- 小工具 / Helpers ---- */

typedef struct {
    char* buf;
    size_t len, cap;
    bool fail;
} wbuf_t;

static void w_put(wbuf_t* w, const char* s, size_t n) {
    if (w->fail) return;
    if (w->len + n + 1 > w->cap) {
        size_t cap = w->cap ? w->cap : 64 * 1024;
        while (cap < w->len + n + 1) cap *= 2;
        char* nb = heap_caps_realloc(w->buf, cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!nb) { w->fail = true; return; }
        w->buf = nb;
        w->cap = cap;
    }
    memcpy(w->buf + w->len, s, n);
    w->len += n;
    w->buf[w->len] = 0;
}

static void w_raw(wbuf_t* w, const char* s) { w_put(w, s, strlen(s)); }

static void w_str_n(wbuf_t* w, const char* s, size_t n) {
    w_put(w, "\"", 1);
    size_t run = 0;
    for (size_t i = 0; i < n; i++) {
        const unsigned char c = (unsigned char)s[i];
        if (c >= 0x20 && c != '"' && c != '\\') { run++; continue; }
        w_put(w, s + i - run, run);
        run = 0;
        char e[8];
        if (c == '"' || c == '\\') { e[0] = '\\'; e[1] = (char)c; e[2] = 0; }
        else if (c == '\n') snprintf(e, sizeof(e), "\\n");
        else if (c == '\r') snprintf(e, sizeof(e), "\\r");
        else if (c == '\t') snprintf(e, sizeof(e), "\\t");
        else snprintf(e, sizeof(e), "\\u%04x", c);
        w_raw(w, e);
    }
    w_put(w, s + n - run, run);
    w_put(w, "\"", 1);
}

static void w_str(wbuf_t* w, const char* s) { w_str_n(w, s, strlen(s)); }

static const char k_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void w_b64(wbuf_t* w, const uint8_t* d, size_t n) {
    w_put(w, "\"", 1);
    char q[4];
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        q[0] = k_b64[v >> 18 & 63];
        q[1] = k_b64[v >> 12 & 63];
        q[2] = i + 1 < n ? k_b64[v >> 6 & 63] : '=';
        q[3] = i + 2 < n ? k_b64[v & 63] : '=';
        w_put(w, q, 4);
    }
    w_put(w, "\"", 1);
}

static int b64_val(char c) {
    const char* p = c ? strchr(k_b64, c) : NULL;
    return p ? (int)(p - k_b64) : -1;
}

// 解码到 PSRAM，返回长度；格式错返回 -1。/ Decode into PSRAM; -1 on bad input.
static long b64_decode(const char* s, uint8_t** out) {
    const size_t n = strlen(s);
    uint8_t* d = heap_caps_malloc(n / 4 * 3 + 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!d) return -1;
    size_t o = 0;
    for (size_t i = 0; i + 3 < n; i += 4) {
        int a = b64_val(s[i]), b = b64_val(s[i + 1]), c = s[i + 2] == '=' ? 0 : b64_val(s[i + 2]),
            e = s[i + 3] == '=' ? 0 : b64_val(s[i + 3]);
        if (a < 0 || b < 0 || c < 0 || e < 0) { free(d); return -1; }
        const uint32_t v = (uint32_t)a << 18 | (uint32_t)b << 12 | (uint32_t)c << 6 | (uint32_t)e;
        d[o++] = (uint8_t)(v >> 16);
        if (s[i + 2] != '=') d[o++] = (uint8_t)(v >> 8);
        if (s[i + 3] != '=') d[o++] = (uint8_t)v;
    }
    *out = d;
    return (long)o;
}

/* ---- 哪些要备份 / What to back up ---- */

static bool ns_allowed(const char* ns) {
    static const char* const extra[] = { "rp_books", "read_pico", "weread", "rp_wifi" };
    if (!strncmp(ns, "aj", 2)) return true;
    for (unsigned i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) if (!strcmp(ns, extra[i])) return true;
    return false;
}

// read_pico 里只带阅读相关的键，不碰开机记录和出厂标定。/ From read_pico only reading keys; never boot records or calibration.
static bool key_allowed(const char* ns, const char* key) {
    if (strcmp(ns, "read_pico")) return true;
    static const char* const keys[] = { "font", "ui_font", "bk_px", "bk_shake", "sleep2", "pickup" };
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) if (!strcmp(key, keys[i])) return true;
    return false;
}

static bool key_secret(const char* ns, const char* key) {
    if (!strcmp(ns, "weread") || !strcmp(ns, "rp_wifi")) return true;
    static const char* const words[] = { "pass", "token", "key", "cookie", "secret", "pwd", "auth" };
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) if (strstr(key, words[i])) return true;
    return false;
}

static bool path_allowed(const char* p) {
    if (strstr(p, "..") || strlen(p) >= 256) return false;
    if (!strncmp(p, "/sdcard/.ajie/", 14)) {
        static const char* const skip[] = { "covers/", "weread/", "wrdl/", "backup/" };
        for (unsigned i = 0; i < sizeof(skip) / sizeof(skip[0]); i++) if (!strncmp(p + 14, skip[i], strlen(skip[i]))) return false;
        return true;
    }
    return !strncmp(p, "/sdcard/words/.ajw/", 19);
}

bool ajie_backup_secrets(void) {
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open("ajbk", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, "sec", &v); nvs_close(h); }
    return v != 0;
}

void ajie_backup_set_secrets(bool on) {
    nvs_handle_t h;
    if (nvs_open("ajbk", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "sec", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

/* ---- 生成 / Build ---- */

static const char* type_name(nvs_type_t t) {
    switch (t) {
        case NVS_TYPE_U8: return "u8";
        case NVS_TYPE_I8: return "i8";
        case NVS_TYPE_U16: return "u16";
        case NVS_TYPE_I16: return "i16";
        case NVS_TYPE_U32: return "u32";
        case NVS_TYPE_I32: return "i32";
        case NVS_TYPE_U64: return "u64";
        case NVS_TYPE_I64: return "i64";
        case NVS_TYPE_STR: return "str";
        case NVS_TYPE_BLOB: return "blob";
        default: return NULL;
    }
}

static bool w_nvs_value(wbuf_t* w, nvs_handle_t h, const char* key, nvs_type_t t) {
    char num[32];
    esp_err_t err = ESP_FAIL;
    switch (t) {
        case NVS_TYPE_U8: { uint8_t v; if ((err = nvs_get_u8(h, key, &v)) == ESP_OK) snprintf(num, sizeof(num), "%u", v); break; }
        case NVS_TYPE_I8: { int8_t v; if ((err = nvs_get_i8(h, key, &v)) == ESP_OK) snprintf(num, sizeof(num), "%d", v); break; }
        case NVS_TYPE_U16: { uint16_t v; if ((err = nvs_get_u16(h, key, &v)) == ESP_OK) snprintf(num, sizeof(num), "%u", v); break; }
        case NVS_TYPE_I16: { int16_t v; if ((err = nvs_get_i16(h, key, &v)) == ESP_OK) snprintf(num, sizeof(num), "%d", v); break; }
        case NVS_TYPE_U32: { uint32_t v; if ((err = nvs_get_u32(h, key, &v)) == ESP_OK) snprintf(num, sizeof(num), "%" PRIu32, v); break; }
        case NVS_TYPE_I32: { int32_t v; if ((err = nvs_get_i32(h, key, &v)) == ESP_OK) snprintf(num, sizeof(num), "%" PRId32, v); break; }
        // 64 位用字符串，免得 JSON 浮点丢精度。/ 64-bit values as strings so JSON doubles do not lose precision.
        case NVS_TYPE_U64: { uint64_t v; if ((err = nvs_get_u64(h, key, &v)) == ESP_OK) snprintf(num, sizeof(num), "\"%" PRIu64 "\"", v); break; }
        case NVS_TYPE_I64: { int64_t v; if ((err = nvs_get_i64(h, key, &v)) == ESP_OK) snprintf(num, sizeof(num), "\"%" PRId64 "\"", v); break; }
        case NVS_TYPE_STR:
        case NVS_TYPE_BLOB: {
            size_t n = 0;
            err = t == NVS_TYPE_STR ? nvs_get_str(h, key, NULL, &n) : nvs_get_blob(h, key, NULL, &n);
            if (err != ESP_OK) return false;
            char* d = heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!d) return false;
            err = t == NVS_TYPE_STR ? nvs_get_str(h, key, d, &n) : nvs_get_blob(h, key, d, &n);
            if (err == ESP_OK) {
                w_raw(w, "{\"t\":\"");
                w_raw(w, type_name(t));
                w_raw(w, "\",\"v\":");
                if (t == NVS_TYPE_STR) w_str(w, d);
                else w_b64(w, (const uint8_t*)d, n);
                w_raw(w, "}");
            }
            free(d);
            return err == ESP_OK;
        }
        default: return false;
    }
    if (err != ESP_OK) return false;
    w_raw(w, "{\"t\":\"");
    w_raw(w, type_name(t));
    w_raw(w, "\",\"v\":");
    w_raw(w, num);
    w_raw(w, "}");
    return true;
}

static int w_nvs(wbuf_t* w, bool secrets) {
    // 先收集命名空间，再按命名空间逐个导出。/ Collect namespaces first, then export one by one.
    char (*names)[16] = heap_caps_calloc(NS_MAX, 16, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!names) return 0;
    int nn = 0, keys = 0;
    nvs_iterator_t it = NULL;
    esp_err_t res = nvs_entry_find(NVS_DEFAULT_PART_NAME, NULL, NVS_TYPE_ANY, &it);
    while (res == ESP_OK) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        bool seen = false;
        for (int i = 0; i < nn; i++) if (!strcmp(names[i], info.namespace_name)) seen = true;
        if (!seen && nn < NS_MAX && ns_allowed(info.namespace_name)) snprintf(names[nn++], 16, "%s", info.namespace_name);
        res = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    w_raw(w, "\"nvs\":{");
    bool first_ns = true;
    for (int k = 0; k < nn; k++) {
        nvs_handle_t h;
        if (nvs_open(names[k], NVS_READONLY, &h) != ESP_OK) continue;
        w_raw(w, first_ns ? "" : ",");
        first_ns = false;
        w_str(w, names[k]);
        w_raw(w, ":{");
        bool first = true;
        it = NULL;
        res = nvs_entry_find(NVS_DEFAULT_PART_NAME, names[k], NVS_TYPE_ANY, &it);
        while (res == ESP_OK) {
            nvs_entry_info_t info;
            nvs_entry_info(it, &info);
            if (type_name(info.type) && key_allowed(names[k], info.key) && (secrets || !key_secret(names[k], info.key))) {
                const size_t mark = w->len;
                w_raw(w, first ? "" : ",");
                w_str(w, info.key);
                w_raw(w, ":");
                if (w_nvs_value(w, h, info.key, info.type)) { first = false; keys++; }
                else if (!w->fail) { w->len = mark; w->buf[mark] = 0; }
            }
            res = nvs_entry_next(&it);
        }
        nvs_release_iterator(it);
        w_raw(w, "}");
        nvs_close(h);
    }
    w_raw(w, "}");
    free(names);
    return keys;
}

static bool is_text(const uint8_t* d, size_t n) {
    for (size_t i = 0; i < n; i++) {
        const uint8_t c = d[i];
        if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') return false;
        if (c >= 0x80) {
            // 粗查 UTF-8：首字节后跟正确个数的续字节。/ Rough UTF-8 check: a lead byte followed by enough continuations.
            int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
            if (more < 0 || i + (size_t)more >= n) return false;
            for (int k = 1; k <= more; k++) if ((d[i + k] & 0xC0) != 0x80) return false;
            i += (size_t)more;
        }
    }
    return true;
}

static void w_files_in(wbuf_t* w, const char* dir, int depth, bool* first, int* count) {
    DIR* d = opendir(dir);
    if (!d) return;
    struct dirent* e;
    char* path = malloc(300);
    while (path && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        int n = snprintf(path, 300, "%s/%s", dir, e->d_name);
        if (n <= 0 || n >= 256) continue;
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            char probe[300];
            snprintf(probe, sizeof(probe), "%s/", path);
            if (depth < 3 && path_allowed(probe)) w_files_in(w, path, depth + 1, first, count);
            continue;
        }
        if (!S_ISREG(st.st_mode) || !path_allowed(path) || st.st_size <= 0 || (size_t)st.st_size > FILE_MAX) continue;
        if (w->len + (size_t)st.st_size * 4 / 3 > TOTAL_MAX) { ESP_LOGW(TAG, "skip %s: backup full", path); continue; }
        FILE* f = fopen(path, "rb");
        if (!f) continue;
        uint8_t* data = heap_caps_malloc((size_t)st.st_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        size_t got = data ? fread(data, 1, (size_t)st.st_size, f) : 0;
        fclose(f);
        if (data && got == (size_t)st.st_size) {
            const bool text = is_text(data, got);
            w_raw(w, *first ? "{\"p\":" : ",{\"p\":");
            *first = false;
            w_str(w, path);
            w_raw(w, text ? ",\"e\":\"t\",\"d\":" : ",\"e\":\"b\",\"d\":");
            if (text) w_str_n(w, (const char*)data, got);
            else w_b64(w, data, got);
            w_raw(w, "}");
            (*count)++;
        }
        free(data);
    }
    free(path);
    closedir(d);
}

static void now_label(char* out, size_t cap, char* stamp, size_t scap) {
    int y, mo, d, wd, h, mi;
    if (aj_local_time(&y, &mo, &d, &wd, &h, &mi)) {
        snprintf(out, cap, "%04d-%02d-%02d %02d:%02d", y, mo, d, h, mi);
        if (stamp) snprintf(stamp, scap, "%04d%02d%02d-%02d%02d", y, mo, d, h, mi);
    } else {
        snprintf(out, cap, "未对时");
        if (stamp) snprintf(stamp, scap, "00000000-%04x", (unsigned)(esp_random() & 0xffff));
    }
}

esp_err_t ajie_backup_build(bool secrets, char** out, size_t* len) {
    wbuf_t w = { 0 };
    char created[32];
    now_label(created, sizeof(created), NULL, 0);
    w_raw(&w, "{\"format\":\"ajie-backup\",\"version\":1,\"created\":");
    w_str(&w, created);
    w_raw(&w, secrets ? ",\"secrets\":true," : ",\"secrets\":false,");
    int keys = w_nvs(&w, secrets);
    w_raw(&w, ",\"files\":[");
    bool first = true;
    int files = 0;
    w_files_in(&w, "/sdcard/.ajie", 0, &first, &files);
    w_files_in(&w, "/sdcard/words/.ajw", 1, &first, &files);
    w_raw(&w, "]}");
    if (w.fail) { free(w.buf); return ESP_ERR_NO_MEM; }
    ESP_LOGI(TAG, "built %u bytes, %d keys, %d files", (unsigned)w.len, keys, files);
    *out = w.buf;
    *len = w.len;
    return ESP_OK;
}

/* ---- 恢复 / Restore ---- */

static esp_err_t put_nvs(nvs_handle_t h, const char* key, cJSON* o) {
    cJSON* t = cJSON_GetObjectItem(o, "t");
    cJSON* v = cJSON_GetObjectItem(o, "v");
    if (!cJSON_IsString(t) || !v) return ESP_ERR_INVALID_ARG;
    const char* ty = t->valuestring;
    if (!strcmp(ty, "str")) return cJSON_IsString(v) ? nvs_set_str(h, key, v->valuestring) : ESP_ERR_INVALID_ARG;
    if (!strcmp(ty, "blob")) {
        uint8_t* d = NULL;
        long n = cJSON_IsString(v) ? b64_decode(v->valuestring, &d) : -1;
        if (n < 0) return ESP_ERR_INVALID_ARG;
        esp_err_t err = nvs_set_blob(h, key, d, (size_t)n);
        free(d);
        return err;
    }
    if (!strcmp(ty, "u64") || !strcmp(ty, "i64")) {
        if (!cJSON_IsString(v)) return ESP_ERR_INVALID_ARG;
        return ty[0] == 'u' ? nvs_set_u64(h, key, strtoull(v->valuestring, NULL, 10)) : nvs_set_i64(h, key, strtoll(v->valuestring, NULL, 10));
    }
    if (!cJSON_IsNumber(v)) return ESP_ERR_INVALID_ARG;
    const double d = v->valuedouble;
    if (!strcmp(ty, "u8")) return nvs_set_u8(h, key, (uint8_t)d);
    if (!strcmp(ty, "i8")) return nvs_set_i8(h, key, (int8_t)d);
    if (!strcmp(ty, "u16")) return nvs_set_u16(h, key, (uint16_t)d);
    if (!strcmp(ty, "i16")) return nvs_set_i16(h, key, (int16_t)d);
    if (!strcmp(ty, "u32")) return nvs_set_u32(h, key, (uint32_t)d);
    if (!strcmp(ty, "i32")) return nvs_set_i32(h, key, (int32_t)d);
    return ESP_ERR_INVALID_ARG;
}

static void mkdirs(const char* path) {
    char p[256];
    snprintf(p, sizeof(p), "%s", path);
    for (char* s = p + 1; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        mkdir(p, 0775);
        *s = '/';
    }
}

static bool write_file(const char* path, const void* d, size_t n) {
    char tmp[272];
    snprintf(tmp, sizeof(tmp), "%s.rst", path);
    mkdirs(path);
    FILE* f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (ok) { remove(path); ok = rename(tmp, path) == 0; }
    if (!ok) remove(tmp);
    return ok;
}

esp_err_t ajie_backup_apply(const char* json, size_t len, int* n_keys, int* n_files) {
    *n_keys = *n_files = 0;
    (void)len;
    cJSON* root = cJSON_Parse(json);
    cJSON* fmt = cJSON_GetObjectItem(root, "format");
    if (!cJSON_IsString(fmt) || strcmp(fmt->valuestring, "ajie-backup")) { cJSON_Delete(root); return ESP_ERR_INVALID_ARG; }
    cJSON* nvs = cJSON_GetObjectItem(root, "nvs");
    cJSON* ns;
    if (cJSON_IsObject(nvs)) cJSON_ArrayForEach(ns, nvs) {
        if (!ns->string || strlen(ns->string) > 15 || !ns_allowed(ns->string) || !cJSON_IsObject(ns)) continue;
        nvs_handle_t h;
        if (nvs_open(ns->string, NVS_READWRITE, &h) != ESP_OK) continue;
        cJSON* k;
        cJSON_ArrayForEach(k, ns) {
            if (!k->string || strlen(k->string) > 15 || !key_allowed(ns->string, k->string)) continue;
            if (put_nvs(h, k->string, k) == ESP_OK) (*n_keys)++;
            else ESP_LOGW(TAG, "skip %s/%s", ns->string, k->string);
        }
        nvs_commit(h);
        nvs_close(h);
    }
    cJSON* files = cJSON_GetObjectItem(root, "files");
    cJSON* f;
    if (cJSON_IsArray(files)) cJSON_ArrayForEach(f, files) {
        cJSON* p = cJSON_GetObjectItem(f, "p");
        cJSON* e = cJSON_GetObjectItem(f, "e");
        cJSON* d = cJSON_GetObjectItem(f, "d");
        if (!cJSON_IsString(p) || !path_allowed(p->valuestring) || !cJSON_IsString(e) || !cJSON_IsString(d)) continue;
        bool ok;
        if (!strcmp(e->valuestring, "b")) {
            uint8_t* bin = NULL;
            long n = b64_decode(d->valuestring, &bin);
            ok = n >= 0 && write_file(p->valuestring, bin, (size_t)n);
            free(bin);
        } else ok = write_file(p->valuestring, d->valuestring, strlen(d->valuestring));
        if (ok) (*n_files)++;
        else ESP_LOGW(TAG, "write %s failed", p->valuestring);
    }
    cJSON_Delete(root);
    ESP_LOGI(TAG, "restored %d keys, %d files", *n_keys, *n_files);
    return ESP_OK;
}

/* ---- TF 卡 / TF card ---- */

static bool backup_name_ok(const char* n) {
    size_t l = strlen(n);
    return l > 17 && l < AJ_BACKUP_NAME_MAX && !strncmp(n, "ajie-backup-", 12) && !strcmp(n + l - 5, ".json") &&
           !strchr(n, '/') && !strstr(n, "..");
}

// “ajie-backup-20261128-1905.json” → “2026-11-28 19:05”。/ Name to display time.
static void label_of(const char* name, char* out, size_t cap) {
    int y, mo, d, h, mi;
    if (sscanf(name + 12, "%4d%2d%2d-%2d%2d", &y, &mo, &d, &h, &mi) == 5 && y > 2000)
        snprintf(out, cap, "%04d-%02d-%02d %02d:%02d%s", y, mo, d, h, mi, strstr(name, "-web") ? " 网页" : "");
    else snprintf(out, cap, "%.31s", name + 12);
}

static int item_cmp(const void* a, const void* b) {
    return strcmp(((const aj_backup_item_t*)b)->name, ((const aj_backup_item_t*)a)->name);
}

static esp_err_t save_tf(const char* data, size_t len, const char* suffix, char* name, size_t cap) {
    char stamp[24], label[32];
    now_label(label, sizeof(label), stamp, sizeof(stamp));
    mkdir("/sdcard/.ajie", 0775);
    mkdir(AJ_BACKUP_TF_DIR, 0775);
    char path[128];
    snprintf(name, cap, "ajie-backup-%s%s.json", stamp, suffix);
    snprintf(path, sizeof(path), AJ_BACKUP_TF_DIR "/%s", name);
    return write_file(path, data, len) ? ESP_OK : ESP_FAIL;
}

esp_err_t ajie_backup_to_tf(char* name, size_t cap) {
    char* data = NULL;
    size_t len = 0;
    esp_err_t err = ajie_backup_build(ajie_backup_secrets(), &data, &len);
    if (err == ESP_OK) err = save_tf(data, len, "", name, cap);
    free(data);
    return err;
}

int ajie_backup_list_tf(aj_backup_item_t* items, int cap) {
    DIR* d = opendir(AJ_BACKUP_TF_DIR);
    if (!d) return 0;
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d)) && n < cap) {
        if (!backup_name_ok(e->d_name)) continue;
        snprintf(items[n].name, sizeof(items[n].name), "%.63s", e->d_name);
        label_of(e->d_name, items[n].label, sizeof(items[n].label));
        n++;
    }
    closedir(d);
    qsort(items, (size_t)n, sizeof(*items), item_cmp);
    return n;
}

esp_err_t ajie_backup_read_tf(const char* name, char** out, size_t* len) {
    if (!backup_name_ok(name)) return ESP_ERR_INVALID_ARG;
    char path[128];
    snprintf(path, sizeof(path), AJ_BACKUP_TF_DIR "/%s", name);
    FILE* f = fopen(path, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > (long)(TOTAL_MAX + 64 * 1024)) { fclose(f); return ESP_ERR_INVALID_SIZE; }
    char* buf = heap_caps_malloc((size_t)n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t got = buf ? fread(buf, 1, (size_t)n, f) : 0;
    fclose(f);
    if (!buf) return ESP_ERR_NO_MEM;
    buf[got] = 0;
    *out = buf;
    *len = got;
    return got == (size_t)n ? ESP_OK : ESP_FAIL;
}

/* ---- WebDAV ---- */

static void enc_path(const char* in, char* out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p && o + 4 < cap; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || strchr("-._~/", *p)) out[o++] = (char)*p;
        else { out[o++] = '%'; out[o++] = hex[*p >> 4]; out[o++] = hex[*p & 15]; }
    }
    out[o] = 0;
}

// 备份目录地址：<WebDAV 地址>/<备份目录>/backups/。/ Backup folder URL.
static esp_err_t dav_dir(aj_src_cfg_t* c, char* base, char* url, size_t cap) {
    if (!ajie_sync_cfg_get(AJ_SRC_DAV, c)) return ESP_ERR_NOT_SUPPORTED;
    char raw[64], dir[200];
    ajie_dav_backup_dir(raw, sizeof(raw));
    enc_path(raw, dir, sizeof(dir));
    size_t n = strlen(c->url);
    int w = snprintf(base, cap, "%s%s%s/", c->url, n && c->url[n - 1] == '/' ? "" : "/", dir);
    if (w < 0 || (size_t)w >= cap) return ESP_ERR_INVALID_SIZE;  // 地址太长，别用被截断的地址 / URL too long: do not use a truncated one
    w = snprintf(url, cap, "%sbackups/", base);
    if (w < 0 || (size_t)w >= cap) return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

static esp_err_t dav_status(esp_err_t err, int status) {
    if (err != ESP_OK) return err;
    if (status == 401 || status == 403) return ESP_ERR_INVALID_STATE;
    if (status == 404) return ESP_ERR_NOT_FOUND;
    return status >= 200 && status < 300 ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t dav_mkcol(const aj_src_cfg_t* c, const char* url) {
    ajx_req_t q = { .method = "MKCOL", .url = url, .user = c->user, .pass = c->pass, .max = 4096, .timeout_ms = 20000 };
    ajx_resp_t r = { 0 };
    esp_err_t err = ajx_request(&q, &r);
    int st = r.status;
    ajx_resp_free(&r);
    if (err == ESP_OK && st == 405) return ESP_OK;  // 已存在 / Exists already
    return dav_status(err, st);
}

typedef struct {
    aj_src_cfg_t c;
    char base[AJ_SYNC_URL_MAX + 200];
    char url[AJ_SYNC_URL_MAX + 200];
} dav_t;

esp_err_t ajie_backup_to_dav(char* name, size_t cap) {
    dav_t* d = malloc(sizeof(*d));
    if (!d) return ESP_ERR_NO_MEM;
    esp_err_t err = dav_dir(&d->c, d->base, d->url, sizeof(d->url));
    if (err == ESP_OK) err = dav_mkcol(&d->c, d->base);
    if (err == ESP_OK) err = dav_mkcol(&d->c, d->url);
    char* data = NULL;
    size_t len = 0;
    if (err == ESP_OK) err = ajie_backup_build(ajie_backup_secrets(), &data, &len);
    if (err == ESP_OK) {
        char stamp[24], label[32];
        now_label(label, sizeof(label), stamp, sizeof(stamp));
        snprintf(name, cap, "ajie-backup-%s.json", stamp);
        size_t ul = strlen(d->url);
        snprintf(d->url + ul, sizeof(d->url) - ul, "%s", name);
        ajx_req_t q = { .method = "PUT", .url = d->url, .user = d->c.user, .pass = d->c.pass, .body = data, .body_len = len,
                        .content_type = "application/json", .max = 4096, .timeout_ms = 60000 };
        ajx_resp_t r = { 0 };
        err = ajx_request(&q, &r);
        int st = r.status;
        ajx_resp_free(&r);
        err = dav_status(err, st);
    }
    free(data);
    memset(&d->c, 0, sizeof(d->c));
    free(d);
    return err;
}

// 从 PROPFIND 回应里取每个 href 的文件名。/ Take each href's file name from a PROPFIND reply.
static int parse_hrefs(const char* body, aj_backup_item_t* items, int cap) {
    int n = 0;
    char raw[320], dec[320];
    for (const char* p = strchr(body, '<'); p && n < cap; p = strchr(p + 1, '<')) {
        if (p[1] == '/') continue;
        const char* gt = strchr(p, '>');
        if (!gt) break;
        const char* colon = memchr(p, ':', (size_t)(gt - p));
        const char* tag = colon ? colon + 1 : p + 1;
        if ((size_t)(gt - tag) != 4 || strncasecmp(tag, "href", 4)) continue;
        const char* end = strchr(gt + 1, '<');
        if (!end || (size_t)(end - gt - 1) >= sizeof(raw)) continue;
        snprintf(raw, sizeof(raw), "%.*s", (int)(end - gt - 1), gt + 1);
        ajx_url_decode(raw, dec, sizeof(dec));
        const char* slash = strrchr(dec, '/');
        const char* fn = slash ? slash + 1 : dec;
        if (!backup_name_ok(fn)) continue;
        bool dup = false;
        for (int i = 0; i < n; i++) if (!strcmp(items[i].name, fn)) dup = true;
        if (dup) continue;
        snprintf(items[n].name, sizeof(items[n].name), "%.63s", fn);
        label_of(fn, items[n].label, sizeof(items[n].label));
        n++;
    }
    return n;
}

esp_err_t ajie_backup_list_dav(aj_backup_item_t* items, int cap, int* n) {
    *n = 0;
    dav_t* d = malloc(sizeof(*d));
    if (!d) return ESP_ERR_NO_MEM;
    esp_err_t err = dav_dir(&d->c, d->base, d->url, sizeof(d->url));
    if (err == ESP_OK) {
        static const char body[] = "<?xml version=\"1.0\" encoding=\"utf-8\"?><d:propfind xmlns:d=\"DAV:\"><d:prop><d:getlastmodified/></d:prop></d:propfind>";
        const char* hdr[] = { "Depth", "1", NULL };
        ajx_req_t q = { .method = "PROPFIND", .url = d->url, .user = d->c.user, .pass = d->c.pass, .headers = hdr,
                        .body = body, .body_len = sizeof(body) - 1, .content_type = "application/xml; charset=utf-8",
                        .max = 256 * 1024, .timeout_ms = 20000 };
        ajx_resp_t r = { 0 };
        err = ajx_request(&q, &r);
        if (err == ESP_OK && r.status == 207 && r.body) {
            *n = parse_hrefs(r.body, items, cap);
            qsort(items, (size_t)*n, sizeof(*items), item_cmp);
        } else err = r.status == 404 ? ESP_OK : dav_status(err, r.status);  // 目录还没有 = 没有备份 / No folder = no backups
        ajx_resp_free(&r);
    }
    memset(&d->c, 0, sizeof(d->c));
    free(d);
    return err;
}

esp_err_t ajie_backup_read_dav(const char* name, char** out, size_t* len) {
    if (!backup_name_ok(name)) return ESP_ERR_INVALID_ARG;
    dav_t* d = malloc(sizeof(*d));
    if (!d) return ESP_ERR_NO_MEM;
    esp_err_t err = dav_dir(&d->c, d->base, d->url, sizeof(d->url));
    if (err == ESP_OK) {
        size_t ul = strlen(d->url);
        snprintf(d->url + ul, sizeof(d->url) - ul, "%s", name);
        ajx_req_t q = { .method = "GET", .url = d->url, .user = d->c.user, .pass = d->c.pass, .max = TOTAL_MAX + 64 * 1024, .timeout_ms = 60000 };
        ajx_resp_t r = { 0 };
        err = ajx_request(&q, &r);
        err = dav_status(err, r.status);
        if (err == ESP_OK && r.body) { *out = r.body; *len = r.len; r.body = NULL; }
        else if (err == ESP_OK) err = ESP_ERR_INVALID_RESPONSE;
        ajx_resp_free(&r);
    }
    memset(&d->c, 0, sizeof(d->c));
    free(d);
    return err;
}

/* ---- 传书网页 / Transfer page ---- */

char* ajie_backup_web_get(void) {
    char* data = NULL;
    size_t len = 0;
    return ajie_backup_build(ajie_backup_secrets(), &data, &len) == ESP_OK ? data : NULL;
}

esp_err_t ajie_backup_web_put(const char* json, size_t len) {
    // 只粗查格式就存盘，真正解析在设备上恢复时做（HTTP 任务里不建大 cJSON 树）。
    // Only a rough format check before saving; the full parse happens on the device when restoring.
    const char* head = strstr(json, "\"format\"");
    if (!head || head - json > 64 || !strstr(head, "\"ajie-backup\"") || strstr(head, "\"ajie-backup\"") - head > 24)
        return ESP_ERR_INVALID_ARG;
    char name[AJ_BACKUP_NAME_MAX];
    return save_tf(json, len, "-web", name, sizeof(name));
}
