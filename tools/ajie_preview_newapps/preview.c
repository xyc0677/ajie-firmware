/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 应用分类宫格与新应用的主机预览：真实绘制代码，按场景出 PGM，顺带跑规则自测。
 * Host preview of the categorized apps grid and the new apps: real drawing code, one PGM per scene,
 * plus rule self-tests.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_prefs.h"
#include "app.h"
#include "host.h"
#include "sc7a20h.h"
#include "ui_gesture.h"

sc7a20h_sample_t host_acc = { .z_mg = 1000 };

static app_ctx_t s_ctx = { .now_ms = 100000 };
static cst836u_touch_t s_touch;
static const char* s_dir;

app_redraw_t pv_gesture(const app_desc_t* app, ui_gesture_type_t type, int x0, int y0, int x, int y) {
    s_ctx.fb = host_fb;
    s_ctx.request_app = NULL;
    s_ctx.request_return = false;
    ui_gesture_event_t ev = { .type = type, .x0 = (uint16_t)x0, .y0 = (uint16_t)y0, .x = (uint16_t)x, .y = (uint16_t)y };
    return app->on_gesture(&s_ctx, &ev);
}
void pv_tap(const app_desc_t* app, int x, int y) { pv_gesture(app, UI_GESTURE_TAP, x, y, x, y); }
void pv_shot(const app_desc_t* app, const char* name) {
    s_ctx.fb = host_fb;
    app->render(&s_ctx, host_fb);
    host_save(s_dir, name);
}
void pv_raw(const char* name) { host_save(s_dir, name); }
app_ctx_t* pv_ctx(void) { s_ctx.fb = host_fb; s_ctx.touch = &s_touch; return &s_ctx; }
cst836u_touch_t* pv_touch(void) { return &s_touch; }
const char* pv_dir(void) { return s_dir; }

void pv_apps(void);
void pv_sketch(void);
void pv_xiangqi(void);
void pv_solitaire(void);
void pv_nonogram(void);
void pv_dice(void);
void pv_metronome(void);

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    host_font_load(argv[1]);
    ajie_prefs_init();
    host_rng_seed(2026);
    s_dir = argv[2];
    const char* only = argc > 3 ? argv[3] : "";
#define RUN(n, f) if (!only[0] || !strcmp(only, n)) f()
    RUN("apps", pv_apps);
    RUN("sketch", pv_sketch);
    RUN("xiangqi", pv_xiangqi);
    RUN("solitaire", pv_solitaire);
    RUN("nonogram", pv_nonogram);
    RUN("dice", pv_dice);
    RUN("metronome", pv_metronome);
    return 0;
}
