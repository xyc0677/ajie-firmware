/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 多书架。见 ajie_shelves.h。/ AJie multiple shelves. See ajie_shelves.h.
 */
#include "ajie_prefs.h"
#include "ajie_shelves.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#ifndef AJ_SHELVES_PATH
#define AJ_SHELVES_PATH "/sdcard/.ajie/shelves.json"
#endif
#define TAG_MAX AJ_LIBRARY_MAX

typedef struct {
    char id[AJ_SHELF_ID_MAX];
    char name[AJ_SHELF_NAME_MAX];  ///< 显示名，空则用 id / Display name, id when empty
    bool manual;                   ///< 手动新建的（文件夹没了也保留）/ Created by hand (kept without a folder)
    bool folder;                   ///< 当前书库里有这个子目录 / A library subfolder exists right now
    int books;
} cat_t;

typedef struct {
    uint32_t hash;
    int16_t cat;
    char path[BOOK_STORE_PATH_MAX];
} tag_t;

static cat_t* s_cats;   // PSRAM
static tag_t* s_tags;   // PSRAM
static int s_ncat, s_ntag;
static int s_filter = AJ_SHELF_ALL;
static char s_last[AJ_SHELF_ID_MAX + 2];  // 文件里的筛选，下标在 refresh 后才确定 / Filter from the file, resolved after refresh
static bool s_loaded;
static char s_order[AJ_SHELF_MAX][AJ_SHELF_ID_MAX];  ///< 用户排好的分类顺序（id）/ Category order chosen by the user (ids)
static int s_norder;
static SemaphoreHandle_t s_lock;

static void lock(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

static uint32_t hash_of(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static bool mem_ok(void) {
    if (!s_cats) s_cats = heap_caps_calloc(AJ_SHELF_MAX, sizeof(cat_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_tags) s_tags = heap_caps_calloc(TAG_MAX, sizeof(tag_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_cats && s_tags;
}

static int find_cat(const char* id) {
    for (int i = 0; i < s_ncat; i++) if (!strcmp(s_cats[i].id, id)) return i;
    return -1;
}

static int add_cat(const char* id) {
    int i = find_cat(id);
    if (i >= 0 || s_ncat >= AJ_SHELF_MAX) return i;
    memset(&s_cats[s_ncat], 0, sizeof(cat_t));
    snprintf(s_cats[s_ncat].id, AJ_SHELF_ID_MAX, "%s", id);
    return s_ncat++;
}

// 书在根目录下的子目录名，没有返回 false。/ The book's subfolder under its root; false when at the root.
static bool folder_of(const char* path, char* out, size_t cap) {
    const char* rest = NULL;
    if (!strncmp(path, "/sdcard/books/", 14)) rest = path + 14;
    else if (!strncmp(path, "/flash/books/", 13)) rest = path + 13;
    const char* xd = ajie_prefs_shelf_dir();
    const size_t xl = strlen(xd);
    if (!rest && xl && !strncmp(path, xd, xl) && path[xl] == '/') rest = path + xl + 1;
    if (!rest) return false;
    const char* slash = strchr(rest, '/');
    if (!slash || slash == rest) return false;
    size_t n = (size_t)(slash - rest);
    if (n >= cap) n = cap - 1;
    memcpy(out, rest, n);
    out[n] = 0;
    return true;
}

static bool id_ok(const char* s) {
    size_t n = strlen(s);
    if (!n || n >= AJ_SHELF_ID_MAX) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20 || s[i] == '"' || s[i] == '\\' || s[i] == '/') return false;
    return true;
}

static bool name_ok(const char* s) {
    size_t n = strlen(s);
    if (n >= AJ_SHELF_NAME_MAX) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) return false;
    return true;
}

/* ---- 文件 / File ---- */

static void put_json_str(FILE* f, const char* s) {
    fputc('"', f);
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        if (*p == '"' || *p == '\\') { fputc('\\', f); fputc(*p, f); }
        else if (*p < 0x20) fprintf(f, "\\u%04x", *p);
        else fputc(*p, f);
    }
    fputc('"', f);
}

// 手写 JSON：标签可能有几百条，别为它建一棵 cJSON 树占内部内存。调用方持锁。
// Hand-written JSON: there can be hundreds of tags, so no cJSON tree in internal RAM. Caller holds the lock.
static esp_err_t save(void) {
    mkdir("/sdcard/.ajie", 0775);
    FILE* f = fopen(AJ_SHELVES_PATH ".tmp", "wb");
    if (!f) return ESP_FAIL;
    fputs("{\"version\":1,\"last\":", f);
    put_json_str(f, s_filter == AJ_SHELF_ALL ? "*" : s_filter == AJ_SHELF_NONE ? "-" : s_cats[s_filter].id);
    fputs(",\"cats\":[", f);
    bool first = true;
    for (int i = 0; i < s_ncat; i++) {
        const cat_t* c = &s_cats[i];
        if (!c->manual && !c->name[0]) continue;  // 没改名的文件夹分类不用存 / Unnamed folder categories need no record
        if (!first) fputc(',', f);
        first = false;
        fputs("{\"id\":", f);
        put_json_str(f, c->id);
        fputs(",\"name\":", f);
        put_json_str(f, c->name);
        fprintf(f, ",\"manual\":%s}", c->manual ? "true" : "false");
    }
    fputs("],\"order\":[", f);
    for (int i = 0; i < s_ncat; i++) {
        if (i) fputc(',', f);
        put_json_str(f, s_cats[i].id);
    }
    fputs("],\"tags\":{", f);
    first = true;
    for (int i = 0; i < s_ntag; i++) {
        if (s_tags[i].cat < 0 || s_tags[i].cat >= s_ncat) continue;
        if (!first) fputc(',', f);
        first = false;
        put_json_str(f, s_tags[i].path);
        fputc(':', f);
        put_json_str(f, s_cats[s_tags[i].cat].id);
    }
    fputs("}}", f);
    bool ok = !ferror(f);
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(AJ_SHELVES_PATH ".tmp"); return ESP_FAIL; }
    remove(AJ_SHELVES_PATH);
    return rename(AJ_SHELVES_PATH ".tmp", AJ_SHELVES_PATH) == 0 ? ESP_OK : ESP_FAIL;
}

static void put_tag(const char* path, int cat) {
    const uint32_t h = hash_of(path);
    for (int i = 0; i < s_ntag; i++) {
        if (s_tags[i].hash == h && !strcmp(s_tags[i].path, path)) {
            if (cat < 0) { s_tags[i] = s_tags[--s_ntag]; }
            else s_tags[i].cat = (int16_t)cat;
            return;
        }
    }
    if (cat < 0 || s_ntag >= TAG_MAX) return;
    tag_t* t = &s_tags[s_ntag++];
    t->hash = h;
    t->cat = (int16_t)cat;
    snprintf(t->path, sizeof(t->path), "%s", path);
}

// 调用方持锁。/ Caller holds the lock.
static void load(void) {
    if (s_loaded || !mem_ok()) return;
    s_loaded = true;
    s_ncat = s_ntag = 0;
    s_last[0] = 0;
    FILE* f = fopen(AJ_SHELVES_PATH, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = n > 0 && n < 512 * 1024 ? heap_caps_malloc((size_t)n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    size_t got = buf ? fread(buf, 1, (size_t)n, f) : 0;
    fclose(f);
    if (!buf) return;
    buf[got] = 0;
    cJSON* root = cJSON_Parse(buf);
    free(buf);
    cJSON* x = cJSON_GetObjectItem(root, "last");
    if (cJSON_IsString(x)) snprintf(s_last, sizeof(s_last), "%s", x->valuestring);
    cJSON* cats = cJSON_GetObjectItem(root, "cats");
    cJSON* it;
    if (cJSON_IsArray(cats)) cJSON_ArrayForEach(it, cats) {
        cJSON* id = cJSON_GetObjectItem(it, "id");
        cJSON* name = cJSON_GetObjectItem(it, "name");
        if (!cJSON_IsString(id) || !id_ok(id->valuestring)) continue;
        int i = add_cat(id->valuestring);
        if (i < 0) break;
        if (cJSON_IsString(name) && name_ok(name->valuestring)) snprintf(s_cats[i].name, AJ_SHELF_NAME_MAX, "%s", name->valuestring);
        s_cats[i].manual = cJSON_IsTrue(cJSON_GetObjectItem(it, "manual"));
    }
    cJSON* order = cJSON_GetObjectItem(root, "order");
    s_norder = 0;
    if (cJSON_IsArray(order)) cJSON_ArrayForEach(it, order) {
        if (!cJSON_IsString(it) || !id_ok(it->valuestring) || s_norder >= AJ_SHELF_MAX) continue;
        snprintf(s_order[s_norder++], AJ_SHELF_ID_MAX, "%s", it->valuestring);
    }
    cJSON* tags = cJSON_GetObjectItem(root, "tags");
    if (cJSON_IsObject(tags)) cJSON_ArrayForEach(it, tags) {
        if (!cJSON_IsString(it) || !it->string || strlen(it->string) >= BOOK_STORE_PATH_MAX) continue;
        int c = find_cat(it->valuestring);
        if (c < 0 && id_ok(it->valuestring)) {
            c = add_cat(it->valuestring);
            if (c >= 0) s_cats[c].manual = true;
        }
        if (c >= 0) put_tag(it->string, c);
    }
    cJSON_Delete(root);
}

static int tag_of(const char* path) {
    const uint32_t h = hash_of(path);
    for (int i = 0; i < s_ntag; i++) if (s_tags[i].hash == h && !strcmp(s_tags[i].path, path)) return s_tags[i].cat;
    return -1;
}

// 调用方持锁。/ Caller holds the lock.
static int of_locked(const aj_book_t* b) {
    int c = tag_of(b->path);
    if (c >= 0) return c;
    char dir[AJ_SHELF_ID_MAX];
    return folder_of(b->path, dir, sizeof(dir)) ? find_cat(dir) : -1;
}

/* ---- 顺序 / Order ---- */

// 调用方持锁：把当前 s_cats 的顺序记成偏好顺序。/ Caller holds the lock: remember the current order as the preference.
static void remember_order(void) {
    s_norder = 0;
    for (int i = 0; i < s_ncat && s_norder < AJ_SHELF_MAX; i++) snprintf(s_order[s_norder++], AJ_SHELF_ID_MAX, "%s", s_cats[i].id);
}

// 调用方持锁：按 perm（新位置 → 旧下标）重排分类，同步标签下标和当前筛选。
// Caller holds the lock: reorder categories by perm (new position -> old index) and remap tags and the current filter.
static void apply_perm(const int* perm) {
    cat_t tmp[AJ_SHELF_MAX];
    int inv[AJ_SHELF_MAX];
    for (int i = 0; i < s_ncat; i++) { tmp[i] = s_cats[perm[i]]; inv[perm[i]] = i; }
    memcpy(s_cats, tmp, sizeof(cat_t) * (size_t)s_ncat);
    for (int t = 0; t < s_ntag; t++) if (s_tags[t].cat >= 0 && s_tags[t].cat < s_ncat) s_tags[t].cat = (int16_t)inv[s_tags[t].cat];
    if (s_filter >= 0 && s_filter < s_ncat) s_filter = inv[s_filter];
}

// 调用方持锁：按偏好顺序稳定排序（没在顺序里的新分类放最后，保持原相对顺序）。
// Caller holds the lock: stable-sort by the preferred order (categories not listed go last in their current order).
static void sort_by_order(void) {
    if (!s_norder || s_ncat < 2) return;
    int key[AJ_SHELF_MAX], perm[AJ_SHELF_MAX];
    bool changed = false;
    for (int i = 0; i < s_ncat; i++) {
        key[i] = 1000 + i;
        for (int k = 0; k < s_norder; k++) if (!strcmp(s_order[k], s_cats[i].id)) { key[i] = k; break; }
        perm[i] = i;
    }
    for (int i = 1; i < s_ncat; i++) {  // 插入排序，稳定 / insertion sort, stable
        const int p = perm[i];
        int j = i - 1;
        while (j >= 0 && key[perm[j]] > key[p]) { perm[j + 1] = perm[j]; j--; changed = true; }
        perm[j + 1] = p;
    }
    if (changed) apply_perm(perm);
}

/* ---- 公共接口 / Public API ---- */

void ajie_shelves_refresh(void) {
    lock();
    load();
    if (!mem_ok()) { unlock(); return; }
    for (int i = 0; i < s_ncat; i++) { s_cats[i].folder = false; s_cats[i].books = 0; }
    const int n = ajie_library_count();
    char dir[AJ_SHELF_ID_MAX];
    for (int i = 0; i < n; i++) {
        const aj_book_t* b = ajie_library_at(i);
        if (b && folder_of(b->path, dir, sizeof(dir)) && id_ok(dir)) {
            int c = add_cat(dir);
            if (c >= 0) s_cats[c].folder = true;
        }
    }
    sort_by_order();
    for (int i = 0; i < n; i++) {
        const aj_book_t* b = ajie_library_at(i);
        int c = b ? of_locked(b) : -1;
        if (c >= 0) s_cats[c].books++;
    }
    // 文件夹没了、也不是手动建的分类不再显示（有名字的留在文件里等文件夹回来）。
    // Hide categories with neither a folder nor a manual origin (named ones stay in the file for when the folder returns).
    if (s_last[0]) {
        if (!strcmp(s_last, "*")) s_filter = AJ_SHELF_ALL;
        else if (!strcmp(s_last, "-")) s_filter = AJ_SHELF_NONE;
        else { int c = find_cat(s_last); s_filter = c >= 0 ? c : AJ_SHELF_ALL; }
        s_last[0] = 0;
    }
    if (s_filter >= s_ncat) s_filter = AJ_SHELF_ALL;
    unlock();
}

static bool visible(int i) { return s_cats[i].manual || s_cats[i].folder || s_cats[i].books > 0; }

// 对外的下标只数可见分类。/ Public indices count visible categories only.
static int real_index(int vi) {
    for (int i = 0, k = 0; i < s_ncat; i++) {
        if (!visible(i)) continue;
        if (k++ == vi) return i;
    }
    return -1;
}

static int visible_index(int ri) {
    if (ri < 0 || ri >= s_ncat || !visible(ri)) return -1;
    int k = 0;
    for (int i = 0; i < ri; i++) if (visible(i)) k++;
    return k;
}

int ajie_shelves_count(void) {
    lock();
    load();
    int k = 0;
    for (int i = 0; i < s_ncat; i++) if (visible(i)) k++;
    unlock();
    return k;
}

bool ajie_shelves_id(int vi, char* out, size_t cap) {
    lock();
    int i = real_index(vi);
    if (i >= 0) snprintf(out, cap, "%s", s_cats[i].id);
    unlock();
    return i >= 0;
}

bool ajie_shelves_name(int vi, char* out, size_t cap) {
    lock();
    int i = real_index(vi);
    if (i >= 0) snprintf(out, cap, "%s", s_cats[i].name[0] ? s_cats[i].name : s_cats[i].id);
    unlock();
    return i >= 0;
}

bool ajie_shelves_is_folder(int vi) {
    lock();
    int i = real_index(vi);
    bool f = i >= 0 && s_cats[i].folder;
    unlock();
    return f;
}

int ajie_shelves_of(const aj_book_t* b) {
    if (!b) return -1;
    lock();
    load();
    int vi = mem_ok() ? visible_index(of_locked(b)) : -1;
    unlock();
    return vi;
}

bool ajie_shelves_has_tag(const aj_book_t* b) {
    if (!b) return false;
    lock();
    load();
    bool t = mem_ok() && tag_of(b->path) >= 0;
    unlock();
    return t;
}

esp_err_t ajie_shelves_set(const aj_book_t* b, int vi) {
    if (!b) return ESP_ERR_INVALID_ARG;
    lock();
    load();
    if (!mem_ok()) { unlock(); return ESP_ERR_NO_MEM; }
    int i = vi >= 0 ? real_index(vi) : -1;
    if (vi >= 0 && i < 0) { unlock(); return ESP_ERR_NOT_FOUND; }
    const int old = of_locked(b);
    put_tag(b->path, i);
    const int now = of_locked(b);
    if (old >= 0) s_cats[old].books--;
    if (now >= 0) s_cats[now].books++;
    esp_err_t err = save();
    unlock();
    return err;
}

int ajie_shelves_add(const char* id) {
    if (!id_ok(id)) return -1;
    lock();
    load();
    int i = mem_ok() ? add_cat(id) : -1;
    int vi = -1;
    if (i >= 0) {
        if (!s_cats[i].folder) s_cats[i].manual = true;
        save();
        vi = visible_index(i);
    }
    unlock();
    return vi;
}

int ajie_shelves_filter(void) {
    lock();
    load();
    int f = s_filter >= 0 ? visible_index(s_filter) : s_filter;
    if (f == -1 && s_filter >= 0) f = AJ_SHELF_ALL;
    unlock();
    return f;
}

void ajie_shelves_set_filter(int vf) {
    lock();
    load();
    int f = vf >= 0 ? real_index(vf) : vf;
    if (vf >= 0 && f < 0) f = AJ_SHELF_ALL;
    if (f != s_filter && mem_ok()) { s_filter = f; save(); }
    unlock();
}

bool ajie_shelves_match(const aj_book_t* b, int vf) {
    if (vf == AJ_SHELF_ALL) return true;
    int c = ajie_shelves_of(b);
    return vf == AJ_SHELF_NONE ? c < 0 : c == vf;
}

/* ---- 整理：排序、改名、删除、批量 / Organize: order, rename, delete, batch ---- */

esp_err_t ajie_shelves_move(int vi, int dir) {
    lock();
    load();
    if (!mem_ok()) { unlock(); return ESP_ERR_NO_MEM; }
    const int ri = real_index(vi), rj = real_index(vi + (dir < 0 ? -1 : 1));
    if (ri < 0 || rj < 0) { unlock(); return ESP_ERR_NOT_FOUND; }
    int perm[AJ_SHELF_MAX];
    for (int i = 0; i < s_ncat; i++) perm[i] = i;
    perm[ri] = rj;
    perm[rj] = ri;
    apply_perm(perm);
    remember_order();
    esp_err_t err = save();
    unlock();
    return err;
}

esp_err_t ajie_shelves_rename(int vi, const char* name) {
    if (!name || !name_ok(name)) return ESP_ERR_INVALID_ARG;
    lock();
    load();
    const int i = mem_ok() ? real_index(vi) : -1;
    if (i < 0) { unlock(); return ESP_ERR_NOT_FOUND; }
    snprintf(s_cats[i].name, AJ_SHELF_NAME_MAX, "%s", name);
    esp_err_t err = save();
    unlock();
    return err;
}

esp_err_t ajie_shelves_remove(int vi) {
    lock();
    load();
    const int i = mem_ok() ? real_index(vi) : -1;
    if (i < 0) { unlock(); return ESP_ERR_NOT_FOUND; }
    if (s_cats[i].folder) { unlock(); return ESP_ERR_NOT_SUPPORTED; }  // 文件夹分类只能改名 / Folder categories can only be renamed
    for (int t = 0; t < s_ntag; t++) {
        if (s_tags[t].cat == i) { s_tags[t] = s_tags[--s_ntag]; t--; }
    }
    for (int t = 0; t < s_ntag; t++) if (s_tags[t].cat > i) s_tags[t].cat--;
    if (s_filter == i) s_filter = AJ_SHELF_ALL;
    else if (s_filter > i) s_filter--;
    memmove(&s_cats[i], &s_cats[i + 1], sizeof(cat_t) * (size_t)(s_ncat - i - 1));
    s_ncat--;
    remember_order();
    esp_err_t err = save();
    unlock();
    return err;
}

esp_err_t ajie_shelves_set_many(const int* lib_idx, int n, int vi) {
    if (!lib_idx || n < 1) return ESP_ERR_INVALID_ARG;
    lock();
    load();
    if (!mem_ok()) { unlock(); return ESP_ERR_NO_MEM; }
    const int i = vi >= 0 ? real_index(vi) : -1;
    if (vi >= 0 && i < 0) { unlock(); return ESP_ERR_NOT_FOUND; }
    for (int k = 0; k < n; k++) {
        const aj_book_t* b = ajie_library_at(lib_idx[k]);
        if (!b) continue;
        const int old = of_locked(b);
        put_tag(b->path, i);
        const int now = of_locked(b);
        if (old >= 0) s_cats[old].books--;
        if (now >= 0) s_cats[now].books++;
    }
    esp_err_t err = save();
    unlock();
    return err;
}

/* ---- 传书网页 / Transfer page ---- */

char* ajie_shelves_json(void) {
    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(root, "cats");
    lock();
    load();
    for (int i = 0; mem_ok() && i < s_ncat; i++) {
        if (!visible(i)) continue;
        cJSON* o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", s_cats[i].id);
        cJSON_AddStringToObject(o, "name", s_cats[i].name);
        cJSON_AddBoolToObject(o, "folder", s_cats[i].folder);
        cJSON_AddNumberToObject(o, "books", s_cats[i].books);
        cJSON_AddItemToArray(arr, o);
    }
    unlock();
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

esp_err_t ajie_shelves_set_json(const char* json) {
    cJSON* root = cJSON_Parse(json);
    cJSON* cats = cJSON_GetObjectItem(root, "cats");
    if (!cJSON_IsArray(cats) || cJSON_GetArraySize(cats) > AJ_SHELF_MAX) { cJSON_Delete(root); return ESP_ERR_INVALID_ARG; }
    cJSON* it;
    cJSON_ArrayForEach(it, cats) {
        cJSON* id = cJSON_GetObjectItem(it, "id");
        cJSON* name = cJSON_GetObjectItem(it, "name");
        if (!cJSON_IsString(id) || !id_ok(id->valuestring) || (name && (!cJSON_IsString(name) || !name_ok(name->valuestring)))) {
            cJSON_Delete(root);
            return ESP_ERR_INVALID_ARG;
        }
    }
    lock();
    load();
    if (!mem_ok()) { unlock(); cJSON_Delete(root); return ESP_ERR_NO_MEM; }
    // 列表里没有的手动分类删掉，连同它的标签；文件夹分类只能改名。
    // Manual categories missing from the list are deleted with their tags; folder categories can only be renamed.
    for (int i = 0; i < s_ncat; i++) {
        bool keep = s_cats[i].folder;
        cJSON_ArrayForEach(it, cats) if (!strcmp(cJSON_GetObjectItem(it, "id")->valuestring, s_cats[i].id)) keep = true;
        if (keep) continue;
        for (int t = 0; t < s_ntag; t++) {
            if (s_tags[t].cat == i) { s_tags[t] = s_tags[--s_ntag]; t--; }
        }
        for (int t = 0; t < s_ntag; t++) if (s_tags[t].cat > i) s_tags[t].cat--;
        if (s_filter == i) s_filter = AJ_SHELF_ALL;
        else if (s_filter > i) s_filter--;
        memmove(&s_cats[i], &s_cats[i + 1], sizeof(cat_t) * (size_t)(s_ncat - i - 1));
        s_ncat--;
        i--;
    }
    cJSON_ArrayForEach(it, cats) {
        cJSON* name = cJSON_GetObjectItem(it, "name");
        int i = add_cat(cJSON_GetObjectItem(it, "id")->valuestring);
        if (i < 0) continue;
        if (!s_cats[i].folder) s_cats[i].manual = true;
        snprintf(s_cats[i].name, AJ_SHELF_NAME_MAX, "%s", cJSON_IsString(name) ? name->valuestring : "");
    }
    // 网页里排好的顺序：列表里的先后就是新顺序。/ The order set on the web page: the list order is the new order.
    s_norder = 0;
    cJSON_ArrayForEach(it, cats) {
        if (s_norder >= AJ_SHELF_MAX) break;
        snprintf(s_order[s_norder++], AJ_SHELF_ID_MAX, "%s", cJSON_GetObjectItem(it, "id")->valuestring);
    }
    sort_by_order();
    remember_order();
    esp_err_t err = save();
    unlock();
    cJSON_Delete(root);
    return err;
}
