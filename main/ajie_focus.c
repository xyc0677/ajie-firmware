/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 专注记录。见 ajie_focus.h。整份记录一个 NVS blob（约 130 字节），只在完成番茄或改时长时写。
 * AJie focus record. See ajie_focus.h. One NVS blob (about 130 bytes), written only when a pomodoro
 * finishes or a length changes.
 */
#include "ajie_focus.h"

#include <stdint.h>
#include <string.h>

#include "ajie_ui.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"

#define NS "ajie_fx"
#define KEY "focus"
#define VER 1

typedef struct {
    uint8_t ver, len, brk, rsv;
    int32_t last_day;               ///< 环最新一天（自 1970 起的本地日），-1 未知 / Newest ring day, -1 unknown
    uint16_t cnt[AJ_FOCUS_DAYS];
    uint16_t min[AJ_FOCUS_DAYS];
    uint32_t total_cnt, total_min;
} rec_t;

static rec_t s_r = { VER, 25, 5, 0, -1, { 0 }, { 0 }, 0, 0 };
static bool s_loaded;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static int32_t days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static int32_t today(void) {
    int y, mo, d, wd, h, mi;
    return aj_local_time(&y, &mo, &d, &wd, &h, &mi) ? days_from_civil(y, mo, d) : -1;
}

static void load(void) {
    if (s_loaded) return;
    s_loaded = true;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    rec_t r;
    size_t n = sizeof(r);
    if (nvs_get_blob(h, KEY, &r, &n) == ESP_OK && n == sizeof(r) && r.ver == VER &&
        r.len >= 15 && r.len <= 60 && r.brk >= 3 && r.brk <= 15) {
        taskENTER_CRITICAL(&s_mux);
        s_r = r;
        taskEXIT_CRITICAL(&s_mux);
    }
    nvs_close(h);
}

static void save(void) {
    rec_t r;
    taskENTER_CRITICAL(&s_mux);
    r = s_r;
    taskEXIT_CRITICAL(&s_mux);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, KEY, &r, sizeof(r)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

// 推进到今天：中间没记的日子清零。调用方持锁。/ Roll the ring to `day`, zeroing skipped days. Caller holds the lock.
static void roll_locked(int32_t day) {
    if (day < 0 || day <= s_r.last_day) return;
    const int32_t gap = day - s_r.last_day;
    if (s_r.last_day < 0 || gap >= AJ_FOCUS_DAYS) {
        memset(s_r.cnt, 0, sizeof(s_r.cnt));
        memset(s_r.min, 0, sizeof(s_r.min));
    } else {
        for (int32_t k = 1; k <= gap; k++) {
            s_r.cnt[(s_r.last_day + k) % AJ_FOCUS_DAYS] = 0;
            s_r.min[(s_r.last_day + k) % AJ_FOCUS_DAYS] = 0;
        }
    }
    s_r.last_day = day;
}

int ajie_focus_len_min(void) { load(); return s_r.len; }
int ajie_focus_break_min(void) { load(); return s_r.brk; }
int ajie_focus_long_min(void) {
    const int l = ajie_focus_break_min() * 3;
    return l < 15 ? 15 : l > 30 ? 30 : l;
}

bool ajie_focus_set_len(int m) {
    load();
    if (m < 15 || m > 60) return false;
    s_r.len = (uint8_t)m;
    save();
    return true;
}

bool ajie_focus_set_break(int m) {
    load();
    if (m < 3 || m > 15) return false;
    s_r.brk = (uint8_t)m;
    save();
    return true;
}

void ajie_focus_record(int minutes) {
    load();
    if (minutes < 0) minutes = 0;
    const int32_t day = today();
    taskENTER_CRITICAL(&s_mux);
    roll_locked(day);
    if (day >= 0) {
        const int i = day % AJ_FOCUS_DAYS;
        if (s_r.cnt[i] < 0xFFFF) s_r.cnt[i]++;
        s_r.min[i] = (uint16_t)(s_r.min[i] + minutes > 0xFFFF ? 0xFFFF : s_r.min[i] + minutes);
    }
    s_r.total_cnt++;
    s_r.total_min += (uint32_t)minutes;
    taskEXIT_CRITICAL(&s_mux);
    save();
}

// 第 back 天前的计数或分钟；超出环返回 0。/ Count or minutes `back` days ago; 0 outside the ring.
static int ring(int back, bool minutes) {
    load();
    const int32_t day = today();
    if (day < 0 || back < 0 || back >= AJ_FOCUS_DAYS) return 0;
    const int32_t want = day - back;
    int v = 0;
    taskENTER_CRITICAL(&s_mux);
    if (s_r.last_day >= 0 && want <= s_r.last_day && want > s_r.last_day - AJ_FOCUS_DAYS)
        v = minutes ? s_r.min[want % AJ_FOCUS_DAYS] : s_r.cnt[want % AJ_FOCUS_DAYS];
    taskEXIT_CRITICAL(&s_mux);
    return v;
}

int ajie_focus_today_count(void) { return ring(0, false); }
int ajie_focus_today_min(void) { return ring(0, true); }
int ajie_focus_day_min(int back) { return ring(back, true); }
int ajie_focus_week_min(void) {
    int s = 0;
    for (int i = 0; i < 7; i++) s += ring(i, true);
    return s;
}
int ajie_focus_total_count(void) { load(); return (int)s_r.total_cnt; }
int ajie_focus_total_min(void) { load(); return (int)s_r.total_min; }
