/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 数独：随机回溯生成满盘，再随机挖空并保证唯一解（易约 40 个提示数、中约 32、难约 26）。
 * 点格子选中，点数字键填入，题目数字加粗不可改。“检查”标出错格，“提示”填入选中格（没选就填第一个空格）。
 * 当前棋局离页时存进 NVS（命名空间 "ajsudoku"），再进来接着下。
 *
 * AJie sudoku: a random backtracking fill, then random digging that keeps a unique solution (about
 * 40 clues easy, 32 medium, 26 hard). Tap a cell to select it and a pad key to fill it; bold clues
 * are fixed. "检查" marks wrong cells and "提示" fills the selected cell (or the first empty one).
 * The current game is saved to NVS (namespace "ajsudoku") on exit and resumed on entry.
 *
 * 冻结：不做笔记；点按在抬手时生效；render 只画图并记命中区。
 * Frozen: No pencil marks; taps act on release; render paints and records hit areas only.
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

#define CELL 66
#define BOARD (CELL * 9)
#define BX ((AJ_W - BOARD) / 2)
#define BY (AJ_BODY_TOP + 12)
#define PAD_Y (BY + BOARD + 62)
#define NS "ajsudoku"

typedef struct {
    uint8_t ver;
    uint8_t level;          // 0 易 1 中 2 难 / easy, medium, hard
    uint8_t solution[81];
    uint8_t given[81];      // 1 = 题目数字 / clue
    uint8_t value[81];      // 当前填的数（含题目）/ Current digits (clues included)
    uint8_t wrong[81];      // 检查后标出的错格 / Cells marked wrong by a check
    uint16_t hints;
} game_t;

static game_t s_g;
static bool s_loaded;
static int s_sel = -1;
static int s_next_level = 1;
static char s_msg[48];
static EpdRect s_pad[10], s_btn[4];

static const char* const k_level[3] = { "易", "中", "难" };

/* ---- 求解器 / Solver ---- */

static int box_of(int i) { return (i / 27) * 3 + (i % 9) / 3; }

// 计数解，最多数到 limit。/ Count solutions up to limit.
static int count_solutions(uint8_t* g, int limit) {
    uint16_t row[9] = { 0 }, col[9] = { 0 }, box[9] = { 0 };
    for (int i = 0; i < 81; i++)
        if (g[i]) {
            uint16_t b = (uint16_t)(1u << g[i]);
            row[i / 9] |= b; col[i % 9] |= b; box[box_of(i)] |= b;
        }
    // 选候选最少的空格。/ Pick the empty cell with the fewest candidates.
    int best = -1, best_n = 10;
    uint16_t best_m = 0;
    for (int i = 0; i < 81; i++) {
        if (g[i]) continue;
        uint16_t m = (uint16_t)(~(row[i / 9] | col[i % 9] | box[box_of(i)]) & 0x3FE);
        int n = __builtin_popcount(m);
        if (n < best_n) { best = i; best_n = n; best_m = m; if (n <= 1) break; }
    }
    if (best < 0) return 1;
    int total = 0;
    for (int v = 1; v <= 9 && total < limit; v++) {
        if (!(best_m & (1u << v))) continue;
        g[best] = (uint8_t)v;
        total += count_solutions(g, limit - total);
        g[best] = 0;
    }
    return total;
}

static bool fill(uint8_t* g, int i) {
    if (i == 81) return true;
    if (g[i]) return fill(g, i + 1);
    uint8_t order[9];
    for (int k = 0; k < 9; k++) order[k] = (uint8_t)(k + 1);
    for (int k = 8; k > 0; k--) {
        int j = (int)(esp_random() % (uint32_t)(k + 1));
        uint8_t t = order[k]; order[k] = order[j]; order[j] = t;
    }
    for (int k = 0; k < 9; k++) {
        const int v = order[k];
        bool ok = true;
        for (int j = 0; j < 9 && ok; j++) {
            if (g[(i / 9) * 9 + j] == v || g[j * 9 + i % 9] == v) ok = false;
            const int bi = (i / 27) * 27 + ((i % 9) / 3) * 3 + (j / 3) * 9 + j % 3;
            if (g[bi] == v) ok = false;
        }
        if (!ok) continue;
        g[i] = (uint8_t)v;
        if (fill(g, i + 1)) return true;
        g[i] = 0;
    }
    return false;
}

static void generate(int level) {
    static const int k_clues[3] = { 40, 32, 26 };
    memset(&s_g, 0, sizeof(s_g));
    s_g.ver = 1;
    s_g.level = (uint8_t)level;
    fill(s_g.solution, 0);
    uint8_t puzzle[81];
    memcpy(puzzle, s_g.solution, 81);
    uint8_t order[81];
    for (int i = 0; i < 81; i++) order[i] = (uint8_t)i;
    for (int k = 80; k > 0; k--) {
        int j = (int)(esp_random() % (uint32_t)(k + 1));
        uint8_t t = order[k]; order[k] = order[j]; order[j] = t;
    }
    int clues = 81;
    for (int k = 0; k < 81 && clues > k_clues[level]; k++) {
        const int i = order[k];
        const uint8_t keep = puzzle[i];
        puzzle[i] = 0;
        uint8_t tmp[81];
        memcpy(tmp, puzzle, 81);
        if (count_solutions(tmp, 2) != 1) puzzle[i] = keep;
        else clues--;
    }
    for (int i = 0; i < 81; i++) {
        s_g.value[i] = puzzle[i];
        s_g.given[i] = puzzle[i] ? 1 : 0;
    }
    s_sel = -1;
    snprintf(s_msg, sizeof(s_msg), "新局 · %s · %d 个提示数", k_level[level], clues);
}

/* ---- 存档 / Save ---- */

static void save_game(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "game", &s_g, sizeof(s_g)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static bool load_game(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = sizeof(s_g);
    bool ok = nvs_get_blob(h, "game", &s_g, &n) == ESP_OK && n == sizeof(s_g) && s_g.ver == 1 && s_g.level < 3;
    nvs_close(h);
    for (int i = 0; ok && i < 81; i++)
        if (s_g.solution[i] < 1 || s_g.solution[i] > 9 || s_g.value[i] > 9) ok = false;
    return ok;
}

/* ---- 状态 / State ---- */

static int filled(void) {
    int n = 0;
    for (int i = 0; i < 81; i++) n += s_g.value[i] != 0;
    return n;
}

static bool solved(void) { return !memcmp(s_g.value, s_g.solution, 81); }

/* ---- 绘制 / Drawing ---- */

static void sudoku_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char right[24];
    snprintf(right, sizeof(right), "%s · %d/81", k_level[s_g.level], filled());
    aj_header(fb, "数独", true, right);
    const int sel_v = s_sel >= 0 ? s_g.value[s_sel] : 0;
    for (int i = 0; i < 81; i++) {
        const int x = BX + (i % 9) * CELL, y = BY + (i / 9) * CELL;
        const bool sel = i == s_sel;
        const bool same = !sel && sel_v && s_g.value[i] == sel_v;
        if (sel) aj_fill(fb, (EpdRect){ x + 2, y + 2, CELL - 3, CELL - 3 }, AJ_INK);
        else if (same) aj_round_stroke(fb, (EpdRect){ x + 6, y + 6, CELL - 11, CELL - 11 }, 8, 3, AJ_INK);
        if (s_g.value[i]) {
            char t[2] = { (char)('0' + s_g.value[i]), 0 };
            const bool given = s_g.given[i];
            aj_text_center_t(fb, x + CELL / 2, y + (CELL - 44) / 2 - 2, 44, t, given, sel ? 15 : given ? AJ_T_INK : AJ_T_SUB, sel ? 0 : 15);
        }
        if (s_g.wrong[i]) {
            // 错格：右下角斜线（选中格里反白）。/ Wrong cell: a corner slash (inverted when selected).
            for (int k = 0; k < 4; k++)
                aj_fill(fb, (EpdRect){ x + CELL - 22 + k * 4, y + CELL - 10 - k * 4, 6, 4 }, sel ? AJ_WHITE : AJ_INK);
        }
    }
    for (int k = 0; k <= 9; k++) {
        const int w = k % 3 == 0 ? 4 : 1;
        aj_fill(fb, (EpdRect){ BX + k * CELL - w / 2, BY, w, BOARD + 1 }, AJ_INK);
        aj_fill(fb, (EpdRect){ BX, BY + k * CELL - w / 2, BOARD + 1, w }, AJ_INK);
    }
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, BY + BOARD + 14, AJ_PX_SMALL, s_msg, false, AJ_T_INK, 15);
    // 数字键 1-9 与擦除。/ Digit pad 1-9 and erase.
    const int gap = 14, pw = (AJ_W - 2 * AJ_MARGIN - 4 * gap) / 5, ph = 96;
    for (int k = 0; k < 10; k++) {
        EpdRect r = { AJ_MARGIN + (k % 5) * (pw + gap), PAD_Y + (k / 5) * (ph + gap), pw, ph };
        s_pad[k] = r;
        char t[4];
        snprintf(t, sizeof(t), "%d", k + 1);
        // 按钮自带的字太小，数字另外用大号字画。/ The button label is small; draw digits larger.
        aj_button(fb, r, k < 9 ? "" : "擦除", false);
        if (k < 9) {
            const int sh = aj_style() == 0 ? 6 : 0;
            aj_text_center_t(fb, r.x + (r.width - sh) / 2, r.y + (r.height - sh - 48) / 2 - 4, 48, t, true, AJ_T_INK, 15);
        }
    }
    const int by = PAD_Y + 2 * (ph + gap) + 6, bw = (AJ_W - 2 * AJ_MARGIN - 3 * gap) / 4;
    char lv[16];
    snprintf(lv, sizeof(lv), "难度 %s", k_level[s_next_level]);
    const char* labels[4] = { lv, "新局", "检查", "提示" };
    for (int k = 0; k < 4; k++) {
        s_btn[k] = (EpdRect){ AJ_MARGIN + k * (bw + gap), by, bw, 84 };
        aj_button(fb, s_btn[k], labels[k], k == 1);
    }
}

/* ---- 操作 / Actions ---- */

static void put(int i, int v) {
    if (i < 0 || s_g.given[i]) return;
    s_g.value[i] = (uint8_t)v;
    s_g.wrong[i] = 0;
    s_msg[0] = 0;
    if (filled() == 81) snprintf(s_msg, sizeof(s_msg), solved() ? "完成 · 全部正确" : "填满了，但还有错");
}

static app_redraw_t sudoku_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (x >= BX && x < BX + BOARD && y >= BY && y < BY + BOARD) {
        int i = ((y - BY) / CELL) * 9 + (x - BX) / CELL;
        s_sel = s_sel == i ? -1 : i;
        return APP_REDRAW_PAGE;
    }
    for (int k = 0; k < 10; k++) {
        if (!ui_rect_hit(s_pad[k], x, y)) continue;
        if (s_sel < 0) { snprintf(s_msg, sizeof(s_msg), "先点一个空格"); return APP_REDRAW_PAGE; }
        if (s_g.given[s_sel]) { snprintf(s_msg, sizeof(s_msg), "题目数字不能改"); return APP_REDRAW_PAGE; }
        put(s_sel, k < 9 ? k + 1 : 0);
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_btn[0], x, y)) { s_next_level = (s_next_level + 1) % 3; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_btn[1], x, y)) { generate(s_next_level); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_btn[2], x, y)) {
        int bad = 0;
        for (int i = 0; i < 81; i++) {
            s_g.wrong[i] = s_g.value[i] && s_g.value[i] != s_g.solution[i];
            bad += s_g.wrong[i];
        }
        if (bad) snprintf(s_msg, sizeof(s_msg), "有 %d 处不对", bad);
        else if (solved()) snprintf(s_msg, sizeof(s_msg), "完成 · 全部正确");
        else snprintf(s_msg, sizeof(s_msg), "目前都对，还剩 %d 格", 81 - filled());
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_btn[3], x, y)) {
        int i = s_sel >= 0 && s_g.value[s_sel] != s_g.solution[s_sel] ? s_sel : -1;
        for (int k = 0; k < 81 && i < 0; k++)
            if (s_g.value[k] != s_g.solution[k]) i = k;
        if (i < 0) { snprintf(s_msg, sizeof(s_msg), "已经完成"); return APP_REDRAW_PAGE; }
        s_g.hints++;
        s_sel = i;
        put(i, s_g.solution[i]);
        if (!s_msg[0]) snprintf(s_msg, sizeof(s_msg), "已提示 %d 次", s_g.hints);
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

// 左键 = 上一个空格（跳过题目数字，回绕），右键 = 下一个，中键 = 给当前格循环填 1→9→擦除。
// Left = previous editable cell (skips clues, wraps), right = next, middle = cycle the cell 1..9 then erase.
static app_redraw_t sudoku_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    if (key == UI_KEY_2) {
        if (s_sel < 0) { s_sel = 0; return APP_REDRAW_PAGE; }
        if (s_g.given[s_sel]) { snprintf(s_msg, sizeof(s_msg), "题目数字不能改"); return APP_REDRAW_PAGE; }
        put(s_sel, (s_g.value[s_sel] + 1) % 10);
        return APP_REDRAW_PAGE;
    }
    if (key != UI_KEY_1 && key != UI_KEY_3) return APP_REDRAW_NONE;
    const int step = key == UI_KEY_3 ? 1 : 80;
    int i = s_sel < 0 ? (key == UI_KEY_3 ? 80 : 0) : s_sel;
    for (int n = 0; n < 81; n++) {
        i = (i + step) % 81;
        if (!s_g.given[i]) { s_sel = i; break; }
    }
    s_msg[0] = 0;
    return APP_REDRAW_PAGE;
}

static void sudoku_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_loaded) {
        s_loaded = true;
        if (!load_game()) generate(s_next_level);
        else snprintf(s_msg, sizeof(s_msg), "接着上次的棋局");
        s_next_level = s_g.level;
    }
}

static void sudoku_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    save_game();
}

const app_desc_t app_ajie_sudoku = {
    .title = "数独 Sudoku",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .game_keys = true,
    .on_key = sudoku_key,
    .on_enter = sudoku_enter,
    .on_exit = sudoku_exit,
    .render = sudoku_render,
    .on_gesture = sudoku_gesture,
};
