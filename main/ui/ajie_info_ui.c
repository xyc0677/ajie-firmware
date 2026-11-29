/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 信息屏共用绘制。见 ajie_info_ui.h。/ AJie info-screen drawing helpers. See ajie_info_ui.h.
 */
#include "ajie_info_ui.h"

#include <stdio.h>
#include <stdlib.h>

#include "ajie_info_net.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "esp_timer.h"
#include "read_pico_pmu.h"

bool aj_info_now(int64_t* utc) {
    if (!read_pico_pmu_ready()) return false;
    const pmu_snapshot_t* s = read_pico_pmu_get();
    if (!s->time_ok || !s->time_synced || s->unix_sec < 1700000000u) return false;
    // 和 aj_local_time 一样：快照之间用本机计时器往前推。/ Like aj_local_time: advance between snapshots with the timer.
    static uint32_t s_base_unix;
    static int64_t s_base_us;
    const int64_t now_us = esp_timer_get_time();
    if (s->unix_sec != s_base_unix) { s_base_unix = s->unix_sec; s_base_us = now_us; }
    *utc = (int64_t)s_base_unix + (now_us - s_base_us) / 1000000;
    return true;
}

bool aj_info_now_local(int64_t* local) {
    int64_t t;
    if (!aj_info_now(&t)) return false;
    *local = t + (int64_t)ajie_prefs_tz_offset_min() * 60;
    return true;
}

void aj_info_line(uint8_t* fb, int x0, int y0, int x1, int y1, int w) {
    const int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    const int h = w / 2;
    for (;;) {
        aj_fill(fb, (EpdRect){ x0 - h, y0 - h, w, w }, AJ_INK);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void aj_info_spark(uint8_t* fb, EpdRect r, const float* pts, int n) {
    if (n < 2 || r.width < 8 || r.height < 8) return;
    float lo = pts[0], hi = pts[0];
    for (int i = 1; i < n; i++) { if (pts[i] < lo) lo = pts[i]; if (pts[i] > hi) hi = pts[i]; }
    const float span = hi - lo > 1e-9f ? hi - lo : 1.0f;
    const int pad = 4;
    int px = 0, py = 0;
    for (int i = 0; i < n; i++) {
        const int x = r.x + pad + (int)((int64_t)i * (r.width - 2 * pad) / (n - 1));
        const int y = r.y + pad + (int)((hi - pts[i]) / span * (float)(r.height - 2 * pad));
        if (i) aj_info_line(fb, px, py, x, y, 3);
        px = x;
        py = y;
    }
    aj_fill(fb, (EpdRect){ px - 5, py - 5, 10, 10 }, AJ_INK);
}

void aj_info_tri(uint8_t* fb, int cx, int cy, int size, bool up) {
    const int h = size * 7 / 8;
    for (int i = 0; i < h; i++) {
        const int half = (i * size / 2) / (h ? h : 1);
        const int y = up ? cy - h / 2 + i : cy + h / 2 - i;
        aj_fill(fb, (EpdRect){ cx - half, y, 2 * half + 1, 1 }, AJ_INK);
    }
}

int aj_info_tabs(uint8_t* fb, int y, const char* const* labels, int n, int active, EpdRect* hits) {
    const int h = 72, w = AJ_W - 2 * AJ_MARGIN, cw = w / n;
    aj_fill(fb, (EpdRect){ AJ_MARGIN, y, cw * n, h }, AJ_INK);
    for (int i = 0; i < n; i++) {
        const EpdRect c = { AJ_MARGIN + i * cw, y, cw, h };
        if (hits) hits[i] = c;
        if (i != active) aj_fill(fb, (EpdRect){ c.x + 3, c.y + 3, c.width - (i == n - 1 ? 6 : 3), c.height - 6 }, AJ_WHITE);
        const bool on = i == active;
        aj_text_center_t(fb, c.x + c.width / 2, c.y + 16, AJ_PX_BODY, labels[i], true, on ? 15 : AJ_T_INK, on ? 0 : 15);
    }
    return h;
}

void aj_info_ago(uint32_t updated, char* out, size_t cap) {
    out[0] = 0;
    int64_t now;
    if (!updated || !aj_info_now(&now)) return;
    const long ago = (long)(now - (int64_t)updated);
    if (ago < 0) return;
    if (ago < 60) snprintf(out, cap, "刚刚更新");
    else if (ago < 3600) snprintf(out, cap, "%ld 分钟前更新", ago / 60);
    else if (ago < 86400) snprintf(out, cap, "%ld 小时前更新", ago / 3600);
    else snprintf(out, cap, "%ld 天前更新", ago / 86400);
}

int aj_info_net_hint(uint8_t* fb, int y, const char* empty_hint) {
    const char* st = ajn_status();
    if (st) { aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_SMALL, st, false, AJ_T_INK, 15); y += 52; }
    if (empty_hint) { aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_BODY, empty_hint, true, AJ_T_INK, 15); y += 60; }
    const char* url = ajn_url();
    if (ajn_state() == AJN_SETUP || (empty_hint && url[0])) {
        aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_H2, url[0] ? url : "连接中…", true, AJ_T_INK, 15);
        y += 64;
    }
    return y;
}
