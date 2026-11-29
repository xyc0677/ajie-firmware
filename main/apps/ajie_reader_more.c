/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读二期偏好、转屏去抖与阅读计划，见 ajie_reader_more.h。
 * AJie reading phase 2 preferences, rotation debounce and reading plans; see ajie_reader_more.h.
 */
#include "ajie_reader_more.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_ui.h"
#include "ajie_userdata.h"
#include "nvs.h"

#define NS "ajread2"
#define PLAN_NS "ajplan"
static uint8_t s_vert, s_zh, s_gloss, s_rot, s_crtl, s_ccrop = 1;

static void put_u8(const char* key, uint8_t v) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, key, v);
    nvs_commit(h);
    nvs_close(h);
}
void aj_more_load(void) {
    s_vert = s_zh = s_gloss = s_rot = s_crtl = 0;  // 多用户：先回默认 / Multi-user: defaults first
    s_ccrop = 1;
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(h, "vt", &v) == ESP_OK) s_vert = v != 0;
    if (nvs_get_u8(h, "zh", &v) == ESP_OK && v < 3) s_zh = v;
    if (nvs_get_u8(h, "gs", &v) == ESP_OK) s_gloss = v != 0;
    if (nvs_get_u8(h, "rt", &v) == ESP_OK && v < AJ_RM_ROT_COUNT) s_rot = v;
    if (nvs_get_u8(h, "cr", &v) == ESP_OK) s_crtl = v != 0;
    if (nvs_get_u8(h, "cc", &v) == ESP_OK) s_ccrop = v != 0;
    nvs_close(h);
}
bool aj_more_vertical(void) { return s_vert; }
void aj_more_set_vertical(bool on) { s_vert = on; put_u8("vt", s_vert); }
int aj_more_zh(void) { return s_zh; }
void aj_more_cycle_zh(void) { s_zh = (uint8_t)((s_zh + 1) % 3); put_u8("zh", s_zh); }
bool aj_more_gloss(void) { return s_gloss; }
void aj_more_set_gloss(bool on) { s_gloss = on; put_u8("gs", s_gloss); }
int aj_more_rot(void) { return s_rot; }
void aj_more_cycle_rot(void) { s_rot = (uint8_t)((s_rot + 1) % AJ_RM_ROT_COUNT); put_u8("rt", s_rot); }
bool aj_more_comic_rtl(void) { return s_crtl; }
void aj_more_set_comic_rtl(bool on) { s_crtl = on; put_u8("cr", s_crtl); }
bool aj_more_comic_crop(void) { return s_ccrop; }
void aj_more_set_comic_crop(bool on) { s_ccrop = on; put_u8("cc", s_ccrop); }
const char* aj_more_rot_name(int rot) {
    static const char* const k[AJ_RM_ROT_COUNT] = { "竖屏", "横屏 90°", "倒置 180°", "横屏 270°", "自动" };
    return rot >= 0 && rot < AJ_RM_ROT_COUNT ? k[rot] : k[0];
}

/* ---- 转屏 / Rotation ---- */
int aj_orient_from_accel(int x, int y, int z) {
    const int ax = abs(x), ay = abs(y), az = abs(z);
    // 平放（重力主要在 Z）不判；主轴要占优（> 0.55 g 且比另一轴大 1.6 倍）才算。
    // Lying flat (gravity mostly on Z) decides nothing; the main axis must dominate (> 0.55 g and 1.6x the other).
    if (az > 800 || (ax < 550 && ay < 550)) return -1;
    if (ay * 10 >= ax * 16) return y < 0 ? 0 : 2;
    if (ax * 10 >= ay * 16) return x > 0 ? 1 : 3;
    return -1;
}
bool aj_orient_feed(aj_orient_t* o, int sample, int64_t now_ms, int hold_ms) {
    if (sample < 0 || sample == o->stable) { o->candidate = -1; return false; }
    if (sample != o->candidate) { o->candidate = sample; o->since_ms = now_ms; return false; }
    if (now_ms - o->since_ms < hold_ms) return false;
    o->stable = sample;
    o->candidate = -1;
    return true;
}

/* ---- 阅读计划 / Reading plan ---- */
typedef struct {
    uint16_t days;       ///< 计划总天数 / Planned days
    uint16_t end_day;    ///< 计划最后一天（日序）/ Last planned day (day number)
    uint16_t day;        ///< day_pct 对应的那天 / Day of day_pct
    uint8_t day_pct;     ///< 那天开始时的进度 / Progress when that day began
    uint8_t pad;
} plan_t;

static void plan_key(const char* path, char key[12]) {
    uint32_t h = 2166136261u;
    for (const char* p = path; *p; ++p) { h ^= (uint8_t)*p; h *= 16777619u; }
    snprintf(key, 12, "p%08lx", (unsigned long)h);
}
// 1970 年起的日序（本地日期，没对时返回 -1）。/ Day number since 1970 (local date; -1 without the clock).
static int today(void) {
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi) || y < 2020) return -1;
    // 公历日序（Howard Hinnant 算法）。/ Civil day number (Howard Hinnant's algorithm).
    y -= mo <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (unsigned)((153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int)doe - 719468;
}
static bool plan_get(const char* path, plan_t* p) {
    char key[12];
    plan_key(path, key);
    nvs_handle_t h;
    if (ajie_user_nvs_open_ext(PLAN_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = sizeof(*p);
    bool ok = nvs_get_blob(h, key, p, &n) == ESP_OK && n == sizeof(*p) && p->days;
    nvs_close(h);
    return ok;
}
static void plan_put(const char* path, const plan_t* p) {
    char key[12];
    plan_key(path, key);
    nvs_handle_t h;
    if (ajie_user_nvs_open_ext(PLAN_NS, NVS_READWRITE, &h) != ESP_OK) return;
    // 取消计划写一条 days=0（plan_get 当作没有）。/ Clearing writes days=0, which plan_get treats as none.
    const plan_t none = {0};
    nvs_set_blob(h, key, p ? p : &none, sizeof(*p));
    nvs_commit(h);
    nvs_close(h);
}
void aj_plan_forget(const char* path) {
    if (!path || !path[0]) return;
    char key[12];
    plan_key(path, key);
    nvs_handle_t h;
    if (ajie_user_nvs_open_ext(PLAN_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_erase_key(h, key) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}
void aj_plan_set(const char* path, int days, int pct) {
    if (!path || !path[0]) return;
    int t = today();
    if (days <= 0 || t < 0) { plan_put(path, NULL); return; }
    plan_t p = { (uint16_t)days, (uint16_t)(t + days - 1), (uint16_t)t, (uint8_t)pct, 0 };
    plan_put(path, &p);
}
int aj_plan_days(const char* path) {
    plan_t p;
    return path && plan_get(path, &p) ? p.days : 0;
}
int aj_plan_next_days(int days) {
    static const int k[] = { 0, 7, 14, 30, 60 };
    for (size_t i = 0; i + 1 < sizeof(k) / sizeof(k[0]); ++i) if (days == k[i]) return k[i + 1];
    return 0;
}
void aj_plan_calc(int day_start_pct, int days_left, int pct, aj_plan_today_t* out) {
    memset(out, 0, sizeof(*out));
    out->active = true;
    out->late = days_left <= 0;
    out->days_left = days_left > 0 ? days_left : 1;
    int remain = 100 - day_start_pct;
    if (remain < 0) remain = 0;
    out->goal_pct = (remain + out->days_left - 1) / out->days_left;
    if (out->goal_pct < 1 && remain > 0) out->goal_pct = 1;
    out->done_pct = pct - day_start_pct;
    if (out->done_pct < 0) out->done_pct = 0;
}
bool aj_plan_today(const char* path, int pct, aj_plan_today_t* out) {
    plan_t p;
    memset(out, 0, sizeof(*out));
    if (!path || !plan_get(path, &p)) return false;
    int t = today();
    if (t < 0) t = p.day;
    if (t != p.day) {
        // 新的一天：记下今天的起点。/ A new day: record today's starting point.
        p.day = (uint16_t)t;
        p.day_pct = (uint8_t)(pct < 0 ? 0 : pct > 100 ? 100 : pct);
        plan_put(path, &p);
    }
    aj_plan_calc(p.day_pct, (int)p.end_day - t + 1, pct, out);
    return true;
}
bool aj_plan_line(const char* path, int pct, char* buf, size_t n) {
    aj_plan_today_t t;
    if (!n || !aj_plan_today(path, pct, &t)) return false;
    if (pct >= 100) snprintf(buf, n, "计划完成");
    else if (t.done_pct >= t.goal_pct) snprintf(buf, n, "今日已达标 %d%%", t.done_pct);
    else if (t.late) snprintf(buf, n, "今日 %d/%d%% · 已超期", t.done_pct, t.goal_pct);
    else snprintf(buf, n, "今日 %d/%d%% · 剩 %d 天", t.done_pct, t.goal_pct, t.days_left);
    return true;
}
