// 节拍器预览场景。/ Metronome preview scenes.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#include "app_ajie_metronome.c"
#include "pv_common.h"

void pv_metronome(void) {
    const app_desc_t* a = &app_ajie_metronome;
    app_ctx_t* c = pv_ctx();
    a->on_enter(c);
    pv_shot(a, "70-metronome");
    // 打拍：每 500 ms 点一次 = 120 BPM。/ Tap every 500 ms = 120 BPM.
    for (int k = 0; k < 4; k++) { c->now_ms += 500; pv_tap(a, pv_cx(s_tap), pv_cy(s_tap)); }
    if (s_bpm != 120) printf("FAIL metronome tap tempo %d\n", s_bpm);
    pv_tap(a, pv_cx(s_mminus), pv_cy(s_mminus));
    pv_tap(a, pv_cx(s_start), pv_cy(s_start));
    s_beat = 5;  // 主机上没有打拍任务：手动推进 / No click task on the host: advance by hand
    pv_shot(a, "70b-metronome-running");
    s_beat = 7;
    a->on_tick(c);
    pv_raw("70c-metronome-beat-push");
    a->on_exit(c);
}
