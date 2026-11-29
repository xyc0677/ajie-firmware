// 成语接龙预览场景（读 build/ajie-idioms/idioms.bin）。/ Idiom chain preview scenes (reads build/ajie-idioms/idioms.bin).
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#define AJI_DIR "build/ajie-idioms"
#include "app_ajie_idioms.c"
#include "pv_common.h"

// 联网、字体槽与传书页的桩。/ Stubs for networking, font slots and the transfer page.
aj_net_state_t ajie_session_begin(void) { return AJ_NET_NO_WIFI; }
aj_net_state_t ajie_session_poll(void) { return AJ_NET_FAILED; }
void ajie_session_end(void) {}
esp_err_t ajie_https_download(const char* u, const char* p, uint64_t f, ajie_dl_progress_t cb, void* user) {
    (void)u; (void)p; (void)f; (void)cb; (void)user; return ESP_FAIL;
}
bool ttf_slot_ready(int slot) { (void)slot; return false; }
bool ttf_slot_is_builtin(int slot) { (void)slot; return true; }
void ttf_scope_begin(ttf_scope_t* s, int slot) { (void)s; (void)slot; }
void ttf_scope_end(ttf_scope_t* s) { (void)s; }
void app_transfer_open_wifi_setup(void) {}
const app_desc_t app_transfer = { .title = "transfer" };
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* i) { i->mounted = true; i->free_bytes = 1u << 30; return ESP_OK; }

static void tap_cand(int k) { pv_tap(&app_ajie_idioms, pv_cx(s_cand_r[k]), pv_cy(s_cand_r[k])); }

void pv_idioms(const char* dir, const char* sfx) {
    const app_desc_t* a = &app_ajie_idioms;
    a->on_enter(&pv_ctx);
    if (s_view != V_PLAY) { printf("idioms: no data, run tools/gen_ajie_idioms.py first\n"); pv_shot(a, dir, "43-idioms-nodata", sfx); a->on_exit(&pv_ctx); return; }
    s_mode = MODE_CHAIN; s_rule = RULE_CHAR;
    new_round();
    pv_shot(a, dir, "43-idioms-chain", sfx);
    // 自测：200 题里正确答案都能接、错误答案都接不上。/ Self-test over 200 questions.
    int bad = 0;
    for (int t = 0; t < 200; t++) {
        for (int k = 0; k < 4; k++) if ((k == s_right) != continues(s_cur, s_cand[k])) bad++;
        for (int k = 0; k < 4; k++) for (int j = k + 1; j < 4; j++) if (s_cand[k] == s_cand[j]) bad++;
        answer_right();
        if (t == 100) s_rule = RULE_SOUND;
    }
    printf("idioms: %d idioms, chain self-test bad=%d score=%lu combo=%d\n", s_db.n, bad, (unsigned long)s_score, s_combo);
    s_rule = RULE_CHAR;
    new_round();
    tap_cand((s_right + 1) % 4);
    pv_shot(a, dir, "43b-idioms-wrong", sfx);
    pv_tap(a, 300, 700);
    tap_cand(s_right);
    tap_cand(s_right);
    pv_shot(a, dir, "43c-idioms-combo", sfx);
    s_rule = RULE_SOUND;
    s_msg[0] = 0;
    ask();
    pv_shot(a, dir, "43d-idioms-sound", sfx);
    s_mode = MODE_GUESS;
    new_round();
    bad = 0;
    for (int t = 0; t < 100; t++) {
        for (int k = 0; k < 4; k++) if (k != s_right && s_cand[k] == s_cur) bad++;
        if (s_cand[s_right] != s_cur) bad++;
        answer_right();
    }
    printf("idioms: guess self-test bad=%d\n", bad);
    new_round();
    pv_shot(a, dir, "43e-idioms-guess", sfx);
    s_lives = 1;
    tap_cand((s_right + 1) % 4);
    pv_tap(a, 300, 700);
    pv_shot(a, dir, "43f-idioms-over", sfx);
    s_mode = MODE_CHAIN;
    a->on_exit(&pv_ctx);
    s_view = V_NODATA;
    snprintf(s_msg, sizeof(s_msg), "没有 TF 卡，成语库要存在卡上");
    pv_shot(a, dir, "43g-idioms-nodata", sfx);
}
