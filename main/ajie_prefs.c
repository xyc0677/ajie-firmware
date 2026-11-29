/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 偏好设置。见 ajie_prefs.h。/ AJie preferences. See ajie_prefs.h.
 */
#include "ajie_prefs.h"

#include <stdio.h>

#include <string.h>

#include "ajie_nvs_schema.h"
#include "ajie_reliability.h"
#include "ajie_ui.h"
#include "ajie_userdata.h"
#include "book_image.h"
#include "nvs.h"

#define NS "ajie"

static uint8_t s_saver = AJ_SAVER_COVER;
static uint8_t s_sleep_min = 5;
static uint8_t s_sort = AJ_SORT_RECENT;
static uint8_t s_weread_ok;
static uint8_t s_clock;
static uint8_t s_style;
static uint8_t s_refresh = 1;  // 0 清晰 1 柔和 2 流畅 / 0 crisp, 1 soft, 2 smooth
static uint8_t s_text_clarity = 2;  // 文字清晰度：0 柔和 1 标准 2 锐利 3 纯黑白 / Text clarity: 0 soft .. 3 binary
static uint8_t s_open_anim = 0;  // 开书动画默认关：4 步 DU 约 0.9 s，纯拖慢开书 / default off: 4 DU steps cost ~0.9 s before the book even starts parsing
static uint8_t s_key_turn = 1;
static uint8_t s_frame_mode, s_frame_style;  ///< 图片锁屏换图方式/样式 / Picture-lock pick mode and style
static uint16_t s_frame_idx;                 ///< 顺序/固定下标 / Index for order and fixed
static uint8_t s_ov_bg, s_ov_pos, s_ov_pick;  ///< 透明图片：背景/位置/换图 / Transparent picture: background, position, pick
static uint16_t s_ov_idx;                     ///< 透明图片顺序下标 / Transparent picture order index
static uint8_t s_shelf_view;     ///< 书架视图 / Shelf view
static uint8_t s_pwr_turn = 1;
static uint8_t s_touch_catch = 0;  ///< 刷屏时补发点按（实验，默认关）/ replay taps made during a push (experiment, off)
static uint8_t s_smart_refresh = 1;  ///< 智能刷新（按内容选刷法与区域，默认开）/ smart present (default on)
static uint8_t s_idle_settle = 0;    ///< 静置整理（默认关）/ idle settle (default off)
static uint8_t s_img_dither = 0;   ///< 图片抖动 0 Bayer4 1 Bayer8 2 蓝噪声 / Image dither
static uint8_t s_img_gamma = 1;    ///< 图片灰阶曲线档 / Image gray curve step
static uint8_t s_img_levels = 1;   ///< 图片自动色阶 / Image auto levels
static uint8_t s_deghost = 0;   ///< 去残影 0 关 1 墨迹附近 2 整屏 / Deghost 0 off 1 near ink 2 whole
static uint8_t s_night;          ///< 夜间模式（全局反色）/ Night mode (global invert)   ///< 阅读时电源键翻页 / Power key turns pages while reading
static char s_shelf_dir[96];     ///< 指定的书架目录（空 = 无）/ Custom shelf folder (empty = none)
// 首页默认（schema 2 起）：只有“在读”卡；小组件由用户在“首页卡片组”里自己加。老用户没明确设置过的按老缺省固定（见 migrate_user）。
// Home default (from schema 2): the reading card only; widgets are added by the user in "Home card deck". Old users who never
// chose keep the old default (see migrate_user).
#define HOME_WIDGET_DEFAULT AJ_HOME_RECENT
#define HOME_WIDGET_OLD_DEFAULT AJ_HOME_STATS
#define AJ_PREFS_SCHEMA 2
static uint8_t s_home = HOME_WIDGET_DEFAULT;
static uint8_t s_lean;  ///< 精简模式：应用页只留阅读相关（整机设置，默认关）/ Lean mode: the apps page keeps reading-related apps only (device-wide, default off)
// 首页卡片组：哪些小组件出现在首页的卡片组里（位 = aj_home_widget_t，按用户存）。/ Home card deck: which widgets appear (bit = aj_home_widget_t, per user).
#define HOME_CARDS_OLD_DEFAULT ((1u << AJ_HOME_STATS) | (1u << AJ_HOME_CALENDAR) | (1u << AJ_HOME_POEM) | (1u << AJ_HOME_WEATHER) | (1u << AJ_HOME_COUNTDOWN))
#define HOME_CARDS_DEFAULT 0u
static uint32_t s_home_cards = HOME_CARDS_DEFAULT;
static uint8_t s_auto_time = 1;
static int16_t s_tz_min = 480;   ///< 本地时区偏移（分钟）/ Local UTC offset in minutes
static uint8_t s_tz_auto = 1;    ///< 跟随天气城市 / Follow the weather city
static const uint8_t k_sleep_steps[] = { 2, 5, 10, 30, 0 };
// 主题（方块风格内的变化，按用户存）。/ Theme (variations within the Blocks style, per user).
static uint8_t s_icon_style, s_deco = 1, s_clock_size, s_poems;
static char s_pack[32];
static const aj_poem_src_t* s_poem_src;

// 这些键跟着用户走（存当前用户的命名空间），其余是整机设置。/ These keys follow the user; the rest are device-wide.
static bool user_key(const char* key) {
    static const char* const k[] = { "saver", "sort", "clock", "home", "homecards", "ticon", "tdeco", "tclk", "tpoem", "tpack" };
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (!strcmp(k[i], key)) return true;
    return false;
}

static esp_err_t open_for(const char* key, int mode, nvs_handle_t* h) {
    return user_key(key) ? ajie_user_nvs_open(NS, mode, h) : nvs_open(NS, mode, h);
}

// 写 NVS：写前先过余量护栏；满了就清理旧记录后重试一次，设置不会因为存储满而悄悄丢掉。
// NVS write: pass the headroom guard first; when full, clean old records and retry once so a setting is never silently lost.
static bool nvs_full_err(esp_err_t e) {
    return e == ESP_ERR_NVS_NOT_ENOUGH_SPACE || e == ESP_ERR_NVS_PAGE_FULL || e == ESP_ERR_NVS_NO_FREE_PAGES;
}

static void put(const char* key, uint8_t v) {
    ajie_rel_nvs_guard();
    nvs_handle_t h;
    if (open_for(key, NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t e = nvs_set_u8(h, key, v);
    if (nvs_full_err(e)) {
        (void)ajie_rel_nvs_cleanup();
        e = nvs_set_u8(h, key, v);
    }
    if (e == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

/* ---- 键版本迁移 / Key schema migration ----
 * 用户命名空间的探测键：只要有一个存在，就说明这是老设备（用户写过设置）。
 * Probe keys of the per-user namespace: if one exists this is an old device (the user wrote settings). */
static bool user_ns_existing(nvs_handle_t h) {
    static const char* const probe[] = { "saver", "sort", "clock", "home", "homecards", "ticon", "tdeco", "tclk", "tpoem", "tpack",
                                         "sleep", "wr_ok", "txt_clr", "kturn", "refresh3", "tz", "tzauto" };
    for (unsigned i = 0; i < sizeof(probe) / sizeof(probe[0]); i++) {
        size_t n = 0;
        uint8_t v8;
        uint32_t v32;
        if (nvs_get_u8(h, probe[i], &v8) == ESP_OK || nvs_get_u32(h, probe[i], &v32) == ESP_OK ||
            nvs_get_blob(h, probe[i], NULL, &n) == ESP_OK)
            return true;
    }
    return false;
}

// schema 1 -> 2：首页默认改成只有“在读”卡。老设备上没明确设置过“首页组件 / 首页卡片组”的，按老缺省写下来，外观不变。
// schema 1 -> 2: the home default became the reading card only. On an old device that never set "home widget / card deck",
// write the old defaults down so nothing changes for that user.
static void migrate_user(nvs_handle_t h, int from, int to, bool existing) {
    if (from == 1 && to == 2 && existing) {
        uint8_t v;
        uint32_t m;
        if (nvs_get_u8(h, "home", &v) != ESP_OK) nvs_set_u8(h, "home", HOME_WIDGET_OLD_DEFAULT);
        if (nvs_get_u32(h, "homecards", &m) != ESP_OK) nvs_set_u32(h, "homecards", HOME_CARDS_OLD_DEFAULT);
    }
}

static void schema_user_ns(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    ajie_nvs_schema_run(h, AJ_PREFS_SCHEMA, migrate_user, user_ns_existing(h));
    nvs_close(h);
}

// 按用户的那部分：先回默认值再读，换用户时新用户没存过的项不会沿用上一个人的。
// The per-user part: reset to defaults first so a new user does not inherit the previous one's values.
static void load_user(void) {
    schema_user_ns();  // 先迁移再读：老设备的首页缺省在这里固定 / migrate before reading: an old device's home default is frozen here
    s_saver = AJ_SAVER_COVER;
    s_sort = AJ_SORT_RECENT;
    s_clock = 0;
    s_home = HOME_WIDGET_DEFAULT;
    s_home_cards = HOME_CARDS_DEFAULT;
    s_icon_style = 0;
    s_deco = 1;
    s_clock_size = 0;
    s_poems = 0;
    s_pack[0] = 0;
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(h, "saver", &v) == ESP_OK && v < AJ_SAVER_COUNT) s_saver = v;
    if (nvs_get_u8(h, "sort", &v) == ESP_OK && v < AJ_SORT_COUNT) s_sort = v;
    if (nvs_get_u8(h, "clock", &v) == ESP_OK && v < 3) s_clock = v;
    if (nvs_get_u8(h, "home", &v) == ESP_OK && v < AJ_HOME_COUNT) s_home = v;
    {
        uint32_t m;
        if (nvs_get_u32(h, "homecards", &m) == ESP_OK) s_home_cards = m & ((1u << AJ_HOME_COUNT) - 1);
    }
    if (nvs_get_u8(h, "ticon", &v) == ESP_OK && v < 2) s_icon_style = v;
    if (nvs_get_u8(h, "tdeco", &v) == ESP_OK && v < 3) s_deco = v;
    if (nvs_get_u8(h, "tclk", &v) == ESP_OK && v < 2) s_clock_size = v;
    if (nvs_get_u8(h, "tpoem", &v) == ESP_OK && v < 2) s_poems = v;
    size_t n = sizeof(s_pack) - 1;
    if (nvs_get_blob(h, "tpack", s_pack, &n) != ESP_OK) n = 0;
    s_pack[n < sizeof(s_pack) ? n : sizeof(s_pack) - 1] = 0;
    nvs_close(h);
}

void ajie_prefs_init(void) {
    load_user();
    {
        // 整机命名空间与默认用户共用 "ajie"：当前用户不是 0 时，这里补做默认用户那一份迁移。
        // The device-wide namespace is also user 0's: when another user is active, run user 0's migration here.
        nvs_handle_t gh;
        if (nvs_open(NS, NVS_READWRITE, &gh) == ESP_OK) {
            ajie_nvs_schema_run(gh, AJ_PREFS_SCHEMA, migrate_user, user_ns_existing(gh));
            nvs_close(gh);
        }
    }
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) { ajie_prefs_apply_image(); return; }
    uint8_t v;
    if (nvs_get_u8(h, "sleep", &v) == ESP_OK) {
        for (unsigned i = 0; i < sizeof(k_sleep_steps); i++) if (k_sleep_steps[i] == v) s_sleep_min = v;
    }
    if (nvs_get_u8(h, "wr_ok", &v) == ESP_OK) s_weread_ok = v ? 1 : 0;
    if (nvs_get_u8(h, "lean", &v) == ESP_OK) s_lean = v ? 1 : 0;
    if (nvs_get_u8(h, "style", &v) == ESP_OK && v < 2) s_style = v;
    // refresh2：旧的 "refresh" 多半只是当时的默认“柔和”（页面级 GL16 约 0.47 s），换键让所有人先回到默认“流畅”
    // （DU 约 0.23 s），想要柔和/清晰仍可在设置里再选。/ The old "refresh" was mostly just the then-default Soft
    // (page-level GL16, ~0.47 s); a new key moves everyone to the Smooth default (DU, ~0.23 s); Soft/Crisp stay selectable.
    if (nvs_get_u8(h, "refresh3", &v) == ESP_OK && v < 3) s_refresh = v;
    if (nvs_get_u8(h, "txt_clr", &v) == ESP_OK && v < 4) s_text_clarity = v;
    if (nvs_get_u8(h, "oanim2", &v) == ESP_OK) s_open_anim = v ? 1 : 0;
    if (nvs_get_u8(h, "kturn", &v) == ESP_OK) s_key_turn = v ? 1 : 0;
    if (nvs_get_u8(h, "frmode", &v) == ESP_OK && v < 3) s_frame_mode = v;
    if (nvs_get_u8(h, "frstyle", &v) == ESP_OK && v < 2) s_frame_style = v;
    { uint16_t w; if (nvs_get_u16(h, "fridx", &w) == ESP_OK) s_frame_idx = w; }
    if (nvs_get_u8(h, "ovbg", &v) == ESP_OK && v < 2) s_ov_bg = v;
    if (nvs_get_u8(h, "ovpos", &v) == ESP_OK && v < 3) s_ov_pos = v;
    if (nvs_get_u8(h, "ovpick", &v) == ESP_OK && v < 2) s_ov_pick = v;
    { uint16_t w; if (nvs_get_u16(h, "ovidx", &w) == ESP_OK) s_ov_idx = w; }
    if (nvs_get_u8(h, "pwrturn", &v) == ESP_OK) s_pwr_turn = v ? 1 : 0;
    if (nvs_get_u8(h, "tcatch", &v) == ESP_OK) s_touch_catch = v ? 1 : 0;
    if (nvs_get_u8(h, "smartrf", &v) == ESP_OK) s_smart_refresh = v ? 1 : 0;
    if (nvs_get_u8(h, "settle", &v) == ESP_OK) s_idle_settle = v ? 1 : 0;
    if (nvs_get_u8(h, "imgdth", &v) == ESP_OK && v < 3) s_img_dither = v;
    if (nvs_get_u8(h, "imggam", &v) == ESP_OK && v < 5) s_img_gamma = v;
    if (nvs_get_u8(h, "imglvl", &v) == ESP_OK) s_img_levels = v ? 1 : 0;
    if (nvs_get_u8(h, "night", &v) == ESP_OK) s_night = v ? 1 : 0;
    if (nvs_get_u8(h, "deghost", &v) == ESP_OK && v < 3) s_deghost = v;
    if (nvs_get_u8(h, "shview", &v) == ESP_OK && v < 3) s_shelf_view = v;
    {
        size_t sn = sizeof(s_shelf_dir) - 1;
        if (nvs_get_blob(h, "shelfdir", s_shelf_dir, &sn) != ESP_OK) sn = 0;
        s_shelf_dir[sn < sizeof(s_shelf_dir) ? sn : sizeof(s_shelf_dir) - 1] = 0;
    }
    if (nvs_get_u8(h, "atime", &v) == ESP_OK) s_auto_time = v ? 1 : 0;
    // 时区按刻钟存，+48 偏移成无符号。/ Time zone stored in quarter hours, biased by 48.
    if (nvs_get_u8(h, "tz", &v) == ESP_OK && v <= 104) s_tz_min = (int16_t)((v - 48) * 15);
    if (nvs_get_u8(h, "tzauto", &v) == ESP_OK) s_tz_auto = v ? 1 : 0;
    nvs_close(h);
    ajie_prefs_apply_image();
}

aj_saver_t ajie_prefs_saver(void) { return (aj_saver_t)s_saver; }
void ajie_prefs_set_saver(aj_saver_t v) {
    if (v >= AJ_SAVER_COUNT) return;
    s_saver = (uint8_t)v;
    put("saver", s_saver);
}
const char* ajie_saver_name(aj_saver_t v) {
    switch (v) {
        case AJ_SAVER_COVER: return "书籍封面";
        case AJ_SAVER_POEM: return "日期诗文";
        case AJ_SAVER_PHOTO: return "我的图片";
        case AJ_SAVER_CLASSIC: return "经典";
        case AJ_SAVER_STATS: return "阅读足迹";
        case AJ_SAVER_RESUME: return "保留当前页";
        case AJ_SAVER_ALMANAC: return "老黄历";
        case AJ_SAVER_CALENDAR: return "日历页";
        case AJ_SAVER_MOSAIC: return "方块拼贴";
        case AJ_SAVER_FRAME: return "图片锁屏";
        case AJ_SAVER_TICKET: return "阅读小票";
        case AJ_SAVER_OVERLAY: return "透明图片";
        default: return "";
    }
}

int ajie_prefs_auto_sleep_min(void) { return s_sleep_min; }
void ajie_prefs_cycle_auto_sleep(void) {
    unsigned i = 0;
    while (i < sizeof(k_sleep_steps) && k_sleep_steps[i] != s_sleep_min) i++;
    s_sleep_min = k_sleep_steps[(i + 1) % sizeof(k_sleep_steps)];
    put("sleep", s_sleep_min);
}

aj_sort_t ajie_prefs_sort(void) { return (aj_sort_t)s_sort; }
void ajie_prefs_set_sort(aj_sort_t v) {
    if (v >= AJ_SORT_COUNT) return;
    s_sort = (uint8_t)v;
    put("sort", s_sort);
}

bool ajie_prefs_weread_ok(void) { return s_weread_ok != 0; }
void ajie_prefs_set_weread_ok(void) {
    s_weread_ok = 1;
    put("wr_ok", 1);
}

int ajie_prefs_clock_style(void) { return s_clock; }
void ajie_prefs_cycle_clock_style(void) {
    s_clock = (uint8_t)((s_clock + 1) % 3);
    put("clock", s_clock);
}
const char* ajie_clock_style_name(int v) {
    static const char* const n[3] = { "大字数字", "指针表盘", "日历" };
    return v >= 0 && v < 3 ? n[v] : "";
}

bool ajie_prefs_lean(void) { return s_lean != 0; }
void ajie_prefs_set_lean(bool on) { s_lean = on ? 1 : 0; put("lean", s_lean); }

uint32_t ajie_prefs_home_cards(void) { return s_home_cards; }
void ajie_prefs_toggle_home_card(int w) {
    if (w < 0 || w >= AJ_HOME_COUNT) return;
    s_home_cards ^= 1u << w;
    nvs_handle_t h;
    ajie_rel_nvs_guard();
    if (open_for("homecards", NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t e = nvs_set_u32(h, "homecards", s_home_cards);
    if (nvs_full_err(e)) { (void)ajie_rel_nvs_cleanup(); e = nvs_set_u32(h, "homecards", s_home_cards); }
    if (e == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

aj_home_widget_t ajie_prefs_home_widget(void) { return (aj_home_widget_t)s_home; }
void ajie_prefs_cycle_home_widget(void) {
    s_home = (uint8_t)((s_home + 1) % AJ_HOME_COUNT);
    put("home", s_home);
}
const char* ajie_home_widget_name(aj_home_widget_t v) {
    switch (v) {
        case AJ_HOME_STATS: return "阅读概览";
        case AJ_HOME_CALENDAR: return "月历";
        case AJ_HOME_POEM: return "今日诗词";
        case AJ_HOME_RECENT: return "最近阅读";
        case AJ_HOME_WEATHER: return "天气";
        case AJ_HOME_COUNTDOWN: return "倒数日";
        case AJ_HOME_WORLD: return "世界时钟";
        case AJ_HOME_PROGRESS: return "时间进度";
        case AJ_HOME_MOON: return "月相";
        case AJ_HOME_SUN: return "日出日落";
        case AJ_HOME_TERMS: return "节气节日";
        case AJ_HOME_DEVICE: return "电量与存储";
        case AJ_HOME_ACHIEVE: return "下一个成就";
        case AJ_HOME_TODO: return "待办";
        case AJ_HOME_MEMO: return "便签";
        case AJ_HOME_HA: return "家居";
        case AJ_HOME_DAILY: return "每日一篇";
        case AJ_HOME_HABITS: return "习惯";
        case AJ_HOME_AGENDA: return "日程";
        default: return "";
    }
}

bool ajie_prefs_auto_time(void) { return s_auto_time != 0; }
void ajie_prefs_set_auto_time(bool on) {
    s_auto_time = on ? 1 : 0;
    put("atime", s_auto_time);
}

void ajie_prefs_reset(void) {
    nvs_handle_t h;
    // 非默认用户的个人设置在自己的命名空间里，一起清掉。/ A non-default user's own keys live in their namespace; clear them too.
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        uint8_t keep = s_weread_ok;
        nvs_erase_all(h);
        if (keep) nvs_set_u8(h, "wr_ok", 1);
        nvs_commit(h);
        nvs_close(h);
    }
    s_saver = AJ_SAVER_COVER;
    s_sleep_min = 5;
    s_sort = AJ_SORT_RECENT;
    s_clock = 0;
    s_style = 0;
    s_refresh = 1;
    s_text_clarity = 2;
    s_tz_auto = 1;
    s_open_anim = 0;
    s_key_turn = 1;
    s_frame_mode = 0; s_frame_style = 0; s_frame_idx = 0;
    s_ov_bg = 0; s_ov_pos = 0; s_ov_pick = 0; s_ov_idx = 0;
    s_pwr_turn = 1;
    s_touch_catch = 0;
    s_smart_refresh = 1;
    s_idle_settle = 0;
    s_shelf_view = 0;
    s_shelf_dir[0] = 0;
    s_lean = 0;
    s_home = HOME_WIDGET_DEFAULT;
    s_home_cards = HOME_CARDS_DEFAULT;
    s_auto_time = 1;
    s_icon_style = 0;
    s_deco = 1;
    s_clock_size = 0;
    s_poems = 0;
    s_pack[0] = 0;
}

int ajie_prefs_style(void) { return s_style; }
void ajie_prefs_cycle_style(void) {
    s_style = (uint8_t)((s_style + 1) % 2);
    put("style", s_style);
}
const char* ajie_style_name(int v) { return v == 1 ? "简约" : "方块"; }

bool ajie_prefs_set_auto_sleep(int m) {
    for (unsigned i = 0; i < sizeof(k_sleep_steps); i++) {
        if (k_sleep_steps[i] == m) { s_sleep_min = (uint8_t)m; put("sleep", s_sleep_min); return true; }
    }
    return false;
}
void ajie_prefs_set_style(int v) { if (v >= 0 && v < 2) { s_style = (uint8_t)v; put("style", s_style); } }
void ajie_prefs_set_clock_style(int v) { if (v >= 0 && v < 3) { s_clock = (uint8_t)v; put("clock", s_clock); } }
void ajie_prefs_set_home_widget(int v) { if (v >= 0 && v < AJ_HOME_COUNT) { s_home = (uint8_t)v; put("home", s_home); } }

int ajie_prefs_refresh(void) { return s_refresh; }
void ajie_prefs_set_refresh(int v) { if (v >= 0 && v < 3) { s_refresh = (uint8_t)v; put("refresh3", s_refresh); } }
int ajie_prefs_text_clarity(void) { return s_text_clarity; }
void ajie_prefs_set_text_clarity(int v) { if (v >= 0 && v < 4) { s_text_clarity = (uint8_t)v; put("txt_clr", s_text_clarity); } }
bool ajie_prefs_open_anim(void) { return s_open_anim != 0; }
void ajie_prefs_set_open_anim(bool on) { s_open_anim = on ? 1 : 0; put("oanim2", s_open_anim); }
int ajie_prefs_shelf_view(void) { return s_shelf_view; }
void ajie_prefs_set_shelf_view(int v) { if (v >= 0 && v < 3) { s_shelf_view = (uint8_t)v; put("shview", s_shelf_view); } }
int ajie_prefs_deghost(void) { return s_deghost; }
void ajie_prefs_set_deghost(int v) { if (v >= 0 && v < 3) { s_deghost = (uint8_t)v; put("deghost", s_deghost); } }
bool ajie_prefs_night(void) { return s_night != 0; }
void ajie_prefs_set_night(bool on) { s_night = on ? 1 : 0; put("night", s_night); }
int ajie_prefs_img_dither(void) { return s_img_dither; }
void ajie_prefs_set_img_dither(int v) { if (v >= 0 && v < 3) { s_img_dither = (uint8_t)v; aj_set_img_dither(v); put("imgdth", s_img_dither); } }
int ajie_prefs_img_gamma(void) { return s_img_gamma; }
void ajie_prefs_set_img_gamma(int v) { if (v >= 0 && v < 5) { s_img_gamma = (uint8_t)v; aj_set_img_gamma(v); put("imggam", s_img_gamma); } }
bool ajie_prefs_img_levels(void) { return s_img_levels != 0; }
void ajie_prefs_set_img_levels(bool on) { s_img_levels = on ? 1 : 0; book_image_set_autolevel(on); put("imglvl", s_img_levels); }
/// 把已存的图片显示设置推给绘制/解码层（启动时、恢复默认后）。/ Push the stored image settings to the draw/decode layers (boot, after a reset).
void ajie_prefs_apply_image(void) { aj_set_img_dither(s_img_dither); aj_set_img_gamma(s_img_gamma); book_image_set_autolevel(s_img_levels); }
bool ajie_prefs_smart_refresh(void) { return s_smart_refresh != 0; }
void ajie_prefs_set_smart_refresh(bool on) { s_smart_refresh = on ? 1 : 0; put("smartrf", s_smart_refresh); }
bool ajie_prefs_idle_settle(void) { return s_idle_settle != 0; }
void ajie_prefs_set_idle_settle(bool on) { s_idle_settle = on ? 1 : 0; put("settle", s_idle_settle); }
bool ajie_prefs_touch_catch(void) { return s_touch_catch != 0; }
void ajie_prefs_set_touch_catch(bool on) { s_touch_catch = on ? 1 : 0; put("tcatch", s_touch_catch); }
bool ajie_prefs_pwr_turn(void) { return s_pwr_turn != 0; }
void ajie_prefs_set_pwr_turn(bool on) { s_pwr_turn = on ? 1 : 0; put("pwrturn", s_pwr_turn); }
const char* ajie_prefs_shelf_dir(void) { return s_shelf_dir; }
void ajie_prefs_set_shelf_dir(const char* dir) {
    if (dir && strlen(dir) >= sizeof(s_shelf_dir)) return;
    snprintf(s_shelf_dir, sizeof(s_shelf_dir), "%s", dir ? dir : "");
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (s_shelf_dir[0]) nvs_set_blob(h, "shelfdir", s_shelf_dir, strlen(s_shelf_dir));
    else nvs_erase_key(h, "shelfdir");
    nvs_commit(h);
    nvs_close(h);
}
int ajie_prefs_frame_mode(void) { return s_frame_mode; }
void ajie_prefs_set_frame_mode(int v) { if (v >= 0 && v < 3) { s_frame_mode = (uint8_t)v; put("frmode", s_frame_mode); } }
int ajie_prefs_frame_style(void) { return s_frame_style; }
void ajie_prefs_set_frame_style(int v) { if (v >= 0 && v < 2) { s_frame_style = (uint8_t)v; put("frstyle", s_frame_style); } }
int ajie_prefs_frame_index(void) { return s_frame_idx; }
void ajie_prefs_set_frame_index(int v) {
    if (v < 0 || v > 65535 || v == s_frame_idx) return;
    s_frame_idx = (uint16_t)v;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u16(h, "fridx", s_frame_idx);
    nvs_commit(h);
    nvs_close(h);
}
int ajie_prefs_overlay_bg(void) { return s_ov_bg; }
void ajie_prefs_set_overlay_bg(int v) { if (v >= 0 && v < 2) { s_ov_bg = (uint8_t)v; put("ovbg", s_ov_bg); } }
int ajie_prefs_overlay_pos(void) { return s_ov_pos; }
void ajie_prefs_set_overlay_pos(int v) { if (v >= 0 && v < 3) { s_ov_pos = (uint8_t)v; put("ovpos", s_ov_pos); } }
int ajie_prefs_overlay_pick(void) { return s_ov_pick; }
void ajie_prefs_set_overlay_pick(int v) { if (v >= 0 && v < 2) { s_ov_pick = (uint8_t)v; put("ovpick", s_ov_pick); } }
int ajie_prefs_overlay_index(void) { return s_ov_idx; }
void ajie_prefs_set_overlay_index(int v) {
    if (v < 0 || v > 65535 || v == s_ov_idx) return;
    s_ov_idx = (uint16_t)v;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u16(h, "ovidx", s_ov_idx);
    nvs_commit(h);
    nvs_close(h);
}
bool ajie_prefs_key_turn(void) { return s_key_turn != 0; }
void ajie_prefs_set_key_turn(bool on) { s_key_turn = on ? 1 : 0; put("kturn", s_key_turn); }

int ajie_prefs_tz_offset_min(void) { return s_tz_min; }
void ajie_prefs_set_tz_offset_min(int minutes) {
    if (minutes < -12 * 60 || minutes > 14 * 60 || minutes % 15) return;
    if (minutes == s_tz_min) return;
    s_tz_min = (int16_t)minutes;
    put("tz", (uint8_t)(minutes / 15 + 48));
}
bool ajie_prefs_tz_auto(void) { return s_tz_auto; }
void ajie_prefs_set_tz_auto(bool on) { s_tz_auto = on ? 1 : 0; put("tzauto", s_tz_auto); }
void ajie_tz_name(int minutes, char* out, int n) {
    const int a = minutes < 0 ? -minutes : minutes;
    if (a % 60) snprintf(out, n, "UTC%c%d:%02d", minutes < 0 ? '-' : '+', a / 60, a % 60);
    else snprintf(out, n, "UTC%c%d", minutes < 0 ? '-' : '+', a / 60);
}

/* ---- 主题 / Theme ---- */

int ajie_prefs_icon_style(void) { return s_icon_style; }
void ajie_prefs_set_icon_style(int v) { if (v >= 0 && v < 2) { s_icon_style = (uint8_t)v; put("ticon", s_icon_style); } }
int ajie_prefs_deco(void) { return s_deco; }
void ajie_prefs_set_deco(int v) { if (v >= 0 && v < 3) { s_deco = (uint8_t)v; put("tdeco", s_deco); } }
int ajie_prefs_clock_size(void) { return s_clock_size; }
void ajie_prefs_set_clock_size(int v) { if (v >= 0 && v < 2) { s_clock_size = (uint8_t)v; put("tclk", s_clock_size); } }
int ajie_prefs_poems(void) { return s_poems; }
void ajie_prefs_set_poems(int v) { if (v >= 0 && v < 2) { s_poems = (uint8_t)v; put("tpoem", s_poems); } }
const char* ajie_prefs_saver_pack(void) { return s_pack; }
void ajie_prefs_set_saver_pack(const char* name) {
    // 只接受一层文件夹名。/ A single folder name only.
    if (!name || strlen(name) >= sizeof(s_pack) || strchr(name, '/') || strstr(name, "..")) return;
    snprintf(s_pack, sizeof(s_pack), "%s", name);
    nvs_handle_t h;
    if (open_for("tpack", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "tpack", s_pack, strlen(s_pack));
    nvs_commit(h);
    nvs_close(h);
}
void ajie_prefs_saver_dir(char* out, int n) {
    if (s_pack[0]) snprintf(out, (size_t)n, AJ_SAVER_ROOT "/%s", s_pack);
    else snprintf(out, (size_t)n, AJ_SAVER_ROOT);
}
const aj_poem_src_t* ajie_prefs_poem_src(void) {
    return s_poems == 1 && s_poem_src && s_poem_src->count() > 0 ? s_poem_src : NULL;
}
void ajie_prefs_set_poem_src(const aj_poem_src_t* src) { s_poem_src = src; }
