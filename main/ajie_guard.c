/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 门卫：开机密码、儿童模式拦截与计时。见 ajie_guard.h。
 * AJie guard: boot passcode, kid-mode blocking and timers. See ajie_guard.h.
 */
#include "ajie_guard.h"

#include <string.h>

#include "ajie_common.h"
#include "ajie_lock_pages.h"
#include "ajie_secure.h"
#include "ajie_stats.h"
#include "ajie_theme.h"
#include "ajie_user.h"
#include "esp_timer.h"

extern const app_desc_t app_book, app_transfer, app_sd, app_font_pick, app_selftest;
extern const app_desc_t app_ajie_settings, app_ajie_transfer, app_ajie_weread, app_ajie_sync, app_ajie_ha,
    app_ajie_files, app_ajie_backup, app_ajie_netdiag, app_ajie_fontstore, app_ajie_subs, app_ajie_market,
    app_ajie_trmnl, app_ajie_status, app_ajie_fonts, app_ajie_about, app_ajie_frame, app_ajie_daily;

#define PARENT_WINDOW_MS (5 * 60 * 1000)
#define EYE_EVERY_MS (20 * 60 * 1000)

static bool s_need_unlock;
static const app_desc_t* s_after;
static int64_t s_parent_until_ms;
static int64_t s_eye_since_ms;
// 儿童计时：日期没对上时自己按在阅读器里的时间累计。/ Kid timer: count reader time ourselves when undated.
static int64_t s_read_ms, s_last_poll_ms;
static int32_t s_day = -1;
static int s_bonus_min;
static bool s_no_limit_today;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

/* ---- 主循环钩子 / Loop hooks ---- */

const app_desc_t* ajie_guard_boot_page(const app_desc_t* first) {
    s_eye_since_ms = now_ms();
    if (!ajie_pin_is_set(AJ_PIN_BOOT)) return first;
    s_need_unlock = true;
    ajie_pinpad_prepare(AJ_PP_UNLOCK, AJ_PIN_BOOT, AJ_ACT_NONE, NULL);
    return &app_ajie_pinpad;
}

bool ajie_guard_on_wake(void) {
    s_eye_since_ms = now_ms();
    s_parent_until_ms = 0;
    if (!ajie_pin_is_set(AJ_PIN_BOOT)) return false;
    s_need_unlock = true;
    ajie_pinpad_prepare(AJ_PP_UNLOCK, AJ_PIN_BOOT, AJ_ACT_NONE, NULL);
    return true;
}

static void roll_day(void) {
    const int32_t d = ajie_stats_today();
    if (d == s_day) return;
    s_day = d;
    s_read_ms = 0;
    s_bonus_min = 0;
    s_no_limit_today = false;
}

int ajie_guard_used_min(void) {
    aj_stats_t st;
    ajie_stats_get(&st);
    const int own = (int)(s_read_ms / 60000);
    return st.dated && st.today_min > own ? st.today_min : own;
}

int ajie_guard_limit_min(void) {
    aj_kid_t k;
    ajie_kid_get(ajie_user_current(), &k);
    return k.limit_min ? k.limit_min + s_bonus_min : 0;
}

bool ajie_guard_rest_due(void) {
    if (!ajie_kid_active() || s_no_limit_today) return false;
    const int lim = ajie_guard_limit_min();
    return lim > 0 && ajie_guard_used_min() >= lim;
}

const app_desc_t* ajie_guard_poll(app_ctx_t* ctx, const app_desc_t* current) {
    const int64_t t = ctx->now_ms;
    const int64_t dt = s_last_poll_ms ? t - s_last_poll_ms : 0;
    s_last_poll_ms = t;
    if (s_need_unlock) return current == &app_ajie_pinpad ? NULL : &app_ajie_pinpad;
    if (s_after) {
        const app_desc_t* a = s_after;
        s_after = NULL;
        return a != current ? a : NULL;
    }
    if (!ajie_kid_active()) return NULL;
    roll_day();
    // 只数在阅读器里的时间；一轮超过 1 秒的空档（锁屏等）不算。/ Count reader time only; gaps over 1 s (lock etc.) are skipped.
    if (current == &app_book && dt > 0 && dt < 1000) s_read_ms += dt;
    if (current == &app_ajie_pinpad || current == &app_ajie_rest || current == &app_ajie_eyes) return NULL;
    // 每 4 秒左右查一次上限（要读 NVS）。/ Check the limit about every 4 seconds (it reads NVS).
    static int64_t s_next_check;
    if (t >= s_next_check) {
        s_next_check = t + 4000;
        if (ajie_guard_rest_due()) return &app_ajie_rest;
        aj_kid_t k;
        ajie_kid_get(ajie_user_current(), &k);
        if (k.eye && t - s_eye_since_ms >= EYE_EVERY_MS) return &app_ajie_eyes;
    }
    return NULL;
}

bool ajie_guard_allow(const app_desc_t* current, const app_desc_t* next, bool back) {
    if (s_need_unlock) return next == &app_ajie_pinpad;
    if (current == &app_ajie_rest && ajie_guard_rest_due()) return next == &app_ajie_pinpad;
    if (current == &app_ajie_eyes && (back || next)) {
        // 护眼页只能自己结束。/ The eye-care page ends by itself.
        return next == &app_ajie_pinpad || next == &app_ajie_rest || !ajie_kid_active() || now_ms() - s_eye_since_ms < 5000;
    }
    if (next && ajie_guard_kid_blocked(next)) {
        ajie_toast_set("儿童模式下不能打开");
        return false;
    }
    return true;
}

/* ---- 页面之间 / Between pages ---- */

void ajie_guard_unlocked(void) { s_need_unlock = false; s_eye_since_ms = now_ms(); }
void ajie_guard_parent_ok(void) { s_parent_until_ms = now_ms() + PARENT_WINDOW_MS; }
bool ajie_guard_parent_window(void) { return s_parent_until_ms && now_ms() < s_parent_until_ms; }
void ajie_guard_after(const app_desc_t* page) { s_after = page; }
void ajie_guard_eyes_done(void) { s_eye_since_ms = now_ms(); }

void ajie_guard_rest_extend(int minutes) {
    roll_day();
    if (minutes <= 0) s_no_limit_today = true;
    else {
        // 从现在起再给 minutes 分钟。/ Give `minutes` more from now.
        const int used = ajie_guard_used_min(), lim = ajie_guard_limit_min();
        s_bonus_min += (used > lim ? used - lim : 0) + minutes;
    }
}

/* ---- 共享页面用 / For shared pages ---- */

bool ajie_guard_kid_blocked(const app_desc_t* app) {
    if (!app || !ajie_kid_active() || ajie_guard_parent_window()) return false;
    static const app_desc_t* const k_blocked[] = {
        &app_ajie_settings, &app_ajie_transfer, &app_transfer, &app_ajie_weread, &app_ajie_sync, &app_ajie_ha,
        &app_ajie_files, &app_ajie_backup, &app_ajie_netdiag, &app_ajie_fontstore, &app_ajie_subs, &app_ajie_daily,
        &app_ajie_market, &app_ajie_trmnl, &app_ajie_status, &app_ajie_fonts, &app_ajie_about, &app_ajie_frame,
        &app_sd, &app_font_pick, &app_selftest, &app_ajie_security, &app_ajie_users, &app_ajie_kid, &app_ajie_namekb,
    };
    for (unsigned i = 0; i < sizeof(k_blocked) / sizeof(k_blocked[0]); i++) if (k_blocked[i] == app) return true;
    return false;
}

bool ajie_guard_book_ok(const void* book) { return ajie_kid_book_ok((const aj_book_t*)book); }
bool ajie_guard_kid_on(void) { return ajie_kid_active(); }

const char* ajie_guard_user_name(void) {
    const aj_user_t* u = ajie_user_get(ajie_user_current());
    return u ? u->name : "";
}

char ajie_guard_user_avatar(void) {
    const aj_user_t* u = ajie_user_get(ajie_user_current());
    return u ? u->avatar : 'A';
}

bool ajie_guard_boot_pin_on(void) { return ajie_pin_is_set(AJ_PIN_BOOT); }

void ajie_guard_open_users(app_ctx_t* ctx) { ajie_parent_gate(ctx, &app_ajie_users); }

void ajie_guard_open_kid(app_ctx_t* ctx) {
    ajie_kid_page_for(ajie_user_current());
    ajie_parent_gate(ctx, &app_ajie_kid);
}

void ajie_guard_open_security(app_ctx_t* ctx) { ajie_parent_gate(ctx, &app_ajie_security); }

static char s_packs[AJ_THEME_PACKS_MAX][32];
static int s_pack_n = -1;

int ajie_guard_pack_count(void) {
    s_pack_n = ajie_theme_packs(s_packs, AJ_THEME_PACKS_MAX);
    return s_pack_n;
}

const char* ajie_guard_pack_name(int i) {
    if (s_pack_n < 0) ajie_guard_pack_count();
    return i >= 0 && i < s_pack_n ? s_packs[i] : "";
}

void ajie_guard_draw_small_clock(uint8_t* fb, EpdRect r) { ajie_theme_draw_small_clock(fb, r); }
