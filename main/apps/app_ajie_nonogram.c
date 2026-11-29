/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 数织（Nonogram / 绘图方块）：按行列两边的数字把格子涂黑，数字是该行 / 列连续黑格的长度。
 * 题目现场随机生成，并用逐行推理器验证“只靠推理就能解开”（因而唯一）；尺寸 5 / 8 / 10 / 12。
 * 点格子在“涂黑 / 打叉 / 空”之间切换（“打叉”模式下点按只打叉），按住拖动把同一状态刷过去，笔迹用 DU 局刷。
 * 所有行列都对上就算完成。题目与进度存当前用户 NVS（"ajnono"）。
 *
 * AJie nonogram: fill cells so each row and column matches its clue (lengths of the black runs). Puzzles are
 * generated on the spot and checked with a line solver to be solvable by deduction alone (hence unique);
 * sizes 5 / 8 / 10 / 12. Tap a cell to cycle fill / cross / empty ("Cross" mode taps only cross); press
 * and drag to paint the same state, pushed with DU. Done when every line matches. The puzzle and progress
 * live in the current user's NVS ("ajnono").
 *
 * 冻结：render 只画图并记命中区；拖动只在按下落在格子里时开始。
 * Frozen: render paints and records hit areas only; a drag starts only from a press on the grid.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "ajie_userdata.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_random.h"
#include "nvs.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define NS "ajnono"
#define NMAX 12
#define KMAX ((NMAX + 1) / 2)
#define GX_MAX (AJ_W - 24)
#define TOP (AJ_BODY_TOP + 14)
#define CLUE_PX 26
#define CLUE_STEP 30

enum { EMPTY = 0, FILL = 1, CROSS = 2 };

static const uint8_t k_sizes[4] = { 5, 8, 10, 12 };
static uint8_t s_size_i = 2, s_n = 10;
static uint8_t s_sol[NMAX][NMAX], s_mark[NMAX][NMAX];
static bool s_loaded, s_cross_mode, s_painting, s_done;
static uint8_t s_paint_val;
static int s_pr = -1, s_pc = -1;
static int s_cr, s_cc;       // 按键光标 / key cursor
static bool s_cur_on;
static EpdRect s_area, s_btn[3];
static int s_gx, s_gy, s_cell;  // 网格左上角与格宽 / Grid origin and cell size

/* ---- 线索与推理 / Clues and line solver ---- */

// 一条线的线索：返回段数。/ Clue of one line; returns the number of runs.
static int clue_of(const uint8_t* cells, int stride, int n, uint8_t* out) {
    int k = 0, run = 0;
    for (int i = 0; i < n; i++) {
        if (cells[i * stride] == FILL) run++;
        else if (run) { out[k++] = (uint8_t)run; run = 0; }
    }
    if (run) out[k++] = (uint8_t)run;
    return k;
}

static void row_clue(int r, uint8_t* out, int* k, bool sol) { *k = clue_of(sol ? s_sol[r] : s_mark[r], 1, s_n, out); }
static void col_clue(int c, uint8_t* out, int* k, bool sol) { *k = clue_of(sol ? &s_sol[0][c] : &s_mark[0][c], NMAX, s_n, out); }

// 枚举一条线的全部合法摆法，记下每格能不能黑 / 能不能白。known: -1 未知 / 0 白 / 1 黑。
// Enumerate every placement of a line; note which cells can be black / white. known: -1 / 0 / 1.
typedef struct { const uint8_t* clue; int k, n; const int8_t* known; int8_t cur[NMAX]; bool can_b[NMAX], can_w[NMAX]; int found; } line_t;

static void place(line_t* L, int b, int pos) {
    if (L->found > 2000) return;  // 防爆 / Safety cap
    if (b == L->k) {
        for (int i = pos; i < L->n; i++) if (L->known[i] == 1) return;
        for (int i = pos; i < L->n; i++) L->cur[i] = 0;
        for (int i = 0; i < L->n; i++) { if (L->cur[i]) L->can_b[i] = true; else L->can_w[i] = true; }
        L->found++;
        return;
    }
    int rest = 0;
    for (int j = b + 1; j < L->k; j++) rest += L->clue[j] + 1;
    for (int s = pos; s + L->clue[b] + rest <= L->n; s++) {
        bool ok = true;
        for (int i = pos; i < s && ok; i++) if (L->known[i] == 1) ok = false;
        for (int i = s; i < s + L->clue[b] && ok; i++) if (L->known[i] == 0) ok = false;
        const int e = s + L->clue[b];
        if (ok && e < L->n && L->known[e] == 1) ok = false;
        if (ok) {
            for (int i = pos; i < s; i++) L->cur[i] = 0;
            for (int i = s; i < e; i++) L->cur[i] = 1;
            if (e < L->n) L->cur[e] = 0;
            place(L, b + 1, e + 1 > L->n ? L->n : e + 1);
        }
        if (L->known[s] == 1) break;  // 黑格不能被跳过 / A known black cannot be skipped
    }
}

// 只靠逐行推理能否解开。/ Whether line-by-line deduction alone solves the puzzle.
static bool logic_solvable(void) {
    int8_t g[NMAX][NMAX];
    memset(g, -1, sizeof(g));
    uint8_t clue[KMAX];
    bool changed = true;
    while (changed) {
        changed = false;
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < s_n; i++) {
                int k;
                int8_t known[NMAX];
                for (int j = 0; j < s_n; j++) known[j] = pass ? g[j][i] : g[i][j];
                if (pass) col_clue(i, clue, &k, true);
                else row_clue(i, clue, &k, true);
                line_t L = { .clue = clue, .k = k, .n = s_n, .known = known };
                place(&L, 0, 0);
                if (!L.found) return false;
                for (int j = 0; j < s_n; j++) {
                    if (known[j] >= 0) continue;
                    const int8_t v = L.can_b[j] && !L.can_w[j] ? 1 : !L.can_b[j] && L.can_w[j] ? 0 : -1;
                    if (v < 0) continue;
                    if (pass) g[j][i] = v;
                    else g[i][j] = v;
                    changed = true;
                }
            }
    }
    for (int r = 0; r < s_n; r++)
        for (int c = 0; c < s_n; c++) if (g[r][c] < 0) return false;
    return true;
}

static void generate(void) {
    s_n = k_sizes[s_size_i];
    for (int tries = 0; tries < 300; tries++) {
        memset(s_sol, 0, sizeof(s_sol));
        const uint32_t dens = 52 + esp_random() % 12;  // 52%~63% 黑 / black
        int filled = 0;
        for (int r = 0; r < s_n; r++)
            for (int c = 0; c < s_n; c++)
                if (esp_random() % 100 < dens) { s_sol[r][c] = FILL; filled++; }
        if (filled < s_n) continue;
        if (logic_solvable()) break;
    }
    memset(s_mark, 0, sizeof(s_mark));
    s_done = false;
    s_cr = s_cc = 0;
}

static bool solved(void) {
    for (int i = 0; i < s_n; i++) {
        uint8_t a[KMAX], b[KMAX];
        int ka, kb;
        row_clue(i, a, &ka, true);
        row_clue(i, b, &kb, false);
        if (ka != kb || memcmp(a, b, (size_t)ka)) return false;
        col_clue(i, a, &ka, true);
        col_clue(i, b, &kb, false);
        if (ka != kb || memcmp(a, b, (size_t)ka)) return false;
    }
    return true;
}

/* ---- 存档 / Save ---- */

typedef struct { uint8_t size_i, n, done, cross; uint8_t sol[NMAX * NMAX / 8 + 1]; uint8_t mark[NMAX][NMAX]; } save_t;

static void nono_load(void) {
    s_loaded = true;
    nvs_handle_t h;
    save_t sv;
    bool ok = false;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(sv);
        ok = nvs_get_blob(h, "game", &sv, &n) == ESP_OK && n == sizeof(sv) && sv.size_i < 4 && sv.n == k_sizes[sv.size_i];
        nvs_close(h);
    }
    if (!ok) { generate(); return; }
    s_size_i = sv.size_i;
    s_n = sv.n;
    s_done = sv.done;
    s_cross_mode = sv.cross;
    for (int i = 0; i < NMAX * NMAX; i++) s_sol[i / NMAX][i % NMAX] = (sv.sol[i / 8] >> (i % 8)) & 1;
    memcpy(s_mark, sv.mark, sizeof(s_mark));
}

static void nono_save(void) {
    save_t sv = { .size_i = s_size_i, .n = s_n, .done = s_done, .cross = s_cross_mode };
    for (int i = 0; i < NMAX * NMAX; i++) if (s_sol[i / NMAX][i % NMAX]) sv.sol[i / 8] |= (uint8_t)(1 << (i % 8));
    memcpy(sv.mark, s_mark, sizeof(s_mark));
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "game", &sv, sizeof(sv)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

/* ---- 绘制 / Drawing ---- */

static void layout(void) {
    const int kmax = (s_n + 1) / 2, clue_w = kmax * CLUE_STEP + 12;
    s_cell = (GX_MAX - 24 - clue_w) / s_n;
    if (s_cell > 88) s_cell = 88;
    const int grid = s_cell * s_n;
    s_gx = (AJ_W - grid - clue_w) / 2 + clue_w;
    s_gy = TOP + kmax * CLUE_STEP + 12;
}

static EpdRect cell_rect(int r, int c) { return (EpdRect){ s_gx + c * s_cell, s_gy + r * s_cell, s_cell, s_cell }; }

static void draw_cell(uint8_t* fb, int r, int c) {
    const EpdRect e = cell_rect(r, c);
    const EpdRect in = { e.x + 2, e.y + 2, e.width - 3, e.height - 3 };
    aj_fill(fb, in, AJ_WHITE);
    if (s_mark[r][c] == FILL) aj_fill(fb, (EpdRect){ in.x + 2, in.y + 2, in.width - 4, in.height - 4 }, AJ_INK);
    else if (s_mark[r][c] == CROSS) {
        const int m = s_cell / 4, len = s_cell - 2 * m;
        for (int i = 0; i < len; i++) {
            aj_fill(fb, (EpdRect){ e.x + m + i - 1, e.y + m + i - 1, 3, 3 }, AJ_INK);
            aj_fill(fb, (EpdRect){ e.x + s_cell - m - i - 2, e.y + m + i - 1, 3, 3 }, AJ_INK);
        }
    }
    if (s_cur_on && r == s_cr && c == s_cc && !s_done) {
        // 光标：黑粗框 + 内侧白线，黑格里也看得见。/ Cursor: thick black frame with an inner white line, visible on black cells too.
        aj_round_stroke(fb, in, 0, 5, AJ_INK);
        aj_round_stroke(fb, (EpdRect){ in.x + 5, in.y + 5, in.width - 10, in.height - 10 }, 0, 2, AJ_WHITE);
    }
}

static void draw_grid_lines(uint8_t* fb) {
    const int g = s_cell * s_n;
    for (int i = 0; i <= s_n; i++) {
        const int w = (i % 5 == 0 || i == s_n) ? 4 : 2;  // 每 5 格一道粗线 / Thick line every 5 cells
        aj_fill(fb, (EpdRect){ s_gx + i * s_cell - w / 2, s_gy - w / 2, w, g + w }, AJ_INK);
        aj_fill(fb, (EpdRect){ s_gx - w / 2, s_gy + i * s_cell - w / 2, g + w, w }, AJ_INK);
    }
}

static void nono_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char note[16];
    snprintf(note, sizeof(note), "%d×%d", s_n, s_n);
    aj_header(fb, "数织", true, note);
    layout();
    uint8_t cl[KMAX];
    int k;
    char t[4];
    for (int i = 0; i < s_n; i++) {
        // 行线索靠右排在格子左边；列线索靠下排在格子上面。/ Row clues right-aligned left of the grid; column clues above.
        row_clue(i, cl, &k, true);
        if (!k) { cl[0] = 0; k = 1; }
        for (int j = 0; j < k; j++) {
            snprintf(t, sizeof(t), "%d", cl[j]);
            aj_text_center_t(fb, s_gx - 12 - (k - j) * CLUE_STEP + CLUE_STEP / 2, s_gy + i * s_cell + (s_cell - CLUE_PX) / 2 - 3,
                             CLUE_PX, t, true, AJ_T_INK, 15);
        }
        col_clue(i, cl, &k, true);
        if (!k) { cl[0] = 0; k = 1; }
        for (int j = 0; j < k; j++) {
            snprintf(t, sizeof(t), "%d", cl[j]);
            aj_text_center_t(fb, s_gx + i * s_cell + s_cell / 2, s_gy - 12 - (k - j) * CLUE_STEP + 2, CLUE_PX, t, true,
                             AJ_T_INK, 15);
        }
    }
    draw_grid_lines(fb);
    for (int r = 0; r < s_n; r++)
        for (int c = 0; c < s_n; c++) draw_cell(fb, r, c);
    const int by = s_gy + s_cell * s_n + 40;
    if (s_done) {
        EpdRect w = { AJ_MARGIN, by, AJ_W - 2 * AJ_MARGIN, 80 };
        aj_card_dark(fb, w);
        aj_text_center_t(fb, w.x + (w.width - 6) / 2, w.y + (w.height - 6 - AJ_PX_H2) / 2 - 3, AJ_PX_H2, "完成！", true, 15, 0);
    }
    const int gap = 16, bw = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3, y = AJ_H - 150;
    char sz[16];
    snprintf(sz, sizeof(sz), "尺寸 %d", k_sizes[(s_size_i + 1) % 4]);
    const char* lbl[3] = { s_cross_mode ? "打叉" : "涂黑", "新题", sz };
    for (int i = 0; i < 3; i++) {
        s_btn[i] = (EpdRect){ AJ_MARGIN + i * (bw + gap), y, bw, 84 };
        aj_button(fb, s_btn[i], lbl[i], i == 0);
    }
}

/* ---- 操作 / Actions ---- */

static bool hit_cell(int x, int y, int* r, int* c) {
    if (x < s_gx || y < s_gy) return false;
    *c = (x - s_gx) / s_cell;
    *r = (y - s_gy) / s_cell;
    return *r < s_n && *c < s_n;
}

static void area_add(EpdRect e) {
    if (s_area.width <= 0) { s_area = e; return; }
    const int x1 = s_area.x + s_area.width > e.x + e.width ? s_area.x + s_area.width : e.x + e.width;
    const int y1 = s_area.y + s_area.height > e.y + e.height ? s_area.y + s_area.height : e.y + e.height;
    s_area.x = s_area.x < e.x ? s_area.x : e.x;
    s_area.y = s_area.y < e.y ? s_area.y : e.y;
    s_area.width = x1 - s_area.x;
    s_area.height = y1 - s_area.y;
}

static void set_cell(uint8_t* fb, int r, int c, uint8_t v) {
    if (s_mark[r][c] == v) return;
    s_mark[r][c] = v;
    draw_cell(fb, r, c);
    area_add(cell_rect(r, c));
}

// 一笔结束：查是否完成，完成就整页重画。/ End of a stroke: check for completion; repaint the page when done.
static app_redraw_t stroke_end(void) {
    s_painting = false;
    if (!s_done && solved()) {
        s_done = true;
        return APP_REDRAW_PAGE;
    }
    if (s_area.width > 0) return APP_REDRAW_AREA;
    return APP_REDRAW_NONE;
}

static app_redraw_t nono_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int x = ev->x0, y = ev->y0;
    int r, c;
    if (ev->type == UI_GESTURE_PRESS) {
        if (s_done || !hit_cell(x, y, &r, &c)) return APP_REDRAW_NONE;
        const uint8_t m = s_mark[r][c];
        s_paint_val = s_cross_mode ? (m == CROSS ? EMPTY : CROSS) : (m == EMPTY ? FILL : m == FILL ? CROSS : EMPTY);
        s_painting = true;
        s_pr = r;
        s_pc = c;
        s_area.width = 0;
        set_cell(ctx->fb, r, c, s_paint_val);
        return APP_REDRAW_AREA;
    }
    if (s_painting) {
        if (ev->type == UI_GESTURE_LONG_PRESS) return APP_REDRAW_NONE;
        return stroke_end();
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_btn[0], x, y)) { s_cross_mode = !s_cross_mode; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_btn[1], x, y)) { generate(); return APP_REDRAW_FULL; }
    if (ui_rect_hit(s_btn[2], x, y)) {
        s_size_i = (uint8_t)((s_size_i + 1) % 4);
        generate();
        return APP_REDRAW_FULL;
    }
    return APP_REDRAW_NONE;
}

// 左键 = 上一格，右键 = 下一格（行优先、回绕），中键 = 当前格 空→涂黑→打叉→空（打叉模式下 空↔叉）；完成后中键 = 新题。
// Left/right = previous/next cell (row-major, wrapping); middle cycles the cell empty→fill→cross (cross mode: empty↔cross); new puzzle when done.
static app_redraw_t nono_key(app_ctx_t* ctx, int key) {
    if (s_painting) return APP_REDRAW_NONE;
    if (key == UI_KEY_2) {
        if (s_done) { generate(); return APP_REDRAW_FULL; }
        if (!s_cur_on) {
            s_cur_on = true;
            s_area.width = 0;
            draw_cell(ctx->fb, s_cr, s_cc);
            area_add(cell_rect(s_cr, s_cc));
            return APP_REDRAW_AREA;
        }
        const uint8_t m = s_mark[s_cr][s_cc];
        const uint8_t v = s_cross_mode ? (m == CROSS ? EMPTY : CROSS) : (m == EMPTY ? FILL : m == FILL ? CROSS : EMPTY);
        s_area.width = 0;
        set_cell(ctx->fb, s_cr, s_cc, v);
        return stroke_end();
    }
    if (key != UI_KEY_1 && key != UI_KEY_3) return APP_REDRAW_NONE;
    const int or_ = s_cr, oc = s_cc;
    if (!s_cur_on) s_cur_on = true;
    else {
        int i = (s_cr * s_n + s_cc + (key == UI_KEY_3 ? 1 : s_n * s_n - 1)) % (s_n * s_n);
        s_cr = i / s_n;
        s_cc = i % s_n;
    }
    s_area.width = 0;
    draw_cell(ctx->fb, or_, oc);
    area_add(cell_rect(or_, oc));
    draw_cell(ctx->fb, s_cr, s_cc);
    area_add(cell_rect(s_cr, s_cc));
    return APP_REDRAW_AREA;
}

// 拖动：手指经过的格子刷成同一状态；每轮推一次 DU。/ Drag: cells under the finger take the same state; one DU per tick.
static app_redraw_t nono_tick(app_ctx_t* ctx) {
    if (!s_painting) return APP_REDRAW_NONE;
    if (!ctx->touch || !ctx->touch->touched) return stroke_end();
    int r, c;
    if (hit_cell(ctx->touch->x, ctx->touch->y, &r, &c) && (r != s_pr || c != s_pc)) {
        // 只沿第一步的方向刷（横或竖），手抖不会刷歪。/ Paint along the first direction only (row or column).
        if (r != s_pr && c != s_pc) return APP_REDRAW_NONE;
        s_area.width = 0;
        set_cell(ctx->fb, r, c, s_paint_val);
        s_pr = r;
        s_pc = c;
        if (s_area.width > 0) return APP_REDRAW_AREA;
    }
    return APP_REDRAW_NONE;
}

static EpdRect nono_area(app_ctx_t* ctx) { (void)ctx; return s_area; }

static bool nono_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_FOLLOW_WAVEFORM, MODE_DU, s_area));
    s_area.width = 0;
    return true;
}

static void nono_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_loaded) nono_load();
    s_painting = false;
    s_area.width = 0;
    layout();
}

static void nono_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    nono_save();
}

const app_desc_t app_ajie_nonogram = {
    .title = "数织 Nonogram",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .game_keys = true,
    .on_key = nono_key,
    .on_enter = nono_enter,
    .on_exit = nono_exit,
    .render = nono_render,
    .present = nono_present,
    .on_gesture = nono_gesture,
    .on_tick = nono_tick,
    .area_hint = nono_area,
};
