/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 系统扩展核心：偏好、通知中心、全局截屏、夜间充电同步。说明见 ajie_sysx.h。
 * AJie system extras core: preferences, notification center, global screenshot, night charging sync. See ajie_sysx.h.
 */
#include "ajie_sysx.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_alarm.h"
#include "ajie_backup.h"
#include "ajie_common.h"
#include "ajie_guard.h"
#include "ajie_kosync.h"
#include "ajie_reader_extras.h"
#include "ajie_session.h"
#include "ajie_subs.h"
#include "ajie_sync_cfg.h"
#include "ajie_ui.h"
#include "ajie_update.h"
#include "ajie_user.h"
#include "ajie_userdata.h"
#include "ajie_usbmsc.h"
#include "app_registry.h"
#include "cJSON.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "read_pico_pmu.h"
#include "read_pico_sd.h"
#include "read_pico_transfer.h"

static const char* TAG = "ajie_sysx";

#define NS "ajsysx"
#define SHOT_DIR "/sdcard/screenshots"
#define CAL_HOST_MAX 64
#define CAL_PASS_MAX 64

/* ---- 偏好 / Preferences ---- */

typedef struct {
    uint8_t awake, pickup, shot, nsync;
    uint8_t ntiles;
    uint8_t tiles[AJ_TILE_MAX];
} prefs_t;

static const uint8_t k_default_tiles[] = { AJ_TILE_FULL, AJ_TILE_LOCK, AJ_TILE_SHELF, AJ_TILE_WEREAD, AJ_TILE_TRANSFER, AJ_TILE_SETTINGS };
static prefs_t s_p;
static int s_loaded_user = -1;

static void defaults(prefs_t* p) {
    memset(p, 0, sizeof(*p));
    p->pickup = AJ_PICKUP_MID;
    p->shot = 1;
    p->ntiles = sizeof(k_default_tiles);
    memcpy(p->tiles, k_default_tiles, sizeof(k_default_tiles));
}

static void load(void) {
    const int u = ajie_user_current();
    if (u == s_loaded_user) return;
    s_loaded_user = u;
    defaults(&s_p);
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    prefs_t p;
    size_t n = sizeof(p);
    if (nvs_get_blob(h, "p", &p, &n) == ESP_OK && n == sizeof(p)) {
        if (p.awake < AJ_AWAKE_COUNT) s_p.awake = p.awake;
        if (p.pickup < AJ_PICKUP_COUNT) s_p.pickup = p.pickup;
        s_p.shot = p.shot ? 1 : 0;
        if (p.nsync < AJ_NSYNC_COUNT) s_p.nsync = p.nsync;
        int k = 0;
        for (int i = 0; i < p.ntiles && i < AJ_TILE_MAX; i++) {
            bool dup = false;
            for (int j = 0; j < k; j++) dup |= s_p.tiles[j] == p.tiles[i];
            if (p.tiles[i] < AJ_TILE_COUNT && !dup) s_p.tiles[k++] = p.tiles[i];
        }
        if (k > 0) s_p.ntiles = (uint8_t)k;
    }
    nvs_close(h);
}

static void save(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "p", &s_p, sizeof(s_p));
    nvs_commit(h);
    nvs_close(h);
}

static void get_str(const char* key, char* out, size_t n) {
    if (!n) return;
    out[0] = 0;
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t len = n;
    if (nvs_get_str(h, key, out, &len) != ESP_OK) out[0] = 0;
    nvs_close(h);
}

static void set_str(const char* key, const char* v) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (v && v[0]) nvs_set_str(h, key, v);
    else nvs_erase_key(h, key);
    nvs_commit(h);
    nvs_close(h);
}

void ajie_sysx_reload(void) { s_loaded_user = -1; load(); }

aj_awake_t ajie_sysx_awake_mode(void) { load(); return (aj_awake_t)s_p.awake; }
void ajie_sysx_set_awake_mode(aj_awake_t m) { load(); if (m < AJ_AWAKE_COUNT) { s_p.awake = (uint8_t)m; save(); } }
const char* ajie_sysx_awake_name(aj_awake_t m) {
    static const char* const k[] = { "关", "充电时常亮", "始终常亮" };
    return m < AJ_AWAKE_COUNT ? k[m] : "";
}
aj_pickup_t ajie_sysx_pickup_level(void) { load(); return (aj_pickup_t)s_p.pickup; }
void ajie_sysx_set_pickup_level(aj_pickup_t l) { load(); if (l < AJ_PICKUP_COUNT) { s_p.pickup = (uint8_t)l; save(); } }
const char* ajie_sysx_pickup_name(aj_pickup_t l) {
    static const char* const k[] = { "高", "中", "低" };
    return l < AJ_PICKUP_COUNT ? k[l] : "";
}
void ajie_sysx_pickup_cfg(uint16_t* ths_mg, uint8_t* duration) {
    // 中档与原来的固定值一致（350 mg × 3）。/ Medium equals the former fixed values (350 mg x 3).
    static const uint16_t ths[] = { 220, 350, 520 };
    static const uint8_t dur[] = { 2, 3, 4 };
    const aj_pickup_t l = ajie_sysx_pickup_level();
    *ths_mg = ths[l];
    *duration = dur[l];
}
bool ajie_sysx_shot_gesture(void) { load(); return s_p.shot; }
void ajie_sysx_set_shot_gesture(bool on) { load(); s_p.shot = on; save(); }
aj_nsync_t ajie_sysx_nsync_mode(void) { load(); return (aj_nsync_t)s_p.nsync; }
void ajie_sysx_set_nsync_mode(aj_nsync_t m) { load(); if (m < AJ_NSYNC_COUNT) { s_p.nsync = (uint8_t)m; save(); } }
const char* ajie_sysx_nsync_name(aj_nsync_t m) {
    static const char* const k[] = { "关", "夜间充电时", "充电即同步" };
    return m < AJ_NSYNC_COUNT ? k[m] : "";
}

int ajie_sysx_tiles(uint8_t out[AJ_TILE_MAX]) {
    load();
    memcpy(out, s_p.tiles, AJ_TILE_MAX);
    return s_p.ntiles;
}
void ajie_sysx_set_tiles(const uint8_t* ids, int n) {
    load();
    if (n < 1 || n > AJ_TILE_MAX) return;
    memset(s_p.tiles, 0, sizeof(s_p.tiles));
    memcpy(s_p.tiles, ids, (size_t)n);
    s_p.ntiles = (uint8_t)n;
    save();
}
void ajie_sysx_tiles_reset(void) {
    load();
    s_p.ntiles = sizeof(k_default_tiles);
    memset(s_p.tiles, 0, sizeof(s_p.tiles));
    memcpy(s_p.tiles, k_default_tiles, sizeof(k_default_tiles));
    save();
}

void ajie_sysx_calibre_host(char* out, size_t n) { get_str("cal_host", out, n); }
void ajie_sysx_calibre_pass(char* out, size_t n) { get_str("cal_pass", out, n); }

/* ---- 通知 / Notifications ---- */

static aj_note_t* s_notes;  ///< 环形缓冲，在 PSRAM / Ring buffer in PSRAM
static int s_note_head, s_note_n, s_note_unread;
static portMUX_TYPE s_note_lock = portMUX_INITIALIZER_UNLOCKED;

void ajie_notify_post(aj_note_kind_t kind, const char* text) {
    if (!s_notes) s_notes = heap_caps_calloc(AJ_NOTE_MAX, sizeof(aj_note_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_notes || !text) return;
    aj_note_t n = { .kind = (uint8_t)kind, .hour = 0xFF, .min = 0xFF };
    int y, mo, d, wd, h, mi;
    if (aj_local_time(&y, &mo, &d, &wd, &h, &mi)) { n.hour = (uint8_t)h; n.min = (uint8_t)mi; }
    snprintf(n.text, sizeof(n.text), "%s", text);
    portENTER_CRITICAL(&s_note_lock);
    s_note_head = (s_note_head + 1) % AJ_NOTE_MAX;
    s_notes[s_note_head] = n;
    if (s_note_n < AJ_NOTE_MAX) s_note_n++;
    if (s_note_unread < AJ_NOTE_MAX) s_note_unread++;
    portEXIT_CRITICAL(&s_note_lock);
    ESP_LOGI(TAG, "note: %s", text);
}

int ajie_notify_count(void) { return s_note_n; }
int ajie_notify_unread(void) { return s_note_unread; }
void ajie_notify_mark_read(void) { s_note_unread = 0; }

bool ajie_notify_get(int i, aj_note_t* out) {
    if (!s_notes || i < 0) return false;
    bool ok = false;
    portENTER_CRITICAL(&s_note_lock);
    if (i < s_note_n) { *out = s_notes[(s_note_head - i + AJ_NOTE_MAX) % AJ_NOTE_MAX]; ok = true; }
    portEXIT_CRITICAL(&s_note_lock);
    return ok;
}

void ajie_notify_remove(int i) {
    if (!s_notes) return;
    portENTER_CRITICAL(&s_note_lock);
    if (i >= 0 && i < s_note_n) {
        // 把更旧的往新的方向挪一格。/ Shift the older entries one step toward the newer ones.
        for (int k = i; k < s_note_n - 1; k++)
            s_notes[(s_note_head - k + AJ_NOTE_MAX) % AJ_NOTE_MAX] = s_notes[(s_note_head - k - 1 + AJ_NOTE_MAX) % AJ_NOTE_MAX];
        s_note_n--;
        if (s_note_unread > s_note_n) s_note_unread = s_note_n;
    }
    portEXIT_CRITICAL(&s_note_lock);
}

void ajie_notify_clear(void) {
    portENTER_CRITICAL(&s_note_lock);
    s_note_n = s_note_unread = 0;
    portEXIT_CRITICAL(&s_note_lock);
}

const char* ajie_notify_kind_name(aj_note_kind_t k) {
    static const char* const n[] = { "消息", "提醒", "更新", "电量", "同步", "截屏", "传书" };
    return (unsigned)k < sizeof(n) / sizeof(n[0]) ? n[k] : "消息";
}

/* ---- 截屏 / Screenshot ---- */

static bool s_shot_pending;
static int64_t s_shot_due_ms;
static int64_t s_toast_clear_ms;  ///< 截屏提示条要在这个时刻擦掉 / Clear the screenshot bar at this time
static int s_shot_count = -1;

void ajie_sysx_request_shot(void) {
    s_shot_pending = true;
    s_shot_due_ms = 0;  // 第一次 tick 再定时 / Timed on the next tick
}

int ajie_sysx_shot_count(void) {
    if (s_shot_count >= 0) return s_shot_count;
    DIR* d = opendir(SHOT_DIR);
    int n = 0;
    if (d) {
        struct dirent* e;
        while ((e = readdir(d))) if (strstr(e->d_name, ".bmp")) n++;
        closedir(d);
    }
    return s_shot_count = n;
}

static bool sd_ready(void) {
    read_pico_sd_info_t info = {0};
    return read_pico_sd_get_info(&info) == ESP_OK && info.mounted;
}

// 截当前 framebuffer，底部提示条快刷，1.5 秒后整页重画擦掉。
// Capture the framebuffer, flash a bottom bar with a fast update, then redraw the page after 1.5 s.
static void take_shot(app_ctx_t* ctx) {
    char name[64] = "", msg[96];
    esp_err_t err = sd_ready() ? aj_rx_screenshot(ctx->fb, name, sizeof(name)) : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) {
        s_shot_count = -1;
        snprintf(msg, sizeof(msg), "已截屏：screenshots/%s", name);
        ajie_notify_post(AJ_NOTE_SHOT, msg);
    } else snprintf(msg, sizeof(msg), "%s", err == ESP_ERR_NOT_FOUND ? "截屏失败：没有可用的 TF 卡" : "截屏失败");
    ajie_toast_draw(ctx->fb, msg);
    const EpdRect r = { 0, AJ_H - 170, AJ_W, 120 };
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_DU, r));
    s_toast_clear_ms = ctx->now_ms + 1500;
}

/* ---- 夜间同步 / Night sync ---- */

typedef enum { NS_IDLE = 0, NS_CONNECTING, NS_RUNNING, NS_FINISHING } ns_state_t;
static struct {
    ns_state_t st;
    bool manual, own_session;
    int64_t since_ms, quiet_ms;
    uint32_t last_day, fail_day;
    int fails;
    bool subs_seen;
    volatile bool worker_done;
    volatile int kos, bk;  ///< -1 未做，>=0 结果 / -1 skipped, >= 0 result
    char status[200];
} s_ns;
static TaskHandle_t s_ns_task;

static uint32_t today(void) {
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) return 0;
    return (uint32_t)(y * 400 + mo * 32 + d);
}

static bool wifi_saved(void) {
    char ssid[33] = "";
    bool configured = false;
    return read_pico_transfer_get_saved_wifi(ssid, &configured) == ESP_OK && configured;
}

static void ns_worker(void* arg) {
    (void)arg;
    // KOReader：把离线攒下的进度推上去。/ KOReader: push progress queued while offline.
    if (ajie_kosync_enabled() && ajie_kosync_pending_count() > 0) s_ns.kos = ajie_kosync_flush_pending();
    // WebDAV 备份：配了地址才做。/ WebDAV backup, only when configured.
    aj_src_cfg_t* c = malloc(sizeof(*c));
    if (c && ajie_sync_cfg_get(AJ_SRC_DAV, c)) {
        char name[AJ_BACKUP_NAME_MAX];
        s_ns.bk = ajie_backup_to_dav(name, sizeof(name)) == ESP_OK ? 1 : 0;
    }
    free(c);
    s_ns.worker_done = true;
    s_ns_task = NULL;
    vTaskDelete(NULL);
}

static bool ns_start(bool manual) {
    if (s_ns.st != NS_IDLE) return false;
    if (!wifi_saved()) {
        if (manual) snprintf(s_ns.status, sizeof(s_ns.status), "还没有保存 Wi-Fi");
        return false;
    }
    s_ns.own_session = ajie_session_poll() == AJ_NET_OFF;
    const aj_net_state_t n = ajie_session_begin();
    if (n == AJ_NET_NO_WIFI || n == AJ_NET_FAILED) {
        if (s_ns.own_session) ajie_session_end();
        snprintf(s_ns.status, sizeof(s_ns.status), "联网失败");
        return false;
    }
    s_ns.manual = manual;
    s_ns.st = NS_CONNECTING;
    s_ns.since_ms = esp_timer_get_time() / 1000;
    s_ns.kos = s_ns.bk = -1;
    s_ns.worker_done = false;
    s_ns.subs_seen = false;
    snprintf(s_ns.status, sizeof(s_ns.status), "正在联网…");
    ESP_LOGI(TAG, "sync start (%s)", manual ? "manual" : "night");
    return true;
}

bool ajie_sysx_sync_now(void) { return ns_start(true); }
bool ajie_sysx_sync_running(void) { return s_ns.st != NS_IDLE; }
void ajie_sysx_sync_status(char* out, size_t n) { snprintf(out, n, "%s", s_ns.status[0] ? s_ns.status : "还没同步过"); }

static void ns_finish(bool ok, const char* why) {
    if (s_ns.own_session) ajie_session_end();
    char msg[160];
    if (!ok) snprintf(msg, sizeof(msg), "同步失败：%s", why);
    else {
        char ver[24] = "";
        const bool upd = ajie_update_available(ver, sizeof(ver));
        snprintf(msg, sizeof(msg), "同步完成：订阅%s · 进度%s · 备份%s%s%s", s_ns.subs_seen ? "已更新" : "无变化",
                 s_ns.kos < 0 ? "无待传" : s_ns.kos > 0 ? "已上传" : "失败", s_ns.bk < 0 ? "未配置" : s_ns.bk ? "成功" : "失败",
                 upd ? " · 新版本 " : "", upd ? ver : "");
    }
    if (ok) { s_ns.last_day = today(); s_ns.fails = 0; }
    else if (!s_ns.manual) { s_ns.fail_day = today(); s_ns.fails++; }
    int y, mo, d, wd, h, mi;
    if (aj_local_time(&y, &mo, &d, &wd, &h, &mi)) snprintf(s_ns.status, sizeof(s_ns.status), "%02d:%02d %s", h, mi, msg);
    else snprintf(s_ns.status, sizeof(s_ns.status), "%s", msg);
    ajie_notify_post(AJ_NOTE_SYNC, msg);
    s_ns.st = NS_IDLE;
}

static void ns_poll(int64_t now) {
    switch (s_ns.st) {
        case NS_IDLE: return;
        case NS_CONNECTING: {
            const aj_net_state_t n = ajie_session_poll();
            if (n == AJ_NET_READY) {
                // 联网会话就绪时已自动触发“订阅每日更新”和“检查更新”。/ Session readiness already kicked feeds and update checks.
                snprintf(s_ns.status, sizeof(s_ns.status), "正在同步…");
                s_ns.st = NS_RUNNING;
                if (xTaskCreatePinnedToCore(ns_worker, "ajie_nsync", 8192, NULL, 3, &s_ns_task, 1) != pdPASS) {
                    s_ns_task = NULL;
                    s_ns.worker_done = true;
                }
            } else if (n != AJ_NET_CONNECTING || now - s_ns.since_ms > 90000) ns_finish(false, "连不上 Wi-Fi");
            return;
        }
        case NS_RUNNING:
            ajie_session_poll();
            if (ajie_subs_busy()) s_ns.subs_seen = true;
            if (s_ns.worker_done) { s_ns.st = NS_FINISHING; s_ns.quiet_ms = now; }
            else if (now - s_ns.since_ms > 15 * 60000) ns_finish(false, "超时");
            return;
        case NS_FINISHING:
            ajie_session_poll();
            if (ajie_subs_busy()) s_ns.subs_seen = true;
            // 订阅和检查更新都停下 3 秒再收尾。/ Wrap up after feeds and the update check have been idle for 3 s.
            if (ajie_subs_busy() || ajie_update_busy()) s_ns.quiet_ms = now;
            if (now - s_ns.quiet_ms > 3000) ns_finish(true, NULL);
            else if (now - s_ns.since_ms > 15 * 60000) ns_finish(false, "超时");
            return;
    }
}

/* ---- 常亮 / Keep awake ---- */

static bool s_charging;

bool ajie_sysx_keep_awake(void) {
    if (s_ns.st != NS_IDLE) return true;
    switch (ajie_sysx_awake_mode()) {
        case AJ_AWAKE_ALWAYS: return true;
        case AJ_AWAKE_CHARGING: return s_charging;
        default: return false;
    }
}

/* ---- 主循环 / Main loop ---- */

extern const app_desc_t app_ajie_standby, app_ajie_panel;

void ajie_sysx_tick(app_ctx_t* ctx, const app_desc_t* current, bool menu_open) {
    static int64_t last_slow_ms, last_touch_ms, two_since_ms;
    static uint16_t two_x[2], two_y[2];
    static bool two_fired;
    static int last_pct = -1;
    static bool full_noted;
    static uint32_t alarm_rev;
    static bool alarm_init;
    static char upd_ver[24];
    const int64_t now = ctx->now_ms;
    static bool booted;
    if (!booted) { booted = true; ajie_usbmsc_boot_check(); }
    load();

    const cst836u_touch_t* t = ctx->touch;
    if (t && t->touched) last_touch_ms = now;

    // 提示条到时擦掉：整页重画当前页。/ Clear the screenshot bar by redrawing the current page.
    if (s_toast_clear_ms && now >= s_toast_clear_ms && !(t && t->touched)) {
        s_toast_clear_ms = 0;
        if (!menu_open) app_present(ctx, current, APP_REDRAW_PAGE);
    }

    // 双指按住不动 1.2 秒截屏。/ Two fingers held still for 1.2 s take a screenshot.
    if (s_p.shot && !menu_open && t && t->touched && t->count == 2 && t->points[0].active && t->points[1].active) {
        if (!two_since_ms) {
            two_since_ms = now;
            two_fired = false;
            for (int i = 0; i < 2; i++) { two_x[i] = t->points[i].x; two_y[i] = t->points[i].y; }
        } else if (!two_fired) {
            bool moved = false;
            for (int i = 0; i < 2; i++)
                moved |= abs((int)t->points[i].x - two_x[i]) > 40 || abs((int)t->points[i].y - two_y[i]) > 40;
            if (moved) two_since_ms = 0;
            else if (now - two_since_ms >= 1200) { two_fired = true; take_shot(ctx); }
        }
    } else if (!(t && t->touched)) two_since_ms = 0;

    // 面板 / 电源菜单请求的截屏：等回到原页、画好之后再截。/ Panel / power-menu shots: wait until back on the page.
    if (s_shot_pending && !menu_open && current != &app_ajie_panel && current != &app_ajie_power) {
        if (!s_shot_due_ms) s_shot_due_ms = now + 400;
        else if (now >= s_shot_due_ms && !(t && t->touched)) { s_shot_pending = false; take_shot(ctx); }
    }

    ns_poll(now);

    if (now - last_slow_ms < 1000) return;
    last_slow_ms = now;

    // 电量：低电量与充满。/ Battery: low and full.
    // 接着电源 = 充电中或已充满（PMU 推断）。/ Plugged in = charging or inferred full.
    bool chg = false;
    const int pct = aj_battery_percent(&chg);
    const uint8_t cs = read_pico_pmu_ready() ? read_pico_pmu_get()->charge_state : PMU_CHARGE_UNKNOWN;
    const bool full = cs == PMU_CHARGE_FULL_INFERRED;
    chg = chg || full;
    s_charging = chg;
    if (pct >= 0) {
        char m[64];
        if (!chg && last_pct > 20 && pct <= 20) { snprintf(m, sizeof(m), "电量 %d%%，请及时充电", pct); ajie_notify_post(AJ_NOTE_BATTERY, m); }
        else if (!chg && last_pct > 10 && pct <= 10) { snprintf(m, sizeof(m), "电量只剩 %d%%", pct); ajie_notify_post(AJ_NOTE_BATTERY, m); }
        if (chg && (full || pct >= 100) && !full_noted) { full_noted = true; ajie_notify_post(AJ_NOTE_BATTERY, "已充满，可以拔掉电源"); }
        if (!chg) full_noted = false;
        last_pct = pct;
    }

    // 提醒：到点的提醒卡同时记一条。/ Reminders: a due reminder also lands in the list.
    {
        char title[64] = "";
        int32_t at = 0;
        uint32_t rev = 0;
        const aj_alert_kind_t k = ajie_alarm_pending(title, sizeof(title), &at, &rev);
        if (k != AJ_ALERT_NONE && (!alarm_init || rev != alarm_rev)) {
            char m[96];
            if (k == AJ_ALERT_REMIND) snprintf(m, sizeof(m), "提醒：%s", title[0] ? title : "到点了");
            else snprintf(m, sizeof(m), "定时关机即将开始");
            ajie_notify_post(AJ_NOTE_REMIND, m);
        }
        alarm_rev = rev;
        alarm_init = true;
    }

    // 新版本。/ New firmware.
    {
        char v[24] = "";
        if (ajie_update_available(v, sizeof(v)) && strcmp(v, upd_ver)) {
            snprintf(upd_ver, sizeof(upd_ver), "%s", v);
            char m[96];
            snprintf(m, sizeof(m), "发现新版本 %s，在「设置 · 固件更新」安装", v);
            ajie_notify_post(AJ_NOTE_UPDATE, m);
        }
    }

    // 夜间充电同步：充电 + 时段 + 今天没跑过 + 停在首页/待机页一分钟没碰。
    // Night sync: charging + window + not done today + idle on home/standby for a minute.
    const aj_nsync_t mode = (aj_nsync_t)s_p.nsync;
    if (mode != AJ_NSYNC_OFF && s_ns.st == NS_IDLE && chg && !ajie_guard_kid_on() && !menu_open &&
        (current == app_home_page() || current == &app_ajie_standby) && now - last_touch_ms > 60000) {
        const uint32_t d = today();
        int y, mo, dd, wd, h, mi;
        const bool timed = aj_local_time(&y, &mo, &dd, &wd, &h, &mi);
        const bool window = mode == AJ_NSYNC_CHARGING || (timed && h >= 1 && h < 6);
        static int64_t last_try_ms;
        // 失败最多每天试三次、每 30 分钟一次。/ After failures: at most three tries a day, 30 minutes apart.
        const bool retry_ok = s_ns.fail_day != d || (s_ns.fails < 3 && now - last_try_ms > 30 * 60000);
        if (d && timed && window && s_ns.last_day != d && retry_ok && wifi_saved()) {
            if (s_ns.fail_day != d) s_ns.fails = 0;
            last_try_ms = now;
            ns_start(false);
        }
    }
}

/* ---- 传书网页 / Web page ---- */

static cJSON* item(cJSON* arr, const char* key, const char* label, const char* type) {
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "key", key);
    cJSON_AddStringToObject(o, "label", label);
    cJSON_AddStringToObject(o, "group", "系统功能");
    cJSON_AddStringToObject(o, "type", type);
    cJSON_AddItemToArray(arr, o);
    return o;
}

static void options(cJSON* o, int value, int n, const char* (*name)(int)) {
    cJSON_AddNumberToObject(o, "value", value);
    cJSON* opts = cJSON_AddArrayToObject(o, "options");
    for (int i = 0; i < n; i++) {
        cJSON* x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "value", i);
        cJSON_AddStringToObject(x, "label", name(i));
        cJSON_AddItemToArray(opts, x);
    }
}
static const char* awake_n(int i) { return ajie_sysx_awake_name((aj_awake_t)i); }
static const char* pickup_n(int i) { return ajie_sysx_pickup_name((aj_pickup_t)i); }
static const char* nsync_n(int i) { return ajie_sysx_nsync_name((aj_nsync_t)i); }

void ajie_sysx_settings_items(void* items) {
    cJSON* a = items;
    load();
    options(item(a, "sx_awake", "屏幕常亮", "enum"), s_p.awake, AJ_AWAKE_COUNT, awake_n);
    options(item(a, "sx_pickup", "拿起唤醒灵敏度", "enum"), s_p.pickup, AJ_PICKUP_COUNT, pickup_n);
    cJSON_AddBoolToObject(item(a, "sx_shot", "双指长按截屏", "bool"), "value", s_p.shot);
    options(item(a, "sx_nsync", "夜间充电同步", "enum"), s_p.nsync, AJ_NSYNC_COUNT, nsync_n);
    char v[CAL_PASS_MAX + 1];
    ajie_sysx_calibre_host(v, sizeof(v));
    cJSON* h = item(a, "sx_cal_host", "Calibre 地址（留空自动发现）", "text");
    cJSON_AddStringToObject(h, "value", v);
    cJSON_AddStringToObject(h, "placeholder", "例如 192.168.1.20:9090");
    cJSON_AddNumberToObject(h, "maxlength", CAL_HOST_MAX);
    ajie_sysx_calibre_pass(v, sizeof(v));
    cJSON* p = item(a, "sx_cal_pass", "Calibre 无线设备密码", "text");
    cJSON_AddStringToObject(p, "value", "");
    cJSON_AddStringToObject(p, "placeholder", v[0] ? "已设置，重新输入可修改" : "未设置");
    cJSON_AddNumberToObject(p, "maxlength", CAL_PASS_MAX);
    cJSON_AddBoolToObject(p, "secret", true);
}

static bool host_ok(const char* s) {
    if (strlen(s) > CAL_HOST_MAX) return false;
    for (const char* p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == ':' || *p == '-'))
            return false;
    return true;
}

int ajie_sysx_settings_apply(const void* root_v) {
    const cJSON* root = root_v;
    int err = ESP_OK;
    const cJSON* x;
    load();
    if ((x = cJSON_GetObjectItem(root, "sx_awake")) && cJSON_IsNumber(x)) {
        if (x->valueint < 0 || x->valueint >= AJ_AWAKE_COUNT) err = ESP_ERR_INVALID_ARG;
        else ajie_sysx_set_awake_mode((aj_awake_t)x->valueint);
    }
    if ((x = cJSON_GetObjectItem(root, "sx_pickup")) && cJSON_IsNumber(x)) {
        if (x->valueint < 0 || x->valueint >= AJ_PICKUP_COUNT) err = ESP_ERR_INVALID_ARG;
        else ajie_sysx_set_pickup_level((aj_pickup_t)x->valueint);
    }
    if ((x = cJSON_GetObjectItem(root, "sx_shot")) && cJSON_IsBool(x)) ajie_sysx_set_shot_gesture(cJSON_IsTrue(x));
    if ((x = cJSON_GetObjectItem(root, "sx_nsync")) && cJSON_IsNumber(x)) {
        if (x->valueint < 0 || x->valueint >= AJ_NSYNC_COUNT) err = ESP_ERR_INVALID_ARG;
        else ajie_sysx_set_nsync_mode((aj_nsync_t)x->valueint);
    }
    if ((x = cJSON_GetObjectItem(root, "sx_cal_host")) && cJSON_IsString(x)) {
        if (!host_ok(x->valuestring)) err = ESP_ERR_INVALID_ARG;
        else set_str("cal_host", x->valuestring);
    }
    if ((x = cJSON_GetObjectItem(root, "sx_cal_pass")) && cJSON_IsString(x)) {
        if (strlen(x->valuestring) > CAL_PASS_MAX) err = ESP_ERR_INVALID_ARG;
        else set_str("cal_pass", x->valuestring);
    }
    return err;
}

// 截屏文件名 ↔ 网页键：ajie-20261129-120102.bmp ↔ shot_20261129_120102。
// Screenshot file name <-> web key.
static bool key_to_path(const char* key, char* path, size_t n) {
    if (strncmp(key, "shot_", 5) || !key[5]) return false;
    char stem[32];
    snprintf(stem, sizeof(stem), "%s", key + 5);
    for (char* p = stem; *p; p++) {
        if (*p == '_') *p = '-';
        else if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z'))) return false;
    }
    snprintf(path, n, SHOT_DIR "/ajie-%s.bmp", stem);
    return true;
}

static void name_to_key(const char* name, char* key, size_t n) {
    // name 形如 ajie-XXXX.bmp。/ name looks like ajie-XXXX.bmp.
    const char* s = strncmp(name, "ajie-", 5) ? name : name + 5;
    size_t k = (size_t)snprintf(key, n, "shot_");
    for (; *s && *s != '.' && k + 1 < n; s++) key[k++] = *s == '-' ? '_' : *s;
    key[k] = 0;
}

static char* b64_file(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 2 * 1024 * 1024) { fclose(f); return NULL; }
    const size_t out_n = 16 + ((size_t)len + 2) / 3 * 4 + 4;
    char* out = heap_caps_malloc(out_n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t* buf = heap_caps_malloc(3 * 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out || !buf) { free(out); free(buf); fclose(f); return NULL; }
    static const char tb[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = (size_t)snprintf(out, out_n, "{\"b64\":\"");
    size_t got;
    while ((got = fread(buf, 1, 3 * 1024, f)) > 0) {
        for (size_t i = 0; i < got; i += 3) {
            const uint32_t v = (uint32_t)buf[i] << 16 | (i + 1 < got ? (uint32_t)buf[i + 1] << 8 : 0) | (i + 2 < got ? buf[i + 2] : 0);
            out[o++] = tb[(v >> 18) & 63];
            out[o++] = tb[(v >> 12) & 63];
            out[o++] = i + 1 < got ? tb[(v >> 6) & 63] : '=';
            out[o++] = i + 2 < got ? tb[v & 63] : '=';
        }
    }
    out[o++] = '"';
    out[o++] = '}';
    out[o] = 0;
    free(buf);
    fclose(f);
    return out;
}

char* ajie_sysx_ext_get(const char* name) {
    if (!strcmp(name, "shots")) {
        cJSON* root = cJSON_CreateObject();
        cJSON* arr = cJSON_AddArrayToObject(root, "items");
        DIR* d = opendir(SHOT_DIR);
        if (d) {
            struct dirent* e;
            int n = 0;
            while ((e = readdir(d)) && n < 200) {
                if (!strstr(e->d_name, ".bmp") || strncmp(e->d_name, "ajie-", 5)) continue;
                char path[300], key[40];
                snprintf(path, sizeof(path), SHOT_DIR "/%s", e->d_name);
                struct stat st;
                if (stat(path, &st) != 0) continue;
                name_to_key(e->d_name, key, sizeof(key));
                cJSON* o = cJSON_CreateObject();
                cJSON_AddStringToObject(o, "name", e->d_name);
                cJSON_AddStringToObject(o, "key", key);
                cJSON_AddNumberToObject(o, "size", (double)st.st_size);
                cJSON_AddItemToArray(arr, o);
                n++;
            }
            closedir(d);
        }
        char* out = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        return out;
    }
    if (!strncmp(name, "shot_", 5)) {
        char path[96];
        if (!key_to_path(name, path, sizeof(path))) return NULL;
        return b64_file(path);
    }
    if (!strcmp(name, "notify")) {
        cJSON* root = cJSON_CreateObject();
        cJSON* arr = cJSON_AddArrayToObject(root, "items");
        aj_note_t n;
        for (int i = 0; ajie_notify_get(i, &n); i++) {
            cJSON* o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "kind", ajie_notify_kind_name((aj_note_kind_t)n.kind));
            char tm[8] = "";
            if (n.hour != 0xFF) snprintf(tm, sizeof(tm), "%02d:%02d", n.hour, n.min);
            cJSON_AddStringToObject(o, "time", tm);
            cJSON_AddStringToObject(o, "text", n.text);
            cJSON_AddItemToArray(arr, o);
        }
        char* out = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        return out;
    }
    return NULL;
}

int ajie_sysx_ext_set(const char* name, const char* json) {
    if (!strcmp(name, "notify_clear")) { ajie_notify_clear(); return ESP_OK; }
    if (strcmp(name, "shot_del")) return ESP_ERR_NOT_FOUND;
    cJSON* root = cJSON_Parse(json);
    const cJSON* k = cJSON_GetObjectItem(root, "key");
    char path[96];
    int err = ESP_ERR_INVALID_ARG;
    if (cJSON_IsString(k) && key_to_path(k->valuestring, path, sizeof(path))) {
        err = unlink(path) == 0 ? ESP_OK : ESP_FAIL;
        s_shot_count = -1;
    }
    cJSON_Delete(root);
    return err;
}
