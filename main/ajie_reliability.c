/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 可靠性。见 ajie_reliability.h。
 *
 * OTA 健康判定：以前首帧上屏就确认新固件，进阅读器、联网、锁屏回来才崩的坏固件也会被确认，回滚形同虚设。
 * 现在要“运行满 60 秒，且有过一次用户输入或首页又完成过一次正常整页刷新”才确认；确认前崩溃或看门狗重启，
 * bootloader 自动回到旧固件。用户主动锁屏下电/重启时，若已运行 15 秒且有过输入也先确认（否则正常关机也会回滚）。
 * 资源缺失提示页（ajie_assets_rescue.c）进来就确认，保持不变。
 *
 * 崩溃计数：esp_reset_reason 为 panic / 中断看门狗 / 任务看门狗 / 其他看门狗时，NVS 计数 +1（只在异常重启时写，
 * 不磨损）；正常运行 2 分钟清零；连续 3 次进安全模式。崩溃时间取 RTC 慢速内存里每 10 秒记一次的墙钟（软件复位和
 * panic 不清 RTC 内存，掉电会清）。
 *
 * AJie reliability. See ajie_reliability.h.
 *
 * OTA health: the first frame used to confirm a new firmware, so builds that crash in the reader, online or after a
 * lock were confirmed too and rollback never happened. Now confirmation needs 60 s of uptime plus either one user
 * input or another successful full refresh of the home page; a crash or watchdog reset before that makes the
 * bootloader return to the old firmware. A deliberate power-down lock or restart confirms first when the boot has
 * run 15 s with input (otherwise even a normal power-off would roll back). The assets-missing page
 * (ajie_assets_rescue.c) still confirms on entry.
 *
 * Crash counter: a reset reason of panic / interrupt WDT / task WDT / other WDT adds 1 in NVS (written only on
 * abnormal resets, so no wear); 2 minutes of normal running clears it; 3 in a row enter safe mode. The crash time is
 * the wall clock stamped into RTC slow memory every 10 s (software resets and panics keep RTC memory; power loss
 * clears it).
 */
#include "ajie_reliability.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include "ajie_nvs_rescue.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "display.h"
#include "ajie_update.h"
#include "book_progress.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_core_dump.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "read_pico_pmu.h"
#include "read_pico_sd.h"
#include "settings.h"
#include "ui_kit.h"

static const char* TAG = "ajie_rel";

#define NS "ajrel"
#define CRASH_DIR "/sdcard/.ajie/crash"
#define HEALTH_UPTIME_MS 60000
#define CLEAR_UPTIME_MS 120000
#define POWERDOWN_MIN_MS 15000
#define RTC_MAGIC 0xA71E5AFEu
#define CRASH_TEXT_MAX 2048
#define NVS_LOW_PCT AJ_NVS_LOW_PCT
#define NVS_CRIT_PCT AJ_NVS_CRIT_PCT
#define PROGRESS_KEEP 200

// RTC 慢速内存：panic/看门狗/软件复位后仍在。/ RTC slow memory: survives panics, watchdogs and software resets.
RTC_NOINIT_ATTR static uint32_t s_rtc_magic;
RTC_NOINIT_ATTR static uint32_t s_rtc_time;

static bool s_safe, s_pending, s_input, s_ui_ready, s_counter_cleared;
static int s_home_ok;
static uint8_t s_crash_n;
static uint32_t s_crash_t;
static char s_crash_s[48];
static char s_crash_file[72];
static bool s_lowbat_saver = true;
static int s_nvs_free_pct = -1;
static int s_nvs_ext_free_pct = -1;  ///< nvs_ext 分区余量（-1 = 没有该分区）/ nvs_ext headroom (-1 = partition absent)
static esp_reset_reason_t s_reason;
static bool s_dump_pending;
static char* s_crash_text;
static bool s_prune_done;
static int64_t s_last_rtc_ms, s_last_bat_ms, s_last_sd_ms, s_last_nvs_ms, s_guard_ms;
static TaskHandle_t s_main_task;     ///< ajie_rel_boot 所在的主任务 / the main task that ran ajie_rel_boot
static volatile bool s_guard_req;    ///< 别的任务请求的护栏检查 / a guard check requested by another task
static int s_bat_pct = -1;
static bool s_warn20, s_warn10, s_low;
static bool s_lean, s_reading;
static uint32_t s_rate[2];  // 放电斜率 permille/h ×10：[0] 待机 standby, [1] 读书 reading / discharge slope
static int s_crit_hits;
static bool s_notice;
static char s_notice_title[48], s_notice_body[160];

/* ---- 小工具 / Helpers ---- */

static const char* reason_name(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON: return "power-on";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "interrupt watchdog";
        case ESP_RST_TASK_WDT: return "task watchdog";
        case ESP_RST_WDT: return "watchdog";
        case ESP_RST_DEEPSLEEP: return "deep sleep";
        case ESP_RST_BROWNOUT: return "brownout";
        default: return "other";
    }
}

static bool abnormal(esp_reset_reason_t r) {
    return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT;
}

static bool time_valid(uint32_t t) { return t > 1700000000u; }

// 按设置的时区格式化。/ Format in the configured time zone.
static void fmt_time(uint32_t t, char* out, size_t n, bool file) {
    if (!time_valid(t)) { snprintf(out, n, file ? "notime-%06x" : "时间未知", (unsigned)(esp_random() & 0xffffff)); return; }
    time_t lt = (time_t)t + (time_t)ajie_prefs_tz_offset_min() * 60;
    struct tm tm;
    gmtime_r(&lt, &tm);
    if (file) strftime(out, n, "%Y%m%d-%H%M%S", &tm);
    else strftime(out, n, "%Y-%m-%d %H:%M", &tm);
}

static void nvs_put_u8(const char* k, uint8_t v) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, k, v);
    nvs_commit(h);
    nvs_close(h);
}

static bool sd_mounted(void) {
    read_pico_sd_info_t info = { 0 };
    return read_pico_sd_get_info(&info) == ESP_OK && info.mounted;
}

static void confirm_ota(const char* why) {
    if (!s_pending) return;
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    s_pending = false;
    ESP_LOGI(TAG, "firmware confirmed (%s): %s", why, esp_err_to_name(err));
}

static void refresh_nvs_stats(void) {
    nvs_stats_t st;
    if (nvs_get_stats(NULL, &st) == ESP_OK && st.total_entries) {
        s_nvs_free_pct = (int)(st.available_entries * 100 / st.total_entries);
        if (s_nvs_free_pct < NVS_LOW_PCT)
            ESP_LOGW(TAG, "NVS low: %u of %u entries free (%d%%), %u namespaces", (unsigned)st.available_entries,
                     (unsigned)st.total_entries, s_nvs_free_pct, (unsigned)st.namespace_count);
    }
    // 扩展分区（多用户、逐书排版、阅读计划都放这里）也要盯：用户数据比主分区涨得快。
    // The extension partition (multi-user data, per-book typesetting, reading plans) is watched too; it grows faster than the main one.
    nvs_stats_t ex;
    if (nvs_get_stats("nvs_ext", &ex) == ESP_OK && ex.total_entries) {
        s_nvs_ext_free_pct = (int)(ex.available_entries * 100 / ex.total_entries);
        if (s_nvs_ext_free_pct < NVS_LOW_PCT)
            ESP_LOGW(TAG, "NVS_EXT low: %u of %u entries free (%d%%), %u namespaces", (unsigned)ex.available_entries,
                     (unsigned)ex.total_entries, s_nvs_ext_free_pct, (unsigned)ex.namespace_count);
    }
}

/* ---- NVS 余量护栏 / NVS headroom guard ---- */

int ajie_rel_nvs_cleanup(void) {
    // 先归档到 TF 再删；归档不成才强制删，保证设置还写得进去。/ Archive to the card first; delete anyway only when that fails, so settings still fit.
    int n = book_progress_prune(PROGRESS_KEEP / 5, false);
    refresh_nvs_stats();
    if (ajie_rel_nvs_plan(s_nvs_free_pct) > 0) {
        n += book_progress_prune(PROGRESS_KEEP / 5, true);
        refresh_nvs_stats();
    }
    ESP_LOGW(TAG, "nvs cleanup: removed %d progress records, main %d%% free, ext %d%% free", n, s_nvs_free_pct, s_nvs_ext_free_pct);
    return n;
}

static void guard_run(void) {
    refresh_nvs_stats();
    const int plan = ajie_rel_nvs_plan(s_nvs_free_pct);
    if (plan == 0) return;
    const int n = book_progress_prune(plan == 2 ? PROGRESS_KEEP / 4 : PROGRESS_KEEP / 2, plan == 2);
    ESP_LOGW(TAG, "nvs guard: %d%% free (plan %d), pruned %d progress records", s_nvs_free_pct, plan, n);
    if (n > 0) refresh_nvs_stats();
}

void ajie_rel_nvs_guard(void) {
    const int64_t now = esp_timer_get_time() / 1000;
    if (s_guard_ms && now - s_guard_ms < 5000) return;  // 限频 / rate limit
    s_guard_ms = now;
    // 只有主任务自己做淘汰（它会写 TF 归档文件）；别的任务（网页服务）只留请求。
    // Only the main task prunes (it writes the TF archive); other tasks (the web server) just leave a request.
    if (s_main_task && xTaskGetCurrentTaskHandle() != s_main_task) { s_guard_req = true; return; }
    guard_run();
}

/* ---- coredump ---- */

static void build_crash_text(void) {
    esp_core_dump_summary_t* sm = heap_caps_calloc(1, sizeof(*sm), MALLOC_CAP_SPIRAM);
    s_crash_text = heap_caps_malloc(CRASH_TEXT_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!sm || !s_crash_text) { free(sm); free(s_crash_text); s_crash_text = NULL; return; }
    const esp_app_desc_t* app = esp_app_get_description();
    char when[32], sha[17] = "";
    fmt_time(s_crash_t, when, sizeof(when), false);
    esp_app_get_elf_sha256(sha, sizeof(sha));
    int n = snprintf(s_crash_text, CRASH_TEXT_MAX,
                     "AJie 崩溃报告 / crash report\n"
                     "固件 firmware: %s %s (%s %s), running ELF sha256 %s…\n"
                     "崩溃时间 time: %s\n"
                     "重启原因 reset: %s\n"
                     "连续异常重启 consecutive: %u\n",
                     app->project_name, app->version, app->date, app->time, sha, when, reason_name(s_reason),
                     (unsigned)s_crash_n);
    if (esp_core_dump_get_summary(sm) == ESP_OK) {
        char task[17];
        snprintf(task, sizeof(task), "%.16s", sm->exc_task);
        n += snprintf(s_crash_text + n, CRASH_TEXT_MAX - n,
                      "任务 task: %s\nPC: 0x%08lx\n异常 cause: %lu  vaddr: 0x%08lx\n回溯 backtrace%s:",
                      task, (unsigned long)sm->exc_pc, (unsigned long)sm->ex_info.exc_cause,
                      (unsigned long)sm->ex_info.exc_vaddr, sm->exc_bt_info.corrupted ? " (corrupted)" : "");
        for (uint32_t i = 0; i < sm->exc_bt_info.depth && i < 16 && n < CRASH_TEXT_MAX - 16; i++)
            n += snprintf(s_crash_text + n, CRASH_TEXT_MAX - n, " 0x%08lx", (unsigned long)sm->exc_bt_info.bt[i]);
        n += snprintf(s_crash_text + n, CRASH_TEXT_MAX - n, "\n崩溃固件 ELF sha256: %.16s…\n",
                      (const char*)sm->app_elf_sha256);
        snprintf(s_crash_s, sizeof(s_crash_s), "%s @ 0x%08lx", task, (unsigned long)sm->exc_pc);
    }
    char reason[160];
    if (n < CRASH_TEXT_MAX - 200 && esp_core_dump_get_panic_reason(reason, sizeof(reason)) == ESP_OK)
        n += snprintf(s_crash_text + n, CRASH_TEXT_MAX - n, "原因 reason: %s\n", reason);
    if (n < CRASH_TEXT_MAX - 220)
        snprintf(s_crash_text + n, CRASH_TEXT_MAX - n,
                 "\n解码 decode:\n  idf.py coredump-info --core <同名 .elf.bin> --core-format raw\n"
                 "  xtensa-esp32s3-elf-addr2line -pfiaC -e build/AJie.elf <PC 与回溯地址>\n");
    free(sm);
}

// 把 coredump 写成 TF 卡上的 .txt 摘要和原始 .elf.bin，然后擦掉分区里的这份。
// Write the coredump as a .txt summary and a raw .elf.bin on the card, then erase it from the partition.
static void export_dump(void) {
    size_t addr = 0, size = 0;
    if (esp_core_dump_image_get(&addr, &size) != ESP_OK || !size) { s_dump_pending = false; return; }
    mkdir("/sdcard/.ajie", 0755);
    mkdir(CRASH_DIR, 0755);
    char stamp[24], path[72];
    fmt_time(s_crash_t, stamp, sizeof(stamp), true);
    snprintf(path, sizeof(path), CRASH_DIR "/%s.txt", stamp);
    FILE* f = fopen(path, "w");
    if (!f) return;  // 卡还不能写，稍后再试 / Not writable yet; retry later
    fputs(s_crash_text ? s_crash_text : "AJie crash report (summary unavailable)\n", f);
    bool ok = fclose(f) == 0;
    snprintf(s_crash_file, sizeof(s_crash_file), "%s", path);
    snprintf(path, sizeof(path), CRASH_DIR "/%s.elf.bin", stamp);
    f = fopen(path, "wb");
    uint8_t* buf = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ok = ok && f && buf;
    for (size_t off = 0; ok && off < size; off += 4096) {
        const size_t c = size - off < 4096 ? size - off : 4096;
        ok = esp_flash_read(NULL, buf, addr + off, c) == ESP_OK && fwrite(buf, 1, c, f) == c;
    }
    if (f && fclose(f) != 0) ok = false;
    free(buf);
    if (!ok) { ESP_LOGW(TAG, "coredump export failed, keeping it in flash"); return; }
    esp_core_dump_image_erase();
    s_dump_pending = false;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "crash_f", s_crash_file);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGW(TAG, "coredump exported to %s (%u bytes)", s_crash_file, (unsigned)size);
}

/* ---- 开机 / Boot ---- */

static void on_shutdown(void) { ajie_rel_before_power_down(); }

void ajie_rel_boot(void) {
    s_reason = esp_reset_reason();
    nvs_handle_t h;
    uint8_t lowbat = 1;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "crash_n", &s_crash_n);
        nvs_get_u32(h, "crash_t", &s_crash_t);
        size_t n = sizeof(s_crash_s);
        if (nvs_get_str(h, "crash_s", s_crash_s, &n) != ESP_OK) s_crash_s[0] = 0;
        n = sizeof(s_crash_file);
        if (nvs_get_str(h, "crash_f", s_crash_file, &n) != ESP_OK) s_crash_file[0] = 0;
        nvs_get_u8(h, "lowbat", &lowbat);
        nvs_get_u32(h, "bat_sb", &s_rate[0]);
        nvs_get_u32(h, "bat_rd", &s_rate[1]);
        nvs_close(h);
    }
    s_lowbat_saver = lowbat != 0;
    const bool bad = abnormal(s_reason);
    if (bad) {
        if (s_crash_n < 255) s_crash_n++;
        s_crash_t = s_rtc_magic == RTC_MAGIC ? s_rtc_time : 0;
        snprintf(s_crash_s, sizeof(s_crash_s), "%s", reason_name(s_reason));
    }
    s_rtc_magic = RTC_MAGIC;
    s_safe = s_crash_n >= AJ_REL_SAFE_AFTER;
    if (esp_core_dump_image_check() == ESP_OK) {
        s_dump_pending = true;
        build_crash_text();
    }
    if (bad) {
        if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_u8(h, "crash_n", s_crash_n);
            nvs_set_u32(h, "crash_t", s_crash_t);
            nvs_set_str(h, "crash_s", s_crash_s);
            nvs_commit(h);
            nvs_close(h);
        }
    }
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    s_pending = running && esp_ota_get_state_partition(running, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
    s_main_task = xTaskGetCurrentTaskHandle();
    refresh_nvs_stats();
    esp_register_shutdown_handler(on_shutdown);
    if (s_safe) app_settings_force_builtin_fonts();
    ESP_LOGW(TAG, "boot: reset %s, crashes in a row %u%s, ota %s, nvs free %d%% (ext %d%%), coredump %s",
             reason_name(s_reason), (unsigned)s_crash_n, s_safe ? " -> SAFE MODE" : "",
             s_pending ? "pending verify" : "confirmed", s_nvs_free_pct, s_nvs_ext_free_pct, s_dump_pending ? "found" : "none");
}

bool ajie_rel_safe_mode(void) { return s_safe; }
bool ajie_rel_low_power(void) { return s_low; }
bool ajie_rel_auto_net_allowed(void) { return !s_safe && !s_low; }
bool ajie_rel_ota_pending(void) { return s_pending; }
int ajie_rel_crash_count(void) { return s_crash_n; }
int ajie_rel_nvs_free_pct(void) { return s_nvs_free_pct; }
int ajie_rel_nvs_ext_free_pct(void) { return s_nvs_ext_free_pct; }

int ajie_rel_auto_sleep_min(void) {
    int m = ajie_prefs_auto_sleep_min();
    if (s_low && (m == 0 || m > 2)) m = 2;
    return m;
}

bool ajie_rel_lowbat_saver(void) { return s_lowbat_saver; }

void ajie_rel_set_lowbat_saver(bool on) {
    if (s_lowbat_saver == on) return;
    s_lowbat_saver = on;
    if (!on) { s_low = false; if (s_lean) { s_lean = false; display_set_lean(false); } }
    nvs_put_u8("lowbat", on ? 1 : 0);
}

/* ---- 主循环钩子 / Main-loop hooks ---- */

void ajie_rel_ui_ready(void) {
    s_ui_ready = true;
    if (s_pending) ESP_LOGI(TAG, "new firmware on trial: confirm after %d s with input", HEALTH_UPTIME_MS / 1000);
}

void ajie_rel_note_input(void) { s_input = true; }

void ajie_rel_note_home(bool ok) {
    if (ok && s_home_ok < 100) s_home_ok++;
}

void ajie_rel_before_power_down(void) {
    if (!s_pending || !s_ui_ready) return;
    const int64_t up = esp_timer_get_time() / 1000;
    if (up >= POWERDOWN_MIN_MS && (s_input || s_home_ok >= 2)) confirm_ota("healthy before power-down");
    else ESP_LOGW(TAG, "power-down before the firmware was confirmed: the bootloader will roll back");
}

static void notice(const char* title, const char* body) {
    snprintf(s_notice_title, sizeof(s_notice_title), "%s", title);
    snprintf(s_notice_body, sizeof(s_notice_body), "%s", body);
    s_notice = true;
}

/* ---- 剩余时间估算 / Time-left estimate ----
 * 记一个锚点（时间、读数、读书还是待机），放电 ≥10 分钟且掉了 ≥0.4% 就算出一次斜率（permille/小时 ×10），
 * 读书和待机各一个滑动平均；充电、读数回升、换模式都重新记锚点。斜率存 NVS（至多每 20 分钟一次），重启后仍可用。
 * One anchor (time, reading, reading-or-standby); after >=10 min of discharge and >=0.4% dropped one slope
 * (permille per hour x10) is computed and folded into a moving average per mode; charging, a rising reading or a mode
 * change re-anchors. Slopes are kept in NVS (at most once per 20 min) so they survive reboots. */
static int64_t s_est_t0, s_est_saved_ms;
static int s_est_soc0;
static bool s_est_mode0, s_rate_dirty;

static void nvs_put_u32_pair(const char* k0, uint32_t v0, const char* k1, uint32_t v1) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, k0, v0);
    nvs_set_u32(h, k1, v1);
    nvs_commit(h);
    nvs_close(h);
}

static void est_update(int64_t now, int soc_pm, bool chg, bool reading) {
    if (chg || soc_pm <= 0) { s_est_t0 = 0; return; }
    if (!s_est_t0 || reading != s_est_mode0) { s_est_t0 = now; s_est_soc0 = soc_pm; s_est_mode0 = reading; return; }
    const int drop = s_est_soc0 - soc_pm;
    const int64_t dt = now - s_est_t0;
    if (drop < 0) { s_est_t0 = now; s_est_soc0 = soc_pm; return; }
    if (dt >= 10 * 60000 && drop >= 4) {
        const uint32_t r = (uint32_t)((int64_t)drop * 10 * 3600000 / dt);
        if (r >= 5 && r <= 40000) {
            s_rate[reading] = s_rate[reading] ? (s_rate[reading] * 3 + r) / 4 : r;
            s_rate_dirty = true;
        }
        s_est_t0 = now; s_est_soc0 = soc_pm;
    } else if (dt > 3 * 3600000) { s_est_t0 = now; s_est_soc0 = soc_pm; }
    if (s_rate_dirty && now - s_est_saved_ms >= 20 * 60000) {
        s_rate_dirty = false;
        s_est_saved_ms = now;
        nvs_put_u32_pair("bat_sb", s_rate[0], "bat_rd", s_rate[1]);
    }
}

void ajie_rel_set_reading(bool reading) { s_reading = reading; }
bool ajie_rel_lean(void) { return s_lean; }

int ajie_rel_est_minutes(bool reading) {
    if (!read_pico_pmu_ready()) return -1;
    const pmu_snapshot_t* snap = read_pico_pmu_get();
    const uint32_t r = s_rate[reading ? 1 : 0];
    if (!snap || !snap->status_ok || !snap->soc_permille || !r) return -1;
    const int64_t m = (int64_t)snap->soc_permille * 10 * 60 / r;
    return m > 99999 ? 99999 : (int)m;
}

static aj_rel_action_t battery_tick(int64_t now, bool pmu_free) {
    if (!pmu_free || !read_pico_pmu_ready() || now < 8000) return AJ_REL_NONE;
    const int64_t every = s_bat_pct >= 0 && s_bat_pct <= 5 ? 20000 : 60000;
    if (s_last_bat_ms && now - s_last_bat_ms < every) return AJ_REL_NONE;
    s_last_bat_ms = now;
    read_pico_pmu_poll();
    bool chg = false;
    const int pct = aj_battery_percent(&chg);
    const pmu_snapshot_t* snap = read_pico_pmu_get();
    if (pct < 0 || !snap || !snap->battery_mv) return AJ_REL_NONE;
    chg = chg || snap->charge_state == PMU_CHARGE_FULL_INFERRED || aj_battery_full();
    s_bat_pct = pct;
    est_update(now, snap->soc_permille, chg, s_reading);
    // 精简档：≤20% 进入，>23% 或充电退出（带迟滞）。/ Lean tier: in at <=20%, out above 23% or on charge (hysteresis).
    {
        const bool want = !chg && s_lowbat_saver && (s_lean ? pct <= 23 : pct <= 20);
        if (want != s_lean) {
            s_lean = want;
            display_set_lean(want);
            ESP_LOGI(TAG, "battery %d%%: lean tier %s", pct, want ? "on" : "off");
        }
    }
    if (chg) {
        // 插上电：省电解除，下次放电重新提示。/ On power: saving ends and warnings re-arm for the next discharge.
        if (s_low) ESP_LOGI(TAG, "charging: low-battery saving off");
        s_low = false;
        s_crit_hits = 0;
        if (pct > 25) s_warn20 = s_warn10 = false;
        return AJ_REL_NONE;
    }
    if (pct <= 5) {
        // 连续两次读数都 ≤5% 才关机（主循环会先保存进度），避免一次误读。/ Two readings in a row at <=5% before powering off (the loop saves progress first).
        if (++s_crit_hits >= 2) { s_crit_hits = 0; ESP_LOGW(TAG, "battery %d%%: power off", pct); return AJ_REL_SHUTDOWN; }
    } else s_crit_hits = 0;
    if (s_lowbat_saver && pct <= 10 && !s_low) {
        s_low = true;
        ESP_LOGW(TAG, "battery %d%%: low-battery saving on", pct);
        if (!s_warn10) {
            s_warn10 = s_warn20 = true;
            notice("电量低于 10%", "已进入低电量省电：暂停后台联网与信息屏刷新，阅读时减少整屏刷新，2 分钟无操作就休眠。请尽快充电。");
            return AJ_REL_NOTICE;
        }
    } else if (s_low && pct > 12) s_low = false;
    if (pct <= 20 && !s_warn20) {
        s_warn20 = true;
        char body[96];
        snprintf(body, sizeof(body), "电量还剩 %d%%，请及时充电。", pct);
        notice("电量偏低", body);
        return AJ_REL_NOTICE;
    }
    return AJ_REL_NONE;
}

aj_rel_action_t ajie_rel_tick(int64_t now, bool pmu_free) {
    if (!s_ui_ready) return AJ_REL_NONE;
    // 每 10 秒把墙钟记进 RTC 内存，崩溃后据此知道大概时间。/ Stamp the wall clock into RTC memory every 10 s.
    if (now - s_last_rtc_ms >= 10000) {
        s_last_rtc_ms = now;
        struct timeval tv;
        gettimeofday(&tv, NULL);
        if (time_valid((uint32_t)tv.tv_sec)) s_rtc_time = (uint32_t)tv.tv_sec;
    }
    if (s_pending && now >= HEALTH_UPTIME_MS && (s_input || s_home_ok >= 2)) confirm_ota("60 s healthy");
    if (!s_counter_cleared && !s_safe && now >= CLEAR_UPTIME_MS) {
        s_counter_cleared = true;
        if (s_crash_n) { s_crash_n = 0; nvs_put_u8("crash_n", 0); ESP_LOGI(TAG, "2 min healthy: crash counter cleared"); }
    }
    // TF 卡上的事：转存 coredump / NVS 抢救镜像、书籍进度淘汰。/ Card jobs: coredump and NVS rescue export, progress pruning.
    if ((s_dump_pending || ajie_nvs_rescue_pending() || !s_prune_done) && now - s_last_sd_ms >= 2000) {
        s_last_sd_ms = now;
        const bool sd = sd_mounted();
        if (sd && s_dump_pending) export_dump();
        if (sd && ajie_nvs_rescue_pending()) ajie_nvs_rescue_export();
        if (!s_prune_done && (sd ? now >= 15000 : now >= 90000)) {
            s_prune_done = true;
            const int n = book_progress_prune(PROGRESS_KEEP, false);
            if (n > 0) { ESP_LOGI(TAG, "pruned %d old progress records", n); refresh_nvs_stats(); }
        }
    }
    // 别的任务（网页服务）写设置前留下的护栏请求，由主循环处理。/ Guard requests left by other tasks (the web server) are served here.
    if (s_guard_req) { s_guard_req = false; guard_run(); }
    // 每 10 分钟看一次 NVS 余量，紧张就多淘汰一些进度记录。/ Every 10 min check NVS headroom; prune harder when tight.
    if (now - s_last_nvs_ms >= 600000) {
        s_last_nvs_ms = now;
        refresh_nvs_stats();
        if (s_nvs_free_pct >= 0 && s_nvs_free_pct < NVS_LOW_PCT) {
            const int n = book_progress_prune(PROGRESS_KEEP / 2, s_nvs_free_pct < NVS_CRIT_PCT);
            ESP_LOGW(TAG, "NVS %d%% free: pruned %d progress records", s_nvs_free_pct, n);
            refresh_nvs_stats();
        }
    }
    return battery_tick(now, pmu_free);
}

/* ---- 提示卡 / Notice card ---- */

bool ajie_rel_notice_showing(void) { return s_notice; }
void ajie_rel_notice_dismiss(void) { s_notice = false; }

EpdRect ajie_rel_notice_draw(uint8_t* fb) {
    if (!s_notice) return (EpdRect){ 0 };
    const EpdRect r = { AJ_MARGIN, AJ_H / 2 - 170, AJ_W - 2 * AJ_MARGIN, 300 };
    aj_fill(fb, (EpdRect){ r.x - 8, r.y - 8, r.width + 16, r.height + 16 }, AJ_WHITE);
    aj_card(fb, r);
    aj_icon(fb, r.x + 32, r.y + 34, AJ_ICON_POWER, 64, AJ_INK, AJ_WHITE);
    aj_text_t(fb, r.x + 120, r.y + 40, AJ_PX_H2, s_notice_title, true, AJ_T_INK, 15);
    aj_text_wrap_t(fb, r.x + 32, r.y + 120, r.width - 70, AJ_PX_SMALL, AJ_PX_SMALL + 12, s_notice_body, 4, false,
                   AJ_T_INK, 15);
    aj_text_right_t(fb, r.x + r.width - 34, r.y + r.height - 50, AJ_PX_TINY, "点任意处关闭", false, AJ_T_HINT, 15);
    return (EpdRect){ r.x - 8, r.y - 8, r.width + 16, r.height + 16 };
}

void ajie_rel_draw_shutdown(uint8_t* fb) {
    ui_clear_page(fb);
    const int cx = AJ_W / 2;
    // 方块电池：粗黑框、右侧小凸起、只剩一格。/ A block battery: thick frame, a nub, one cell left.
    const EpdRect body = { cx - 130, 360, 240, 130 };
    aj_round_stroke(fb, body, 12, 8, AJ_INK);
    aj_fill(fb, (EpdRect){ body.x + body.width + 4, body.y + 40, 18, 50 }, AJ_INK);
    aj_fill(fb, (EpdRect){ body.x + 22, body.y + 22, 30, body.height - 44 }, AJ_INK);
    aj_text_center_t(fb, cx, 560, AJ_PX_H1, "电量过低，已关机", true, AJ_T_INK, 15);
    aj_text_center_t(fb, cx, 646, AJ_PX_BODY, "请充电后长按电源键开机", false, AJ_T_INK, 15);
    aj_text_center_t(fb, cx, 706, AJ_PX_SMALL, "阅读进度与设置已保存", false, AJ_T_SUB, 15);
}

/* ---- 首页横幅 / Home banner ---- */

static const EpdRect k_banner = { AJ_MARGIN, 4, AJ_W - 2 * AJ_MARGIN, AJ_STATUS_H - 8 };

bool ajie_rel_home_banner(uint8_t* fb) {
    char ver[24], line[64];
    if (s_safe) snprintf(line, sizeof(line), "安全模式 · 点此处理");
    else if (ajie_update_available(ver, sizeof(ver))) snprintf(line, sizeof(line), "发现新固件 %s · 点此查看", ver);
    else return false;
    aj_fill(fb, (EpdRect){ 0, 0, AJ_W, AJ_STATUS_H }, AJ_WHITE);
    aj_round_fill(fb, k_banner, 10, AJ_INK);
    aj_text_center_t(fb, AJ_W / 2, k_banner.y + (k_banner.height - AJ_PX_SMALL) / 2 - 2, AJ_PX_SMALL, line, true, 15, 0);
    return true;
}

const app_desc_t* ajie_rel_home_banner_hit(int x, int y) {
    if (y > AJ_STATUS_H + 8 || x < 0) return NULL;
    if (s_safe) return &app_ajie_safe;
    if (ajie_update_available(NULL, 0)) return &app_ajie_update;
    return NULL;
}

/* ---- 诊断 / Diagnostics ---- */

bool ajie_rel_last_crash(char* out, size_t n) {
    if (!s_crash_s[0] && !s_crash_t) return false;
    char when[32];
    fmt_time(s_crash_t, when, sizeof(when), false);
    snprintf(out, n, "%s", when);
    return true;
}

static char* read_small(const char* path, size_t max) {
    FILE* f = fopen(path, "r");
    if (!f) return NULL;
    char* buf = heap_caps_malloc(max + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t n = buf ? fread(buf, 1, max, f) : 0;
    fclose(f);
    if (buf) buf[n] = 0;
    return buf;
}

char* ajie_rel_crash_json(void) {
    cJSON* o = cJSON_CreateObject();
    if (!o) return NULL;
    char when[32] = "";
    const bool has = ajie_rel_last_crash(when, sizeof(when));
    cJSON_AddBoolToObject(o, "has", has);
    cJSON_AddStringToObject(o, "time", has ? when : "");
    cJSON_AddStringToObject(o, "summary", s_crash_s);
    cJSON_AddNumberToObject(o, "count", s_crash_n);
    cJSON_AddBoolToObject(o, "safe_mode", s_safe);
    cJSON_AddStringToObject(o, "file", s_crash_file);
    char* file_text = !s_crash_text && s_crash_file[0] ? read_small(s_crash_file, 4096) : NULL;
    cJSON_AddStringToObject(o, "text", s_crash_text ? s_crash_text : file_text ? file_text : "");
    free(file_text);
    char* out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

esp_err_t ajie_rel_export_logs(char* msg, size_t n) {
    if (!sd_mounted()) { snprintf(msg, n, "没有 TF 卡，无法导出"); return ESP_ERR_NOT_FOUND; }
    mkdir("/sdcard/.ajie", 0755);
    mkdir(CRASH_DIR, 0755);
    struct timeval tv;
    gettimeofday(&tv, NULL);
    char stamp[24], path[72], when[32] = "";
    fmt_time((uint32_t)tv.tv_sec, stamp, sizeof(stamp), true);
    snprintf(path, sizeof(path), CRASH_DIR "/diag-%s.txt", stamp);
    FILE* f = fopen(path, "w");
    if (!f) { snprintf(msg, n, "写入 TF 卡失败"); return ESP_FAIL; }
    const esp_app_desc_t* app = esp_app_get_description();
    nvs_stats_t ns = { 0 };
    nvs_get_stats(NULL, &ns);
    int restored = 0, failed = 0;
    const bool rescued = ajie_nvs_rescue_result(&restored, &failed);
    const bool has = ajie_rel_last_crash(when, sizeof(when));
    fprintf(f, "AJie 诊断 / diagnostics\n固件: %s %s (%s %s)\n运行分区: %s%s\n重启原因: %s\n运行时间: %lld s\n"
               "安全模式: %s\n连续异常重启: %u\n最近崩溃: %s %s\n"
               "NVS: 已用 %u / 共 %u 条，可用 %u，命名空间 %u%s\n"
               "内部 RAM: 空闲 %u，最小 %u，最大块 %u\nPSRAM: 空闲 %u\n电量: %d%%\n低电量省电: %s\n\n",
            app->project_name, app->version, app->date, app->time,
            esp_ota_get_running_partition() ? esp_ota_get_running_partition()->label : "?",
            s_pending ? "（待确认）" : "", reason_name(s_reason), (long long)(esp_timer_get_time() / 1000000),
            s_safe ? "是" : "否", (unsigned)s_crash_n, has ? when : "无", s_crash_s,
            (unsigned)ns.used_entries, (unsigned)ns.total_entries, (unsigned)ns.available_entries,
            (unsigned)ns.namespace_count, rescued ? "（本次开机做过抢救）" : "",
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
            s_bat_pct, s_low ? "生效中" : s_lowbat_saver ? "开" : "关");
    if (rescued) fprintf(f, "NVS 抢救: 写回 %d 条，失败 %d 条\n\n", restored, failed);
    if (s_crash_text) fputs(s_crash_text, f);
    const bool ok = fclose(f) == 0;
    snprintf(msg, n, ok ? "已导出到 TF 卡 .ajie/crash" : "写入 TF 卡失败");
    return ok ? ESP_OK : ESP_FAIL;
}

void ajie_rel_exit_safe_mode(void) {
    s_crash_n = 0;
    nvs_put_u8("crash_n", 0);
    ESP_LOGW(TAG, "leaving safe mode: restart");
    esp_restart();
}

void ajie_rel_restore_defaults(void) {
    ajie_prefs_reset();
    app_settings_set_font_path("");
    app_settings_set_ui_font_path("");
}
