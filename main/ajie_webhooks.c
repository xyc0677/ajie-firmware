/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 给传书网页的设备回调：设置列表与修改、阅读统计、倒数日、扩展数据（书摘导出等）。在 HTTP 任务里调用，只读写偏好和 NVS。
 * AJie device hooks for the transfer page: settings list and changes, reading stats, countdowns and extension data (notes export, ...).
 * Called from the HTTP task; they only touch preferences and NVS.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_achievements.h"
#include "ajie_alarm.h"
#include "ajie_countdown.h"
#include "ajie_focus.h"
#include "ajie_todo.h"
#include "ajie_highlights.h"
#include "ajie_library.h"
#include "ajie_notes_export.h"
#include "ajie_backup.h"
#include "ajie_ha.h"
#include "ajie_life.h"
#include "ajie_shelves.h"
#include "ajie_book_import.h"
#include "ajie_prefs.h"
#include "ajie_reliability.h"
#include "ajie_ui.h"
#include "ajie_update.h"
#include "ajie_session.h"
#include "ajie_stats.h"
#include "ajie_sysx.h"
#include "ajie_subs.h"
#include "ajie_theme.h"
#include "ajie_year.h"
#include "ajie_user.h"
#include "ajie_sync_cfg.h"
#include "ajie_info_cfg.h"
#include "ajie_weather.h"
#include "ajie_widgets_extra.h"
#include "ajie_library.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "read_pico_pmu.h"
#include "settings.h"
#include "sleep.h"

static cJSON* item(cJSON* arr, const char* key, const char* label, const char* group, const char* type) {
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "key", key);
    cJSON_AddStringToObject(o, "label", label);
    cJSON_AddStringToObject(o, "group", group);
    cJSON_AddStringToObject(o, "type", type);
    cJSON_AddItemToArray(arr, o);
    return o;
}

static void options(cJSON* o, int value, int n, const int* vals, const char* const* labels) {
    cJSON_AddNumberToObject(o, "value", value);
    cJSON* opts = cJSON_AddArrayToObject(o, "options");
    for (int i = 0; i < n; i++) {
        cJSON* x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "value", vals[i]);
        cJSON_AddStringToObject(x, "label", labels[i]);
        cJSON_AddItemToArray(opts, x);
    }
}

static char* settings_get(void* ctx) {
    (void)ctx;
    cJSON* root = cJSON_CreateObject();
    cJSON* a = cJSON_AddArrayToObject(root, "items");
    static const int v3[] = { 0, 1, 2 }, vs[] = { 2, 5, 10, 30, 0 };
    const char* clock[] = { ajie_clock_style_name(0), ajie_clock_style_name(1), ajie_clock_style_name(2) };
    {
        // 设备名称：设置页名字卡、开机画面、关于页、屏保署名等品牌位置显示它，留空恢复默认。
        // Device name: shown on the settings card, splash, About and screensaver captions; empty restores the default.
        cJSON* dn = item(a, "device_name", "设备名称", "显示", "text");
        cJSON_AddStringToObject(dn, "value", ajie_prefs_device_name());
        cJSON_AddStringToObject(dn, "placeholder", "最多 16 个字，留空恢复默认");
    }
    options(item(a, "clock", "时钟样式", "显示", "enum"), ajie_prefs_clock_style(), 3, v3, clock);
    {
        // 时区：AJ_TZ_AUTO 表示跟随天气城市。/ Time zone: AJ_TZ_AUTO follows the weather city.
        static const int16_t odd[] = { -570, -210, 210, 270, 330, 345, 390, 525, 570, 630, 765, 825 };
        enum { TZ_MAX = 1 + 27 + sizeof(odd) / sizeof(odd[0]) };
        int* tv = malloc(TZ_MAX * sizeof(int));
        char (*tl)[48] = malloc(TZ_MAX * sizeof(*tl));
        const char** tp = malloc(TZ_MAX * sizeof(char*));
        if (tv && tl && tp) {
            int k = 0;
            tv[k] = AJ_TZ_AUTO; snprintf(tl[k], sizeof(tl[k]), "自动（跟随天气城市）"); k++;
            for (int m = -720; m <= 840; m += 15) {
                bool use = m % 60 == 0;
                for (unsigned j = 0; j < sizeof(odd) / sizeof(odd[0]); j++) if (odd[j] == m) use = true;
                if (!use) continue;
                tv[k] = m; ajie_tz_name(m, tl[k], sizeof(tl[k])); k++;
            }
            for (int i = 0; i < k; i++) tp[i] = tl[i];
            options(item(a, "tz", "时区", "显示", "enum"), ajie_prefs_tz_auto() ? AJ_TZ_AUTO : ajie_prefs_tz_offset_min(), k, tv, tp);
        }
        free(tv); free(tl); free(tp);
    }
    const char* home[AJ_HOME_COUNT];
    int hv[AJ_HOME_COUNT];
    for (int i = 0; i < AJ_HOME_COUNT; i++) { home[i] = ajie_home_widget_name((aj_home_widget_t)i); hv[i] = i; }
    options(item(a, "home_widget", "首页组件", "显示", "enum"), ajie_prefs_home_widget(), AJ_HOME_COUNT, hv, home);
    {
        // 世界时钟三个城市。/ The world clock's three cities.
        const int cn = aj_world_city_count();
        const char* cl[64];
        int cv[64];
        for (int i = 0; i < cn && i < 64; i++) { cl[i] = aj_world_city_name(i); cv[i] = i; }
        static const char* const keys[AJ_WORLD_SLOTS] = { "wclock1", "wclock2", "wclock3" };
        static const char* const labels[AJ_WORLD_SLOTS] = { "世界时钟城市一", "世界时钟城市二", "世界时钟城市三" };
        for (int s = 0; s < AJ_WORLD_SLOTS; s++)
            options(item(a, keys[s], labels[s], "显示", "enum"), aj_world_city_get(s), cn < 64 ? cn : 64, cv, cl);
    }
    const char* saver[AJ_SAVER_COUNT];
    for (int i = 0; i < AJ_SAVER_COUNT; i++) saver[i] = ajie_saver_name((aj_saver_t)i);
    int sv[AJ_SAVER_COUNT];
    for (int i = 0; i < AJ_SAVER_COUNT; i++) sv[i] = i;  // 按屏保个数生成，别写死。/ Generated from the count, not hard-coded.
    options(item(a, "saver", "屏保", "显示", "enum"), ajie_prefs_saver(), AJ_SAVER_COUNT, sv, saver);
    cJSON* px = item(a, "book_px", "正文字号", "阅读", "int");
    cJSON_AddNumberToObject(px, "value", app_settings_book_px());
    cJSON_AddNumberToObject(px, "min", 36);
    cJSON_AddNumberToObject(px, "max", 72);
    cJSON_AddNumberToObject(px, "step", 4);
    cJSON_AddBoolToObject(item(a, "shake", "晃动翻页", "阅读", "bool"), "value", app_settings_book_shake());
    static const int gv[] = { 15, 30, 45, 60 };
    const char* gl[] = { "15 分钟", "30 分钟", "45 分钟", "60 分钟" };
    options(item(a, "daily_goal", "每日目标", "阅读", "enum"), ajie_stats_goal_min(), 4, gv, gl);
    cJSON_AddBoolToObject(item(a, "ach_popup", "成就弹窗", "阅读", "bool"), "value", ajie_achievements_popup_enabled());
    const char* sl[] = { "2 分钟", "5 分钟", "10 分钟", "30 分钟", "从不" };
    options(item(a, "auto_sleep", "自动休眠", "电源", "enum"), ajie_prefs_auto_sleep_min(), 5, vs, sl);
    const char* sm[] = { "浅睡（秒醒，较耗电）", "深睡（短按唤醒，省电）", "关机（长按 1 秒开机）" };
    static const int smv[] = { APP_SLEEP_LIGHT, APP_SLEEP_DEEP, APP_SLEEP_OFF };
    options(item(a, "sleep_mode", "休眠方式", "电源", "enum"), app_settings_sleep_mode(), 3, smv, sm);
    cJSON_AddBoolToObject(item(a, "pickup", "拿起唤醒", "电源", "bool"), "value", app_settings_pickup_wake());
    cJSON_AddBoolToObject(item(a, "lowbat", "低电量省电", "电源", "bool"), "value", ajie_rel_lowbat_saver());
    cJSON_AddBoolToObject(item(a, "auto_time", "联网自动对时", "网络", "bool"), "value", ajie_prefs_auto_time());
    cJSON_AddBoolToObject(item(a, "rename_by_title", "传书后按书名改名", "传书", "bool"), "value", ajie_prefs_rename_by_title());
    cJSON_AddBoolToObject(item(a, "gen_cover", "没有封面的书自动生成封面", "阅读", "bool"), "value", ajie_prefs_gen_cover());
    cJSON_AddBoolToObject(item(a, "notes_dav", "导出笔记后同步到 WebDAV", "阅读", "bool"), "value", ajie_prefs_notes_dav());
    {
        cJSON* nh = item(a, "notes_hook", "笔记 Webhook 地址", "阅读", "text");
        cJSON_AddStringToObject(nh, "value", ajie_prefs_notes_hook());
        cJSON_AddStringToObject(nh, "placeholder", "http(s)://… 留空关闭");
    }
    cJSON* city = item(a, "weather_city", "城市", "天气", "text");
    cJSON_AddStringToObject(city, "value", ajie_weather_city());
    cJSON_AddStringToObject(city, "placeholder", "例如 杭州");
    item(a, "weather_refresh", "立即更新天气", "天气", "action");
    ajie_sync_settings_items(a);  // 同步与书源 / Sync and sources
    aj_info_settings_items(a);    // 信息屏：日程、行情、卡片、TRMNL / Info screens
    ajie_ha_settings_items(a);    // 家居 / Home Assistant
    cJSON_AddBoolToObject(item(a, "bk_sec", "备份包含账号密码", "备份", "bool"), "value", ajie_backup_secrets());
    ajie_alarm_settings_items(a);  // 番茄钟、勿扰、定时开关机 / Pomodoro, DND, scheduled power
    ajie_update_settings_items(a);  // 固件更新清单地址 / Firmware update manifest URL
    ajie_sysx_settings_items(a);    // 系统功能：常亮、拿起灵敏度、截屏、夜间同步、Calibre / System extras
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

static bool num(cJSON* root, const char* k, int* v) {
    cJSON* x = cJSON_GetObjectItem(root, k);
    if (!x) return false;
    if (cJSON_IsBool(x)) { *v = cJSON_IsTrue(x); return true; }
    if (cJSON_IsNumber(x)) { *v = x->valueint; return true; }
    return false;
}

static esp_err_t settings_set(const char* json, void* ctx) {
    (void)ctx;
    cJSON* root = cJSON_Parse(json);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return ESP_ERR_INVALID_ARG; }
    esp_err_t err = ESP_OK;
    int v;
    // "style" 已取消（只剩方块风格）。/ "style" was removed (blocks only).
    if (num(root, "clock", &v)) { if (v < 0 || v > 2) err = ESP_ERR_INVALID_ARG; else ajie_prefs_set_clock_style(v); }
    if (num(root, "tz", &v)) {
        if (v == AJ_TZ_AUTO) ajie_prefs_set_tz_auto(true);
        else if (v < -720 || v > 840 || v % 15) err = ESP_ERR_INVALID_ARG;
        else { ajie_prefs_set_tz_auto(false); ajie_prefs_set_tz_offset_min(v); }
    }
    if (num(root, "home_widget", &v)) { if (v < 0 || v >= AJ_HOME_COUNT) err = ESP_ERR_INVALID_ARG; else ajie_prefs_set_home_widget(v); }
    {
        static const char* const keys[AJ_WORLD_SLOTS] = { "wclock1", "wclock2", "wclock3" };
        for (int s = 0; s < AJ_WORLD_SLOTS; s++)
            if (num(root, keys[s], &v) && !aj_world_city_set(s, v)) err = ESP_ERR_INVALID_ARG;
    }
    if (num(root, "saver", &v)) { if (v < 0 || v >= AJ_SAVER_COUNT) err = ESP_ERR_INVALID_ARG; else ajie_prefs_set_saver((aj_saver_t)v); }
    if (num(root, "book_px", &v)) { if (v < 36 || v > 72 || (v - 36) % 4) err = ESP_ERR_INVALID_ARG; else app_settings_set_book_px((uint8_t)v); }
    if (num(root, "shake", &v)) app_settings_set_book_shake(v != 0);
    if (num(root, "daily_goal", &v) && !ajie_stats_set_goal_min(v)) err = ESP_ERR_INVALID_ARG;
    if (num(root, "ach_popup", &v)) ajie_achievements_set_popup_enabled(v != 0);
    if (num(root, "auto_sleep", &v) && !ajie_prefs_set_auto_sleep(v)) err = ESP_ERR_INVALID_ARG;
    if (num(root, "sleep_mode", &v)) {
        if (v != APP_SLEEP_LIGHT && v != APP_SLEEP_DEEP && v != APP_SLEEP_OFF) err = ESP_ERR_INVALID_ARG;
        else app_settings_set_sleep_mode((app_sleep_mode_t)v);
    }
    if (num(root, "pickup", &v)) app_settings_set_pickup_wake(v != 0);
    if (num(root, "lowbat", &v)) ajie_rel_set_lowbat_saver(v != 0);
    if (num(root, "auto_time", &v)) ajie_prefs_set_auto_time(v != 0);
    if (num(root, "rename_by_title", &v)) ajie_prefs_set_rename_by_title(v != 0);
    if (num(root, "gen_cover", &v) && (v != 0) != ajie_prefs_gen_cover()) { ajie_prefs_set_gen_cover(v != 0); ajie_library_invalidate(); }
    if (num(root, "notes_dav", &v)) ajie_prefs_set_notes_dav(v != 0);
    {
        cJSON* nh = cJSON_GetObjectItem(root, "notes_hook");
        if (cJSON_IsString(nh)) {
            const char* u = nh->valuestring;
            if (u[0] && (strncmp(u, "http://", 7) && strncmp(u, "https://", 8))) err = ESP_ERR_INVALID_ARG;
            else if (strlen(u) >= 160) err = ESP_ERR_INVALID_ARG;
            else ajie_prefs_set_notes_hook(u);
        }
    }
    if (cJSON_IsTrue(cJSON_GetObjectItem(root, "notes_export"))) ajie_notes_job_start(cJSON_IsTrue(cJSON_GetObjectItem(root, "notes_push")));
    cJSON* devname = cJSON_GetObjectItem(root, "device_name");
    if (cJSON_IsString(devname)) ajie_prefs_set_device_name(devname->valuestring);
    cJSON* city = cJSON_GetObjectItem(root, "weather_city");
    if (cJSON_IsString(city)) {
        if (ajie_weather_set_city(city->valuestring) != ESP_OK) err = ESP_ERR_INVALID_ARG;
        else ajie_weather_refresh_async();
    }
    if (cJSON_IsTrue(cJSON_GetObjectItem(root, "weather_refresh"))) ajie_weather_refresh_async();
    if (ajie_sync_settings_apply(root) != ESP_OK) err = ESP_ERR_INVALID_ARG;
    if (aj_info_settings_apply(root) != ESP_OK) err = ESP_ERR_INVALID_ARG;
    if (ajie_ha_settings_apply(root) != ESP_OK) err = ESP_ERR_INVALID_ARG;
    if (num(root, "bk_sec", &v)) ajie_backup_set_secrets(v != 0);
    if (ajie_alarm_settings_apply(root) != ESP_OK) err = ESP_ERR_INVALID_ARG;
    if (ajie_update_settings_apply(root) != ESP_OK) err = ESP_ERR_INVALID_ARG;
    if (ajie_sysx_settings_apply(root) != ESP_OK) err = ESP_ERR_INVALID_ARG;
    cJSON_Delete(root);
    return err;
}

static char* stats_get(void* ctx) {
    (void)ctx;
    aj_stats_t st;
    ajie_stats_get(&st);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "dated", st.dated);
    cJSON_AddNumberToObject(root, "today", st.today_min);
    cJSON_AddNumberToObject(root, "week", st.week_min);
    cJSON_AddNumberToObject(root, "month", st.month_min);
    cJSON_AddNumberToObject(root, "total", st.total_min);
    cJSON_AddNumberToObject(root, "pages", st.pages);
    cJSON_AddNumberToObject(root, "finished", st.finished);
    cJSON_AddNumberToObject(root, "streak", st.streak);
    cJSON_AddNumberToObject(root, "best", st.best_streak);
    cJSON_AddNumberToObject(root, "goal", st.goal_min);
    cJSON_AddBoolToObject(root, "goal_met", st.goal_met);
    cJSON_AddNumberToObject(root, "goal_streak", st.goal_streak);
    cJSON_AddNumberToObject(root, "best_goal_streak", st.best_goal_streak);
    cJSON_AddNumberToObject(root, "goal_days", st.goal_days);
    cJSON_AddNumberToObject(root, "books_started", st.books_started);
    cJSON_AddNumberToObject(root, "sessions", st.sessions);
    cJSON_AddNumberToObject(root, "achievements_unlocked", ajie_achievements_unlocked_count());
    cJSON_AddNumberToObject(root, "achievements_total", AJ_ACH_COUNT);
    cJSON* days = cJSON_AddArrayToObject(root, "days");
    for (int i = 0; i < AJ_STATS_DAYS; i++) cJSON_AddItemToArray(days, cJSON_CreateNumber(st.dated ? ajie_stats_day(i) : 0));
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

// 年度阅读报告（只读，/ajie?k=year）：和设备上的报告页同一份数据。网页只在传书页开着时访问，此时主循环不在写统计。
// Year-in-reading report (read-only, /ajie?k=year): the same data as the on-device page. The web page is only reachable
// while the transfer page is up, when the main loop is not writing statistics.
static char* year_json(void) {
    aj_year_t y;
    ajie_year_compute(&y);
    cJSON* o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddBoolToObject(o, "dated", y.dated);
    cJSON_AddNumberToObject(o, "year", y.year);
    cJSON_AddNumberToObject(o, "goal", y.goal);
    cJSON_AddNumberToObject(o, "finished", y.finished);
    cJSON_AddNumberToObject(o, "total_min", y.total_min);
    cJSON_AddNumberToObject(o, "read_days", y.read_days);
    cJSON_AddNumberToObject(o, "best_streak", y.best_streak);
    cJSON* m = cJSON_AddArrayToObject(o, "month");
    for (int i = 0; i < 12; i++) cJSON_AddItemToArray(m, cJSON_CreateNumber(y.month_min[i]));
    cJSON_AddStringToObject(o, "fav_author", y.fav_author);
    cJSON_AddNumberToObject(o, "fav_author_min", y.fav_author_min);
    cJSON_AddStringToObject(o, "fav_cat", y.fav_cat);
    cJSON_AddNumberToObject(o, "fav_cat_min", y.fav_cat_min);
    cJSON_AddNumberToObject(o, "longest_min", y.longest_min);
    char d[16] = "";
    if (y.longest_day >= 0) {
        int yy, mm, dd;
        ajie_stats_civil(y.longest_day, &yy, &mm, &dd, NULL);
        snprintf(d, sizeof(d), "%04d-%02d-%02d", yy, mm, dd);
    }
    cJSON_AddStringToObject(o, "longest_day", d);
    cJSON_AddStringToObject(o, "longest_title", y.longest_title);
    char* out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

static char* countdown_get(void* ctx) { (void)ctx; return ajie_countdown_to_json(); }
static esp_err_t countdown_set(const char* json, void* ctx) { (void)ctx; return ajie_countdown_from_json(json); }


// 传书网页首页仪表盘与新手任务：只读，数据都来自设备已有状态。/ Dashboard and getting-started tasks for the web page: read-only device state.
static char* dash_json(void) {
    cJSON* o = cJSON_CreateObject();
    if (!o) return NULL;
    const esp_app_desc_t* d = esp_app_get_description();
    cJSON_AddStringToObject(o, "ver", d ? d->version : "");
    cJSON_AddStringToObject(o, "name", ajie_prefs_device_name());  // 设备名称，网页标题用 / device name, used for the page title
    bool chg = false;
    const int pct = aj_battery_percent(&chg);  // 与屏幕一致：充满 100、放电带迟滞 / same as on screen: 100 when full, hysteresis while discharging
    cJSON_AddNumberToObject(o, "bat", pct);
    cJSON_AddNumberToObject(o, "bat_mv", aj_battery_mv());
    cJSON_AddBoolToObject(o, "bat_chg", chg);
    cJSON_AddBoolToObject(o, "bat_full", aj_battery_full());
    cJSON_AddNumberToObject(o, "est_min_read", ajie_rel_est_minutes(true));    // -1 = 数据不足 / not enough data
    cJSON_AddNumberToObject(o, "est_min_idle", ajie_rel_est_minutes(false));
    const int n = ajie_library_scan();
    cJSON_AddNumberToObject(o, "books", n);
    const aj_book_t* r = n > 0 ? ajie_library_recent(0) : NULL;
    if (r) {
        cJSON* rc = cJSON_AddObjectToObject(o, "recent");
        cJSON_AddStringToObject(rc, "title", r->title);
        cJSON_AddNumberToObject(rc, "pct", r->has_progress ? r->pct : 0);
    }
    char ver[24] = "";
    const bool avail = ajie_update_available(ver, sizeof(ver));
    cJSON* u = cJSON_AddObjectToObject(o, "update");
    cJSON_AddBoolToObject(u, "avail", avail && !ajie_update_is_skipped());
    cJSON_AddStringToObject(u, "version", ver);
    cJSON* t = cJSON_AddObjectToObject(o, "tasks");
    cJSON_AddBoolToObject(t, "book", n > 0);
    cJSON_AddBoolToObject(t, "city", ajie_weather_city()[0] != 0);
    cJSON_AddBoolToObject(t, "saver", ajie_prefs_saver() != AJ_SAVER_COVER);
    cJSON_AddBoolToObject(t, "update", ajie_update_url()[0] != 0);
    char* out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

// 在线更新：状态、说明、跳过、检查、安装。/ Online update: state, notes, skip, check, install.
static char* upd_json(void) {
    aj_upd_status_t st;
    ajie_update_status(&st);
    const esp_app_desc_t* d = esp_app_get_description();
    cJSON* o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddNumberToObject(o, "state", (int)st.state);
    cJSON_AddStringToObject(o, "current", d ? d->version : "");
    cJSON_AddStringToObject(o, "version", st.version);
    cJSON_AddStringToObject(o, "date", ajie_update_date());
    cJSON_AddStringToObject(o, "notes", ajie_update_notes());
    cJSON_AddBoolToObject(o, "bootloader_changed", ajie_update_bootloader_changed());
    cJSON_AddBoolToObject(o, "skipped", ajie_update_is_skipped());
    cJSON_AddBoolToObject(o, "busy", ajie_update_busy());
    cJSON_AddBoolToObject(o, "can_cancel", ajie_update_can_cancel());
    cJSON_AddNumberToObject(o, "phase", st.phase);
    cJSON_AddNumberToObject(o, "pct", st.pct);
    cJSON_AddStringToObject(o, "msg", st.msg);
    cJSON_AddStringToObject(o, "url", ajie_update_url());
    char* out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

static esp_err_t upd_cmd(const char* json) {
    cJSON* j = cJSON_Parse(json);
    if (!j) return ESP_ERR_INVALID_ARG;
    const cJSON* c = cJSON_GetObjectItem(j, "cmd");
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (cJSON_IsString(c)) {
        const char* cmd = c->valuestring;
        if (!strcmp(cmd, "check")) err = ajie_update_check_async() ? ESP_OK : ESP_ERR_INVALID_STATE;
        else if (!strcmp(cmd, "install")) err = ajie_update_install_async() ? ESP_OK : ESP_ERR_INVALID_STATE;
        else if (!strcmp(cmd, "skip")) { ajie_update_skip(); err = ESP_OK; }
        else if (!strcmp(cmd, "cancel")) { ajie_update_cancel(); err = ESP_OK; }
        else if (!strcmp(cmd, "url")) {
            const cJSON* u = cJSON_GetObjectItem(j, "url");
            err = cJSON_IsString(u) ? ajie_update_set_url(u->valuestring) : ESP_ERR_INVALID_ARG;
        }
    }
    cJSON_Delete(j);
    return err;
}

// /ajie?k=名字 的扩展数据分发：各模块按名字认领，不认识的返回 NULL（404）。
// Dispatch of /ajie?k=name extension data: each module claims its names; unknown names return NULL (404).
static char* ext_get(const char* name, void* ctx) {
    (void)ctx;
    if (!strcmp(name, "dash")) return dash_json();                // 首页仪表盘 / Dashboard
    if (!strcmp(name, "year")) return year_json();                // 年度阅读报告 / Year-in-reading report
    if (!strcmp(name, "upd")) return upd_json();                  // 在线更新状态 / Online update state
    if (!strcmp(name, "highlights")) return ajie_hl_export_json();  // 书摘导出 / Highlights export
    if (!strcmp(name, "notes_md")) return ajie_notes_md_json();     // 每本书的 Markdown 笔记 / Per-book Markdown notes
    if (!strcmp(name, "notes_job")) {                               // 设备端导出任务状态 / On-device export job state
        char m[96];
        aj_notes_result_t r;
        int st = ajie_notes_job_state(&r, m, sizeof(m));
        cJSON* o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "state", st);
        cJSON_AddStringToObject(o, "msg", m);
        cJSON_AddNumberToObject(o, "books", r.books);
        cJSON_AddNumberToObject(o, "files", r.files);
        cJSON_AddNumberToObject(o, "pushed", r.pushed);
        cJSON_AddNumberToObject(o, "push_failed", r.push_failed);
        char* out = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        return out;
    }
    if (!strcmp(name, "todo")) return ajie_todo_to_json();        // 待办 / To-dos
    if (!strcmp(name, "ha_entities")) return ajie_ha_entities_json();  // 家居实体 / Home entities
    if (!strcmp(name, "shelves")) return ajie_shelves_json();     // 书架分类 / Shelf categories
    if (!strcmp(name, "backup")) return ajie_backup_web_get();    // 下载完整备份 / Download a full backup
    if (!strcmp(name, "memo")) return ajie_memo_to_json();        // 便签 / Sticky notes
    if (!strcmp(name, "remind")) return ajie_remind_to_json();    // 日程提醒 / Reminders
    if (!strcmp(name, "focus")) {                                 // 今日专注（只读）/ Today's focus (read-only)
        char* out = malloc(96);
        if (out) snprintf(out, 96, "{\"today\":%d,\"today_min\":%d,\"week_min\":%d,\"total\":%d}", ajie_focus_today_count(),
                          ajie_focus_today_min(), ajie_focus_week_min(), ajie_focus_total_count());
        return out;
    }
    // 订阅、稍后读、微信读书笔记 / Feeds, read-later, WeRead notes
    if (!strncmp(name, "subs", 4) || !strcmp(name, "later") || !strncmp(name, "wrnote", 6)) return ajie_subs_ext_get(name);
    if (!strcmp(name, "habits") || !strcmp(name, "ledger")) return ajie_life_ext_get(name);  // 习惯、记账 / Habits, ledger
    if (!strcmp(name, "crash")) return ajie_rel_crash_json();  // 最近崩溃报告（只读）/ Latest crash report (read-only)
    if (!strcmp(name, "users")) return ajie_users_json();         // 用户列表 / Users
    if (!strcmp(name, "theme")) return ajie_theme_json();         // 主题导出 / Theme export
    // 截屏列表与图片（base64）、通知列表 / Screenshot list and images (base64), notifications
    if (!strcmp(name, "shots") || !strncmp(name, "shot_", 5) || !strcmp(name, "notify")) return ajie_sysx_ext_get(name);
    return NULL;
}

// 整表替换：待办、便签、提醒。/ Whole-list replacement: to-dos, notes, reminders.
static esp_err_t ext_set(const char* name, const char* json, size_t len, void* ctx) {
    (void)ctx;
    (void)len;
    if (!strcmp(name, "upd_cmd")) return upd_cmd(json);             // 在线更新操作 / Online update commands
    if (!strcmp(name, "year_goal")) {                               // 年度读书目标：{"goal":12} / Year goal
        cJSON* r = cJSON_Parse(json);
        const cJSON* g = r ? cJSON_GetObjectItem(r, "goal") : NULL;
        const bool ok = cJSON_IsNumber(g) && ajie_stats_set_year_goal((int)g->valuedouble);
        cJSON_Delete(r);
        return ok ? ESP_OK : ESP_ERR_INVALID_ARG;
    }
    if (!strcmp(name, "todo")) return ajie_todo_from_json(json);
    if (!strcmp(name, "ha_entities")) return ajie_ha_entities_set(json);
    if (!strcmp(name, "shelves")) return ajie_shelves_set_json(json);
    if (!strcmp(name, "backup")) return ajie_backup_web_put(json, len);  // 存到 TF 卡，设备上恢复 / Saved to TF, restored on device
    if (!strcmp(name, "memo")) return ajie_memo_from_json(json);
    if (!strcmp(name, "remind")) return ajie_remind_from_json(json);
    if (!strncmp(name, "subs", 4) || !strcmp(name, "later") || !strcmp(name, "wrnotes")) return ajie_subs_ext_set(name, json, len);
    if (!strcmp(name, "habits") || !strcmp(name, "ledger")) return ajie_life_ext_set(name, json, len);
    if (!strcmp(name, "users")) return ajie_users_set_json(json);   // 改名（可中文）/ Rename (Chinese allowed)
    if (!strcmp(name, "theme")) return ajie_theme_set_json(json);   // 主题导入 / Theme import
    if (!strcmp(name, "poems")) return ajie_theme_set_poems(json);  // 自定义开机诗句 / Custom boot poems
    if (!strcmp(name, "shot_del") || !strcmp(name, "notify_clear")) return ajie_sysx_ext_set(name, json);  // 删截屏、清通知
    return ESP_ERR_NOT_FOUND;
}

static const read_pico_transfer_hooks_t k_hooks = {
    .settings_get = settings_get,
    .settings_set = settings_set,
    .stats_get = stats_get,
    .countdown_get = countdown_get,
    .countdown_set = countdown_set,
    .ext_get = ext_get,
    .ext_set = ext_set,
    .book_import_zip = ajie_book_import_zip,
    .book_post_upload = ajie_book_post_upload,
};

const read_pico_transfer_hooks_t* ajie_web_hooks(void) { return &k_hooks; }
