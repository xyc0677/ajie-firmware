/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 日程提醒、夜间勿扰与定时开关机。见 ajie_alarm.h。
 * 提醒表放 PSRAM（约 0.9 KB），NVS 命名空间 "ajie_fx"：remind（表）、fxcfg（勿扰与定时）、rlast（上次检查到的分钟）。
 *
 * AJie reminders, DND and scheduled power. See ajie_alarm.h.
 * The list lives in PSRAM (about 0.9 KB); NVS namespace "ajie_fx": remind (list), fxcfg (DND and schedule),
 * rlast (the last minute checked).
 */
#include "ajie_alarm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_focus.h"
#include "ajie_prefs.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "read_pico_pmu.h"

#define NS "ajie_fx"
#define GRACE_MIN 30      ///< 错过多久内仍补响 / Late reminders still ring within this
#define OFF_GRACE_MIN 2   ///< 定时关机只在刚到点时触发 / Scheduled off fires only right at its time
#define BLOB_VER 1
#define ALARM_MAX_SEC 2678400u

typedef struct {
    uint8_t ver, n, rsv[2];
    aj_remind_t e[AJ_REMIND_MAX];
} blob_t;

typedef struct { int16_t dnd_s, dnd_e, off, on; } cfg_t;

static blob_t* s_list;
static bool s_loaded;
static cfg_t s_cfg = { -1, -1, -1, -1 };
static bool s_cfg_loaded;
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

// 运行时状态（只在主循环里用）。/ Runtime state (main loop only).
static bool s_started;
static int32_t s_last_min = -1;     ///< 已检查到的分钟 / Minutes already checked
static int64_t s_last_poll_ms;
static aj_alert_kind_t s_kind;
static char s_title[AJ_REMIND_TITLE];
static int32_t s_at;
static uint32_t s_rev;
static int32_t s_snooze_at = -1;
static char s_snooze_title[AJ_REMIND_TITLE];
static int32_t s_off_cancel_day = -1;
static bool s_woke, s_woke_fresh;

/* ---- 时间 / Time ---- */

bool ajie_fx_now(int64_t* local_sec) {
    if (!read_pico_pmu_ready()) return false;
    const pmu_snapshot_t* s = read_pico_pmu_get();
    if (!s->time_ok || !s->time_synced || s->unix_sec < 1700000000u) return false;
    // 快照只在 PMU 刷新时变，中间用本机计时器推算（与状态栏同法）。/ Advance the snapshot with the local timer (as the status bar).
    static uint32_t base_unix;
    static int64_t base_us;
    const int64_t now_us = esp_timer_get_time();
    if (s->unix_sec != base_unix) { base_unix = s->unix_sec; base_us = now_us; }
    *local_sec = (int64_t)base_unix + (now_us - base_us) / 1000000 + (int64_t)ajie_prefs_tz_offset_min() * 60;
    return true;
}

static bool now_min(int32_t* m) {
    int64_t t;
    if (!ajie_fx_now(&t)) return false;
    *m = (int32_t)(t / 60);
    return true;
}

static int32_t days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static void civil_from_days(int32_t z, int* y, int* m, int* d) {
    z += 719468;
    const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int32_t doe = z - era * 146097;
    const int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int32_t mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2));
}

/* ---- 存储 / Storage ---- */

static void lock(void) {
    if (!s_lock) {
        taskENTER_CRITICAL(&s_mux);
        if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
        taskEXIT_CRITICAL(&s_mux);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

// 调用方持锁。/ Caller holds the lock.
static bool load_locked(void) {
    if (s_loaded) return s_list != NULL;
    s_list = heap_caps_calloc(1, sizeof(blob_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_list) s_list = calloc(1, sizeof(blob_t));
    if (!s_list) return false;
    s_loaded = true;
    s_list->ver = BLOB_VER;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return true;
    size_t n = sizeof(blob_t);
    if (nvs_get_blob(h, "remind", s_list, &n) != ESP_OK || n != sizeof(blob_t) || s_list->ver != BLOB_VER ||
        s_list->n > AJ_REMIND_MAX) {
        memset(s_list, 0, sizeof(blob_t));
        s_list->ver = BLOB_VER;
    }
    for (int i = 0; i < s_list->n; i++) s_list->e[i].title[AJ_REMIND_TITLE - 1] = 0;
    nvs_close(h);
    return true;
}

static esp_err_t save_blob(const blob_t* b) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, "remind", b, sizeof(*b));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static void cfg_load(void) {
    if (s_cfg_loaded) return;
    s_cfg_loaded = true;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    cfg_t c;
    size_t n = sizeof(c);
    if (nvs_get_blob(h, "fxcfg", &c, &n) == ESP_OK && n == sizeof(c)) s_cfg = c;
    nvs_close(h);
}

static void cfg_save(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "fxcfg", &s_cfg, sizeof(s_cfg)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static void last_save(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "rlast", &s_last_min, sizeof(s_last_min)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static int32_t last_load(void) {
    int32_t v = -1;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return -1;
    size_t n = sizeof(v);
    if (nvs_get_blob(h, "rlast", &v, &n) != ESP_OK || n != sizeof(v)) v = -1;
    nvs_close(h);
    return v;
}

/* ---- 提醒表 / Reminder list ---- */

int ajie_remind_count(void) {
    lock();
    int n = load_locked() ? s_list->n : 0;
    unlock();
    return n;
}

bool ajie_remind_get(int i, aj_remind_t* out) {
    lock();
    bool ok = load_locked() && i >= 0 && i < s_list->n;
    if (ok) *out = s_list->e[i];
    unlock();
    return ok;
}

bool ajie_remind_set_on(int i, bool on) {
    lock();
    bool ok = load_locked() && i >= 0 && i < s_list->n;
    if (ok) {
        s_list->e[i].on = on ? 1 : 0;
        ok = save_blob(s_list) == ESP_OK;
    }
    unlock();
    return ok;
}

bool ajie_remind_remove(int i) {
    lock();
    bool ok = load_locked() && i >= 0 && i < s_list->n;
    if (ok) {
        memmove(&s_list->e[i], &s_list->e[i + 1], sizeof(aj_remind_t) * (size_t)(s_list->n - i - 1));
        s_list->n--;
        ok = save_blob(s_list) == ESP_OK;
    }
    unlock();
    return ok;
}

int32_t ajie_remind_next(const aj_remind_t* r, int32_t after) {
    if (r->at > after) return r->at;
    const int32_t step = r->repeat == AJ_REPEAT_DAILY ? 1440 : r->repeat == AJ_REPEAT_WEEKLY ? 10080 : 0;
    if (!step) return -1;
    return r->at + ((after - r->at) / step + 1) * step;
}

char* ajie_remind_to_json(void) {
    cJSON* root = cJSON_CreateObject();
    cJSON* a = cJSON_AddArrayToObject(root, "items");
    lock();
    if (load_locked()) {
        for (int i = 0; i < s_list->n; i++) {
            const aj_remind_t* r = &s_list->e[i];
            int y, m, d;
            civil_from_days(r->at / 1440, &y, &m, &d);
            char date[24], tm[16];
            snprintf(date, sizeof(date), "%04d-%02d-%02d", y, m, d);
            snprintf(tm, sizeof(tm), "%02d:%02d", (int)(r->at % 1440 / 60), (int)(r->at % 60));
            cJSON* o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "title", r->title);
            cJSON_AddStringToObject(o, "date", date);
            cJSON_AddStringToObject(o, "time", tm);
            cJSON_AddNumberToObject(o, "repeat", r->repeat);
            cJSON_AddBoolToObject(o, "on", r->on);
            cJSON_AddItemToArray(a, o);
        }
    }
    unlock();
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

esp_err_t ajie_remind_from_json(const char* json) {
    cJSON* root = cJSON_Parse(json);
    cJSON* items = cJSON_GetObjectItemCaseSensitive(root, "items");
    if (!cJSON_IsArray(items) || cJSON_GetArraySize(items) > AJ_REMIND_MAX) { cJSON_Delete(root); return ESP_ERR_INVALID_ARG; }
    blob_t* b = heap_caps_calloc(1, sizeof(blob_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!b) b = calloc(1, sizeof(blob_t));
    if (!b) { cJSON_Delete(root); return ESP_ERR_NO_MEM; }
    b->ver = BLOB_VER;
    esp_err_t err = ESP_OK;
    cJSON* it;
    cJSON_ArrayForEach(it, items) {
        cJSON* t = cJSON_GetObjectItemCaseSensitive(it, "title");
        cJSON* dt = cJSON_GetObjectItemCaseSensitive(it, "date");
        cJSON* tm = cJSON_GetObjectItemCaseSensitive(it, "time");
        cJSON* rp = cJSON_GetObjectItemCaseSensitive(it, "repeat");
        cJSON* on = cJSON_GetObjectItemCaseSensitive(it, "on");
        int y, mo, d, hh, mm;
        if (!cJSON_IsString(t) || !t->valuestring[0] || strlen(t->valuestring) >= AJ_REMIND_TITLE ||
            !cJSON_IsString(dt) || sscanf(dt->valuestring, "%4d-%2d-%2d", &y, &mo, &d) != 3 ||
            !cJSON_IsString(tm) || sscanf(tm->valuestring, "%2d:%2d", &hh, &mm) != 2 ||
            y < 2000 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 || hh < 0 || hh > 23 || mm < 0 || mm > 59 ||
            (rp && (!cJSON_IsNumber(rp) || rp->valueint < 0 || rp->valueint >= AJ_REPEAT_COUNT)) ||
            (on && !cJSON_IsBool(on))) { err = ESP_ERR_INVALID_ARG; break; }
        aj_remind_t* r = &b->e[b->n++];
        snprintf(r->title, sizeof(r->title), "%s", t->valuestring);
        r->repeat = (uint8_t)(rp ? rp->valueint : 0);
        r->on = on ? cJSON_IsTrue(on) : 1;
        r->at = days_from_civil(y, mo, d) * 1440 + hh * 60 + mm;
    }
    cJSON_Delete(root);
    if (err == ESP_OK) {
        lock();
        if (!load_locked()) err = ESP_ERR_NO_MEM;
        else if ((err = save_blob(b)) == ESP_OK) memcpy(s_list, b, sizeof(*b));
        unlock();
    }
    free(b);
    return err;
}

/* ---- 勿扰与定时开关机 / DND and schedule ---- */

int ajie_dnd_start(void) { cfg_load(); return s_cfg.dnd_s; }
int ajie_dnd_end(void) { cfg_load(); return s_cfg.dnd_e; }
int ajie_sched_off_min(void) { cfg_load(); return s_cfg.off; }
int ajie_sched_on_min(void) { cfg_load(); return s_cfg.on; }

// 一天中的分钟 m 是否落在 [s, e)（可跨午夜）。/ Whether minute-of-day m is in [s, e), possibly across midnight.
static bool in_window(int m, int s, int e) {
    if (s < 0 || e < 0 || s == e) return false;
    return s < e ? m >= s && m < e : m >= s || m < e;
}

static bool dnd_at(int32_t abs_min) {
    cfg_load();
    return in_window((int)(abs_min % 1440), s_cfg.dnd_s, s_cfg.dnd_e);
}

bool ajie_dnd_active(void) {
    int32_t m;
    return now_min(&m) && dnd_at(m);
}

bool ajie_sched_off_window(void) {
    int32_t m;
    cfg_load();
    return now_min(&m) && s_cfg.off >= 0 && in_window((int)(m % 1440), s_cfg.off, s_cfg.on >= 0 ? s_cfg.on : s_cfg.off + 480);
}

// 晚于 after 的下一次“每天 mod 分”。/ The next daily time-of-day `mod` after `after`.
static int32_t next_daily(int32_t after, int mod) {
    if (mod < 0) return -1;
    int32_t t = after - after % 1440 + mod;
    return t > after ? t : t + 1440;
}

/* ---- 选项表 / Option tables ---- */

static const uint8_t k_focus[] = { 15, 20, 25, 30, 35, 40, 45, 50, 60 };
static const uint8_t k_break[] = { 3, 5, 8, 10, 15 };
static const int16_t k_dnd[][2] = { { -1, -1 }, { 21 * 60, 7 * 60 }, { 22 * 60, 7 * 60 }, { 22 * 60 + 30, 7 * 60 + 30 },
                                    { 23 * 60, 7 * 60 }, { 23 * 60, 8 * 60 }, { 0, 7 * 60 } };
static const int16_t k_off[] = { -1, 21 * 60, 22 * 60, 22 * 60 + 30, 23 * 60, 23 * 60 + 30, 0, 60 };
static const int16_t k_on[] = { -1, 6 * 60, 6 * 60 + 30, 7 * 60, 7 * 60 + 30, 8 * 60, 8 * 60 + 30, 9 * 60 };
#define NOF(a) ((int)(sizeof(a) / sizeof(a[0])))

int ajie_fx_opt_count(aj_fx_opt_t k) {
    switch (k) {
        case AJ_FX_FOCUS: return NOF(k_focus);
        case AJ_FX_BREAK: return NOF(k_break);
        case AJ_FX_DND: return NOF(k_dnd);
        case AJ_FX_OFF: return NOF(k_off);
        case AJ_FX_ON: return NOF(k_on);
        default: return 0;
    }
}

static void hm(char* out, int n, int m) { snprintf(out, (size_t)n, "%02d:%02d", m / 60, m % 60); }

void ajie_fx_opt_label(aj_fx_opt_t k, int i, char* out, int n) {
    out[0] = 0;
    if (i < 0 || i >= ajie_fx_opt_count(k)) return;
    char a[12], b[12];
    switch (k) {
        case AJ_FX_FOCUS: snprintf(out, (size_t)n, "%d 分钟", k_focus[i]); break;
        case AJ_FX_BREAK: snprintf(out, (size_t)n, "%d 分钟", k_break[i]); break;
        case AJ_FX_DND:
            if (k_dnd[i][0] < 0) { snprintf(out, (size_t)n, "关闭"); break; }
            hm(a, sizeof(a), k_dnd[i][0]); hm(b, sizeof(b), k_dnd[i][1]);
            snprintf(out, (size_t)n, "%s-%s", a, b);
            break;
        case AJ_FX_OFF:
        case AJ_FX_ON: {
            const int v = k == AJ_FX_OFF ? k_off[i] : k_on[i];
            if (v < 0) snprintf(out, (size_t)n, "关闭");
            else hm(out, n, v);
            break;
        }
        default: break;
    }
}

int ajie_fx_opt_current(aj_fx_opt_t k) {
    cfg_load();
    for (int i = 0; i < ajie_fx_opt_count(k); i++) {
        switch (k) {
            case AJ_FX_FOCUS: if (k_focus[i] == ajie_focus_len_min()) return i; break;
            case AJ_FX_BREAK: if (k_break[i] == ajie_focus_break_min()) return i; break;
            case AJ_FX_DND:
                if (k_dnd[i][0] == s_cfg.dnd_s && (k_dnd[i][0] < 0 || k_dnd[i][1] == s_cfg.dnd_e)) return i;
                break;
            case AJ_FX_OFF: if (k_off[i] == s_cfg.off) return i; break;
            case AJ_FX_ON: if (k_on[i] == s_cfg.on) return i; break;
            default: break;
        }
    }
    return -1;
}

void ajie_fx_opt_set(aj_fx_opt_t k, int i) {
    if (i < 0 || i >= ajie_fx_opt_count(k)) return;
    cfg_load();
    switch (k) {
        case AJ_FX_FOCUS: ajie_focus_set_len(k_focus[i]); return;
        case AJ_FX_BREAK: ajie_focus_set_break(k_break[i]); return;
        case AJ_FX_DND: s_cfg.dnd_s = k_dnd[i][0]; s_cfg.dnd_e = k_dnd[i][1]; break;
        case AJ_FX_OFF: s_cfg.off = k_off[i]; break;
        case AJ_FX_ON: s_cfg.on = k_on[i]; break;
        default: return;
    }
    cfg_save();
}

/* ---- 运行时 / Runtime ---- */

static void raise_alert(aj_alert_kind_t kind, const char* title, int32_t at) {
    s_kind = kind;
    snprintf(s_title, sizeof(s_title), "%s", title);
    s_at = at;
    s_rev++;
    s_woke = s_woke_fresh;
    s_woke_fresh = false;
}

// 第一次有时间时初始化：上次检查点取 NVS（睡前写的），没有就从现在开始。
// First call with a valid clock: the checkpoint comes from NVS (written before sleep), else start now.
static void start(int32_t now) {
    s_started = true;
    const int32_t last = last_load();
    s_last_min = last > 0 && last <= now && now - last < 7 * 1440 ? last : now;
    // 开机原因是 PMU 闹钟：这次的提醒卡算“叫醒”。/ Booted by the PMU alarm: the next alert counts as a wake.
    if (read_pico_pmu_get()->wake_reason == 6) s_woke_fresh = true;
}

aj_alert_kind_t ajie_alarm_poll(void) {
    const int64_t ms = esp_timer_get_time() / 1000;
    if (s_last_poll_ms && ms - s_last_poll_ms < 1000) return s_kind;
    s_last_poll_ms = ms;
    int32_t now;
    if (!now_min(&now)) return s_kind;
    if (!s_started) start(now);
    if (now < s_last_min) s_last_min = now;  // 时钟往回调了 / The clock moved back
    if (now == s_last_min && s_snooze_at < 0) return s_kind;
    const int32_t last = s_last_min;
    // 稍后提醒。/ Snoozed alert.
    if (s_snooze_at >= 0 && now >= s_snooze_at) {
        s_snooze_at = -1;
        raise_alert(AJ_ALERT_REMIND, s_snooze_title, now);
    }
    // 最晚到点的一条提醒。/ The latest due reminder.
    int32_t best = -1;
    char title[AJ_REMIND_TITLE] = "";
    lock();
    if (load_locked()) {
        for (int i = 0; i < s_list->n; i++) {
            const aj_remind_t* r = &s_list->e[i];
            if (!r->on) continue;
            const int32_t occ = ajie_remind_next(r, last);
            if (occ < 0 || occ > now || now - occ > GRACE_MIN || occ <= best) continue;
            best = occ;
            snprintf(title, sizeof(title), "%s", r->title);
        }
    }
    unlock();
    if (best >= 0) raise_alert(AJ_ALERT_REMIND, title, best);
    // 定时关机：只在刚到点时触发，今天取消过就跳过。/ Scheduled off: only right at its time, unless cancelled today.
    cfg_load();
    if (s_cfg.off >= 0 && s_kind == AJ_ALERT_NONE) {
        const int32_t occ = next_daily(last, s_cfg.off);
        if (occ <= now && now - occ <= OFF_GRACE_MIN && s_off_cancel_day != occ / 1440)
            raise_alert(AJ_ALERT_POWEROFF, "定时关机", occ);
    }
    s_last_min = now;
    if (best >= 0) last_save();
    s_woke_fresh = false;  // 叫醒标记只对醒来后的第一轮有效 / The wake mark applies to the first pass only
    return s_kind;
}

aj_alert_kind_t ajie_alarm_pending(char* title, int n, int32_t* at_min, uint32_t* revision) {
    if (title && n > 0) snprintf(title, (size_t)n, "%s", s_title);
    if (at_min) *at_min = s_at;
    if (revision) *revision = s_rev;
    return s_kind;
}

void ajie_alarm_dismiss(void) {
    s_kind = AJ_ALERT_NONE;
    s_woke = false;
}

void ajie_alarm_snooze(int minutes) {
    int32_t now;
    if (s_kind == AJ_ALERT_REMIND && now_min(&now)) {
        s_snooze_at = now + minutes;
        snprintf(s_snooze_title, sizeof(s_snooze_title), "%s", s_title);
    }
    ajie_alarm_dismiss();
}

void ajie_alarm_cancel_poweroff(void) {
    if (s_kind == AJ_ALERT_POWEROFF) s_off_cancel_day = s_at / 1440;
    ajie_alarm_dismiss();
}

bool ajie_alarm_woke(void) { return s_woke; }
void ajie_alarm_note_wake(void) { s_woke_fresh = true; s_last_poll_ms = 0; }

// 晚于 now 的下一个事件（本地分钟）：开着且不在勿扰里的提醒、稍后提醒，可选定时关机与定时开机。
// The next event after `now`: enabled non-DND reminders, the snooze, optionally scheduled off and on.
static int32_t next_event(int32_t now, bool with_off, bool with_on) {
    int32_t best = -1;
#define TAKE(t) do { const int32_t t_ = (t); if (t_ > now && (best < 0 || t_ < best)) best = t_; } while (0)
    lock();
    if (load_locked()) {
        for (int i = 0; i < s_list->n; i++) {
            const aj_remind_t* r = &s_list->e[i];
            if (!r->on) continue;
            int32_t occ = ajie_remind_next(r, now);
            // 勿扰时段里的跳过，找下一次（最多看一周）。/ Skip occurrences inside DND, looking up to a week ahead.
            for (int k = 0; k < 8 && occ >= 0 && dnd_at(occ); k++) occ = ajie_remind_next(r, occ);
            if (occ >= 0 && !dnd_at(occ)) TAKE(occ);
        }
    }
    unlock();
    if (s_snooze_at >= 0) TAKE(s_snooze_at);
    cfg_load();
    if (with_off && s_cfg.off >= 0) TAKE(next_daily(now, s_cfg.off));
    if (with_on && s_cfg.on >= 0) TAKE(next_daily(now, s_cfg.on));
#undef TAKE
    return best;
}

uint64_t ajie_alarm_light_sleep_us(void) {
    int64_t t;
    if (!ajie_fx_now(&t)) return 0;
    const int32_t ev = next_event((int32_t)(t / 60), true, false);
    if (ev < 0) return 0;
    const int64_t sec = (int64_t)ev * 60 - t;
    return (uint64_t)(sec < 1 ? 1 : sec) * 1000000ULL;
}

void ajie_alarm_arm_host_sleep(bool power_off) {
    int64_t t;
    uint8_t p[5] = { 0 };
    if (ajie_fx_now(&t)) {
        const int32_t now = (int32_t)(t / 60);
        // 睡前记下检查点，醒来时补响这段时间里到点的提醒。/ Save the checkpoint so reminders due while asleep ring on wake.
        if (s_started) { s_last_min = now; last_save(); }
        const int32_t ev = next_event(now, false, power_off);
        if (ev >= 0) {
            int64_t sec = (int64_t)ev * 60 - t;
            if (sec < 10) sec = 10;
            if (sec <= (int64_t)ALARM_MAX_SEC) {
                p[0] = 1;  // 单次 / once
                p[1] = (uint8_t)sec; p[2] = (uint8_t)(sec >> 8); p[3] = (uint8_t)(sec >> 16); p[4] = (uint8_t)(sec >> 24);
            }
        }
    }
    // 没有事件也要写一次 0，清掉上一次留下的闹钟。/ Write mode 0 when there is nothing, clearing a stale alarm.
    if (read_pico_pmu_ready()) (void)read_pico_pmu_cmd(PMU_CMD_ALARM_SET, p, sizeof(p));
}

/* ---- 网页设置 / Web settings ---- */

void ajie_alarm_settings_items(void* items) {
    static const struct { aj_fx_opt_t k; const char* key; const char* label; } rows[] = {
        { AJ_FX_FOCUS, "fx_focus", "番茄专注时长" }, { AJ_FX_BREAK, "fx_break", "番茄休息时长" },
        { AJ_FX_DND, "fx_dnd", "夜间勿扰" }, { AJ_FX_OFF, "fx_off", "定时关机" }, { AJ_FX_ON, "fx_on", "定时开机" },
    };
    for (unsigned r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
        cJSON* o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "key", rows[r].key);
        cJSON_AddStringToObject(o, "label", rows[r].label);
        cJSON_AddStringToObject(o, "group", "效率");
        cJSON_AddStringToObject(o, "type", "enum");
        cJSON_AddNumberToObject(o, "value", ajie_fx_opt_current(rows[r].k));
        cJSON* opts = cJSON_AddArrayToObject(o, "options");
        for (int i = 0; i < ajie_fx_opt_count(rows[r].k); i++) {
            char l[24];
            ajie_fx_opt_label(rows[r].k, i, l, sizeof(l));
            cJSON* x = cJSON_CreateObject();
            cJSON_AddNumberToObject(x, "value", i);
            cJSON_AddStringToObject(x, "label", l);
            cJSON_AddItemToArray(opts, x);
        }
        cJSON_AddItemToArray((cJSON*)items, o);
    }
}

esp_err_t ajie_alarm_settings_apply(const void* root) {
    static const char* const keys[AJ_FX_COUNT] = { "fx_focus", "fx_break", "fx_dnd", "fx_off", "fx_on" };
    esp_err_t err = ESP_OK;
    for (int k = 0; k < AJ_FX_COUNT; k++) {
        cJSON* x = cJSON_GetObjectItem((const cJSON*)root, keys[k]);
        if (!x) continue;
        if (!cJSON_IsNumber(x) || x->valueint < 0 || x->valueint >= ajie_fx_opt_count((aj_fx_opt_t)k)) { err = ESP_ERR_INVALID_ARG; continue; }
        ajie_fx_opt_set((aj_fx_opt_t)k, x->valueint);
    }
    return err;
}
