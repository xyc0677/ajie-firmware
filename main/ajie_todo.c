/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 待办与便签存储。见 ajie_todo.h。
 * 便签整表可到二十多 KB，cJSON 的节点和字符串会落在紧张的内部 RAM 里，所以这里用一个只认本格式的小解析器
 * （{"items":[{键:字符串|布尔|整数}]}）和手写的输出，缓冲区都在 PSRAM。
 *
 * AJie to-do and note storage. See ajie_todo.h.
 * A full note list can reach twenty-odd KB and cJSON would put its nodes and strings in scarce internal
 * RAM, so this file uses a tiny parser for exactly this shape ({"items":[{key: string|bool|integer}]})
 * and a hand-written serializer, with all buffers in PSRAM.
 */
#include "ajie_todo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "read_pico_sd.h"

#define DIR_PATH "/sdcard/.ajie"
#define NS "ajie_fx"
#define NVS_MAX 1536  ///< NVS 只有 20 KB，无卡时每份最多这么大 / NVS is 20 KB; the no-card cap per list

typedef struct { const char* path; const char* tmp; const char* key; } where_t;
static const where_t k_todo_at = { DIR_PATH "/todo.json", DIR_PATH "/todo.tmp", "todo" };
static const where_t k_memo_at = { DIR_PATH "/memo.json", DIR_PATH "/memo.tmp", "memo" };

static aj_todo_t* s_todo;
static int s_todo_n;
static aj_memo_t* s_note;
static int s_memo_n;
static bool s_loaded;
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static void lock(void) {
    if (!s_lock) {
        taskENTER_CRITICAL(&s_mux);
        if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
        taskEXIT_CRITICAL(&s_mux);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

static void* ps_alloc(size_t n) {
    void* p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(1, n);
}

static bool card_ready(void) {
    read_pico_sd_info_t info = { 0 };
    return read_pico_sd_get_info(&info) == ESP_OK && info.mounted;
}

/* ---- 小 JSON 解析 / Tiny JSON parser ---- */

typedef struct { const char* p; const char* end; } cur_t;

static void ws(cur_t* c) { while (c->p < c->end && (*c->p == ' ' || *c->p == '\n' || *c->p == '\r' || *c->p == '\t')) c->p++; }
static bool eat(cur_t* c, char ch) { ws(c); if (c->p < c->end && *c->p == ch) { c->p++; return true; } return false; }

static int hex4(const char* s) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        const char h = s[i];
        v = v * 16 + (h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -9999);
    }
    return v < 0 ? -1 : v;
}

// 读一个字符串到 out（最多 n-1 字节，超长返回 false）。/ Read a string into out (n-1 bytes max; too long fails).
static bool str(cur_t* c, char* out, size_t n) {
    if (!eat(c, '"')) return false;
    size_t k = 0;
    while (c->p < c->end && *c->p != '"') {
        unsigned cp = (unsigned char)*c->p++;
        if (cp < 0x20) return false;
        if (cp == '\\') {
            if (c->p >= c->end) return false;
            const char e = *c->p++;
            switch (e) {
                case 'n': cp = '\n'; break;
                case 't': cp = '\t'; break;
                case 'r': cp = '\r'; break;
                case 'b': cp = '\b'; break;
                case 'f': cp = '\f'; break;
                case '"': case '\\': case '/': cp = (unsigned char)e; break;
                case 'u': {
                    if (c->end - c->p < 4) return false;
                    int v = hex4(c->p);
                    c->p += 4;
                    if (v < 0) return false;
                    if (v >= 0xD800 && v < 0xDC00 && c->end - c->p >= 6 && c->p[0] == '\\' && c->p[1] == 'u') {
                        int lo = hex4(c->p + 2);
                        if (lo >= 0xDC00 && lo < 0xE000) { v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00); c->p += 6; }
                    }
                    char u[4];
                    int m;
                    if (v < 0x80) { u[0] = (char)v; m = 1; }
                    else if (v < 0x800) { u[0] = (char)(0xC0 | v >> 6); u[1] = (char)(0x80 | (v & 63)); m = 2; }
                    else if (v < 0x10000) { u[0] = (char)(0xE0 | v >> 12); u[1] = (char)(0x80 | (v >> 6 & 63)); u[2] = (char)(0x80 | (v & 63)); m = 3; }
                    else { u[0] = (char)(0xF0 | v >> 18); u[1] = (char)(0x80 | (v >> 12 & 63)); u[2] = (char)(0x80 | (v >> 6 & 63)); u[3] = (char)(0x80 | (v & 63)); m = 4; }
                    if (k + (size_t)m >= n) return false;
                    memcpy(out + k, u, (size_t)m);
                    k += (size_t)m;
                    continue;
                }
                default: return false;
            }
        }
        if (k + 1 >= n) return false;
        out[k++] = (char)cp;
    }
    if (c->p >= c->end) return false;
    c->p++;
    out[k] = 0;
    return true;
}

/// 每个字段回调：按 key 读值写进 item。/ Per-field callback: read the value for key into item.
typedef bool (*field_fn)(void* item, const char* key, cur_t* c);

// 解析 {"items":[{...}]}；每个对象先 begin 拿到槽位，再逐字段 field。/ Parse; begin() hands a slot per object, field() fills it.
static bool parse_items(const char* json, size_t len, void* (*begin)(void* ctx), field_fn field, void* ctx) {
    cur_t c = { json, json + len };
    char key[16];
    if (!eat(&c, '{') || !str(&c, key, sizeof(key)) || strcmp(key, "items") || !eat(&c, ':') || !eat(&c, '[')) return false;
    if (eat(&c, ']')) return eat(&c, '}');
    do {
        void* item = begin(ctx);
        if (!item || !eat(&c, '{')) return false;
        if (!eat(&c, '}')) {
            do {
                if (!str(&c, key, sizeof(key)) || !eat(&c, ':')) return false;
                ws(&c);
                if (!field(item, key, &c)) return false;
            } while (eat(&c, ','));
            if (!eat(&c, '}')) return false;
        }
    } while (eat(&c, ','));
    return eat(&c, ']') && eat(&c, '}');
}

static bool val_bool(cur_t* c, bool* out) {
    ws(c);
    if (c->end - c->p >= 4 && !strncmp(c->p, "true", 4)) { c->p += 4; *out = true; return true; }
    if (c->end - c->p >= 5 && !strncmp(c->p, "false", 5)) { c->p += 5; *out = false; return true; }
    return false;
}

static bool val_num(cur_t* c, long long* out) {
    ws(c);
    char* e;
    char buf[24];
    size_t n = (size_t)(c->end - c->p) < sizeof(buf) - 1 ? (size_t)(c->end - c->p) : sizeof(buf) - 1;
    memcpy(buf, c->p, n);
    buf[n] = 0;
    double d = strtod(buf, &e);
    if (e == buf) return false;
    c->p += e - buf;
    *out = (long long)d;
    return true;
}

// 未知键跳过：只认字符串、布尔、数字、null。/ Skip unknown keys: strings, booleans, numbers or null.
static bool skip(cur_t* c) {
    ws(c);
    if (c->p < c->end && *c->p == '"') {
        c->p++;
        while (c->p < c->end && *c->p != '"') { if (*c->p == '\\') c->p++; c->p++; }
        if (c->p >= c->end) return false;
        c->p++;
        return true;
    }
    bool b;
    long long n;
    if (val_bool(c, &b)) return true;
    if (c->end - c->p >= 4 && !strncmp(c->p, "null", 4)) { c->p += 4; return true; }
    return val_num(c, &n);
}

/* ---- 输出 / Output ---- */

typedef struct { char* b; size_t n, cap; bool bad; } out_t;

static void put(out_t* o, const char* s, size_t n) {
    if (o->bad) return;
    if (o->n + n + 1 > o->cap) {
        size_t cap = o->cap ? o->cap * 2 : 1024;
        while (cap < o->n + n + 1) cap *= 2;
        char* nb = heap_caps_realloc(o->b, cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!nb) nb = realloc(o->b, cap);
        if (!nb) { o->bad = true; return; }
        o->b = nb;
        o->cap = cap;
    }
    memcpy(o->b + o->n, s, n);
    o->n += n;
    o->b[o->n] = 0;
}
static void puts_(out_t* o, const char* s) { put(o, s, strlen(s)); }

static void put_str(out_t* o, const char* s) {
    put(o, "\"", 1);
    for (; *s; s++) {
        const unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') { char e[2] = { '\\', (char)ch }; put(o, e, 2); }
        else if (ch == '\n') put(o, "\\n", 2);
        else if (ch < 0x20) { char e[8]; snprintf(e, sizeof(e), "\\u%04x", ch); put(o, e, 6); }
        else put(o, (const char*)s, 1);
    }
    put(o, "\"", 1);
}

/* ---- 读写介质 / Media ---- */

// 读回整份 JSON（PSRAM），没有返回 NULL。/ Read the whole JSON (PSRAM); NULL when absent.
static char* read_text(const where_t* w, size_t* len) {
    if (card_ready()) {
        FILE* f = fopen(w->path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            char* b = n > 0 && n < 256 * 1024 ? ps_alloc((size_t)n + 1) : NULL;
            if (b && fread(b, 1, (size_t)n, f) == (size_t)n) { fclose(f); *len = (size_t)n; return b; }
            free(b);
            fclose(f);
        }
    }
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return NULL;
    size_t n = 0;
    char* b = NULL;
    if (nvs_get_blob(h, w->key, NULL, &n) == ESP_OK && n > 0 && n <= NVS_MAX && (b = ps_alloc(n + 1)) &&
        nvs_get_blob(h, w->key, b, &n) != ESP_OK) { free(b); b = NULL; }
    nvs_close(h);
    if (b) *len = strlen(b);
    return b;
}

static esp_err_t write_text(const where_t* w, const char* text, size_t len) {
    if (card_ready()) {
        mkdir(DIR_PATH, 0775);
        FILE* f = fopen(w->tmp, "wb");
        if (f) {
            bool ok = fwrite(text, 1, len, f) == len;
            ok = fclose(f) == 0 && ok;
            if (ok) {
                remove(w->path);
                if (rename(w->tmp, w->path) == 0) {
                    // 卡上存好了，NVS 里的旧份不再需要。/ Saved on the card; the NVS copy is no longer needed.
                    nvs_handle_t h;
                    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
                        if (nvs_erase_key(h, w->key) == ESP_OK) nvs_commit(h);
                        nvs_close(h);
                    }
                    return ESP_OK;
                }
            }
            remove(w->tmp);
        }
    }
    // 没卡：小容量存 NVS。/ No card: a small copy in NVS.
    if (len + 1 > NVS_MAX) return ESP_ERR_NO_MEM;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, w->key, text, len + 1);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

/* ---- 待办 / To-dos ---- */

typedef struct { aj_todo_t* a; int n, max; } todo_list_t;

static void* todo_begin(void* ctx) {
    todo_list_t* l = ctx;
    if (l->n >= l->max) return NULL;
    memset(&l->a[l->n], 0, sizeof(aj_todo_t));
    return &l->a[l->n++];
}

static bool due_ok(const char* d) {
    if (!d[0]) return true;
    int y, m, dd;
    return strlen(d) == 10 && sscanf(d, "%4d-%2d-%2d", &y, &m, &dd) == 3 && y >= 2000 && y <= 2099 && m >= 1 && m <= 12 && dd >= 1 && dd <= 31;
}

static bool todo_field(void* item, const char* key, cur_t* c) {
    aj_todo_t* t = item;
    if (!strcmp(key, "text")) return str(c, t->text, sizeof(t->text)) && t->text[0];
    if (!strcmp(key, "due")) return str(c, t->due, sizeof(t->due)) && due_ok(t->due);
    if (!strcmp(key, "done")) return val_bool(c, &t->done);
    return skip(c);
}

static char* todo_json_locked(void) {
    out_t o = { 0 };
    puts_(&o, "{\"items\":[");
    for (int i = 0; i < s_todo_n; i++) {
        if (i) puts_(&o, ",");
        puts_(&o, "{\"text\":");
        put_str(&o, s_todo[i].text);
        puts_(&o, ",\"due\":");
        put_str(&o, s_todo[i].due);
        puts_(&o, s_todo[i].done ? ",\"done\":true}" : ",\"done\":false}");
    }
    puts_(&o, "]}");
    if (o.bad) { free(o.b); return NULL; }
    return o.b;
}

/* ---- 便签 / Notes ---- */

typedef struct { aj_memo_t* a; int n, max; } memo_list_t;

static void* memo_begin(void* ctx) {
    memo_list_t* l = ctx;
    if (l->n >= l->max) return NULL;
    memset(&l->a[l->n], 0, sizeof(aj_memo_t));
    return &l->a[l->n++];
}

static bool memo_field(void* item, const char* key, cur_t* c) {
    aj_memo_t* t = item;
    long long v;
    if (!strcmp(key, "text")) return str(c, t->text, sizeof(t->text)) && t->text[0];
    if (!strcmp(key, "pinned")) return val_bool(c, &t->pinned);
    if (!strcmp(key, "time")) { if (!val_num(c, &v)) return false; t->time = v > 0 && v < 0xFFFFFFFFLL ? (uint32_t)v : 0; return true; }
    return skip(c);
}

// 置顶在前，新的在前（插入排序，稳定）。/ Pinned first, newest first (stable insertion sort).
static void memo_sort(aj_memo_t* a, int n) {
    for (int i = 1; i < n; i++) {
        int j = i;
        while (j > 0 && ((a[j].pinned && !a[j - 1].pinned) ||
                         (a[j].pinned == a[j - 1].pinned && a[j].time > a[j - 1].time))) {
            aj_memo_t t = a[j];
            a[j] = a[j - 1];
            a[j - 1] = t;
            j--;
        }
    }
}

static char* memo_json_locked(void) {
    out_t o = { 0 };
    puts_(&o, "{\"items\":[");
    for (int i = 0; i < s_memo_n; i++) {
        char t[48];
        if (i) puts_(&o, ",");
        puts_(&o, "{\"text\":");
        put_str(&o, s_note[i].text);
        snprintf(t, sizeof(t), ",\"pinned\":%s,\"time\":%lu}", s_note[i].pinned ? "true" : "false", (unsigned long)s_note[i].time);
        puts_(&o, t);
    }
    puts_(&o, "]}");
    if (o.bad) { free(o.b); return NULL; }
    return o.b;
}

/* ---- 载入 / Loading ---- */

static bool alloc_locked(void) {
    if (!s_todo) s_todo = ps_alloc(sizeof(aj_todo_t) * AJ_TODO_MAX);
    if (!s_note) s_note = ps_alloc(sizeof(aj_memo_t) * AJ_MEMO_MAX);
    return s_todo && s_note;
}

static void load_locked(bool force) {
    if (s_loaded && !force) return;
    if (!alloc_locked()) return;
    s_loaded = true;
    size_t len = 0;
    char* t = read_text(&k_todo_at, &len);
    todo_list_t tl = { s_todo, 0, AJ_TODO_MAX };
    s_todo_n = t && parse_items(t, len, todo_begin, todo_field, &tl) ? tl.n : 0;
    free(t);
    t = read_text(&k_memo_at, &len);
    memo_list_t nl = { s_note, 0, AJ_MEMO_MAX };
    s_memo_n = t && parse_items(t, len, memo_begin, memo_field, &nl) ? nl.n : 0;
    free(t);
    memo_sort(s_note, s_memo_n);
}

void ajie_todo_reload(void) {
    lock();
    load_locked(true);
    unlock();
}

static bool save_todo_locked(void) {
    char* j = todo_json_locked();
    bool ok = j && write_text(&k_todo_at, j, strlen(j)) == ESP_OK;
    free(j);
    return ok;
}

static bool save_memo_locked(void) {
    char* j = memo_json_locked();
    bool ok = j && write_text(&k_memo_at, j, strlen(j)) == ESP_OK;
    free(j);
    return ok;
}

int ajie_todo_count(void) { lock(); load_locked(false); int n = s_todo_n; unlock(); return n; }

int ajie_todo_open_count(void) {
    lock();
    load_locked(false);
    int n = 0;
    for (int i = 0; i < s_todo_n; i++) n += !s_todo[i].done;
    unlock();
    return n;
}

bool ajie_todo_get(int i, aj_todo_t* out) {
    lock();
    load_locked(false);
    bool ok = i >= 0 && i < s_todo_n;
    if (ok) *out = s_todo[i];
    unlock();
    return ok;
}

bool ajie_todo_toggle(int i) {
    lock();
    load_locked(false);
    bool ok = i >= 0 && i < s_todo_n;
    if (ok) {
        s_todo[i].done = !s_todo[i].done;
        if (!(ok = save_todo_locked())) s_todo[i].done = !s_todo[i].done;
    }
    unlock();
    return ok;
}

bool ajie_todo_add(const char* text) {
    if (!text || !text[0] || strlen(text) >= AJ_TODO_TEXT) return false;
    lock();
    load_locked(false);
    bool ok = s_todo && s_todo_n < AJ_TODO_MAX;
    if (ok) {
        memset(&s_todo[s_todo_n], 0, sizeof(aj_todo_t));
        snprintf(s_todo[s_todo_n].text, AJ_TODO_TEXT, "%s", text);
        s_todo_n++;
        if (!(ok = save_todo_locked())) s_todo_n--;
    }
    unlock();
    return ok;
}

bool ajie_todo_remove(int i) {
    lock();
    load_locked(false);
    bool ok = i >= 0 && i < s_todo_n;
    if (ok) {
        memmove(&s_todo[i], &s_todo[i + 1], sizeof(aj_todo_t) * (size_t)(s_todo_n - i - 1));
        s_todo_n--;
        ok = save_todo_locked();
    }
    unlock();
    return ok;
}

int ajie_todo_clear_done(void) {
    lock();
    load_locked(false);
    int k = 0;
    for (int i = 0; i < s_todo_n; i++) if (!s_todo[i].done) s_todo[k++] = s_todo[i];
    const int removed = s_todo_n - k;
    s_todo_n = k;
    if (removed) save_todo_locked();
    unlock();
    return removed;
}

char* ajie_todo_to_json(void) {
    lock();
    load_locked(true);  // 网页每次拿最新的卡上内容 / The web page always reads the current card file
    char* j = todo_json_locked();
    unlock();
    return j;
}

esp_err_t ajie_todo_from_json(const char* json) {
    aj_todo_t* a = ps_alloc(sizeof(aj_todo_t) * AJ_TODO_MAX);
    if (!a) return ESP_ERR_NO_MEM;
    todo_list_t tl = { a, 0, AJ_TODO_MAX };
    if (!parse_items(json, strlen(json), todo_begin, todo_field, &tl)) { free(a); return ESP_ERR_INVALID_ARG; }
    lock();
    load_locked(false);
    esp_err_t err = ESP_ERR_NO_MEM;
    if (s_todo) {
        aj_todo_t* old = s_todo;
        const int old_n = s_todo_n;
        s_todo = a;
        s_todo_n = tl.n;
        if (save_todo_locked()) { err = ESP_OK; a = old; }
        else { s_todo = old; s_todo_n = old_n; err = ESP_FAIL; }
    }
    unlock();
    free(a);
    return err;
}

int ajie_memo_count(void) { lock(); load_locked(false); int n = s_memo_n; unlock(); return n; }

bool ajie_memo_get(int i, aj_memo_t* out) {
    lock();
    load_locked(false);
    bool ok = i >= 0 && i < s_memo_n;
    if (ok) *out = s_note[i];
    unlock();
    return ok;
}

bool ajie_memo_set_pinned(int i, bool on) {
    lock();
    load_locked(false);
    bool ok = i >= 0 && i < s_memo_n;
    if (ok) {
        s_note[i].pinned = on;
        memo_sort(s_note, s_memo_n);
        ok = save_memo_locked();
    }
    unlock();
    return ok;
}

bool ajie_memo_remove(int i) {
    lock();
    load_locked(false);
    bool ok = i >= 0 && i < s_memo_n;
    if (ok) {
        memmove(&s_note[i], &s_note[i + 1], sizeof(aj_memo_t) * (size_t)(s_memo_n - i - 1));
        s_memo_n--;
        ok = save_memo_locked();
    }
    unlock();
    return ok;
}

char* ajie_memo_to_json(void) {
    lock();
    load_locked(true);
    char* j = memo_json_locked();
    unlock();
    return j;
}

esp_err_t ajie_memo_from_json(const char* json) {
    aj_memo_t* a = ps_alloc(sizeof(aj_memo_t) * AJ_MEMO_MAX);
    if (!a) return ESP_ERR_NO_MEM;
    memo_list_t nl = { a, 0, AJ_MEMO_MAX };
    if (!parse_items(json, strlen(json), memo_begin, memo_field, &nl)) { free(a); return ESP_ERR_INVALID_ARG; }
    memo_sort(a, nl.n);
    lock();
    load_locked(false);
    esp_err_t err = ESP_ERR_NO_MEM;
    if (s_note) {
        aj_memo_t* old = s_note;
        const int old_n = s_memo_n;
        s_note = a;
        s_memo_n = nl.n;
        if (save_memo_locked()) { err = ESP_OK; a = old; }
        else { s_note = old; s_memo_n = old_n; err = ESP_FAIL; }
    }
    unlock();
    free(a);
    return err;
}
