/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 记账本数据（见 ajie_ledger.h）。每次改动整份重写 CSV（先写 .tmp 再改名）。
 * AJie ledger data (see ajie_ledger.h). Every change rewrites the whole CSV (via .tmp and rename).
 */
#include "ajie_ledger.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_life.h"
#include "ajie_lunar.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define FILE_NAME "ledger.csv"

static const char* const k_cats[AJ_LEDGER_CATS] = {
    "餐饮", "交通", "购物", "日用", "娱乐", "住房", "医疗", "学习", "通讯", "其他",
};

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static aj_ledger_item_t* s_items;  // PSRAM，新的在前 / PSRAM, newest first
static int s_n;
static uint32_t s_next_id = 1;
static bool s_loaded;

static void lock(void) {
    if (!s_lock) {
        taskENTER_CRITICAL(&s_mux);
        if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
        taskEXIT_CRITICAL(&s_mux);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

const char* ajie_ledger_cat_name(int cat) { return k_cats[cat >= 0 && cat < AJ_LEDGER_CATS ? cat : AJ_LEDGER_CATS - 1]; }

static int cat_of(const char* s) {
    for (int i = 0; i < AJ_LEDGER_CATS; i++) if (!strcmp(s, k_cats[i])) return i;
    return AJ_LEDGER_CATS - 1;
}

static int cmp(const void* a, const void* b) {
    const aj_ledger_item_t* x = a, *y = b;
    if (x->day != y->day) return x->day > y->day ? -1 : 1;
    return x->id > y->id ? -1 : x->id < y->id ? 1 : 0;
}

// "YYYY-MM-DD" → 日序号，非法返回 false。/ Parse a date into a day number.
static bool parse_date(const char* s, int* day) {
    int y, m, d;
    if (!s || sscanf(s, "%4d-%2d-%2d", &y, &m, &d) != 3 || y < 2000 || y > 2100 || m < 1 || m > 12 || d < 1 || d > 31) return false;
    *day = ajie_days_from_civil(y, m, d);
    return true;
}

static void fmt_date(int day, char* out, size_t cap) {
    int y, m, d;
    ajie_civil_from_days(day, &y, &m, &d);
    snprintf(out, cap, "%04d-%02d-%02d", y, m, d);
}

// "12.5" → 1250 分。/ Parse a decimal amount into cents.
static bool parse_amount(const char* s, int32_t* cents) {
    if (!s) return false;
    double v = strtod(s, NULL);
    if (!(v > 0) || v > 10000000.0) return false;
    *cents = (int32_t)(v * 100 + 0.5);
    return *cents > 0;
}

// 读一个 CSV 字段（支持双引号转义），返回下一个字段起点。/ Read one CSV field (quoted fields supported).
static const char* field(const char* p, char* out, size_t cap) {
    size_t o = 0;
    if (*p == '"') {
        p++;
        while (*p && !(*p == '"' && p[1] != '"')) {
            if (*p == '"') p++;
            if (o + 1 < cap) out[o++] = *p;
            p++;
        }
        if (*p == '"') p++;
    } else {
        while (*p && *p != ',' && *p != '\n' && *p != '\r') { if (o + 1 < cap) out[o++] = *p; p++; }
    }
    out[o] = 0;
    if (*p == ',') p++;
    return p;
}

static bool ensure(void) {
    if (!s_items) {
        s_items = heap_caps_calloc(AJ_LEDGER_MAX, sizeof(aj_ledger_item_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_items) return false;
    }
    if (s_loaded) return true;
    if (!aj_life_card()) return false;
    s_loaded = true;
    s_n = 0;
    char* text = aj_life_read(FILE_NAME, NULL);
    if (!text) return true;
    char id[16], date[16], amt[24], cat[24];
    for (const char* line = text; *line && s_n < AJ_LEDGER_MAX;) {
        aj_ledger_item_t it = {0};
        const char* p = field(line, id, sizeof(id));
        p = field(p, date, sizeof(date));
        p = field(p, amt, sizeof(amt));
        p = field(p, cat, sizeof(cat));
        p = field(p, it.note, sizeof(it.note));
        int day;
        it.id = (uint32_t)strtoul(id, NULL, 10);
        if (it.id && parse_date(date, &day) && parse_amount(amt, &it.cents)) {
            it.day = day;
            it.cat = (uint8_t)cat_of(cat);
            s_items[s_n++] = it;
            if (it.id >= s_next_id) s_next_id = it.id + 1;
        }
        const char* nl = strchr(p, '\n');
        line = nl ? nl + 1 : p + strlen(p);
    }
    free(text);
    qsort(s_items, (size_t)s_n, sizeof(*s_items), cmp);
    return true;
}

static bool save(void) {
    const size_t cap = 64 + (size_t)s_n * (AJ_LEDGER_NOTE * 2 + 64);
    char* buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return false;
    size_t o = (size_t)snprintf(buf, cap, "id,date,amount,category,note\n");
    for (int i = s_n - 1; i >= 0 && o + 256 < cap; i--) {  // 文件里旧的在前 / Oldest first in the file
        const aj_ledger_item_t* it = &s_items[i];
        char date[16];
        fmt_date(it->day, date, sizeof(date));
        o += (size_t)snprintf(buf + o, cap - o, "%u,%s,%ld.%02ld,%s,\"", (unsigned)it->id, date,
                              (long)(it->cents / 100), (long)(it->cents % 100), k_cats[it->cat]);
        for (const char* s = it->note; *s && o + 4 < cap; s++) {
            if (*s == '\n' || *s == '\r') continue;
            if (*s == '"') buf[o++] = '"';
            buf[o++] = *s;
        }
        buf[o++] = '"';
        buf[o++] = '\n';
    }
    bool ok = aj_life_write(FILE_NAME, buf, o);
    free(buf);
    return ok;
}

bool ajie_ledger_ready(void) {
    lock();
    bool ok = ensure();
    unlock();
    return ok;
}

int ajie_ledger_count(void) {
    lock();
    int n = ensure() ? s_n : 0;
    unlock();
    return n;
}

bool ajie_ledger_at(int i, aj_ledger_item_t* out) {
    lock();
    bool ok = ensure() && i >= 0 && i < s_n;
    if (ok) *out = s_items[i];
    unlock();
    return ok;
}

esp_err_t ajie_ledger_add(int day, int32_t cents, int cat, const char* note) {
    if (cents <= 0 || cents > 1000000000) return ESP_ERR_INVALID_ARG;
    lock();
    esp_err_t err = ESP_OK;
    if (!ensure()) err = ESP_ERR_INVALID_STATE;
    else if (s_n >= AJ_LEDGER_MAX) err = ESP_ERR_NO_MEM;
    else {
        aj_ledger_item_t it = { .id = s_next_id++, .day = day, .cents = cents, .cat = (uint8_t)(cat >= 0 && cat < AJ_LEDGER_CATS ? cat : AJ_LEDGER_CATS - 1) };
        snprintf(it.note, sizeof(it.note), "%s", note ? note : "");
        s_items[s_n++] = it;
        qsort(s_items, (size_t)s_n, sizeof(*s_items), cmp);
        if (!save()) err = ESP_FAIL;
    }
    unlock();
    return err;
}

esp_err_t ajie_ledger_del(uint32_t id) {
    lock();
    esp_err_t err = ESP_ERR_NOT_FOUND;
    if (ensure())
        for (int i = 0; i < s_n; i++)
            if (s_items[i].id == id) {
                memmove(&s_items[i], &s_items[i + 1], sizeof(*s_items) * (size_t)(s_n - i - 1));
                s_n--;
                err = save() ? ESP_OK : ESP_FAIL;
                break;
            }
    unlock();
    return err;
}

int64_t ajie_ledger_month(int y, int m, int64_t sums[AJ_LEDGER_CATS], int* n) {
    const int first = ajie_days_from_civil(y, m, 1);
    const int next = m == 12 ? ajie_days_from_civil(y + 1, 1, 1) : ajie_days_from_civil(y, m + 1, 1);
    int64_t total = 0;
    int cnt = 0;
    if (sums) memset(sums, 0, sizeof(int64_t) * AJ_LEDGER_CATS);
    lock();
    if (ensure())
        for (int i = 0; i < s_n; i++) {
            if (s_items[i].day < first || s_items[i].day >= next) continue;
            total += s_items[i].cents;
            if (sums) sums[s_items[i].cat] += s_items[i].cents;
            cnt++;
        }
    unlock();
    if (n) *n = cnt;
    return total;
}

char* ajie_ledger_to_json(void) {
    lock();
    cJSON* root = cJSON_CreateObject();
    const bool ok = ensure();
    cJSON_AddBoolToObject(root, "card", ok);
    cJSON* cats = cJSON_AddArrayToObject(root, "cats");
    for (int i = 0; i < AJ_LEDGER_CATS; i++) cJSON_AddItemToArray(cats, cJSON_CreateString(k_cats[i]));
    cJSON* items = cJSON_AddArrayToObject(root, "items");
    for (int i = 0; ok && i < s_n; i++) {
        cJSON* o = cJSON_CreateObject();
        char date[16];
        fmt_date(s_items[i].day, date, sizeof(date));
        cJSON_AddNumberToObject(o, "id", s_items[i].id);
        cJSON_AddStringToObject(o, "date", date);
        cJSON_AddNumberToObject(o, "amount", s_items[i].cents / 100.0);
        cJSON_AddStringToObject(o, "cat", k_cats[s_items[i].cat]);
        cJSON_AddStringToObject(o, "note", s_items[i].note);
        cJSON_AddItemToArray(items, o);
    }
    unlock();
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

esp_err_t ajie_ledger_apply_json(const char* json) {
    cJSON* root = cJSON_Parse(json);
    if (!root) return ESP_ERR_INVALID_ARG;
    esp_err_t err = ESP_ERR_INVALID_ARG;
    cJSON* add = cJSON_GetObjectItem(root, "add"), *del = cJSON_GetObjectItem(root, "del");
    if (cJSON_IsObject(add)) {
        cJSON* date = cJSON_GetObjectItem(add, "date"), *amount = cJSON_GetObjectItem(add, "amount");
        cJSON* cat = cJSON_GetObjectItem(add, "cat"), *note = cJSON_GetObjectItem(add, "note");
        int day;
        int32_t cents = 0;
        char num[32] = "";
        if (cJSON_IsNumber(amount)) snprintf(num, sizeof(num), "%.2f", amount->valuedouble);
        else if (cJSON_IsString(amount)) snprintf(num, sizeof(num), "%s", amount->valuestring);
        if (cJSON_IsString(date) && parse_date(date->valuestring, &day) && parse_amount(num, &cents) &&
            (!note || (cJSON_IsString(note) && strlen(note->valuestring) < AJ_LEDGER_NOTE)))
            err = ajie_ledger_add(day, cents, cJSON_IsString(cat) ? cat_of(cat->valuestring) : AJ_LEDGER_CATS - 1,
                                  note ? note->valuestring : "");
    } else if (cJSON_IsNumber(del)) {
        err = ajie_ledger_del((uint32_t)del->valuedouble);
    }
    cJSON_Delete(root);
    return err;
}

void ajie_ledger_reload(void) {
    // AJie 多用户：换用户后下次用到时按新用户重新读。/ AJie users: reread for the new user on next use.
    s_loaded = false;
    s_n = 0;
}
