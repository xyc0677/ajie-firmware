/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 版本化小端进度记录，以完整路径校验哈希碰撞。
 * Versioned little-endian progress records with full-path collision checks.
 *
 * 冻结：独立 rp_books 命名空间；不擦除分区、不覆盖碰撞书籍。为可靠最近阅读排序，
 * v2 改用持久序号，v1 仍可恢复但排序为 0；遗忘只清指定路径，部分失败允许重试。
 * Frozen: use rp_books; never erase partitions or overwrite collisions. Reliable recent ordering uses
 * persistent v2 sequences; v1 resumes with order zero. Forget only the given path, retrying partial failures.
 */
#include "book_progress.h"
#include "book_store.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "ajie_userdata.h"  // AJie：按用户分命名空间 / AJie: per-user namespace
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include <sys/stat.h>
#include <unistd.h>

#define PATH_CAP BOOK_STORE_PATH_MAX
#define HEADER_SIZE 24
#define RECORD_CAP (HEADER_SIZE + PATH_CAP)
static const char* TAG = "book_progress";
static const char* NS = "rp_books";

// 列表拓扑仅在 HTTP 停止并 join 后修改；HTTP 只原子标记已有节点。
// Mutate list topology only after HTTP stops and joins; HTTP only atomically marks existing nodes.
struct book_progress_watch {
    char path[PATH_CAP];
    atomic_bool invalidated;
    struct book_progress_watch* next;
};
static book_progress_watch_t* s_watches;
// AJie：进度写入 / 文件变动的计数，书库缓存用它判断要不要刷新（任何线程可读）。
// AJie: counters of progress writes / file changes; the library cache uses them to decide on refreshes (any thread).
static atomic_uint s_save_gen, s_forget_gen;
unsigned book_progress_generation(void) { return atomic_load(&s_save_gen); }
unsigned book_progress_forget_generation(void) { return atomic_load(&s_forget_gen); }

static bool path_valid(const char* path) {
    return path != NULL && path[0] != '\0' && strnlen(path, PATH_CAP) < PATH_CAP;
}

book_progress_watch_t* book_progress_watch_create(const char* path) {
    if (!path_valid(path)) return NULL;
    book_progress_watch_t* watch = malloc(sizeof(*watch));
    if (!watch) return NULL;
    strcpy(watch->path, path);
    atomic_init(&watch->invalidated, false);
    watch->next = s_watches;
    s_watches = watch;
    return watch;
}

bool book_progress_watch_invalidated(const book_progress_watch_t* watch) {
    return watch && atomic_load(&watch->invalidated);
}

void book_progress_watch_destroy(book_progress_watch_t* watch) {
    book_progress_watch_t** p = &s_watches;
    while (*p && *p != watch) p = &(*p)->next;
    if (*p) { *p = watch->next; free(watch); }
}

static uint32_t path_hash(const char* path) {
    uint32_t hash = UINT32_C(2166136261);
    for (const unsigned char* p = (const unsigned char*)path; *p; ++p) {
        hash = (hash ^ *p) * UINT32_C(16777619);
    }
    return hash;
}

static void make_key(const char* path, char key[11]) {
    snprintf(key, 11, "b_%08" PRIx32, path_hash(path));
}

/* ---- AJie：TF 卡进度归档 / AJie: TF-card progress archive ----
 * NVS 只留最近读过的 N 本（book_progress_prune），更旧的记录搬到当前用户数据目录的 progress-archive.json：
 * 一个 JSON 数组，每行一本 {"key","size","chapter","off","px","pct","seq","path"}（path 放最后）。
 * 内存里只留一张键哈希表（PSRAM），NVS 查不到且哈希在表里时才去读文件，书库扫描不多读卡。
 * NVS keeps only the N most recently read books (book_progress_prune); older records move to progress-archive.json
 * in the current user's data folder: a JSON array, one book per line {"key","size","chapter","off","px","pct","seq",
 * "path"} (path last). Only a table of key hashes stays in memory (PSRAM); the file is read only when NVS misses and
 * the hash is in the table, so library scans do not touch the card more. */
static uint32_t get32(const uint8_t* p);
static bool record_valid(const uint8_t* data, size_t len);

#define ARCHIVE_REL "progress-archive.json"
#define ARCHIVE_LINE 1024

static uint32_t* s_arch;
static int s_arch_n, s_arch_cap;
static bool s_arch_loaded;
static char s_arch_path[128];
static int64_t s_arch_retry_ms;

static bool arch_has(uint32_t hash) {
    for (int i = 0; i < s_arch_n; i++) if (s_arch[i] == hash) return true;
    return false;
}

static void arch_add(uint32_t hash) {
    if (arch_has(hash)) return;
    if (s_arch_n == s_arch_cap) {
        int cap = s_arch_cap ? s_arch_cap * 2 : 128;
        uint32_t* n = heap_caps_realloc(s_arch, (size_t)cap * sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!n) return;
        s_arch = n;
        s_arch_cap = cap;
    }
    s_arch[s_arch_n++] = hash;
}

static void arch_remove(uint32_t hash) {
    for (int i = 0; i < s_arch_n; i++) if (s_arch[i] == hash) { s_arch[i] = s_arch[--s_arch_n]; return; }
}

static bool line_key(const char* line, uint32_t* hash) {
    const char* k = strstr(line, "\"key\":\"b_");
    if (!k) return false;
    char* end;
    *hash = (uint32_t)strtoul(k + 9, &end, 16);  // 跳过 "key":"b_ / skip "key":"b_
    return end != k + 9;
}

static bool line_num(const char* line, const char* name, uint32_t* v) {
    char pat[16];
    snprintf(pat, sizeof(pat), "\"%s\":", name);
    const char* p = strstr(line, pat);
    if (!p) return false;
    *v = (uint32_t)strtoul(p + strlen(pat), NULL, 10);
    return true;
}

static bool line_path(const char* line, char* out, size_t cap) {
    const char* p = strstr(line, "\"path\":\"");
    if (!p) return false;
    p += 8;
    size_t n = 0;
    for (; *p && *p != '"' && n + 1 < cap; p++) {
        if (*p == '\\' && p[1]) p++;
        out[n++] = *p;
    }
    out[n] = 0;
    return *p == '"';
}

// 当前用户的归档文件；换了用户就重新载入哈希表。/ The current user's archive; reload the table on a user switch.
static const char* arch_ensure(void) {
    char path[sizeof(s_arch_path)];
    ajie_user_path(path, sizeof(path), ARCHIVE_REL);
    if (strcmp(path, s_arch_path)) {
        snprintf(s_arch_path, sizeof(s_arch_path), "%s", path);
        s_arch_loaded = false;
        s_arch_n = 0;
        s_arch_retry_ms = 0;
    }
    if (s_arch_loaded) return s_arch_path;
    const int64_t now = esp_timer_get_time() / 1000;
    if (now < s_arch_retry_ms) return NULL;
    FILE* f = fopen(s_arch_path, "r");
    if (!f) {
        // 目录在、文件不在 = 还没有归档；目录都不在（卡没挂好）就过一会儿再试。
        // Folder present but no file = nothing archived yet; no folder (card not mounted) = retry later.
        struct stat st;
        if (stat(ajie_user_dir(), &st) == 0) s_arch_loaded = true;
        else s_arch_retry_ms = now + 10000;
        return s_arch_loaded ? s_arch_path : NULL;
    }
    char* line = heap_caps_malloc(ARCHIVE_LINE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint32_t hash;
    while (line && fgets(line, ARCHIVE_LINE, f)) if (line_key(line, &hash)) arch_add(hash);
    free(line);
    fclose(f);
    s_arch_loaded = true;
    return s_arch_path;
}

static bool archive_load(const char* path, uint32_t size, book_progress_t* out) {
    const uint32_t hash = path_hash(path);
    const char* file = arch_ensure();
    if (!file || !arch_has(hash)) return false;
    FILE* f = fopen(file, "r");
    char* line = heap_caps_malloc(ARCHIVE_LINE + PATH_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool found = false;
    uint32_t k, v[6];
    while (f && line && !found && fgets(line, ARCHIVE_LINE, f)) {
        char* p = line + ARCHIVE_LINE;
        if (!line_key(line, &k) || k != hash || !line_path(line, p, PATH_CAP) || strcmp(p, path)) continue;
        if (!line_num(line, "size", &v[0]) || v[0] != size || !line_num(line, "chapter", &v[1]) ||
            !line_num(line, "off", &v[2]) || !line_num(line, "px", &v[3]) || !line_num(line, "pct", &v[4]) ||
            !line_num(line, "seq", &v[5]) || v[3] < 36 || v[3] > 72 || (v[3] - 36) % 4 || v[4] > 100) continue;
        *out = (book_progress_t){ .file_size = v[0], .chapter = (uint16_t)v[1], .byte_off = v[2], .px = (uint8_t)v[3],
                                  .pct = (uint8_t)v[4], .last_open_s = v[5] };
        found = true;
    }
    free(line);
    if (f) fclose(f);
    return found;
}

// 下面定义的记录工具，归档/修剪代码先用到。/ Record helpers defined below, used first by the archive/prune code.
static uint32_t get32(const uint8_t* p);
static bool record_valid(const uint8_t* data, size_t len);
static void write_record_line(FILE* f, const char* key, const uint8_t* data) {
    fprintf(f, "{\"key\":\"%s\",\"size\":%" PRIu32 ",\"chapter\":%u,\"off\":%" PRIu32 ",\"px\":%u,\"pct\":%u,"
            "\"seq\":%" PRIu32 ",\"path\":\"", key, get32(data + 4), (unsigned)(data[8] | data[9] << 8), get32(data + 10),
            data[14], data[15], data[3] == 2 ? get32(data + 16) : 0);
    for (const char* p = (const char*)data + HEADER_SIZE; *p; p++) {
        if (*p == '"' || *p == '\\') fputc('\\', f);
        fputc((unsigned char)*p < 0x20 ? ' ' : *p, f);
    }
    fputs("\"}", f);
}

typedef struct { char key[16]; uint32_t seq; } prune_item_t;

static int by_seq(const void* a, const void* b) {
    uint32_t x = ((const prune_item_t*)a)->seq, y = ((const prune_item_t*)b)->seq;
    return x < y ? -1 : x > y;
}

// 重写归档：保留旧行（去掉 drop 指定的键与要重新写入的键），追加 victims。成功返回 true。
// Rewrite the archive: keep old lines (minus the dropped key and the keys being rewritten), append victims.
static bool archive_rewrite(nvs_handle_t h, const prune_item_t* victims, int nv, uint32_t drop) {
    const char* file = arch_ensure();
    if (!file) return false;
    char tmp[sizeof(s_arch_path) + 4];
    snprintf(tmp, sizeof(tmp), "%s.tmp", file);
    FILE* out = fopen(tmp, "w");
    if (!out) return false;
    char* line = heap_caps_malloc(ARCHIVE_LINE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t* data = heap_caps_malloc(RECORD_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool ok = line && data;
    bool first = true;
    fputs("[\n", out);
    FILE* in = ok ? fopen(file, "r") : NULL;
    uint32_t hash;
    while (in && fgets(line, ARCHIVE_LINE, in)) {
        if (!line_key(line, &hash) || hash == drop) continue;
        bool replaced = false;
        for (int i = 0; i < nv && !replaced; i++) replaced = strtoul(victims[i].key + 2, NULL, 16) == hash;
        if (replaced) continue;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == ',')) line[--n] = 0;
        fputs(first ? "" : ",\n", out);
        fputs(line, out);
        first = false;
    }
    if (in) fclose(in);
    for (int i = 0; ok && i < nv; i++) {
        size_t len = RECORD_CAP;
        if (nvs_get_blob(h, victims[i].key, data, &len) != ESP_OK || !record_valid(data, len)) continue;
        fputs(first ? "" : ",\n", out);
        write_record_line(out, victims[i].key, data);
        first = false;
    }
    fputs("\n]\n", out);
    if (fclose(out) != 0) ok = false;
    free(line);
    free(data);
    if (ok) {
        unlink(file);
        ok = rename(tmp, file) == 0;
    }
    if (!ok) { unlink(tmp); return false; }
    for (int i = 0; i < nv; i++) arch_add((uint32_t)strtoul(victims[i].key + 2, NULL, 16));
    if (drop) arch_remove(drop);
    return true;
}

int book_progress_count(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return 0;
    int n = 0;
    nvs_iterator_t it = NULL;
    esp_err_t e = nvs_entry_find_in_handle(h, NVS_TYPE_BLOB, &it);
    while (e == ESP_OK) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        if (!strncmp(info.key, "b_", 2)) n++;
        e = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    nvs_close(h);
    return n;
}

int book_progress_prune(int keep, bool force) {
    if (keep < 0) keep = 0;
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return 0;
    int n = 0, cap = 0;
    prune_item_t* items = NULL;
    uint8_t* data = heap_caps_malloc(RECORD_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    nvs_iterator_t it = NULL;
    esp_err_t e = data ? nvs_entry_find_in_handle(h, NVS_TYPE_BLOB, &it) : ESP_ERR_NO_MEM;
    while (e == ESP_OK) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        size_t len = RECORD_CAP;
        // 认不出的记录不动（冻结规则：不盲目覆盖/删除）。/ Unrecognized records stay (frozen: never blindly delete).
        if (!strncmp(info.key, "b_", 2) && nvs_get_blob(h, info.key, data, &len) == ESP_OK && record_valid(data, len)) {
            if (n == cap) {
                cap = cap ? cap * 2 : 128;
                prune_item_t* g = heap_caps_realloc(items, (size_t)cap * sizeof(*items), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (!g) break;
                items = g;
            }
            snprintf(items[n].key, sizeof(items[n].key), "%s", info.key);
            items[n].seq = data[3] == 2 ? get32(data + 16) : 0;
            n++;
        }
        e = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    free(data);
    int removed = 0;
    if (n > keep) {
        qsort(items, (size_t)n, sizeof(*items), by_seq);
        const int nv = n - keep;
        const bool archived = archive_rewrite(h, items, nv, 0);
        if (archived || force) {
            for (int i = 0; i < nv; i++) if (nvs_erase_key(h, items[i].key) == ESP_OK) removed++;
            nvs_commit(h);
        }
        ESP_LOGI(TAG, "prune: %d records, keep %d, %s %d", n, keep, archived ? "archived" : "dropped", removed);
    }
    nvs_close(h);
    free(items);
    return removed;
}

static uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put32(uint8_t* p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

static bool record_valid(const uint8_t* data, size_t len) {
    if (len < HEADER_SIZE + 2 || len > RECORD_CAP || memcmp(data, "RPB", 3) != 0 ||
        (data[3] != 1 && data[3] != 2)) return false;
    size_t path_len = len - HEADER_SIZE;
    if (data[3] == 1 && (path_len > 160 || data[23] != 0)) return false;
    return ((size_t)data[22] | ((size_t)data[23] << 8)) == path_len &&
        strnlen((const char*)data + HEADER_SIZE, path_len) == path_len - 1;
}

static esp_err_t warn_error(esp_err_t err) {
    if (err != ESP_OK) ESP_LOGW(TAG, "progress persistence: %s", esp_err_to_name(err));
    return err;
}

bool book_progress_load(const char* path, uint32_t size, book_progress_t* out) {
    if (!path_valid(path) || out == NULL) return false;
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return false;
    char key[11];
    make_key(path, key);
    uint8_t data[RECORD_CAP];
    size_t len = sizeof(data);
    esp_err_t err = nvs_get_blob(h, key, data, &len);
    nvs_close(h);
    // AJie：NVS 里被淘汰的旧书去 TF 卡归档里找（只读，重新读这本书时进度写回 NVS）。
    // AJie: books pruned from NVS are looked up in the TF archive (read-only; reading the book writes NVS again).
    if (err == ESP_ERR_NVS_NOT_FOUND) return archive_load(path, size, out);
    if (err != ESP_OK || !record_valid(data, len) ||
        strcmp((const char*)data + HEADER_SIZE, path) != 0 || get32(data + 4) != size ||
        data[14] < 36 || data[14] > 72 || (data[14] - 36) % 4 != 0 || data[15] > 100) return false;
    *out = (book_progress_t){
        .file_size = get32(data + 4), .chapter = (uint16_t)(data[8] | (data[9] << 8)),
        .byte_off = get32(data + 10), .px = data[14], .pct = data[15],
        .last_open_s = data[3] == 2 ? get32(data + 16) : 0,
    };
    return true;
}

// 旧记录必须可识别且属于同一路径；损坏或未知版本也不盲目覆盖。
// Existing records must be recognized and owned by this path; preserve corrupt or unknown versions too.
static esp_err_t check_owner(nvs_handle_t h, const char* key, const char* path) {
    uint8_t data[RECORD_CAP];
    size_t len = sizeof(data);
    esp_err_t err = nvs_get_blob(h, key, data, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    return record_valid(data, len) && strcmp((const char*)data + HEADER_SIZE, path) == 0
        ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t book_progress_save(const char* path, const book_progress_t* progress) {
    if (!path_valid(path) || progress == NULL || progress->px < 36 || progress->px > 72 ||
        (progress->px - 36) % 4 != 0 || progress->pct > 100) return ESP_ERR_INVALID_ARG;
    uint8_t data[RECORD_CAP] = {'R', 'P', 'B', 2};
    put32(data + 4, progress->file_size);
    data[8] = (uint8_t)progress->chapter;
    data[9] = (uint8_t)(progress->chapter >> 8);
    put32(data + 10, progress->byte_off);
    data[14] = progress->px;
    data[15] = progress->pct;
    size_t path_len = strlen(path) + 1;
    data[22] = (uint8_t)path_len;
    data[23] = (uint8_t)(path_len >> 8);
    memcpy(data + HEADER_SIZE, path, path_len);
    char key[11];
    make_key(path, key);
    nvs_handle_t h;
    esp_err_t err = ajie_user_nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return warn_error(err);
    err = check_owner(h, key, path);
    uint32_t sequence = 0;
    if (err == ESP_OK) {
        err = nvs_get_u32(h, "seq", &sequence);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    }
    if (err == ESP_OK && sequence == UINT32_MAX) err = ESP_ERR_INVALID_STATE;
    // 先提交序号预留，再写进度；失败可留空洞，但重启后不能倒序。
    // Commit the sequence reservation before progress; failures may leave gaps, never reverse order after restart.
    if (err == ESP_OK) err = nvs_set_u32(h, "seq", ++sequence);
    if (err == ESP_OK) err = nvs_commit(h);
    put32(data + 16, sequence);
    if (err == ESP_OK) err = nvs_set_blob(h, key, data, HEADER_SIZE + path_len);
    if (err == ESP_ERR_NVS_NOT_ENOUGH_SPACE) {
        // AJie：NVS 满了：把最旧的进度挪到 TF 卡（没卡也删），再试一次。/ AJie: NVS full: move the oldest records to
        // the card (dropped without one) and retry once.
        ESP_LOGW(TAG, "NVS full while saving progress: pruning");
        book_progress_prune(100, true);
        err = nvs_set_blob(h, key, data, HEADER_SIZE + path_len);
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    atomic_fetch_add(&s_save_gen, 1);  // AJie：书库据此增量刷新进度 / AJie: lets the library refresh progress incrementally
    return warn_error(err);
}

esp_err_t book_progress_clear(const char* path) {
    if (!path_valid(path)) return ESP_ERR_INVALID_ARG;
    char key[11];
    make_key(path, key);
    nvs_handle_t h;
    esp_err_t err = ajie_user_nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return warn_error(err);
    err = check_owner(h, key, path);
    if (err == ESP_OK) err = nvs_erase_key(h, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    atomic_fetch_add(&s_save_gen, 1);  // AJie：书库据此增量刷新进度 / AJie: lets the library refresh progress incrementally
    return warn_error(err);
}

static void (*s_forget_hook)(const char*);
void book_progress_set_forget_hook(void (*cb)(const char* path)) { s_forget_hook = cb; }

esp_err_t book_progress_forget(const char* path) {
    if (!path_valid(path)) return ESP_ERR_INVALID_ARG;
    if (s_forget_hook) s_forget_hook(path);
    // AJie：文件提交/改名/删除都走这里（含 HTTP 线程），书库据此重扫。/ AJie: file commits, renames and deletes land here
    // (HTTP thread included); the library rescans on it.
    atomic_fetch_add(&s_forget_gen, 1);
    for (book_progress_watch_t* watch = s_watches; watch; watch = watch->next)
        if (!strcmp(watch->path, path)) atomic_store(&watch->invalidated, true);
    char key[11];
    make_key(path, key);
    nvs_handle_t h;
    esp_err_t err = ajie_user_nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return warn_error(err);
    err = check_owner(h, key, path);
    char last[PATH_CAP];
    size_t len = sizeof(last);
    bool matching_last = false;
    if (err == ESP_OK) {
        err = nvs_get_str(h, "last", last, &len);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        else if (err == ESP_OK) matching_last = strcmp(last, path) == 0;
    }
    // 先移除自动恢复入口；失败不继续清进度，重试也不会波及其他书。
    // Remove automatic resume first; on failure retain progress, and retries never touch other books.
    if (err == ESP_OK && matching_last) {
        err = nvs_erase_key(h, "last");
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        if (err == ESP_OK) err = nvs_commit(h);
    }
    if (err == ESP_OK) err = nvs_erase_key(h, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(h);
    // AJie：归档里的旧进度也一起忘掉（文件被替换后不能恢复旧位置）。/ AJie: forget the archived record too.
    if (err == ESP_OK && arch_ensure() && arch_has(path_hash(path))) archive_rewrite(h, NULL, 0, path_hash(path));
    nvs_close(h);
    return warn_error(err);
}

bool book_progress_last_path(char* out, size_t cap) {
    if (out == NULL || cap == 0) return false;
    out[0] = '\0';
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = cap;
    esp_err_t err = nvs_get_str(h, "last", out, &len);
    nvs_close(h);
    if (err != ESP_OK || !path_valid(out)) {
        out[0] = '\0';
        return false;
    }
    return true;
}

esp_err_t book_progress_set_last_path(const char* path) {
    if (path == NULL || strnlen(path, PATH_CAP) >= PATH_CAP) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err = ajie_user_nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return warn_error(err);
    err = nvs_set_str(h, "last", path);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return warn_error(err);
}
