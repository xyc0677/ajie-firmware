/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 调试控制台（说明见 ajie_debug_console.h）。/ AJie debug console (see ajie_debug_console.h).
 */
#include "ajie_debug_console.h"

#if AJIE_DEBUG_CONSOLE

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_library.h"
#include "ajie_prefs.h"
#include "ajie_sysx.h"
#include "ajie_touch_catch.h"
#include "app_registry.h"
#include "display.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/usb_serial_jtag_ll.h"
#include "read_pico_pmu.h"
#include "ui_menu.h"

static const char* TAG = "ajie_dbg";

#define HANDSHAKE_WINDOW_MS 60000
#define LINE_MAX_LEN 200
#define TOUCH_QUEUE 24

typedef struct {
    int64_t due_ms;
    uint16_t x, y;
    bool touched;
} touch_frame_t;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static touch_frame_t s_tq[TOUCH_QUEUE];
static int s_tq_head, s_tq_n;
static volatile const app_desc_t* s_request;
static volatile bool s_redraw;
static volatile const app_desc_t* s_current;
static bool s_enabled;

static void reply(const char* fmt, ...) {
    char buf[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    // 屏幕推送期间向 USB 串口写长行，会让 epdiy 的行缓冲欠载（日志里的 E 级告警）；等推送结束（最多 2.5 s）再回复。
    // Writing a long line to the USB serial during a panel push can underrun epdiy's line buffer (the E-level warning in the
    // log); wait for the push to finish (at most 2.5 s) before replying.
    for (int i = 0; i < 500 && display_push_busy(); i++) vTaskDelay(pdMS_TO_TICKS(5));
    printf("AJ %s\n", buf);
    fflush(stdout);
}

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

/* ---- 合成触摸帧队列 / Synthetic touch frame queue ---- */

static bool tq_push(int64_t due, uint16_t x, uint16_t y, bool touched) {
    bool ok = false;
    taskENTER_CRITICAL(&s_mux);
    if (s_tq_n < TOUCH_QUEUE) {
        s_tq[(s_tq_head + s_tq_n) % TOUCH_QUEUE] = (touch_frame_t){ due, x, y, touched };
        s_tq_n++;
        ok = true;
    }
    taskEXIT_CRITICAL(&s_mux);
    return ok;
}

bool ajie_debug_touch_frame(uint16_t* x, uint16_t* y, bool* touched) {
    bool got = false;
    taskENTER_CRITICAL(&s_mux);
    if (s_tq_n > 0 && s_tq[s_tq_head].due_ms <= now_ms()) {
        *x = s_tq[s_tq_head].x;
        *y = s_tq[s_tq_head].y;
        *touched = s_tq[s_tq_head].touched;
        s_tq_head = (s_tq_head + 1) % TOUCH_QUEUE;
        s_tq_n--;
        got = true;
    }
    taskEXIT_CRITICAL(&s_mux);
    return got;
}

static bool queue_tap(uint16_t x, uint16_t y) {
    const int64_t t = now_ms();
    return tq_push(t, x, y, true) && tq_push(t + 70, x, y, false);
}

static bool queue_swipe(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    const int64_t t = now_ms();
    const int steps = 8;
    if (!tq_push(t, x0, y0, true)) return false;
    for (int i = 1; i <= steps; i++) {
        const uint16_t x = (uint16_t)(x0 + ((int)x1 - (int)x0) * i / steps);
        const uint16_t y = (uint16_t)(y0 + ((int)y1 - (int)y0) * i / steps);
        if (!tq_push(t + 25 * i, x, y, true)) return false;
    }
    return tq_push(t + 25 * steps + 40, x1, y1, false);
}

const app_desc_t* ajie_debug_take_request(void) {
    const app_desc_t* r = (const app_desc_t*)s_request;
    s_request = NULL;
    return r;
}

bool ajie_debug_take_redraw(void) {
    const bool r = s_redraw;
    s_redraw = false;
    return r;
}

// 堆统计：遍历空闲块要在临界区里持堆锁，若和屏幕推送同时发生，会屏蔽中断让 epdiy 行缓冲欠载（冒烟里开书瞬间约一半次数出现 E 级
// “line buffer underrun”，根因就是 state 命令在串口任务里和推屏并发取堆）。所以改成由主循环在两次推屏之间取（推屏是主任务同步做的，
// 主任务在取堆时一定没有在推屏），串口任务只请求并等结果。
// Heap statistics: walking the free blocks takes the heap lock in a critical section; when that overlaps a panel push it masks
// interrupts and underruns epdiy's line buffer (in the smoke test about half of the book opens logged an E-level "line buffer
// underrun" because the state command ran in the serial task concurrently with a push). The main loop now samples between pushes
// (a push is synchronous in the main task, so the main task is never pushing while it samples); the serial task only asks and waits.
static volatile bool s_heap_want, s_heap_ready;
static void heap_read(void);
static struct { unsigned int_free, int_largest, psram_free, psram_largest; } s_heap;

void ajie_debug_loop_tick(const app_desc_t* current) {
    s_current = current;
    if (s_heap_want) {
        s_heap.int_free = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        s_heap.int_largest = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        s_heap.psram_free = (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        s_heap.psram_largest = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        s_heap_ready = true;
        s_heap_want = false;
    }
}

static void heap_read(void) {
    s_heap.int_free = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_heap.int_largest = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    s_heap.psram_free = (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    s_heap.psram_largest = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
}

// 串口任务调用：先请主循环在两次刷屏之间取一次堆统计（遍历堆会关中断，刷屏时做会让 epdiy 行缓冲欠载）。
// 主循环 1 s 内没来得及（正忙于长操作但没在刷屏）就趁此刻没有刷屏自己取。刷屏中则继续等主循环，最多 3 s。
// Serial task: ask the main loop for a sample between pushes (a heap walk masks interrupts and starves epdiy's line buffer
// during a push). If the loop has not got to it within 1 s (busy but not pushing), sample here while no push is running.
// Otherwise keep waiting for the loop, up to 3 s.
static bool heap_sample(void) {
    s_heap_ready = false;
    s_heap_want = true;
    for (int i = 0; i < 600 && !s_heap_ready; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
        if (i >= 200 && !s_heap_ready && !display_push_busy()) {
            s_heap_want = false;
            heap_read();
            s_heap_ready = true;
        }
    }
    s_heap_want = false;
    return s_heap_ready;
}

/* ---- 命令 / Commands ---- */

static bool ieq_contains(const char* hay, const char* needle) {
    const size_t n = strlen(needle);
    if (!n) return false;
    for (const char* p = hay; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == n) return true;
    }
    return false;
}

static void cmd_state(void) {
    const app_desc_t* cur = (const app_desc_t*)s_current;
    char reader[160] = "";
    app_book_debug_state(reader, sizeof(reader));
    int cap = 0, rep = 0, drop = 0;
    ajie_touch_catch_stats(&cap, &rep, &drop);
    const bool have_heap = heap_sample();
    reply("STATE ver=%s up_ms=%lld page=\"%s\" int_free=%u int_largest=%u psram_free=%u psram_largest=%u ghost=%d du_streak=%d "
          "night=%d tcatch=%d/%d/%d queue=%d %s",
          esp_app_get_description()->version, (long long)now_ms(), cur ? cur->title : "?",
          have_heap ? s_heap.int_free : 0u, have_heap ? s_heap.int_largest : 0u,
          have_heap ? s_heap.psram_free : 0u, have_heap ? s_heap.psram_largest : 0u,
          display_ghost_milli(), display_du_streak(), ajie_prefs_night() ? 1 : 0, cap, rep, drop, s_tq_n, reader);
}

static void handle_line(char* line) {
    // 只认 "!aj " 开头的行，别的（日志回显、乱码）一律忽略。/ Only lines starting with "!aj " count; anything else is ignored.
    char* p = strstr(line, "!aj ");
    if (!p) return;
    p += 4;
    while (*p == ' ') p++;
    char* args = p;
    while (*args && *args != ' ') args++;
    char cmd[16];
    size_t cl = (size_t)(args - p);
    if (cl == 0 || cl >= sizeof(cmd)) { reply("ERR bad command"); return; }
    memcpy(cmd, p, cl);
    cmd[cl] = 0;
    while (*args == ' ') args++;

    if (!strcmp(cmd, "hello")) {
        if (!s_enabled && now_ms() > HANDSHAKE_WINDOW_MS) { reply("ERR locked (hello only within %d s of boot)", HANDSHAKE_WINDOW_MS / 1000); return; }
        s_enabled = true;
        ESP_LOGI(TAG, "debug console enabled");
        reply("OK hello ver=%s", esp_app_get_description()->version);
        return;
    }
    if (!s_enabled) { reply("ERR locked"); return; }
    if (!strcmp(cmd, "bye")) { s_enabled = false; reply("OK bye"); return; }
    if (!strcmp(cmd, "state")) { cmd_state(); return; }
    if (!strcmp(cmd, "log-mark")) { ESP_LOGI(TAG, "MARK %s", args); reply("OK mark"); return; }
    if (!strcmp(cmd, "books")) {
        // 书库缓存里的书（至多 12 本）；书库还没扫过就是 0 本，先进一次书架或首页。/ Books in the library cache (up to 12); 0 until the library was scanned (visit the shelf or home first).
        const int n = ajie_library_count();
        reply("BOOKS n=%d", n);
        for (int i = 0; i < n && i < 12; i++) {
            const aj_book_t* b = ajie_library_at(i);
            if (b) reply("BOOK %d %s", i, b->path);
        }
        return;
    }
    if (!strcmp(cmd, "shot")) { ajie_sysx_request_shot(); reply("OK shot requested (saved to /sdcard/screenshots)"); return; }

    if (!strcmp(cmd, "key")) {
        const app_desc_t* cur = (const app_desc_t*)s_current;
        if (!strcmp(args, "1") || !strcmp(args, "2") || !strcmp(args, "3")) {
            // 三个触摸键：点在触摸键区里（x / UI_KEY_PITCH 为键序号）。/ The three touch keys: tap inside the key strip.
            const int k = args[0] - '1';
            const uint16_t x = (uint16_t)(k * UI_KEY_PITCH + UI_KEY_PITCH / 2);
            const uint16_t y = UI_KEY_AREA_TOP + 100;
            reply(queue_tap(x, y) ? "OK key %d" : "ERR queue full", k + 1);
        } else if (!strcmp(args, "pwr") || !strcmp(args, "pwr2")) {
            if (cur != &app_book) { reply("ERR pwr only in the reader (a short press elsewhere locks the screen)"); return; }
            read_pico_pmu_debug_inject_clicks(args[3] == '2' ? 2 : 1);
            reply("OK key %s", args);
        } else {
            reply("ERR key 1|2|3|pwr|pwr2");
        }
        return;
    }
    if (!strcmp(cmd, "tap")) {
        int x, y;
        if (sscanf(args, "%d %d", &x, &y) != 2 || x < 0 || y < 0 || x > 700 || y > 1600) { reply("ERR tap <x> <y>"); return; }
        reply(queue_tap((uint16_t)x, (uint16_t)y) ? "OK tap %d %d" : "ERR queue full", x, y);
        return;
    }
    if (!strcmp(cmd, "swipe")) {
        int a, b, c, d;
        if (sscanf(args, "%d %d %d %d", &a, &b, &c, &d) != 4 || a < 0 || b < 0 || c < 0 || d < 0 || a > 700 || c > 700 || b > 1600 || d > 1600) {
            reply("ERR swipe <x0> <y0> <x1> <y1>");
            return;
        }
        reply(queue_swipe((uint16_t)a, (uint16_t)b, (uint16_t)c, (uint16_t)d) ? "OK swipe" : "ERR queue full");
        return;
    }
    if (!strcmp(cmd, "night")) {
        if (strcmp(args, "0") && strcmp(args, "1")) { reply("ERR night 0|1"); return; }
        ajie_prefs_set_night(args[0] == '1');
        display_set_invert(ajie_prefs_night());
        s_redraw = true;
        reply("OK night %s", args);
        return;
    }
    if (!strcmp(cmd, "open")) {
        if (!*args) { reply("ERR open <title fragment>"); return; }
        for (int i = 0; i < app_count(); i++) {
            const app_desc_t* a = app_at(i);
            if (a && a->title && ieq_contains(a->title, args)) {
                s_request = a;
                reply("OK open \"%s\"", a->title);
                return;
            }
        }
        reply("ERR no page matches \"%s\"", args);
        return;
    }
    if (!strcmp(cmd, "goto")) {
        char what[12] = "";
        const char* rest = args;
        size_t n = 0;
        while (rest[n] && rest[n] != ' ' && n < sizeof(what) - 1) { what[n] = rest[n]; n++; }
        what[n] = 0;
        rest += n;
        while (*rest == ' ') rest++;
        if (!strcmp(what, "home")) s_request = app_home_page();
        else if (!strcmp(what, "shelf")) s_request = &app_ajie_shelf;
        else if (!strcmp(what, "settings")) s_request = &app_ajie_settings;
        else if (!strcmp(what, "book")) {
            if (!*rest) { reply("ERR goto book <path>"); return; }
            app_book_open_direct(rest);
            s_request = &app_book;
        } else { reply("ERR goto home|shelf|settings|book <path>"); return; }
        reply("OK goto %s", what);
        return;
    }
    reply("ERR unknown command");
}

static void console_task(void* arg) {
    (void)arg;
    char line[LINE_MAX_LEN];
    size_t len = 0;
    for (;;) {
        // 直接读 USB-Serial-JTAG 的接收 FIFO（不动 stdin 的 VFS 状态）。/ Read the USB-Serial-JTAG RX FIFO directly (stdin's VFS state is untouched).
        while (usb_serial_jtag_ll_rxfifo_data_available()) {
            uint8_t c = 0;
            if (usb_serial_jtag_ll_read_rxfifo(&c, 1) != 1) break;
            if (c == '\n' || c == '\r') {
                if (len) { line[len] = 0; handle_line(line); }
                len = 0;
            } else if (len < sizeof(line) - 1) {
                line[len++] = (char)c;
            } else {
                len = 0;  // 太长的行丢掉 / drop an over-long line
            }
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

void ajie_debug_console_init(void) {
    xTaskCreate(console_task, "ajie_dbg", 4096, NULL, 2, NULL);
}

#endif  // AJIE_DEBUG_CONSOLE
