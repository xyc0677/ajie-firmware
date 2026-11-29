/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 门卫：主循环与共享页面只通过这个头文件接触开机密码、儿童模式和多用户。
 *   - 开机与锁屏唤醒：设了开机密码就先进密码页，解锁前任何切页请求都被拦下（边缘手势、三键、提醒都不行）。
 *   - 儿童模式：拦下设置/传书/微信读书/网盘/家居等页；每日阅读到上限进休息页（家长密码解除）；每 20 分钟护眼提醒。
 *     家长输对密码后 5 分钟内不拦（用来进设置、切回自己的用户）。
 * 主机预览/测试（没有 ESP_PLATFORM）里全部退化为“什么都不拦”的内联桩，不需要额外链接。
 *
 * AJie guard: the loop and shared pages touch the boot passcode, kid mode and users only through this header.
 *   - Boot and wake from lock: with a boot passcode the passcode page comes first and every page request
 *     is dropped until it unlocks (edge swipes, keys and reminders included).
 *   - Kid mode: settings / transfer / WeRead / cloud / home-automation pages are blocked; reaching the daily
 *     reading limit shows a rest page (parent passcode lifts it); an eye-care reminder every 20 minutes.
 *     After a correct parent passcode nothing is blocked for 5 minutes (to open settings or switch back).
 * Host previews/tests (no ESP_PLATFORM) get inline no-op stubs, so no extra linking is needed.
 */
#pragma once

#include <stdbool.h>

#include "app.h"

#ifdef ESP_PLATFORM
/* ---- 主循环钩子 / Loop hooks ---- */
/// 开机第一页：设了开机密码返回密码页。/ First page at boot: the passcode page when a boot passcode is set.
const app_desc_t* ajie_guard_boot_page(const app_desc_t* first);
/// 锁屏回来调用；返回 true 表示要先输密码，原页先别画出来。/ After waking; true = passcode first, do not show the page.
bool ajie_guard_on_wake(void);
/// 每轮调用：需要强制切到的页（密码、休息、护眼），没有返回 NULL。/ Each tick: a page to force, or NULL.
const app_desc_t* ajie_guard_poll(app_ctx_t* ctx, const app_desc_t* current);
/// 切页/返回请求能不能放行。/ Whether a page or return request may proceed.
bool ajie_guard_allow(const app_desc_t* current, const app_desc_t* next, bool back);

/* ---- 共享页面用 / For shared pages ---- */
/// 儿童模式下这页要不要藏起来。/ Whether a page is hidden in kid mode.
bool ajie_guard_kid_blocked(const app_desc_t* app);
/// 儿童模式下这本书（const aj_book_t*）能不能显示。/ Whether a book (const aj_book_t*) shows in kid mode.
bool ajie_guard_book_ok(const void* book);
bool ajie_guard_kid_on(void);
/// 当前用户名与头像字母。/ Current user name and avatar letter.
const char* ajie_guard_user_name(void);
char ajie_guard_user_avatar(void);
bool ajie_guard_boot_pin_on(void);
/// 打开用户页 / 当前用户的儿童模式页 / 密码与安全页（儿童模式下先要家长密码）。
/// Open the users page / kid page of the current user / security page (kid mode asks for the parent passcode first).
void ajie_guard_open_users(app_ctx_t* ctx);
void ajie_guard_open_kid(app_ctx_t* ctx);
void ajie_guard_open_security(app_ctx_t* ctx);
/// 屏保图片包列表（设置选项页用）：个数与第 i 个名字。/ Screensaver packs for the settings picker.
int ajie_guard_pack_count(void);
const char* ajie_guard_pack_name(int i);
/// 首页小时钟。/ The small home clock.
void ajie_guard_draw_small_clock(uint8_t* fb, EpdRect r);
#else
static inline const app_desc_t* ajie_guard_boot_page(const app_desc_t* first) { return first; }
static inline bool ajie_guard_on_wake(void) { return false; }
static inline const app_desc_t* ajie_guard_poll(app_ctx_t* ctx, const app_desc_t* current) { (void)ctx; (void)current; return 0; }
static inline bool ajie_guard_allow(const app_desc_t* current, const app_desc_t* next, bool back) {
    (void)current; (void)next; (void)back; return true;
}
static inline bool ajie_guard_kid_blocked(const app_desc_t* app) { (void)app; return false; }
static inline bool ajie_guard_book_ok(const void* book) { (void)book; return true; }
static inline bool ajie_guard_kid_on(void) { return false; }
static inline const char* ajie_guard_user_name(void) { return "AJie"; }
static inline char ajie_guard_user_avatar(void) { return 'A'; }
static inline bool ajie_guard_boot_pin_on(void) { return false; }
static inline void ajie_guard_open_users(app_ctx_t* ctx) { (void)ctx; }
static inline void ajie_guard_open_kid(app_ctx_t* ctx) { (void)ctx; }
static inline void ajie_guard_open_security(app_ctx_t* ctx) { (void)ctx; }
static inline int ajie_guard_pack_count(void) { return 0; }
static inline const char* ajie_guard_pack_name(int i) { (void)i; return ""; }
static inline void ajie_guard_draw_small_clock(uint8_t* fb, EpdRect r) { (void)fb; (void)r; }
#endif
