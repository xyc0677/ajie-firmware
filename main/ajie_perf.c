/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 上屏耗时埋点。见 ajie_perf.h。/ AJie present timing. See ajie_perf.h.
 */
#include "ajie_perf.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"

static const char* TAG = "perf";

static aj_perf_rec_t s_ring[AJ_PERF_RING];
static int s_head;   // 下一条写入位置 / next write slot
static int s_count;
static const char* s_page = "-";
static int64_t s_render_t0;
static uint32_t s_render_pending;   // 尚未配对推屏的渲染耗时 / render time not yet paired with a push

void ajie_perf_set_page(const char* page) { s_page = page ? page : "-"; }

void ajie_perf_render_begin(const char* page) {
    ajie_perf_set_page(page);
    s_render_t0 = esp_timer_get_time();
}

void ajie_perf_render_end(void) {
    if (s_render_t0 == 0) return;
    const int64_t dt = esp_timer_get_time() - s_render_t0;
    s_render_t0 = 0;
    s_render_pending = dt > 0 ? (uint32_t)dt : 0;
}

void ajie_perf_push(const char* mode, int64_t push_us) {
    aj_perf_rec_t* r = &s_ring[s_head];
    r->page = s_page;
    r->mode = mode ? mode : "?";
    r->render_us = s_render_pending;
    r->push_us = push_us > 0 ? (uint32_t)push_us : 0;
    s_render_pending = 0;
    s_head = (s_head + 1) % AJ_PERF_RING;
    if (s_count < AJ_PERF_RING) s_count++;
    ESP_LOGI(TAG, "perf page=%s render=%u.%u push=%u.%u mode=%s", r->page, (unsigned)(r->render_us / 1000),
             (unsigned)(r->render_us % 1000 / 100), (unsigned)(r->push_us / 1000), (unsigned)(r->push_us % 1000 / 100),
             r->mode);
}

int ajie_perf_count(void) { return s_count; }

bool ajie_perf_get(int i, aj_perf_rec_t* out) {
    if (i < 0 || i >= s_count || out == NULL) return false;
    *out = s_ring[(s_head - 1 - i + AJ_PERF_RING) % AJ_PERF_RING];
    return true;
}

void ajie_perf_clear(void) {
    memset(s_ring, 0, sizeof(s_ring));
    s_head = s_count = 0;
    s_render_pending = 0;
}
