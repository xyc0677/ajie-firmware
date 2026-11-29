// 预览场景共用：拼名字、发手势、截图。/ Shared by preview scenes: names, gestures and snapshots.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdio.h>
#include "app.h"
#include "host.h"
#include "ui_gesture.h"

static app_ctx_t pv_ctx = { .now_ms = 100000 };

static app_redraw_t pv_gesture(const app_desc_t* app, ui_gesture_type_t type, int x, int y) {
    pv_ctx.fb = host_fb;
    ui_gesture_event_t ev = { .type = type, .x0 = (uint16_t)x, .y0 = (uint16_t)y, .x = (uint16_t)x, .y = (uint16_t)y };
    pv_ctx.request_return = false;
    return app->on_gesture(&pv_ctx, &ev);
}

static void pv_tap(const app_desc_t* app, int x, int y) { pv_gesture(app, UI_GESTURE_TAP, x, y); }

static void pv_shot(const app_desc_t* app, const char* dir, const char* name, const char* sfx) {
    char n[96];
    snprintf(n, sizeof(n), "%s%s", name, sfx);
    pv_ctx.fb = host_fb;
    app->render(&pv_ctx, host_fb);
    host_save(dir, n);
}

// 不重画，直接存当前画布（看局刷后的样子）。/ Save the canvas as is (to see a partial update).
static void pv_raw(const char* dir, const char* name, const char* sfx) {
    char n[96];
    snprintf(n, sizeof(n), "%s%s", name, sfx);
    host_save(dir, n);
}

static int pv_cx(EpdRect r) { return r.x + r.width / 2; }
static int pv_cy(EpdRect r) { return r.y + r.height / 2; }
