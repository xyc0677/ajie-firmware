/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 习惯打卡数据（见 ajie_habits.h）。历史按“第 0 格 = s_day0 那天”存，跨天时整体后移。
 * AJie habit data (see ajie_habits.h). History is kept with slot 0 = day s_day0 and shifted on a new day.
 */
#include "ajie_habits.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_life.h"
#include "ajie_lunar.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define FILE_NAME "habits.json"
#define NVS_KEY "habits"
#define NVS_DAYS 35
#define WEB_DAYS 35

static const aj_habit_preset_t k_presets[] = {
    { "喝水", 8 }, { "运动", 1 }, { "早睡", 1 }, { "阅读", 1 }, { "冥想", 1 }, { "早起", 1 },
    { "背单词", 1 }, { "散步", 1 }, { "吃水果", 1 }, { "不熬夜", 1 }, { "拉伸", 1 }, { "记账", 1 },
};

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_loaded;
static int s_n;
static aj_habit_t s_items[AJ_HABIT_MAX];
static uint8_t (*s_log)[AJ_HABIT_DAYS];  // PSRAM
static int s_day0 = -1;                   // s_log[i][0] 对应的日序号 / day number of slot 0

static void lock(void) {
    if (!s_lock) {
        taskENTER_CRITICAL(&s_mux);
        if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
        taskEXIT_CRITICAL(&s_mux);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

const aj_habit_preset_t* ajie_habit_presets(int* n) {
    *n = (int)(sizeof(k_presets) / sizeof(k_presets[0]));
    return k_presets;
}

static void parse(const char* text) {
    cJSON* root = cJSON_Parse(text);
    if (!root) return;
    cJSON* day = cJSON_GetObjectItem(root, "day");
    if (cJSON_IsNumber(day)) s_day0 = day->valueint;
    cJSON* items = cJSON_GetObjectItem(root, "items");
    s_n = 0;
    cJSON* it;
    cJSON_ArrayForEach(it, items) {
        if (s_n >= AJ_HABIT_MAX) break;
        cJSON* name = cJSON_GetObjectItem(it, "name"), *goal = cJSON_GetObjectItem(it, "goal");
        if (!cJSON_IsString(name) || !name->valuestring[0]) continue;
        snprintf(s_items[s_n].name, AJ_HABIT_NAME, "%s", name->valuestring);
        s_items[s_n].goal = (uint8_t)(cJSON_IsNumber(goal) && goal->valueint >= 1 && goal->valueint <= 20 ? goal->valueint : 1);
        memset(s_log[s_n], 0, AJ_HABIT_DAYS);
        int k = 0;
        cJSON* v;
        cJSON_ArrayForEach(v, cJSON_GetObjectItem(it, "log")) {
            if (k >= AJ_HABIT_DAYS) break;
            int x = cJSON_IsNumber(v) ? v->valueint : 0;
            s_log[s_n][k++] = (uint8_t)(x < 0 ? 0 : x > 99 ? 99 : x);
        }
        s_n++;
    }
    cJSON_Delete(root);
}

// 跨天：历史后移，今天落在第 0 格。/ New day: shift history so today is slot 0.
static void roll(void) {
    int today;
    if (!aj_life_today(&today)) return;
    if (s_day0 < 0) { s_day0 = today; return; }
    int d = today - s_day0;
    if (d <= 0) return;  // 时钟倒退不动历史 / A clock going back leaves history alone
    for (int i = 0; i < AJ_HABIT_MAX; i++) {
        if (d >= AJ_HABIT_DAYS) memset(s_log[i], 0, AJ_HABIT_DAYS);
        else { memmove(s_log[i] + d, s_log[i], (size_t)(AJ_HABIT_DAYS - d)); memset(s_log[i], 0, (size_t)d); }
    }
    s_day0 = today;
}

static bool ensure(void) {
    if (!s_log) {
        s_log = heap_caps_calloc(AJ_HABIT_MAX, AJ_HABIT_DAYS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_log) return false;
    }
    if (!s_loaded) {
        s_loaded = true;
        char* text = aj_life_read(FILE_NAME, NULL);
        if (!text) {
            size_t n = 0;
            if (aj_life_nvs_get(NVS_KEY, NULL, &n) && n > 0 && n < 8192) {
                text = malloc(n + 1);
                if (text && aj_life_nvs_get(NVS_KEY, text, &n)) text[n] = 0;
                else { free(text); text = NULL; }
            }
        }
        if (text) { parse(text); free(text); }
        if (!s_n) {
            static const int def[] = { 0, 3, 1 };  // 喝水、阅读、运动 / water, reading, exercise
            for (int i = 0; i < 3; i++) {
                snprintf(s_items[i].name, AJ_HABIT_NAME, "%s", k_presets[def[i]].name);
                s_items[i].goal = k_presets[def[i]].goal;
            }
            s_n = 3;
        }
    }
    roll();
    return true;
}

static char* build(int days, bool web) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "day", s_day0);
    cJSON* items = cJSON_AddArrayToObject(root, "items");
    for (int i = 0; i < s_n; i++) {
        cJSON* o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", s_items[i].name);
        cJSON_AddNumberToObject(o, "goal", s_items[i].goal);
        int last = days - 1;
        while (!web && last >= 0 && !s_log[i][last]) last--;
        cJSON* log = cJSON_AddArrayToObject(o, "log");
        for (int k = 0; k <= last; k++) cJSON_AddItemToArray(log, cJSON_CreateNumber(s_log[i][k]));
        cJSON_AddItemToArray(items, o);
    }
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

static void save(void) {
    char* text = build(AJ_HABIT_DAYS, false);
    if (!text) return;
    if (!aj_life_write(FILE_NAME, text, strlen(text))) {
        free(text);
        text = build(NVS_DAYS, false);
        if (text) aj_life_nvs_set(NVS_KEY, text, strlen(text));
    }
    free(text);
}

int ajie_habits_count(void) {
    lock();
    int n = ensure() ? s_n : 0;
    unlock();
    return n;
}

bool ajie_habits_get(int i, aj_habit_t* out) {
    lock();
    bool ok = ensure() && i >= 0 && i < s_n;
    if (ok) *out = s_items[i];
    unlock();
    return ok;
}

int ajie_habits_value(int i, int days_ago) {
    lock();
    int v = ensure() && i >= 0 && i < s_n && days_ago >= 0 && days_ago < AJ_HABIT_DAYS ? s_log[i][days_ago] : 0;
    unlock();
    return v;
}

bool ajie_habits_tap(int i, int delta) {
    int today;
    if (!aj_life_today(&today)) return false;
    lock();
    bool ok = ensure() && i >= 0 && i < s_n && s_day0 == today;
    if (ok) {
        int v = s_log[i][0] + delta, cap = s_items[i].goal * 2 > 99 ? 99 : s_items[i].goal * 2;
        if (s_items[i].goal == 1) cap = 1;
        s_log[i][0] = (uint8_t)(v < 0 ? 0 : v > cap ? cap : v);
        save();
    }
    unlock();
    return ok;
}

void ajie_habits_set_list(const aj_habit_t* list, int n) {
    if (n < 1 || n > AJ_HABIT_MAX) return;
    lock();
    if (ensure()) {
        uint8_t (*old)[AJ_HABIT_DAYS] = heap_caps_malloc(sizeof(uint8_t) * AJ_HABIT_MAX * AJ_HABIT_DAYS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        aj_habit_t prev[AJ_HABIT_MAX];
        const int pn = s_n;
        memcpy(prev, s_items, sizeof(prev));
        if (old) memcpy(old, s_log, sizeof(uint8_t) * AJ_HABIT_MAX * AJ_HABIT_DAYS);
        for (int i = 0; i < n; i++) {
            s_items[i] = list[i];
            if (s_items[i].goal < 1) s_items[i].goal = 1;
            if (s_items[i].goal > 20) s_items[i].goal = 20;
            memset(s_log[i], 0, AJ_HABIT_DAYS);
            for (int j = 0; old && j < pn; j++)
                if (!strcmp(prev[j].name, list[i].name)) { memcpy(s_log[i], old[j], AJ_HABIT_DAYS); break; }
        }
        s_n = n;
        free(old);
        save();
    }
    unlock();
}

static bool done_at(int i, int k) { return s_log[i][k] >= s_items[i].goal; }

int ajie_habits_streak(int i, int* best) {
    int cur = 0, b = 0;
    lock();
    if (ensure() && i >= 0 && i < s_n) {
        int k = done_at(i, 0) ? 0 : 1;
        while (k < AJ_HABIT_DAYS && done_at(i, k)) { cur++; k++; }
        for (int run = 0, k2 = AJ_HABIT_DAYS - 1; k2 >= 0; k2--) {
            run = done_at(i, k2) ? run + 1 : 0;
            if (run > b) b = run;
        }
    }
    unlock();
    if (best) *best = b;
    return cur;
}

int ajie_habits_month_rate(int i, int y, int m, int* done_days) {
    int today, done = 0, total = 0;
    if (done_days) *done_days = 0;
    if (!aj_life_today(&today)) return 0;
    lock();
    if (ensure() && i >= 0 && i < s_n) {
        const int first = ajie_days_from_civil(y, m, 1);
        const int next = m == 12 ? ajie_days_from_civil(y + 1, 1, 1) : ajie_days_from_civil(y, m + 1, 1);
        for (int d = first; d < next && d <= today; d++) {
            int k = s_day0 - d;
            total++;
            if (k >= 0 && k < AJ_HABIT_DAYS && done_at(i, k)) done++;
        }
    }
    unlock();
    if (done_days) *done_days = done;
    return total ? done * 100 / total : 0;
}

int ajie_habits_done_today(void) {
    int n = 0;
    lock();
    if (ensure()) for (int i = 0; i < s_n; i++) n += done_at(i, 0);
    unlock();
    return n;
}

char* ajie_habits_to_json(void) {
    lock();
    char* out = NULL;
    if (ensure()) {
        cJSON* root = cJSON_CreateObject();
        int today;
        cJSON_AddBoolToObject(root, "dated", aj_life_today(&today));
        cJSON_AddBoolToObject(root, "card", aj_life_card());
        cJSON* items = cJSON_AddArrayToObject(root, "items");
        for (int i = 0; i < s_n; i++) {
            cJSON* o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "name", s_items[i].name);
            cJSON_AddNumberToObject(o, "goal", s_items[i].goal);
            cJSON_AddNumberToObject(o, "today", s_log[i][0]);
            cJSON* log = cJSON_AddArrayToObject(o, "log");
            for (int k = 0; k < WEB_DAYS; k++) cJSON_AddItemToArray(log, cJSON_CreateNumber(s_log[i][k]));
            cJSON_AddItemToArray(items, o);
        }
        cJSON* pre = cJSON_AddArrayToObject(root, "presets");
        for (size_t i = 0; i < sizeof(k_presets) / sizeof(k_presets[0]); i++) {
            cJSON* o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "name", k_presets[i].name);
            cJSON_AddNumberToObject(o, "goal", k_presets[i].goal);
            cJSON_AddItemToArray(pre, o);
        }
        out = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
    }
    unlock();
    return out;
}

esp_err_t ajie_habits_from_json(const char* json) {
    cJSON* root = cJSON_Parse(json);
    if (!root) return ESP_ERR_INVALID_ARG;
    esp_err_t err = ESP_OK;
    cJSON* tap = cJSON_GetObjectItem(root, "tap");
    cJSON* items = cJSON_GetObjectItem(root, "items");
    if (cJSON_IsNumber(tap)) {
        cJSON* d = cJSON_GetObjectItem(root, "delta");
        if (!ajie_habits_tap(tap->valueint, cJSON_IsNumber(d) && d->valueint < 0 ? -1 : 1)) err = ESP_ERR_INVALID_STATE;
    } else if (cJSON_IsArray(items)) {
        aj_habit_t list[AJ_HABIT_MAX];
        int n = 0;
        cJSON* it;
        cJSON_ArrayForEach(it, items) {
            cJSON* name = cJSON_GetObjectItem(it, "name"), *goal = cJSON_GetObjectItem(it, "goal");
            if (n >= AJ_HABIT_MAX || !cJSON_IsString(name) || !name->valuestring[0] ||
                strlen(name->valuestring) >= AJ_HABIT_NAME) { err = ESP_ERR_INVALID_ARG; break; }
            snprintf(list[n].name, AJ_HABIT_NAME, "%s", name->valuestring);
            list[n].goal = (uint8_t)(cJSON_IsNumber(goal) && goal->valueint >= 1 && goal->valueint <= 20 ? goal->valueint : 1);
            n++;
        }
        if (err == ESP_OK && n >= 1) ajie_habits_set_list(list, n);
        else err = ESP_ERR_INVALID_ARG;
    } else err = ESP_ERR_INVALID_ARG;
    cJSON_Delete(root);
    return err;
}

void ajie_habits_reload(void) {
    // AJie 多用户：换用户后下次用到时按新用户重新读。/ AJie users: reread for the new user on next use.
    lock();
    s_loaded = false;
    s_n = 0;
    s_day0 = -1;
    if (s_log) memset(s_log, 0, (size_t)AJ_HABIT_MAX * AJ_HABIT_DAYS);
    unlock();
}
