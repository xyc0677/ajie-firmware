/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 页面共用：画书的封面、打开一本书、各页面的入口声明。
 * Shared by AJie pages: drawing book covers, opening a book and page entry declarations.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ajie_library.h"
#include "app.h"
#include "epdiy.h"
#include "ui_gesture.h"
#include "ui_menu.h"
#include "ajie_prefs.h"

extern const app_desc_t app_ajie_home;
extern const app_desc_t app_ajie_panel;
extern const app_desc_t app_ajie_shelf;
extern const app_desc_t app_ajie_settings;
extern const app_desc_t app_ajie_weread;
extern const app_desc_t app_ajie_fonts;
extern const app_desc_t app_ajie_fontstore;
extern const app_desc_t app_ajie_netdiag;
extern const app_desc_t app_ajie_graycal;  // AJie 灰阶条校准 / AJie gray-ramp calibration
extern const app_desc_t app_ajie_onboard;  // AJie 新手引导 / AJie first-run guide
/// 首次开机要不要进新手引导（老设备已有设置则不要，并记为已引导）。/ Whether the first boot should open the guide (not for devices with settings).
bool ajie_onboard_needed(void);
extern const app_desc_t app_ajie_files;
extern const app_desc_t app_ajie_words;
extern const app_desc_t app_ajie_poems;
extern const app_desc_t app_ajie_hanzi;
extern const app_desc_t app_ajie_flashcards;
extern const app_desc_t app_ajie_formula;
extern const app_desc_t app_ajie_about;
extern const app_desc_t app_ajie_stats;
extern const app_desc_t app_ajie_widgets;
extern const app_desc_t app_ajie_weather;
extern const app_desc_t app_ajie_album;
extern const app_desc_t app_ajie_apps;
extern const app_desc_t app_ajie_countdown;
extern const app_desc_t app_ajie_transfer;
extern const app_desc_t app_ajie_agenda;
extern const app_desc_t app_ajie_market;
extern const app_desc_t app_ajie_status;
extern const app_desc_t app_ajie_trmnl;
extern const app_desc_t app_book;
extern const app_desc_t app_transfer;
extern const app_desc_t app_font_pick;
extern const app_desc_t app_sd;
extern const app_desc_t app_home;

/// 在 r 里画第 index 本书的封面（有图缩放抖动，无图画生成封面，未处理画占位）。返回封面状态。
/// Draw book `index`'s cover into r (scaled image, generated cover, or a placeholder). Returns the cover state.
aj_cover_state_t ajie_draw_cover(uint8_t* fb, EpdRect r, int index);
/// 让阅读器直接打开这本书；返回阅读器时回到当前页。/ Ask the reader to open this book directly; leaving returns here.
void ajie_open_book(app_ctx_t* ctx, const aj_book_t* book);
/// 同上，从封面所在的矩形播放开书动画（设置里可关）。/ Same, playing the opening animation from the cover rectangle (can be turned off).
void ajie_open_book_from(app_ctx_t* ctx, const aj_book_t* book, EpdRect from);
/// 同上，并留下想跳到的全书百分比（0..100）；阅读器打开书后调用 ajie_open_seek_take() 取走并跳转（取后清为 -1）。
/// 阅读器还没接这个钩子时，效果等同于普通续读。/ Same, leaving a target whole-book percent (0..100); once the book is open the
/// reader calls ajie_open_seek_take() to fetch it (cleared to -1) and jump. Until the reader calls it this is a plain resume.
void ajie_open_book_at(app_ctx_t* ctx, const aj_book_t* book, EpdRect from, int pct);
int ajie_open_seek_take(void);
/// 跨页面提示：一个页面留言，下一个页面进入时取走显示。/ Cross-page notice: one page leaves it, the next page takes and shows it.
void ajie_toast_set(const char* msg);
/// 取走提示（取后清空），没有返回 false。/ Take the notice (clears it); false when none.
bool ajie_toast_take(char* out, int n);
/// 在页面底部画一条黑底提示。/ Draw a black notice bar at the bottom.
void ajie_toast_draw(uint8_t* fb, const char* msg);
/// 订阅页（app_ajie_subs.c）：首页“每日一篇”组件。/ Subscriptions page: the home "daily article" widget.
extern const app_desc_t app_ajie_subs;
extern const app_desc_t app_ajie_daily;
void ajie_subs_draw_daily_widget(uint8_t* fb, EpdRect r);
/// 阅读器提供：下次进入时直接打开 path。/ Provided by the reader: open path directly on next entry.
void app_book_open_direct(const char* path);
/// 调试控制台用：一行阅读器状态。/ For the debug console: one line of reader state.
void app_book_debug_state(char* out, size_t n);

/// AJie 实体键：把左/右键翻译成页面自己已有的“右滑/左滑”手势（上一项/下一项），页面不处理（返回 NONE 且没发请求）
/// 就由主循环落到全局键位。用法：AJ_NAV_KEYS(前缀, 手势函数)，描述符里设 .nav_keys = true, .on_key = 前缀_key。
/// / AJie hardware keys: translate left/right into the page's own swipe-right / swipe-left gestures (previous/next); an
/// unhandled key (NONE, no request) falls through to the global keys. Usage: AJ_NAV_KEYS(prefix, gesture_fn), with
/// .nav_keys = true, .on_key = prefix_key in the descriptor.
#define AJ_NAV_KEYS(prefix, gesture_fn)                                                           \
    static app_redraw_t prefix##_key(app_ctx_t* ctx, int key) {                                    \
        if (key != UI_KEY_1 && key != UI_KEY_3) return APP_REDRAW_NONE;                            \
        ui_gesture_event_t ev = { .type = key == UI_KEY_1 ? UI_GESTURE_SWIPE_R : UI_GESTURE_SWIPE_L }; \
        return gesture_fn(ctx, &ev);                                                               \
    }

/// 电源键单击 = 下一项（左滑），双击 = 上一项（右滑）；cond 为真时才接管电源键（否则仍是锁屏）。
/// 用法：AJ_NAV_POWER(前缀, 手势函数, 条件表达式)，描述符里设 .wants_power_clicks = 前缀_pwant, .on_power_click = 前缀_pclick。
/// / Power key: click = next (swipe left), double click = previous (swipe right); only while cond holds (otherwise it locks).
#define AJ_NAV_POWER(prefix, gesture_fn, cond)                                                     \
    static bool prefix##_pwant(void) { return ajie_prefs_pwr_turn() && (cond); }                   \
    static app_redraw_t prefix##_pclick(app_ctx_t* ctx, int dir) {                                 \
        ui_gesture_event_t ev = { .type = dir > 0 ? UI_GESTURE_SWIPE_L : UI_GESTURE_SWIPE_R };     \
        return gesture_fn(ctx, &ev);                                                               \
    }

/// 合成一次点击矩形 r 中心的手势并交给页面处理（实体键触发页面上的按钮）。
/// / Synthesize a tap at the centre of rect r and feed it to the page's gesture handler (a hardware key presses an on-screen button).
#define AJ_TAP_RECT(gesture_fn, ctx, r)                                                            \
    ({ ui_gesture_event_t _ev = { .type = UI_GESTURE_TAP, .x0 = (uint16_t)((r).x + (r).width / 2),  \
                                  .y0 = (uint16_t)((r).y + (r).height / 2) };                      \
       _ev.x = _ev.x0; _ev.y = _ev.y0;                                                             \
       gesture_fn((ctx), &_ev); })

/// 竖向翻页版：左键 = 上一页（下滑），右键 = 下一页（上滑）；没有可翻的页时页面返回 NONE，键落到全局。
/// / Vertical-paging variant: left = previous page (swipe down), right = next page (swipe up); with nothing to turn
/// the page returns NONE and the key falls through to the global handler.
#define AJ_NAV_KEYS_V(prefix, gesture_fn)                                                          \
    static app_redraw_t prefix##_key(app_ctx_t* ctx, int key) {                                    \
        if (key != UI_KEY_1 && key != UI_KEY_3) return APP_REDRAW_NONE;                            \
        ui_gesture_event_t ev = { .type = key == UI_KEY_1 ? UI_GESTURE_SWIPE_D : UI_GESTURE_SWIPE_U }; \
        return gesture_fn(ctx, &ev);                                                               \
    }
#define AJ_NAV_POWER_V(prefix, gesture_fn, cond)                                                   \
    static bool prefix##_pwant(void) { return ajie_prefs_pwr_turn() && (cond); }                   \
    static app_redraw_t prefix##_pclick(app_ctx_t* ctx, int dir) {                                 \
        ui_gesture_event_t ev = { .type = dir > 0 ? UI_GESTURE_SWIPE_U : UI_GESTURE_SWIPE_D };     \
        return gesture_fn(ctx, &ev);                                                               \
    }
