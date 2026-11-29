/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 倒数日存储与计算。整表一个 NVS blob；所有读写在互斥锁内，NVS 写在锁内完成，写失败不改内存。
 * AJie countdown storage and math. One NVS blob for the whole list; all access holds the mutex, the
 * NVS write happens inside it, and a failed write leaves memory unchanged.
 */
#include "ajie_countdown.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_lunar.h"
#include "ajie_ui.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#define NS "ajcount"
#define KEY "list"
#define BLOB_VER 1

typedef struct {
    uint8_t ver;
    uint8_t n;
    uint8_t reserved[2];
    aj_count_entry_t e[AJ_COUNT_MAX];
} blob_t;

static blob_t s_list;
static bool s_loaded;
static uint32_t s_rev = 1;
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

// 调用方已持锁。/ Caller holds the lock.
static void load_locked(void) {
    if (s_loaded) return;
    s_loaded = true;
    memset(&s_list, 0, sizeof(s_list));
    s_list.ver = BLOB_VER;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    blob_t b;
    size_t n = sizeof(b);
    if (nvs_get_blob(h, KEY, &b, &n) == ESP_OK && n == sizeof(b) && b.ver == BLOB_VER && b.n <= AJ_COUNT_MAX) {
        int k = 0;
        for (int i = 0; i < b.n; i++) {
            b.e[i].name[AJ_COUNT_NAME_MAX] = 0;
            if (ajie_countdown_normalize(&b.e[i])) b.e[k++] = b.e[i];
        }
        b.n = (uint8_t)k;
        s_list = b;
    }
    nvs_close(h);
}

static esp_err_t save(const blob_t* b) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, KEY, b, sizeof(*b));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

// 保存成功才替换内存。/ Replace memory only after a successful save.
static esp_err_t commit_locked(const blob_t* b) {
    esp_err_t err = save(b);
    if (err != ESP_OK) return err;
    s_list = *b;
    s_rev++;
    return ESP_OK;
}

void ajie_countdown_init(void) {
    lock();
    load_locked();
    unlock();
}

int ajie_countdown_count(void) {
    lock();
    load_locked();
    int n = s_list.n;
    unlock();
    return n;
}

bool ajie_countdown_get(int index, aj_count_entry_t* out) {
    lock();
    load_locked();
    bool ok = index >= 0 && index < s_list.n;
    if (ok && out) *out = s_list.e[index];
    unlock();
    return ok;
}

uint32_t ajie_countdown_revision(void) {
    lock();
    uint32_t r = s_rev;
    unlock();
    return r;
}

/* ---- 校验 / Validation ---- */

static bool valid_solar(int y, int m, int d) {
    if (y < 1 || y > 9999 || m < 1 || m > 12 || d < 1) return false;
    int y2, m2, d2;
    ajie_civil_from_days(ajie_days_from_civil(y, m, d), &y2, &m2, &d2);
    return y2 == y && m2 == m && d2 == d;
}

// 截到不超过 max 字节的 UTF-8 字符边界。/ Cut to at most max bytes on a UTF-8 boundary.
static void utf8_cut(char* s, size_t max) {
    size_t n = strlen(s);
    if (n > max) {
        n = max;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
        s[n] = 0;
    }
    // 去掉结尾残缺的多字节字符。/ Drop a trailing incomplete multibyte character.
    size_t lead = n;
    while (lead > 0 && ((unsigned char)s[lead - 1] & 0xC0) == 0x80) lead--;
    if (lead == 0) return;
    unsigned char c = (unsigned char)s[lead - 1];
    size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (n - (lead - 1) < need) s[lead - 1] = 0;
}

bool ajie_countdown_normalize(aj_count_entry_t* e) {
    if (!e) return false;
    e->name[AJ_COUNT_NAME_MAX] = 0;
    utf8_cut(e->name, AJ_COUNT_NAME_MAX);
    // 去掉首尾空白。/ Trim surrounding spaces.
    size_t a = 0, n = strlen(e->name);
    while (a < n && (e->name[a] == ' ' || e->name[a] == '\t')) a++;
    while (n > a && (e->name[n - 1] == ' ' || e->name[n - 1] == '\t')) n--;
    memmove(e->name, e->name + a, n - a);
    e->name[n - a] = 0;
    if (!e->name[0]) return false;
    if (e->lunar) {
        if (e->month < 1 || e->month > 12 || e->day < 1 || e->day > 30) return false;
        if (!e->yearly) {
            if (e->year < AJ_LUNAR_MIN_YEAR || e->year > AJ_LUNAR_MAX_YEAR) return false;
            if (e->leap && ajie_lunar_leap_month(e->year) != e->month) e->leap = false;
            // 小月三十按廿九算。/ Day 30 of a short month becomes day 29.
            if (e->day > ajie_lunar_month_days(e->year, e->month, e->leap)) e->day = 29;
        } else {
            e->leap = false;
        }
        return true;
    }
    e->leap = false;
    if (e->yearly && e->month == 2 && e->day == 29) return e->year >= 1 && e->year <= 9999;
    return valid_solar(e->year, e->month, e->day);
}

/* ---- 计算 / Math ---- */

// 某公历年里的公历周年日；2 月 29 日在平年落到 28 日。/ Solar anniversary in year y; Feb 29 becomes Feb 28.
static int solar_in_year(int y, int m, int d) {
    if (m == 2 && d == 29 && !valid_solar(y, 2, 29)) d = 28;
    return ajie_days_from_civil(y, m, d);
}

// 农历 ly 年 m 月 d 日的天序号；小月三十取廿九；超出范围返回 INT32_MIN。
// Day number of lunar ly/m/d; day 30 of a short month becomes 29; INT32_MIN out of range.
static int lunar_in_year(int ly, int m, int d, bool leap) {
    if (ly < AJ_LUNAR_MIN_YEAR || ly > AJ_LUNAR_MAX_YEAR) return INT32_MIN;
    int md = ajie_lunar_month_days(ly, m, leap);
    if (!md) return INT32_MIN;
    if (d > md) d = md;
    int y, mm, dd;
    if (!ajie_lunar_to_solar(ly, m, d, leap, &y, &mm, &dd)) return INT32_MIN;
    return ajie_days_from_civil(y, mm, dd);
}

aj_count_eval_t ajie_countdown_eval_on(const aj_count_entry_t* e, int ty, int tm, int td) {
    aj_count_eval_t r = { 0 };
    if (!e || !valid_solar(ty, tm, td)) return r;
    const int today = ajie_days_from_civil(ty, tm, td);
    int target = INT32_MIN;
    if (!e->yearly) {
        if (e->lunar) target = lunar_in_year(e->year, e->month, e->day, e->leap);
        else if (valid_solar(e->year, e->month, e->day)) target = ajie_days_from_civil(e->year, e->month, e->day);
    } else if (!e->lunar) {
        target = solar_in_year(ty, e->month, e->day);
        int oy = ty;
        if (target < today) { target = solar_in_year(ty + 1, e->month, e->day); oy = ty + 1; }
        r.years = oy - e->year;
    } else {
        aj_lunar_t l;
        if (!ajie_lunar_from_solar(ty, tm, td, &l)) return r;
        for (int ly = l.year - 1; ly <= l.year + 1; ly++) {
            int t = lunar_in_year(ly, e->month, e->day, false);
            if (t != INT32_MIN && t >= today) { target = t; r.years = ly - e->year; break; }
        }
    }
    if (target == INT32_MIN) { r.years = 0; return r; }
    if (r.years < 0 || e->year < 1000) r.years = 0;
    ajie_civil_from_days(target, &r.y, &r.m, &r.d);
    r.kind = target >= today ? AJ_COUNT_UNTIL : AJ_COUNT_SINCE;
    r.days = target >= today ? target - today : today - target;
    return r;
}

aj_count_eval_t ajie_countdown_eval(const aj_count_entry_t* e) {
    int y, m, d, wd, h, mi;
    if (!aj_local_time(&y, &m, &d, &wd, &h, &mi)) return (aj_count_eval_t){ 0 };
    return ajie_countdown_eval_on(e, y, m, d);
}

int ajie_countdown_sorted(int* idx, int max) {
    aj_count_entry_t list[AJ_COUNT_MAX];
    lock();
    load_locked();
    int n = s_list.n;
    memcpy(list, s_list.e, sizeof(list));
    unlock();
    if (n > max) n = max;
    long key[AJ_COUNT_MAX];
    for (int i = 0; i < n; i++) {
        idx[i] = i;
        aj_count_eval_t r = ajie_countdown_eval(&list[i]);
        key[i] = r.kind == AJ_COUNT_UNTIL ? r.days : r.kind == AJ_COUNT_SINCE ? 1000000L + r.days : 3000000L + i;
    }
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && key[idx[j]] < key[idx[j - 1]]; j--) {
            int t = idx[j];
            idx[j] = idx[j - 1];
            idx[j - 1] = t;
        }
    return n;
}

void ajie_countdown_date_label(const aj_count_entry_t* e, char* out, int n) {
    if (!e || n <= 0) return;
    if (e->lunar) {
        // 借一年拼出农历月日名。/ Borrow a year to spell the lunar month and day.
        static const char* const mn[12] = { "正", "二", "三", "四", "五", "六", "七", "八", "九", "十", "冬", "腊" };
        static const char* const dg[10] = { "", "一", "二", "三", "四", "五", "六", "七", "八", "九" };
        char day[12];
        int d = e->day;
        if (d == 10) snprintf(day, sizeof(day), "初十");
        else if (d == 20) snprintf(day, sizeof(day), "二十");
        else if (d == 30) snprintf(day, sizeof(day), "三十");
        else snprintf(day, sizeof(day), "%s%s", d < 10 ? "初" : d < 20 ? "十" : "廿", dg[d % 10]);
        if (e->yearly) snprintf(out, (size_t)n, "每年农历%s%s月%s", e->leap ? "闰" : "", mn[e->month - 1], day);
        else snprintf(out, (size_t)n, "农历 %d %s%s月%s", e->year, e->leap ? "闰" : "", mn[e->month - 1], day);
        return;
    }
    if (e->yearly) snprintf(out, (size_t)n, "每年 %02d-%02d", e->month, e->day);
    else snprintf(out, (size_t)n, "%04d-%02d-%02d", e->year, e->month, e->day);
}

/* ---- 增删 / Add and delete ---- */

esp_err_t ajie_countdown_add(const aj_count_entry_t* in) {
    if (!in) return ESP_ERR_INVALID_ARG;
    aj_count_entry_t e = *in;
    if (!ajie_countdown_normalize(&e)) return ESP_ERR_INVALID_ARG;
    lock();
    load_locked();
    esp_err_t err = ESP_ERR_NO_MEM;
    if (s_list.n < AJ_COUNT_MAX) {
        blob_t b = s_list;
        b.e[b.n++] = e;
        err = commit_locked(&b);
    }
    unlock();
    return err;
}

esp_err_t ajie_countdown_delete(int index) {
    lock();
    load_locked();
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (index >= 0 && index < s_list.n) {
        blob_t b = s_list;
        memmove(&b.e[index], &b.e[index + 1], sizeof(b.e[0]) * (size_t)(b.n - index - 1));
        b.n--;
        memset(&b.e[b.n], 0, sizeof(b.e[0]));
        err = commit_locked(&b);
    }
    unlock();
    return err;
}

/* ---- JSON ---- */

char* ajie_countdown_to_json(void) {
    aj_count_entry_t list[AJ_COUNT_MAX];
    lock();
    load_locked();
    int n = s_list.n;
    memcpy(list, s_list.e, sizeof(list));
    unlock();
    cJSON* root = cJSON_CreateObject();
    cJSON* items = root ? cJSON_AddArrayToObject(root, "items") : NULL;
    if (!items) { cJSON_Delete(root); return NULL; }
    cJSON_AddNumberToObject(root, "max", AJ_COUNT_MAX);
    for (int i = 0; i < n; i++) {
        const aj_count_entry_t* e = &list[i];
        cJSON* o = cJSON_CreateObject();
        if (!o) { cJSON_Delete(root); return NULL; }
        cJSON_AddItemToArray(items, o);
        char date[16];
        snprintf(date, sizeof(date), "%04d-%02d-%02d", e->year, e->month, e->day);
        cJSON_AddStringToObject(o, "name", e->name);
        cJSON_AddStringToObject(o, "date", date);
        cJSON_AddBoolToObject(o, "lunar", e->lunar);
        cJSON_AddBoolToObject(o, "yearly", e->yearly);
        if (e->leap) cJSON_AddBoolToObject(o, "leap", true);
        // 只读的计算结果，导入时忽略。/ Read-only computed fields, ignored on import.
        aj_count_eval_t r = ajie_countdown_eval(e);
        cJSON_AddStringToObject(o, "state", r.kind == AJ_COUNT_UNTIL ? "until" : r.kind == AJ_COUNT_SINCE ? "since" : "unknown");
        if (r.kind != AJ_COUNT_UNKNOWN) {
            snprintf(date, sizeof(date), "%04d-%02d-%02d", r.y, r.m, r.d);
            cJSON_AddNumberToObject(o, "days", r.days);
            cJSON_AddStringToObject(o, "target", date);
        }
    }
    char* s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return s;
}

static bool parse_date(const char* s, int* y, int* m, int* d) {
    if (!s || strlen(s) != 10 || s[4] != '-' || s[7] != '-') return false;
    for (int i = 0; i < 10; i++)
        if (i != 4 && i != 7 && (s[i] < '0' || s[i] > '9')) return false;
    *y = atoi(s);
    *m = atoi(s + 5);
    *d = atoi(s + 8);
    return true;
}

static bool flag(const cJSON* o, const char* key, bool* out) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!v) { *out = false; return true; }
    if (!cJSON_IsBool(v)) return false;
    *out = cJSON_IsTrue(v);
    return true;
}

esp_err_t ajie_countdown_from_json(const char* json) {
    if (!json) return ESP_ERR_INVALID_ARG;
    cJSON* root = cJSON_Parse(json);
    if (!root) return ESP_ERR_INVALID_ARG;
    const cJSON* items = cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, "items");
    blob_t b = { .ver = BLOB_VER };
    bool ok = cJSON_IsArray(items) && cJSON_GetArraySize(items) <= AJ_COUNT_MAX;
    const cJSON* it;
    if (ok) {
        cJSON_ArrayForEach(it, items) {
            const cJSON* name = cJSON_GetObjectItemCaseSensitive(it, "name");
            const cJSON* date = cJSON_GetObjectItemCaseSensitive(it, "date");
            aj_count_entry_t e = { 0 };
            int y, m, d;
            if (!cJSON_IsObject(it) || !cJSON_IsString(name) || !cJSON_IsString(date) ||
                !parse_date(date->valuestring, &y, &m, &d) || !flag(it, "lunar", &e.lunar) ||
                !flag(it, "yearly", &e.yearly) || !flag(it, "leap", &e.leap)) {
                ok = false;
                break;
            }
            // 超长名称截到 24 字节内的字符边界。/ Long names are cut on a UTF-8 boundary within 24 bytes.
            strncpy(e.name, name->valuestring, AJ_COUNT_NAME_MAX);
            e.name[AJ_COUNT_NAME_MAX] = 0;
            e.year = (uint16_t)y;
            e.month = (uint8_t)m;
            e.day = (uint8_t)d;
            if (!ajie_countdown_normalize(&e)) { ok = false; break; }
            b.e[b.n++] = e;
        }
    }
    cJSON_Delete(root);
    if (!ok) return ESP_ERR_INVALID_ARG;
    lock();
    load_locked();
    esp_err_t err = commit_locked(&b);
    unlock();
    return err;
}
