/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 */
#include "ajie_heapdiag.h"

#include <stdint.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// 默认关：打印任务栈要遍历任务表，若撞上屏幕推送会让 epdiy 行缓冲欠载（冒烟测试里 30 s 时稳定复现）。
// 需要时用 -DAJIE_HEAPDIAG=1 编译，或用调试控制台的 `!aj state` 看堆余量。
// Off by default: listing task stacks walks the task table and, when it collides with a panel push, underruns epdiy's
// line buffer (reproduced at 30 s in the smoke test). Build with -DAJIE_HEAPDIAG=1, or use `!aj state` for heap figures.
#ifndef AJIE_HEAPDIAG
#define AJIE_HEAPDIAG 0
#endif

#if AJIE_HEAPDIAG
static const char* TAG = "heapdiag";
static esp_timer_handle_t s_timer;
static int s_round;
static const uint32_t k_after_ms[] = {30000, 120000, 150000};  // 相邻两次的间隔：30 s、150 s、300 s / gaps give 30 s, 150 s, 300 s

static void sample(void* arg) {
    (void)arg;
    ESP_LOGI(TAG, "sample %d uptime=%lld s: internal free=%u largest=%u min=%u | psram free=%u largest=%u", s_round + 1,
             (long long)(esp_timer_get_time() / 1000000LL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    // 已知任务的栈余量（字节）；任务不存在就跳过。/ Stack headroom of known tasks (bytes); missing tasks are skipped.
    static const char* const names[] = {"main",     "IDLE0",   "IDLE1",     "ipc0",       "ipc1",       "esp_timer", "tiT",
                                        "sys_evt",  "wifi",    "httpd",     "book_prep",  "book_layout", "usbd",     "tcatch",
                                        "bz_job",   "sdcard",  "ajie_upd",  "kosync",     "ajie_subs",  "weread"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        TaskHandle_t th = xTaskGetHandle(names[i]);
        if (th) ESP_LOGI(TAG, "task %-12s stack free %u bytes", names[i], (unsigned)uxTaskGetStackHighWaterMark(th));
    }
    ESP_LOGI(TAG, "tasks=%u", (unsigned)uxTaskGetNumberOfTasks());
    if (++s_round < (int)(sizeof(k_after_ms) / sizeof(k_after_ms[0]))) esp_timer_start_once(s_timer, (uint64_t)k_after_ms[s_round] * 1000ULL);
}

void ajie_heapdiag_start(void) {
    const esp_timer_create_args_t args = {.callback = sample, .name = "heapdiag"};
    if (esp_timer_create(&args, &s_timer) == ESP_OK) esp_timer_start_once(s_timer, (uint64_t)k_after_ms[0] * 1000ULL);
}
#else
void ajie_heapdiag_start(void) {}
#endif
