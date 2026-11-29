/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 微信读书笔记同步。见 ajie_wrnotes.h。/ AJie WeRead notes sync. See ajie_wrnotes.h.
 */
#include "ajie_wrnotes.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_wrnotes_fmt.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "weread.h"

static const char* TAG = "ajie_wrnotes";

#define INDEX_PATH AJ_WRNOTES_DIR "/.index.json"

// FAT 不认的字符换成下划线，截断不切 UTF-8。/ Replace characters FAT rejects; truncate on UTF-8 boundaries.
static void safe_name(const char* in, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < cap; i++) {
        unsigned char ch = (unsigned char)in[i];
        out[o++] = (ch < 0x20 || strchr("/\\:*?\"<>|", ch)) ? '_' : (char)ch;
    }
    while (o && ((unsigned char)out[o - 1] & 0x80)) {
        size_t k = o - 1;
        while (k && ((unsigned char)out[k] & 0xC0) == 0x80) k--;
        unsigned char lead = (unsigned char)out[k];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (o - k >= need) break;
        o = k;
    }
    while (o && (out[o - 1] == ' ' || out[o - 1] == '.')) o--;
    out[o] = 0;
    if (!o || out[0] == '.') snprintf(out, cap, "book");
}

static bool write_file(const char* path, const char* text) {
    char part[AJ_WRNOTES_NAME + 64];
    snprintf(part, sizeof(part), "%s.part", path);
    FILE* f = fopen(part, "wb");
    if (!f) return false;
    size_t n = strlen(text);
    bool ok = fwrite(text, 1, n, f) == n;
    if (fclose(f) != 0) ok = false;
    if (ok) { unlink(path); ok = rename(part, path) == 0; }
    if (!ok) unlink(part);
    return ok;
}

static char* read_text(const char* path, size_t* len, size_t max) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (n >= 0 && (size_t)n <= max) ? heap_caps_malloc((size_t)n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[n] = 0; if (len) *len = (size_t)n; }
    return b;
}

typedef struct {
    char id[WEREAD_ID_MAX];
    char title[WEREAD_TITLE_MAX];
    char author[WEREAD_AUTHOR_MAX];
    double sort;
} nb_t;

static const char* jstr(const cJSON* o, const char* k) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

// 有笔记的书：优先 notebook 接口，失败用书架。/ Books with notes: the notebook API first, the shelf as fallback.
static int list_books(nb_t* out, int cap, esp_err_t* err) {
    char* json = NULL;
    *err = weread_api_get("/api/user/notebook", &json);
    int n = 0;
    if (*err == ESP_OK) {
        cJSON* root = cJSON_Parse(json);
        const cJSON* books = cJSON_GetObjectItemCaseSensitive(root, "books");
        const cJSON* b;
        cJSON_ArrayForEach(b, books) {
            if (n >= cap) break;
            const cJSON* book = cJSON_GetObjectItemCaseSensitive(b, "book");
            const cJSON* idv = cJSON_GetObjectItemCaseSensitive(b, "bookId");
            if (!idv) idv = cJSON_GetObjectItemCaseSensitive(book, "bookId");
            nb_t* k = &out[n];
            memset(k, 0, sizeof(*k));
            if (cJSON_IsString(idv) && idv->valuestring) snprintf(k->id, sizeof(k->id), "%s", idv->valuestring);
            else if (cJSON_IsNumber(idv)) snprintf(k->id, sizeof(k->id), "%.0f", idv->valuedouble);
            if (!k->id[0]) continue;
            snprintf(k->title, sizeof(k->title), "%s", jstr(book, "title"));
            snprintf(k->author, sizeof(k->author), "%s", jstr(book, "author"));
            const cJSON* s = cJSON_GetObjectItemCaseSensitive(b, "sort");
            k->sort = cJSON_IsNumber(s) ? s->valuedouble : 0;
            n++;
        }
        if (!root) *err = ESP_ERR_INVALID_RESPONSE;
        cJSON_Delete(root);
        free(json);
    }
    if (*err == ESP_OK || *err == ESP_ERR_INVALID_STATE) return n;
    // 退回书架（逐本查，没有笔记的稍后跳过）。/ Fall back to the shelf (books without notes are skipped later).
    weread_book_t* shelf = heap_caps_malloc(sizeof(weread_book_t) * 60, MALLOC_CAP_SPIRAM);
    if (!shelf) { *err = ESP_ERR_NO_MEM; return 0; }
    int count = 0;
    *err = weread_shelf(shelf, 60, &count);
    for (int i = 0; i < count && n < cap; i++) {
        nb_t* k = &out[n++];
        memset(k, 0, sizeof(*k));
        snprintf(k->id, sizeof(k->id), "%s", shelf[i].book_id);
        snprintf(k->title, sizeof(k->title), "%s", shelf[i].title);
        snprintf(k->author, sizeof(k->author), "%s", shelf[i].author);
        k->sort = -1;  // 总是重取 / Always refetch
    }
    free(shelf);
    return n;
}

esp_err_t ajie_wrnotes_sync(volatile bool* cancel, aj_wrnotes_progress_t cb, void* user, int* written) {
    *written = 0;
    if (!weread_logged_in()) return ESP_ERR_INVALID_STATE;
    mkdir("/sdcard/.ajie", 0777);
    mkdir(AJ_WRNOTES_DIR, 0777);
    struct stat st;
    if (stat(AJ_WRNOTES_DIR, &st) != 0) return ESP_ERR_NOT_FOUND;
    nb_t* books = heap_caps_malloc(sizeof(nb_t) * AJ_WRNOTES_MAX, MALLOC_CAP_SPIRAM);
    if (!books) return ESP_ERR_NO_MEM;
    if (cb) cb(0, 0, "正在读取有笔记的书…", user);
    esp_err_t err;
    int n = list_books(books, AJ_WRNOTES_MAX, &err);
    if (err != ESP_OK) { free(books); return err; }
    // 上次同步的时间戳表。/ Stamps from the previous sync.
    char* idx_text = read_text(INDEX_PATH, NULL, 64 * 1024);
    cJSON* idx = idx_text ? cJSON_Parse(idx_text) : NULL;
    free(idx_text);
    if (!cJSON_IsObject(idx)) { cJSON_Delete(idx); idx = cJSON_CreateObject(); }
    char* path = malloc(AJ_WRNOTES_NAME + 64);
    char* name = malloc(AJ_WRNOTES_NAME);
    char* url = malloc(160);
    if (!path || !name || !url || !idx) err = ESP_ERR_NO_MEM;
    int failed = 0;
    for (int i = 0; err == ESP_OK && i < n; i++) {
        if (cancel && *cancel) { err = ESP_ERR_INVALID_STATE; break; }
        nb_t* b = &books[i];
        if (cb) cb(i, n, b->title, user);
        safe_name(b->title[0] ? b->title : b->id, name, AJ_WRNOTES_NAME - 4);
        snprintf(path, AJ_WRNOTES_NAME + 64, "%s/%s.md", AJ_WRNOTES_DIR, name);
        const cJSON* old = cJSON_GetObjectItemCaseSensitive(idx, b->id);
        if (b->sort > 0 && cJSON_IsNumber(old) && old->valuedouble == b->sort && stat(path, &st) == 0) continue;
        char* marks = NULL, *reviews = NULL;
        snprintf(url, 160, "/web/book/bookmarklist?bookId=%s", b->id);
        esp_err_t e1 = weread_api_get(url, &marks);
        snprintf(url, 160, "/web/review/list?bookId=%s&listType=11&mine=1&synckey=0", b->id);
        esp_err_t e2 = weread_api_get(url, &reviews);
        if (e1 == ESP_ERR_INVALID_STATE || e2 == ESP_ERR_INVALID_STATE) { free(marks); free(reviews); err = ESP_ERR_INVALID_STATE; break; }
        char* md = NULL;
        int count = (e1 == ESP_OK || e2 == ESP_OK) ? wrn_format_markdown(b->title, b->author, marks, reviews, &md) : -1;
        free(marks);
        free(reviews);
        if (count > 0 && md) {
            if (write_file(path, md)) {
                (*written)++;
                cJSON_DeleteItemFromObjectCaseSensitive(idx, b->id);
                if (b->sort > 0) cJSON_AddNumberToObject(idx, b->id, b->sort);
            } else failed++;
        } else if (count < 0) failed++;
        free(md);
    }
    if (idx && (err == ESP_OK || *written)) {
        char* t = cJSON_PrintUnformatted(idx);
        if (t) { write_file(INDEX_PATH, t); cJSON_free(t); }
    }
    ESP_LOGI(TAG, "sync: %s, %d books, %d written, %d failed", esp_err_to_name(err), n, *written, failed);
    cJSON_Delete(idx);
    free(path); free(name); free(url);
    free(books);
    if (err == ESP_OK && failed && !*written) err = ESP_ERR_INVALID_RESPONSE;
    return err;
}

static int name_cmp(const void* a, const void* b) { return strcmp(a, b); }

int ajie_wrnotes_list(char (*names)[AJ_WRNOTES_NAME], int cap) {
    DIR* d = opendir(AJ_WRNOTES_DIR);
    if (!d) return 0;
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d)) && n < cap) {
        size_t l = strlen(e->d_name);
        if (l < 4 || e->d_name[0] == '.' || strcasecmp(e->d_name + l - 3, ".md")) continue;
        if (l - 3 >= AJ_WRNOTES_NAME) continue;
        memcpy(names[n], e->d_name, l - 3);
        names[n][l - 3] = 0;
        n++;
    }
    closedir(d);
    qsort(names, (size_t)n, AJ_WRNOTES_NAME, name_cmp);
    return n;
}

bool ajie_wrnotes_read(const char* name, char** text, size_t* len) {
    *text = NULL;
    if (!name || !name[0] || strchr(name, '/') || strstr(name, "..")) return false;
    char path[AJ_WRNOTES_NAME + 64];
    snprintf(path, sizeof(path), "%s/%s.md", AJ_WRNOTES_DIR, name);
    *text = read_text(path, len, 2 * 1024 * 1024);
    return *text != NULL;
}
