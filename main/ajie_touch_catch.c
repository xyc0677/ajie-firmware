/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 说明见 ajie_touch_catch.h。/ See ajie_touch_catch.h.
 */
#include "ajie_touch_catch.h"

#include <stdlib.h>

#include "ajie_prefs.h"
#include "display.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "ajie_tcatch";

#define POLL_MS 10
#define TAP_MAX_MS 450      ///< 按下到抬起超过这个就不是点按 / Longer than this is not a tap
#define TAP_MAX_MOVE 40     ///< 位移超过这个（像素）当滑动，不补 / More movement than this (px) is a swipe, not replayed
#define VALID_MS 600        ///< 抬起后多久内补发有效 / How long after release a tap may be replayed

static cst836u_handle_t s_tp;
static volatile bool s_pending;
static volatile uint16_t s_x, s_y;
static volatile int64_t s_up_ms;
static int s_captured, s_replayed, s_dropped;

static void catch_task(void* arg) {
    (void)arg;
    bool down = false;
    // armed：本次推屏里已经看到过“没有手指”，之后出现的按下才是这次推屏期间新按的。推屏一开始手指就在屏上的（正是触发这次推屏的那一下，
    // 主循环已经处理过），不能算新点按，否则会被补发成第二次，表现为输入密码时一个键打出两个字符。
    // armed: a "no finger" has been seen in this push, so a press that comes later was made during the push. A finger already
    // on the panel when the push starts is the press that triggered it (the main loop already handled it) and must not count as
    // a new tap, or it is replayed as a second one: one key typing two characters in the password page.
    bool armed = false;
    uint16_t x0 = 0, y0 = 0, lx = 0, ly = 0;
    int64_t t0 = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        if (!ajie_prefs_touch_catch() || s_tp == NULL) { down = false; armed = false; continue; }
        if (!display_push_busy()) {
            armed = false;
            // 推屏结束时手指还按着：放弃，主循环自己读。/ The finger is still down when the push ended: drop it, the loop reads it itself.
            if (down) { ++s_dropped; down = false; }
            continue;
        }
        cst836u_touch_t t;
        if (cst836u_read(s_tp, &t) != ESP_OK) continue;
        const int64_t now = esp_timer_get_time() / 1000;
        if (!(t.touched && t.count >= 1)) armed = true;
        if (t.touched && t.count == 1) {
            if (!down && armed) { down = true; x0 = t.x; y0 = t.y; t0 = now; s_pending = false; }
            if (down) { lx = t.x; ly = t.y; }
        } else if (down) {
            down = false;
            const int moved = abs((int)lx - (int)x0) + abs((int)ly - (int)y0);
            if (now - t0 <= TAP_MAX_MS && moved <= TAP_MAX_MOVE) {
                s_x = x0; s_y = y0; s_up_ms = now; s_pending = true;
                ++s_captured;
                ESP_LOGI(TAG, "caught tap during push at (%u,%u) held %lld ms", (unsigned)x0, (unsigned)y0, (long long)(now - t0));
            } else {
                ESP_LOGI(TAG, "touch during push not a tap (held %lld ms, moved %d)", (long long)(now - t0), moved);
            }
        }
    }
}

void ajie_touch_catch_init(cst836u_handle_t tp) {
    s_tp = tp;
    // 任务栈放内部 RAM（任务里没有 flash 写操作，但读 I2C 用的驱动在内部 RAM 上更稳）。/ Stack in internal RAM.
    xTaskCreatePinnedToCore(catch_task, "tcatch", 2560, NULL, 2, NULL, 1);
}

bool ajie_touch_catch_take(uint16_t* x, uint16_t* y) {
    if (!s_pending) return false;
    s_pending = false;
    if (esp_timer_get_time() / 1000 - s_up_ms > VALID_MS) return false;
    *x = s_x;
    *y = s_y;
    return true;
}

void ajie_touch_catch_stats(int* captured, int* replayed, int* dropped) {
    if (captured) *captured = s_captured;
    if (replayed) *replayed = s_replayed;
    if (dropped) *dropped = s_dropped;
}
void ajie_touch_catch_note_replayed(void) { ++s_replayed; }
