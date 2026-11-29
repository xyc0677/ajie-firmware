// 电子木鱼预览场景。/ Woodfish preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_woodfish.c"
#include "pv_common.h"

void pv_woodfish(const char* dir, const char* sfx) {
    const app_desc_t* a = &app_ajie_woodfish;
    a->on_enter(&pv_ctx);
    s_total = 10807;
    pv_shot(a, dir, "32-woodfish", sfx);
    pv_gesture(a, UI_GESTURE_PRESS, FISH_CX, FISH_CY);
    pv_gesture(a, UI_GESTURE_PRESS, FISH_CX, FISH_CY);
    pv_raw(dir, "32b-woodfish-knock", sfx);
    pv_ctx.now_ms += 2000;
    a->on_tick(&pv_ctx);
    pv_raw(dir, "32c-woodfish-settled", sfx);
    pv_tap(a, pv_cx(s_sound_btn), pv_cy(s_sound_btn));
    s_total = 4294967295u;
    pv_shot(a, dir, "32d-woodfish-max-mute", sfx);
    s_sound = true;
    a->on_exit(&pv_ctx);
}
