/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 2048：四向滑动合并方块，分数与最高分（最高分存 NVS 命名空间 "aj2048"）。
 * 每次移动整页 GL16 重画；方块越大颜色越深，2/4 白底黑框，128 起黑底白字。
 *
 * AJie 2048: swipe in four directions to merge tiles; score and best score (best in NVS namespace
 * "aj2048"). Every move redraws the page with GL16; bigger tiles get darker, 2/4 are white with a
 * black frame and 128 and up are white on black.
 *
 * 冻结：右滑是移动不是返回，返回用页头箭头；render 只画图并记命中区。
 * Frozen: Swiping right moves tiles rather than going back; use the header arrow. render paints only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "app.h"
#include "esp_random.h"
#include "nvs.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define N 4
#define TILE 136
#define TGAP 14
#define BOARD (N * TILE + (N + 1) * TGAP)
#define BX ((AJ_W - BOARD) / 2)
#define SCORE_Y (AJ_BODY_TOP + 14)
#define BY (SCORE_Y + 150)
#define NS "aj2048"

static uint32_t s_b[N][N];
static uint32_t s_score, s_best;
static bool s_started, s_over, s_won_shown, s_best_dirty;
static char s_msg[40];
static EpdRect s_new_btn;

static void spawn(void) {
    int empty[N * N], n = 0;
    for (int i = 0; i < N * N; i++)
        if (!s_b[i / N][i % N]) empty[n++] = i;
    if (!n) return;
    int i = empty[esp_random() % (uint32_t)n];
    s_b[i / N][i % N] = (esp_random() % 10) ? 2 : 4;
}

static bool can_move(void) {
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++) {
            if (!s_b[r][c]) return true;
            if (c + 1 < N && s_b[r][c] == s_b[r][c + 1]) return true;
            if (r + 1 < N && s_b[r][c] == s_b[r + 1][c]) return true;
        }
    return false;
}

static void save_best(void) {
    if (!s_best_dirty) return;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "best", &s_best, sizeof(s_best)) == ESP_OK && nvs_commit(h) == ESP_OK) s_best_dirty = false;
    nvs_close(h);
}

static void load_best(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(s_best);
    uint32_t v = 0;
    if (nvs_get_blob(h, "best", &v, &n) == ESP_OK && n == sizeof(v)) s_best = v;
    nvs_close(h);
}

static void new_game(void) {
    memset(s_b, 0, sizeof(s_b));
    s_score = 0;
    s_over = s_won_shown = false;
    s_msg[0] = 0;
    spawn();
    spawn();
    s_started = true;
}

// 把一行往下标 0 方向挤并合并，返回是否变化。/ Slide one line toward index 0 and merge; returns whether it changed.
static bool slide(uint32_t* line[N]) {
    uint32_t v[N] = { 0 };
    int k = 0;
    bool merged_last = false;
    for (int i = 0; i < N; i++) {
        uint32_t x = *line[i];
        if (!x) continue;
        if (k > 0 && v[k - 1] == x && !merged_last) {
            v[k - 1] *= 2;
            s_score += v[k - 1];
            merged_last = true;
        } else {
            v[k++] = x;
            merged_last = false;
        }
    }
    bool changed = false;
    for (int i = 0; i < N; i++) {
        if (*line[i] != v[i]) changed = true;
        *line[i] = v[i];
    }
    return changed;
}

// dir: 0 左 1 右 2 上 3 下。/ 0 left, 1 right, 2 up, 3 down.
static bool move(int dir) {
    bool changed = false;
    for (int a = 0; a < N; a++) {
        uint32_t* line[N];
        for (int i = 0; i < N; i++) {
            switch (dir) {
                case 0: line[i] = &s_b[a][i]; break;
                case 1: line[i] = &s_b[a][N - 1 - i]; break;
                case 2: line[i] = &s_b[i][a]; break;
                default: line[i] = &s_b[N - 1 - i][a]; break;
            }
        }
        changed |= slide(line);
    }
    return changed;
}

/* ---- 绘制 / Drawing ---- */

static void score_box(uint8_t* fb, EpdRect r, const char* label, uint32_t v) {
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    char t[16];
    snprintf(t, sizeof(t), "%lu", (unsigned long)v);
    aj_text_t(fb, r.x + 22, r.y + 16, AJ_PX_TINY, label, false, AJ_T_SUB, 15);
    aj_text_fit_t(fb, r.x + 22, r.y + 50, r.width - sh - 36, AJ_PX_H1, t, true, AJ_T_INK, 15);
}

static void draw_tile(uint8_t* fb, int x, int y, uint32_t v) {
    EpdRect r = { x, y, TILE, TILE };
    const int rad = aj_style() == 0 ? 0 : 16;
    if (!v) {
        aj_round_stroke(fb, r, rad, 2, AJ_LINE);
        return;
    }
    int level = 0;
    for (uint32_t t = v; t > 2; t >>= 1) level++;  // 2→0 4→1 8→2 …
    uint8_t fill = AJ_WHITE;
    int ink = AJ_T_INK;
    if (level >= 6) { fill = AJ_INK; ink = 15; }                // 128+
    else if (level >= 4) { fill = 0x50; ink = 15; }            // 32, 64
    else if (level >= 2) { fill = 0x90; ink = AJ_T_INK; }      // 8, 16
    aj_round_fill(fb, r, rad, fill);
    if (level < 2) aj_round_stroke(fb, r, rad, 4, AJ_INK);
    char t[12];
    snprintf(t, sizeof(t), "%lu", (unsigned long)v);
    const int len = (int)strlen(t);
    const int px = len <= 2 ? 68 : len == 3 ? 56 : len == 4 ? 44 : 34;
    aj_text_center_t(fb, x + TILE / 2, y + (TILE - px) / 2 - 4, px, t, true, ink, fill >> 4);
}

static void g2048_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "2048", true, NULL);
    const int gap = 20, bw = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3;
    score_box(fb, (EpdRect){ AJ_MARGIN, SCORE_Y, bw, 122 }, "分数", s_score);
    score_box(fb, (EpdRect){ AJ_MARGIN + bw + gap, SCORE_Y, bw, 122 }, "最高", s_best);
    s_new_btn = (EpdRect){ AJ_MARGIN + 2 * (bw + gap), SCORE_Y + 20, bw, 92 };
    aj_button(fb, s_new_btn, "新局", true);
    EpdRect board = { BX, BY, BOARD, BOARD };
    aj_round_stroke(fb, board, aj_style() == 0 ? 0 : 22, 4, AJ_INK);
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++) draw_tile(fb, BX + TGAP + c * (TILE + TGAP), BY + TGAP + r * (TILE + TGAP), s_b[r][c]);
    const int my = BY + BOARD + 40;
    if (s_over) {
        EpdRect o = { AJ_MARGIN, my, AJ_W - 2 * AJ_MARGIN, 140 };
        aj_card_dark(fb, o);
        aj_text_center_t(fb, AJ_W / 2, o.y + 26, AJ_PX_H2, "没有可走的了", true, 15, 0);
        aj_text_center_t(fb, AJ_W / 2, o.y + 84, AJ_PX_SMALL, "点「新局」再来一局", false, 11, 0);
    } else if (s_msg[0]) {
        aj_text_center_t(fb, AJ_W / 2, my + 20, AJ_PX_H2, s_msg, true, AJ_T_INK, 15);
    } else {
        aj_text_center_t(fb, AJ_W / 2, my + 30, AJ_PX_SMALL, "上下左右滑动，相同数字合并", false, AJ_T_SUB, 15);
    }
}

static app_redraw_t do_move(int dir);
static app_redraw_t g2048_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    int dir = -1;
    switch (ev->type) {
        case UI_GESTURE_SWIPE_L: dir = 0; break;
        case UI_GESTURE_SWIPE_R: dir = 1; break;
        case UI_GESTURE_SWIPE_U: dir = 2; break;
        case UI_GESTURE_SWIPE_D: dir = 3; break;
        case UI_GESTURE_TAP:
            if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
            if (ui_rect_hit(s_new_btn, ev->x0, ev->y0)) { save_best(); new_game(); return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        default: return APP_REDRAW_NONE;
    }
    return do_move(dir);
}

// 三键：左 = 向左，右 = 向右，中 = 轮流向下 / 向上；结束后中键 = 新局。
// Keys: left = swipe left, right = swipe right, middle = alternately down / up; after game over middle = new game.
static app_redraw_t g2048_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    static bool s_mid_up;
    if (key == UI_KEY_1) return do_move(0);
    if (key == UI_KEY_3) return do_move(1);
    if (key != UI_KEY_2) return APP_REDRAW_NONE;
    if (s_over) { save_best(); new_game(); return APP_REDRAW_PAGE; }
    app_redraw_t r = do_move(s_mid_up ? 2 : 3);
    if (r != APP_REDRAW_NONE) s_mid_up = !s_mid_up;
    return r;
}

static app_redraw_t do_move(int dir) {
    if (s_over || !move(dir)) return APP_REDRAW_NONE;
    spawn();
    s_msg[0] = 0;
    if (s_score > s_best) { s_best = s_score; s_best_dirty = true; }
    for (int i = 0; i < N * N && !s_won_shown; i++)
        if (s_b[i / N][i % N] >= 2048) { s_won_shown = true; snprintf(s_msg, sizeof(s_msg), "达成 2048"); }
    if (!can_move()) { s_over = true; save_best(); }
    return APP_REDRAW_PAGE;
}

static void g2048_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_started) {
        load_best();
        new_game();
    }
}

static void g2048_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    save_best();
}

const app_desc_t app_ajie_2048 = {
    .title = "2048",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = g2048_enter,
    .on_exit = g2048_exit,
    .render = g2048_render,
    .on_gesture = g2048_gesture,
    .owns_keys = true,
    .game_keys = true,
    .on_key = g2048_key,
};
