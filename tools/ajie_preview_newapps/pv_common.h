// 预览场景共用。/ Shared by preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "app.h"
#include "cst836u.h"
#include "ui_gesture.h"
app_redraw_t pv_gesture(const app_desc_t* app, ui_gesture_type_t type, int x0, int y0, int x, int y);
void pv_tap(const app_desc_t* app, int x, int y);
void pv_shot(const app_desc_t* app, const char* name);
void pv_raw(const char* name);
app_ctx_t* pv_ctx(void);
cst836u_touch_t* pv_touch(void);
const char* pv_dir(void);
static inline int pv_cx(EpdRect r) { return r.x + r.width / 2; }
static inline int pv_cy(EpdRect r) { return r.y + r.height / 2; }
