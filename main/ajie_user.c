/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 多用户与儿童模式配置。见 ajie_user.h / ajie_userdata.h。
 * AJie multi-user and kid-mode configs. See ajie_user.h / ajie_userdata.h.
 */
#include "ajie_user.h"

#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_habits.h"
#include "ajie_library.h"
#include "ajie_ledger.h"
#include "ajie_prefs.h"
#include "ajie_shelves.h"
#include "ajie_stats.h"
#include "ajie_theme.h"
#include "ajie_words.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#define TAG "ajie_user"
#define NS "ajusers"
#define EXT_PART "nvs_ext"
#define USERS_DIR AJ_DATA_ROOT "/users"
#define TABLE_VER 1
#define KID_VER 1

// 第一版布局，只能在末尾追加字段。/ Version-1 layout; append fields only.
typedef struct {
    uint8_t used;
    uint8_t kid;
    char avatar;
    uint8_t pad;
    char name[AJ_USER_NAME_MAX];
} rec_t;
typedef struct {
    uint8_t ver;
    uint8_t pad[3];
    rec_t u[AJ_USER_MAX];
} table_t;

static table_t s_t;
static int s_cur;
static bool s_loaded;
static int8_t s_ext = -1;  ///< -1 未知 / unknown
static char s_dir[40];
static int64_t s_kid_gen;  ///< 儿童配置改过就加一 / Bumped whenever a kid config changes

/* ---- 表 / Table ---- */

static char avatar_of(const char* name, int id) {
    for (const char* p = name; p && *p; p++)
        if (isalpha((unsigned char)*p)) return (char)toupper((unsigned char)*p);
    return (char)('A' + id);
}

static void save_table(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "t", &s_t, sizeof(s_t)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static void save_cur(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u8(h, "cur", (uint8_t)s_cur) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static void set_dir(void) {
    if (s_cur == 0) snprintf(s_dir, sizeof(s_dir), "%s", AJ_DATA_ROOT);
    else snprintf(s_dir, sizeof(s_dir), USERS_DIR "/%d", s_cur);
}

static void load(void) {
    if (s_loaded) return;
    s_loaded = true;
    memset(&s_t, 0, sizeof(s_t));
    nvs_handle_t h;
    uint8_t cur = 0;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_t);
        if (nvs_get_blob(h, "t", &s_t, &n) != ESP_OK || n != sizeof(s_t) || s_t.ver != TABLE_VER) memset(&s_t, 0, sizeof(s_t));
        nvs_get_u8(h, "cur", &cur);
        nvs_close(h);
    }
    s_t.ver = TABLE_VER;
    if (!s_t.u[0].used) {
        s_t.u[0].used = 1;
        snprintf(s_t.u[0].name, sizeof(s_t.u[0].name), "AJie");
        s_t.u[0].avatar = 'A';
    }
    for (int i = 0; i < AJ_USER_MAX; i++) s_t.u[i].name[AJ_USER_NAME_MAX - 1] = 0;
    s_cur = cur < AJ_USER_MAX && s_t.u[cur].used ? cur : 0;
    // 其他用户的数据在 nvs_ext；分区不可用就退回默认用户（数据不丢，只是暂时看不到）。
    // Other users live in nvs_ext; without it fall back to the default user (data kept, just hidden).
    if (s_cur && !ajie_user_ext_ready()) s_cur = 0;
    set_dir();
    ajie_theme_init();
}

bool ajie_user_ext_ready(void) {
    if (s_ext < 0) {
        nvs_stats_t st;
        s_ext = nvs_get_stats(EXT_PART, &st) == ESP_OK ? 1 : 0;
    }
    return s_ext == 1;
}

int ajie_user_current(void) { load(); return s_cur; }

const aj_user_t* ajie_user_get(int id) {
    static aj_user_t out;
    load();
    if (id < 0 || id >= AJ_USER_MAX || !s_t.u[id].used) return NULL;
    out.used = true;
    out.kid = s_t.u[id].kid != 0;
    out.avatar = s_t.u[id].avatar ? s_t.u[id].avatar : avatar_of(s_t.u[id].name, id);
    memcpy(out.name, s_t.u[id].name, sizeof(out.name));
    return &out;
}

int ajie_user_count(void) {
    load();
    int n = 0;
    for (int i = 0; i < AJ_USER_MAX; i++) n += s_t.u[i].used ? 1 : 0;
    return n;
}

/* ---- 数据根 / Data root ---- */

static void ns_name(int id, const char* ns, char out[16]) { snprintf(out, 16, "u%d_%s", id, ns); }

esp_err_t ajie_user_nvs_open(const char* ns, nvs_open_mode_t mode, nvs_handle_t* h) {
    load();
    if (s_cur == 0) return nvs_open(ns, mode, h);
    char name[16];
    ns_name(s_cur, ns, name);
    return nvs_open_from_partition(EXT_PART, name, mode, h);
}

// 按书存的小数据（逐书排版、阅读计划）放扩展 NVS（192 KB），不占主 NVS 的约 500 个条目；扩展分区不可用时退回主 NVS。
// Per-book small data (per-book typesetting, reading plan) lives in the extra NVS (192 KB) instead of the ~500 entries of the main
// NVS; falls back to the main NVS when the extra partition is unavailable.
esp_err_t ajie_user_nvs_open_ext(const char* ns, nvs_open_mode_t mode, nvs_handle_t* h) {
    load();
    char name[16];
    snprintf(name, sizeof(name), "e%d_%s", s_cur, ns);
    esp_err_t err = nvs_open_from_partition(EXT_PART, name, mode, h);
    if (err == ESP_ERR_NVS_PART_NOT_FOUND || err == ESP_ERR_NOT_FOUND || err == ESP_ERR_NVS_NOT_INITIALIZED)
        return ajie_user_nvs_open(ns, mode, h);
    return err;
}

const char* ajie_user_dir(void) { load(); return s_dir; }

int ajie_user_path(char* out, size_t cap, const char* rel) {
    load();
    if (s_cur) {
        mkdir(AJ_DATA_ROOT, 0775);
        mkdir(USERS_DIR, 0775);
        mkdir(s_dir, 0775);
    }
    return snprintf(out, cap, "%s/%s", s_dir, rel);
}

/* ---- 增删改 / Create, rename, delete ---- */

static void copy_name(char* dst, const char* src) {
    // 按 UTF-8 字符截断，不切半个汉字。/ Truncate on UTF-8 boundaries.
    size_t n = 0;
    while (src && src[n] && n < AJ_USER_NAME_MAX - 1) n++;
    while (n && src[n] && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    memcpy(dst, src, n);
    dst[n] = 0;
    while (n && dst[n - 1] == ' ') dst[--n] = 0;
}

int ajie_user_create(const char* name) {
    load();
    if (!ajie_user_ext_ready()) return -1;
    for (int i = 1; i < AJ_USER_MAX; i++) {
        if (s_t.u[i].used) continue;
        memset(&s_t.u[i], 0, sizeof(s_t.u[i]));
        s_t.u[i].used = 1;
        copy_name(s_t.u[i].name, name && name[0] ? name : "User");
        if (!s_t.u[i].name[0]) snprintf(s_t.u[i].name, sizeof(s_t.u[i].name), "User %d", i + 1);
        s_t.u[i].avatar = avatar_of(s_t.u[i].name, i);
        save_table();
        return i;
    }
    return -1;
}

bool ajie_user_rename(int id, const char* name) {
    load();
    if (id < 0 || id >= AJ_USER_MAX || !s_t.u[id].used || !name) return false;
    char tmp[AJ_USER_NAME_MAX];
    copy_name(tmp, name);
    if (!tmp[0]) return false;
    memcpy(s_t.u[id].name, tmp, sizeof(tmp));
    s_t.u[id].avatar = avatar_of(tmp, id);
    save_table();
    return true;
}

// 删除用户目录（最多两层，足够覆盖 stats/ 这类子目录）。/ Remove the user folder (two levels cover stats/ and friends).
static void rm_tree(const char* dir, int depth) {
    DIR* d = opendir(dir);
    if (!d) return;
    struct dirent* e;
    char* p = malloc(300);
    while (p && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(p, 300, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
            if (depth > 0) rm_tree(p, depth - 1);
            rmdir(p);
        } else remove(p);
    }
    free(p);
    closedir(d);
    rmdir(dir);
}

bool ajie_user_delete(int id) {
    load();
    if (id <= 0 || id >= AJ_USER_MAX || !s_t.u[id].used || id == s_cur) return false;
    // nvs_ext 里属于这个用户的命名空间全部清掉。/ Erase every namespace of this user in nvs_ext.
    char prefix[8];
    snprintf(prefix, sizeof(prefix), "u%d_", id);
    nvs_iterator_t it = NULL;
    char names[24][16];
    int nn = 0;
    esp_err_t err = nvs_entry_find(EXT_PART, NULL, NVS_TYPE_ANY, &it);
    while (err == ESP_OK && nn < 24) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        if (!strncmp(info.namespace_name, prefix, strlen(prefix))) {
            bool seen = false;
            for (int i = 0; i < nn; i++) if (!strcmp(names[i], info.namespace_name)) seen = true;
            if (!seen) snprintf(names[nn++], 16, "%s", info.namespace_name);
        }
        err = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    for (int i = 0; i < nn; i++) {
        nvs_handle_t h;
        if (nvs_open_from_partition(EXT_PART, names[i], NVS_READWRITE, &h) != ESP_OK) continue;
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    char dir[40];
    snprintf(dir, sizeof(dir), USERS_DIR "/%d", id);
    rm_tree(dir, 2);
    memset(&s_t.u[id], 0, sizeof(s_t.u[id]));
    save_table();
    nvs_handle_t h;
    char key[4];
    snprintf(key, sizeof(key), "k%d", id);
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) { nvs_erase_key(h, key); nvs_commit(h); nvs_close(h); }
    ESP_LOGI(TAG, "user %d deleted (%d namespaces)", id, nn);
    return true;
}

bool ajie_user_switch(int id) {
    load();
    if (id < 0 || id >= AJ_USER_MAX || !s_t.u[id].used) return false;
    if (id == s_cur) return true;
    if (id && !ajie_user_ext_ready()) return false;
    // 先把当前用户的统计落盘，再换根，再重新加载。/ Flush the current user's stats, swap the root, then reload.
    ajie_stats_user_flush();
    ajw_close();
    s_cur = id;
    set_dir();
    save_cur();
    ajie_prefs_init();
    ajie_stats_reload();
    ajw_user_changed();
    ajie_habits_reload();
    ajie_ledger_reload();
    ajie_theme_init();
    // 书库缓存里的进度和最近阅读是上一个用户的，作废重读。/ The library cache holds the previous user's progress; invalidate it.
    ajie_library_invalidate();
    ESP_LOGI(TAG, "switched to user %d", id);
    return true;
}

/* ---- 儿童模式 / Kid mode ---- */

void ajie_kid_get(int id, aj_kid_t* out) {
    memset(out, 0, sizeof(*out));
    char key[4];
    snprintf(key, sizeof(key), "k%d", id);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(*out);
        if (nvs_get_blob(h, key, out, &n) != ESP_OK || n != sizeof(*out) || out->ver != KID_VER) memset(out, 0, sizeof(*out));
        nvs_close(h);
    }
    if (out->ver != KID_VER) { out->ver = KID_VER; out->eye = 1; out->limit_min = 0; }
    out->cats[AJ_KID_CATS_MAX - 1] = 0;
}

bool ajie_kid_set(int id, const aj_kid_t* cfg) {
    char key[4];
    snprintf(key, sizeof(key), "k%d", id);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return false;
    aj_kid_t c = *cfg;
    c.ver = KID_VER;
    bool ok = nvs_set_blob(h, key, &c, sizeof(c)) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    s_kid_gen++;
    return ok;
}

bool ajie_kid_set_on(int id, bool on) {
    load();
    if (id < 0 || id >= AJ_USER_MAX || !s_t.u[id].used) return false;
    s_t.u[id].kid = on ? 1 : 0;
    save_table();
    s_kid_gen++;
    return true;
}

bool ajie_kid_active(void) { load(); return s_t.u[s_cur].kid != 0; }

bool ajie_kid_cat_allowed(const aj_kid_t* k, const char* id) {
    const size_t n = strlen(id);
    for (const char* p = k->cats; *p;) {
        const char* e = strchr(p, '\n');
        const size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == n && !strncmp(p, id, n)) return true;
        if (!e) break;
        p = e + 1;
    }
    return false;
}

void ajie_kid_cat_toggle(aj_kid_t* k, const char* id) {
    const size_t n = strlen(id);
    if (!n || strchr(id, '\n')) return;
    char out[AJ_KID_CATS_MAX] = "";
    size_t o = 0;
    bool removed = false;
    for (const char* p = k->cats; *p;) {
        const char* e = strchr(p, '\n');
        const size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == n && !strncmp(p, id, n)) removed = true;
        else if (len && o + len + 2 < sizeof(out)) {
            if (o) out[o++] = '\n';
            memcpy(out + o, p, len);
            o += len;
            out[o] = 0;
        }
        if (!e) break;
        p = e + 1;
    }
    if (!removed && o + n + 2 < sizeof(out)) {
        if (o) out[o++] = '\n';
        memcpy(out + o, id, n);
        out[o + n] = 0;
    }
    memcpy(k->cats, out, sizeof(out));
}

// 缓存当前用户的配置，书库过滤每本书都要查。/ Cache the current kid config; the library filter asks per book.
static aj_kid_t s_kid_cache;
static int s_kid_cache_user = -1;
static int64_t s_kid_cache_gen = -1;

bool ajie_kid_book_ok(const aj_book_t* b) {
    if (!ajie_kid_active() || !b) return true;
    if (s_kid_cache_user != s_cur || s_kid_cache_gen != s_kid_gen) {
        ajie_kid_get(s_cur, &s_kid_cache);
        s_kid_cache_user = s_cur;
        s_kid_cache_gen = s_kid_gen;
    }
    if (!s_kid_cache.cats[0]) return true;
    const int c = ajie_shelves_of(b);
    char id[AJ_SHELF_ID_MAX];
    if (c < 0 || !ajie_shelves_id(c, id, sizeof(id))) return false;
    return ajie_kid_cat_allowed(&s_kid_cache, id);
}


/* ---- 传书网页 / Transfer page ---- */

char* ajie_users_json(void) {
    load();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "cur", s_cur);
    cJSON_AddBoolToObject(root, "ext", ajie_user_ext_ready());
    cJSON* a = cJSON_AddArrayToObject(root, "users");
    for (int i = 0; i < AJ_USER_MAX; i++) {
        const aj_user_t* u = ajie_user_get(i);
        if (!u) continue;
        cJSON* o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", i);
        cJSON_AddStringToObject(o, "name", u->name);
        char av[2] = { u->avatar, 0 };
        cJSON_AddStringToObject(o, "avatar", av);
        cJSON_AddBoolToObject(o, "kid", u->kid);
        cJSON_AddItemToArray(a, o);
    }
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

esp_err_t ajie_users_set_json(const char* json) {
    cJSON* root = cJSON_Parse(json);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return ESP_ERR_INVALID_ARG; }
    esp_err_t err = ESP_ERR_INVALID_ARG;
    cJSON* r = cJSON_GetObjectItem(root, "rename");
    cJSON* id = r ? cJSON_GetObjectItem(r, "id") : NULL;
    cJSON* name = r ? cJSON_GetObjectItem(r, "name") : NULL;
    if (cJSON_IsNumber(id) && cJSON_IsString(name) && strlen(name->valuestring) < AJ_USER_NAME_MAX &&
        ajie_user_rename(id->valueint, name->valuestring))
        err = ESP_OK;
    cJSON_Delete(root);
    return err;
}
