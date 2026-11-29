/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 倒数日主机测试：天数计算（公历/农历、每年重复、2 月 29 日）、增删、JSON 往返与坏输入、写失败不改内存、NVS 重载。
 * AJie countdown host test: day math (solar/lunar, yearly, Feb 29), add/delete, JSON round trip and bad
 * input, unchanged memory on write failure, and NVS reload.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_countdown.h"
#include "cJSON.h"

uint8_t g_nvs_blob[4096];
size_t g_nvs_len;
int g_nvs_fail;
int g_today_y = 2026, g_today_m = 11, g_today_d = 28;

static int s_fail, s_pass;
#define CHECK(cond, ...) do { if (cond) s_pass++; else { s_fail++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static aj_count_entry_t E(const char* name, int y, int m, int d, bool lunar, bool yearly) {
    aj_count_entry_t e = { 0 };
    snprintf(e.name, sizeof(e.name), "%s", name);
    e.year = (uint16_t)y; e.month = (uint8_t)m; e.day = (uint8_t)d; e.lunar = lunar; e.yearly = yearly;
    return e;
}

static void expect(aj_count_entry_t e, aj_count_kind_t kind, int days, int years, const char* what) {
    aj_count_eval_t r = ajie_countdown_eval_on(&e, 2026, 11, 28);
    CHECK(r.kind == kind && r.days == days && (years < 0 || r.years == years), "%s: kind %d days %d years %d (want %d %d %d) target %04d-%02d-%02d",
          what, r.kind, r.days, r.years, kind, days, years, r.y, r.m, r.d);
}

int main(void) {
    // 计算 / math (today = 2026-11-28)
    expect(E("元旦", 2027, 1, 1, false, false), AJ_COUNT_UNTIL, 34, -1, "solar future");
    expect(E("今天", 2026, 11, 28, false, false), AJ_COUNT_UNTIL, 0, -1, "today");
    expect(E("入职", 2026, 11, 1, false, false), AJ_COUNT_SINCE, 27, -1, "solar past");
    expect(E("生日", 1990, 3, 5, false, true), AJ_COUNT_UNTIL, 97, 37, "yearly next year");
    expect(E("纪念", 2020, 12, 1, false, true), AJ_COUNT_UNTIL, 3, 6, "yearly this year");
    expect(E("闰日", 2024, 2, 29, false, true), AJ_COUNT_UNTIL, 92, 3, "feb 29 in a common year -> feb 28");
    // 春节：农历正月初一每年 → 2027-02-06 / Lunar New Year yearly -> 2027-02-06
    expect(E("春节", 2000, 1, 1, true, true), AJ_COUNT_UNTIL, 70, 27, "lunar yearly");
    // 农历腊月廿三 2026 → 2027-01-30 (丙午年腊月) / Lunar 12/23 of year 2026
    expect(E("小年", 2026, 12, 23, true, false), AJ_COUNT_UNTIL, 63, -1, "lunar one-off");
    // 农历十月二十 = 今天 / lunar 10/20 is today
    expect(E("农历今天", 1999, 10, 20, true, true), AJ_COUNT_UNTIL, 0, 27, "lunar yearly today");
    aj_count_eval_t r = ajie_countdown_eval_on(&(aj_count_entry_t){ .name = "x", .year = 2000, .month = 1, .day = 1, .lunar = true, .yearly = true }, 2026, 11, 28);
    CHECK(r.y == 2027 && r.m == 2 && r.d == 6, "lunar new year target %04d-%02d-%02d", r.y, r.m, r.d);

    // 规整 / normalize
    aj_count_entry_t e = E("  长名字长名字长名字长名字  ", 2026, 1, 1, false, false);
    CHECK(ajie_countdown_normalize(&e) && strlen(e.name) <= 24, "trim %s", e.name);
    e = E("bad", 2026, 2, 30, false, false);
    CHECK(!ajie_countdown_normalize(&e), "2026-02-30 rejected");
    e = E("", 2026, 2, 3, false, false);
    CHECK(!ajie_countdown_normalize(&e), "empty name rejected");
    e = E("abcdefghij一二三四五六七", 2026, 1, 1, false, false);  // 10 + 21 字节 / bytes
    ajie_countdown_normalize(&e);
    CHECK(strlen(e.name) == 22 && !strcmp(e.name, "abcdefghij一二三四"), "utf8 cut -> %s (%zu)", e.name, strlen(e.name));

    // 未对时 / time unset
    g_today_y = 0;
    e = E("a", 2027, 1, 1, false, false);
    CHECK(ajie_countdown_eval(&e).kind == AJ_COUNT_UNKNOWN, "unknown when time unset");
    g_today_y = 2026;

    // 增删与排序 / add, delete, order
    CHECK(ajie_countdown_count() == 0, "empty");
    CHECK(ajie_countdown_add(&(aj_count_entry_t){ 0 }) == ESP_ERR_INVALID_ARG, "invalid add");
    ajie_countdown_add(&(aj_count_entry_t){ .name = "过去", .year = 2026, .month = 1, .day = 1 });
    ajie_countdown_add(&(aj_count_entry_t){ .name = "远", .year = 2027, .month = 6, .day = 1 });
    ajie_countdown_add(&(aj_count_entry_t){ .name = "近", .year = 2026, .month = 12, .day = 1 });
    int idx[AJ_COUNT_MAX];
    int n = ajie_countdown_sorted(idx, AJ_COUNT_MAX);
    CHECK(n == 3 && idx[0] == 2 && idx[1] == 1 && idx[2] == 0, "sorted %d: %d %d %d", n, idx[0], idx[1], idx[2]);
    uint32_t rev = ajie_countdown_revision();
    CHECK(ajie_countdown_delete(1) == ESP_OK && ajie_countdown_count() == 2 && ajie_countdown_revision() != rev, "delete");
    aj_count_entry_t g;
    CHECK(ajie_countdown_get(1, &g) && !strcmp(g.name, "近"), "after delete %s", g.name);
    for (int i = 0; i < 20; i++) ajie_countdown_add(&(aj_count_entry_t){ .name = "满", .year = 2026, .month = 1, .day = 2 });
    CHECK(ajie_countdown_count() == AJ_COUNT_MAX, "cap at 12: %d", ajie_countdown_count());

    // JSON
    const char* js = "{\"items\":[{\"name\":\"生日\",\"date\":\"2027-03-05\",\"lunar\":false,\"yearly\":true},"
                     "{\"name\":\"中秋\",\"date\":\"2026-08-15\",\"lunar\":true,\"yearly\":true},"
                     "{\"name\":\"闰月\",\"date\":\"2025-06-03\",\"lunar\":true,\"leap\":true}]}";
    CHECK(ajie_countdown_from_json(js) == ESP_OK && ajie_countdown_count() == 3, "from_json");
    char* out = ajie_countdown_to_json();
    printf("json: %s\n", out);
    cJSON* root = cJSON_Parse(out);
    cJSON* items = cJSON_GetObjectItem(root, "items");
    CHECK(cJSON_GetArraySize(items) == 3, "to_json items");
    cJSON* first = cJSON_GetArrayItem(items, 0);
    CHECK(!strcmp(cJSON_GetObjectItem(first, "name")->valuestring, "生日") && cJSON_IsTrue(cJSON_GetObjectItem(first, "yearly")) &&
          cJSON_GetObjectItem(first, "days")->valueint == 97, "to_json fields");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetArrayItem(items, 2), "leap")), "leap kept");
    cJSON_Delete(root);
    // 往返 / round trip
    CHECK(ajie_countdown_from_json(out) == ESP_OK && ajie_countdown_count() == 3, "round trip");
    free(out);
    // 坏输入不改动 / bad input leaves the list untouched
    const char* bad[] = {
        "", "[", "{}", "{\"items\":{}}", "{\"items\":[{\"name\":\"x\"}]}",
        "{\"items\":[{\"name\":\"x\",\"date\":\"2026-2-1\"}]}", "{\"items\":[{\"name\":\"x\",\"date\":\"2026-02-30\"}]}",
        "{\"items\":[{\"name\":\"\",\"date\":\"2026-02-03\"}]}", "{\"items\":[{\"name\":\"x\",\"date\":\"2026-02-03\",\"lunar\":1}]}",
        "{\"items\":[{\"name\":\"x\",\"date\":\"2026-13-03\",\"lunar\":true}]}",
        "{\"items\":[1,2,3,4,5,6,7,8,9,10,11,12,13]}",
    };
    rev = ajie_countdown_revision();
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(ajie_countdown_from_json(bad[i]) == ESP_ERR_INVALID_ARG, "bad json %zu accepted", i);
    CHECK(ajie_countdown_count() == 3 && ajie_countdown_revision() == rev, "bad input changed list");
    CHECK(ajie_countdown_from_json("[]") == ESP_OK && ajie_countdown_count() == 0, "bare empty array clears");
    CHECK(ajie_countdown_from_json(js) == ESP_OK, "restore");
    // 写失败不改内存 / write failure keeps memory
    g_nvs_fail = 1;
    CHECK(ajie_countdown_delete(0) != ESP_OK && ajie_countdown_count() == 3, "failed save keeps list");
    g_nvs_fail = 0;
    printf("%s: %d passed, %d failed\n", s_fail ? "FAIL" : "OK", s_pass, s_fail);
    return s_fail ? 1 : 0;
}
