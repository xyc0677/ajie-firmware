/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 节拍器：蜂鸣器打拍，30~240 BPM，每小节 1~7 拍（第一拍重音、音高更高）。
 * 打拍由一个小任务按微秒时间表驱动（不受刷屏卡顿影响），页面只把当前拍的小方块用 DU 局刷点亮。
 * “−5 −1 +1 +5”调速度，“打拍”连点几下按间隔取速度，下方显示意大利速度术语的中文名。
 * 速度与拍号存当前用户 NVS（"ajmetro"）；离页即停。
 *
 * AJie metronome: buzzer clicks, 30-240 BPM, 1-7 beats per bar (the first beat accented with a higher pitch).
 * Clicks come from a small task on a microsecond schedule (screen pushes cannot delay them); the page only
 * lights the current beat square with a small DU push. "-5 -1 +1 +5" set the tempo, tapping "Tap" a few
 * times takes the tempo from the intervals, and the Chinese name of the Italian tempo marking is shown.
 * Tempo and meter live in the current user's NVS ("ajmetro"); leaving the page stops it.
 *
 * 冻结：render 只画图并记命中区；蜂鸣只在打拍任务里响。
 * Frozen: render paints and records hit areas only; the buzzer sounds only in the click task.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "ajie_userdata.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "nvs.h"
#include "read_pico_buzzer.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

#define NS "ajmetro"
#define BPM_MIN 30
#define BPM_MAX 240
#define BEAT_Y 740
#define BEAT_H 130

static int s_bpm = 100, s_meter = 4;  // 每小节拍数 / Beats per bar
static volatile bool s_run;
static volatile uint32_t s_beat;  // 已响的拍数 / Clicks so far
static uint32_t s_shown = UINT32_MAX;
static bool s_loaded;
static int64_t s_taps[4];
static int s_ntap;
static EpdRect s_step[4], s_tap, s_start, s_mminus, s_mplus, s_beats;

/* ---- 打拍任务 / Click task ---- */

#ifdef ESP_PLATFORM
static TaskHandle_t s_task;

static void click_task(void* arg) {
    (void)arg;
    int64_t next = esp_timer_get_time();
    while (s_run) {
        const uint32_t b = s_beat;
        const bool accent = s_meter > 1 && b % (uint32_t)s_meter == 0;
        (void)read_pico_buzzer_tone(accent ? 2600 : 1700, accent ? 30 : 18);
        s_beat = b + 1;
        next += 60000000LL / s_bpm;
        const int64_t wait_us = next - esp_timer_get_time();
        if (wait_us < -200000) next = esp_timer_get_time();  // 落后太多就重新对齐 / Re-sync when far behind
        if (wait_us > 0) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS((wait_us + 500) / 1000));
    }
    s_task = NULL;
    vTaskDelete(NULL);
}
#endif

static void metro_start(void) {
    if (s_run) return;
    s_beat = 0;
    s_shown = UINT32_MAX;
    s_run = true;
#ifdef ESP_PLATFORM
    if (xTaskCreatePinnedToCore(click_task, "ajie_metro", 3072, NULL, 6, &s_task, 1) != pdPASS) s_run = false;
#endif
}

static void metro_stop(void) {
    if (!s_run) return;
    s_run = false;
#ifdef ESP_PLATFORM
    // 叫醒任务让它马上退出，等它收尾（最多约 100 ms）。/ Wake the task so it exits now; wait for it (~100 ms max).
    for (int i = 0; i < 100 && s_task; i++) {
        if (s_task) xTaskNotifyGive(s_task);
        vTaskDelay(1);
    }
#endif
}

/* ---- 存档 / Save ---- */

static void metro_load(void) {
    s_loaded = true;
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(h, "bpm", &v) == ESP_OK && v >= BPM_MIN && v <= BPM_MAX) s_bpm = v;
    if (nvs_get_u8(h, "meter", &v) == ESP_OK && v >= 1 && v <= 7) s_meter = v;
    nvs_close(h);
}

static void metro_save(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u8(h, "bpm", (uint8_t)s_bpm) == ESP_OK && nvs_set_u8(h, "meter", (uint8_t)s_meter) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

/* ---- 绘制 / Drawing ---- */

static const char* tempo_name(int bpm) {
    return bpm < 50 ? "广板 Largo" : bpm < 66 ? "慢板 Adagio" : bpm < 80 ? "行板 Andante" : bpm < 110 ? "中板 Moderato"
         : bpm < 160 ? "快板 Allegro" : "急板 Presto";
}

static void draw_beats(uint8_t* fb) {
    const int gap = 14, n = s_meter, w = (AJ_W - 2 * AJ_MARGIN - (7 - 1) * gap) / 7;
    const int total = n * w + (n - 1) * gap, x0 = (AJ_W - total) / 2;
    s_beats = (EpdRect){ AJ_MARGIN, BEAT_Y, AJ_W - 2 * AJ_MARGIN, BEAT_H };
    const int cur = s_run && s_beat ? (int)((s_beat - 1) % (uint32_t)n) : -1;
    for (int i = 0; i < n; i++) {
        const EpdRect r = { x0 + i * (w + gap), BEAT_Y, w, BEAT_H };
        if (i == cur) aj_fill(fb, r, AJ_INK);
        else {
            aj_round_stroke(fb, r, 0, i == 0 ? 6 : 3, AJ_INK);  // 重拍粗框 / Accent beat has a thick frame
        }
    }
}

static void metro_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "节拍器", true, NULL);
    EpdRect c = { AJ_MARGIN, AJ_BODY_TOP + 20, AJ_W - 2 * AJ_MARGIN, 300 };
    aj_card(fb, c);
    char t[24];
    snprintf(t, sizeof(t), "%d", s_bpm);
    const int cx = c.x + (c.width - 6) / 2;
    aj_text_center_t(fb, cx, c.y + 26, AJ_PX_HERO, t, true, AJ_T_INK, 15);
    aj_text_center_t(fb, cx, c.y + 196, AJ_PX_BODY, "BPM", true, AJ_T_INK, 15);
    aj_text_center_t(fb, cx, c.y + 240, AJ_PX_SMALL, tempo_name(s_bpm), false, AJ_T_INK, 15);
    // 速度微调。/ Tempo steps.
    static const char* const k_step[4] = { "−5", "−1", "+1", "+5" };
    const int gap = 14, bw = (AJ_W - 2 * AJ_MARGIN - 3 * gap) / 4, sy = c.y + c.height + 26;
    for (int i = 0; i < 4; i++) {
        s_step[i] = (EpdRect){ AJ_MARGIN + i * (bw + gap), sy, bw, 84 };
        aj_button(fb, s_step[i], k_step[i], false);
    }
    // 拍号。/ Meter.
    const int my = sy + 84 + 30;
    s_mminus = (EpdRect){ AJ_MARGIN, my, 110, 76 };
    s_mplus = (EpdRect){ AJ_W - AJ_MARGIN - 110, my, 110, 76 };
    aj_button(fb, s_mminus, "−", false);
    aj_button(fb, s_mplus, "+", false);
    snprintf(t, sizeof(t), "每小节 %d 拍", s_meter);
    aj_text_center_t(fb, AJ_W / 2, my + (76 - AJ_PX_H2) / 2 - 3, AJ_PX_H2, t, true, AJ_T_INK, 15);
    draw_beats(fb);
    const int by = BEAT_Y + BEAT_H + 56, hw = (AJ_W - 2 * AJ_MARGIN - 20) / 2;
    s_tap = (EpdRect){ AJ_MARGIN, by, hw, 150 };
    s_start = (EpdRect){ AJ_MARGIN + hw + 20, by, hw, 150 };
    aj_button(fb, s_tap, "打拍", false);
    aj_button(fb, s_start, s_run ? "停止" : "开始", true);
}

/* ---- 操作 / Actions ---- */

static void set_bpm(int v) { s_bpm = v < BPM_MIN ? BPM_MIN : v > BPM_MAX ? BPM_MAX : v; }

static app_redraw_t metro_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    static const int k_d[4] = { -5, -1, 1, 5 };
    for (int i = 0; i < 4; i++) if (ui_rect_hit(s_step[i], x, y)) { set_bpm(s_bpm + k_d[i]); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_mminus, x, y) && s_meter > 1) { s_meter--; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_mplus, x, y) && s_meter < 7) { s_meter++; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_start, x, y)) {
        if (s_run) metro_stop();
        else metro_start();
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_tap, x, y)) {
        // 两次点击隔 2 秒以上就重新数。/ Restart counting after a gap over 2 s.
        if (s_ntap && ctx->now_ms - s_taps[s_ntap - 1] > 2000) s_ntap = 0;
        if (s_ntap == 4) { memmove(s_taps, s_taps + 1, sizeof(s_taps[0]) * 3); s_ntap = 3; }
        s_taps[s_ntap++] = ctx->now_ms;
        if (s_ntap >= 2) {
            const int64_t span = s_taps[s_ntap - 1] - s_taps[0];
            if (span > 0) set_bpm((int)((60000LL * (s_ntap - 1) + span / 2) / span));
            return APP_REDRAW_PAGE;
        }
    }
    return APP_REDRAW_NONE;
}

// 拍子变了就局刷拍点那一条。/ Push the beat strip when the beat changes.
static app_redraw_t metro_tick(app_ctx_t* ctx) {
    if (!s_run) return APP_REDRAW_NONE;
    const uint32_t b = s_beat;
    if (b == s_shown) return APP_REDRAW_NONE;
    s_shown = b;
    ui_clear_rect_fast(ctx->fb, s_beats);
    draw_beats(ctx->fb);
    return APP_REDRAW_AREA;
}

static EpdRect metro_area(app_ctx_t* ctx) { (void)ctx; return s_beats; }

static bool metro_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_FOLLOW_WAVEFORM, MODE_DU, s_beats));
    return true;
}

static void metro_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_loaded) metro_load();
    s_ntap = 0;
}

static void metro_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    metro_stop();
    metro_save();
}

// 实体键：左/右 = 速度 -1/+1，中 = 开始/停止，电源键单击 = 开始/停止，双击 = 速度 +5。
// Hardware keys: left/right = BPM -1/+1, middle = start/stop; power click = start/stop, double = BPM +5.
static app_redraw_t metro_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    if (key == UI_KEY_1) { set_bpm(s_bpm - 1); return APP_REDRAW_PAGE; }
    if (key == UI_KEY_3) { set_bpm(s_bpm + 1); return APP_REDRAW_PAGE; }
    if (key == UI_KEY_2) return AJ_TAP_RECT(metro_gesture, ctx, s_start);
    return APP_REDRAW_NONE;
}
static bool metro_pwant(void) { return ajie_prefs_pwr_turn(); }
static app_redraw_t metro_pclick(app_ctx_t* ctx, int dir) {
    if (dir > 0) return AJ_TAP_RECT(metro_gesture, ctx, s_start);
    set_bpm(s_bpm + 5);
    return APP_REDRAW_PAGE;
}

const app_desc_t app_ajie_metronome = {
    .nav_keys = true,
    .on_key = metro_key,
    .wants_power_clicks = metro_pwant,
    .on_power_click = metro_pclick,
    .title = "节拍器 Metronome",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = metro_enter,
    .on_exit = metro_exit,
    .render = metro_render,
    .present = metro_present,
    .on_gesture = metro_gesture,
    .on_tick = metro_tick,
    .area_hint = metro_area,
};
