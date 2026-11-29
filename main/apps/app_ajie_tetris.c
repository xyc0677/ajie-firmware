/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 方块形状与旋转态按 Tetris Guideline 的 SRS 朝向，随机用“七个一袋”；踢墙只做简化版（左右各两格、上一格）。
 * Shapes and rotation states follow the Tetris Guideline SRS orientations with a 7-bag randomizer;
 * wall kicks are simplified (two cells either side, one cell up).
 *
 * AJie 俄罗斯方块（慢速步进）：墨水屏刷新慢，方块每 1 / 1.5 / 2 秒下落一格（可设，存 NVS），手指按在屏上时
 * 不下落（像回合制）。底部五个大按钮：左移、右移、旋转、下移、落底，按下即动；棋盘上左右滑动移动、上滑旋转、
 * 下滑落底。每一步只把动过的格子用 DU 局刷；消行时棋盘与侧栏用 GL16 局刷一次清残影。分数、消行数、
 * 最高分（NVS 命名空间 "ajtetris"），暂停；离页自动暂停，棋局留在内存。
 *
 * AJie Tetris (slow step mode): e-ink is slow, so a piece falls one row every 1 / 1.5 / 2 s (settable,
 * kept in NVS) and does not fall while a finger is on the screen (turn-like). Five large buttons at the
 * bottom (left, right, rotate, down, drop) act on press; on the board, swipe left/right to move, up to
 * rotate and down to drop. Each step pushes only the changed cells with DU; a line clear pushes the
 * board and side panel once with GL16 to clear ghosting. Score, lines, best score (NVS namespace
 * "ajtetris") and pause; leaving the page pauses and keeps the game in RAM.
 *
 * 冻结：右滑是移动不是返回，返回用页头箭头；render 只画图并记命中区。
 * Frozen: Swiping right moves rather than going back; use the header arrow. render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_random.h"
#include "nvs.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define TT_NS "ajtetris"
#define TT_COLS 10
#define TT_ROWS 20
#define CELL 40
#define BX AJ_MARGIN
#define BY (AJ_BODY_TOP + 12)
#define BOARD_W (TT_COLS * CELL)
#define BOARD_H (TT_ROWS * CELL)
#define PX (BX + BOARD_W + 24)
#define PW (AJ_W - AJ_MARGIN - PX)
#define CTRL_Y (BY + BOARD_H + 22)
#define CTRL_H (AJ_H - 16 - CTRL_Y)

// 4×4 位图，最高位是左上角。顺序 I O T S Z J L。/ 4x4 bitmaps, MSB top-left. Order I O T S Z J L.
static const uint16_t k_shape[7][4] = {
    { 0x0F00, 0x2222, 0x00F0, 0x4444 },
    { 0x6600, 0x6600, 0x6600, 0x6600 },
    { 0x4E00, 0x4640, 0x0E40, 0x4C40 },
    { 0x6C00, 0x4620, 0x06C0, 0x8C40 },
    { 0xC600, 0x2640, 0x0C60, 0x4C80 },
    { 0x8E00, 0x6440, 0x0E20, 0x44C0 },
    { 0x2E00, 0x4460, 0x0E80, 0xC440 },
};
static const uint16_t k_interval[3] = { 1000, 1500, 2000 };
static const char* const k_interval_s[3] = { "1 秒", "1.5 秒", "2 秒" };
static const uint16_t k_line_pts[5] = { 0, 100, 300, 500, 800 };

typedef enum { G_PLAY = 0, G_PAUSE, G_OVER } tt_state_t;
enum { B_LEFT = 0, B_RIGHT, B_ROT, B_DOWN, B_DROP, B_COUNT };

static uint8_t s_board[TT_ROWS][TT_COLS];
static uint8_t s_bag[7], s_bag_n;
static int s_type, s_rot, s_x, s_y, s_next;
static uint32_t s_score, s_best;
static uint16_t s_lines;
static uint8_t s_speed = 1;
static tt_state_t s_state;
static bool s_started, s_best_dirty, s_gl16, s_new_best;
static int64_t s_fall_ms;
static EpdRect s_area, s_ctrl[B_COUNT], s_pause_btn, s_speed_btn, s_again_btn;

/* ---- 规则 / Rules ---- */

static bool cell_on(uint16_t m, int r, int c) { return (m >> (15 - (r * 4 + c))) & 1; }

static bool fits(int type, int rot, int x, int y) {
    const uint16_t m = k_shape[type][rot & 3];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            if (!cell_on(m, r, c)) continue;
            const int bx = x + c, by = y + r;
            if (bx < 0 || bx >= TT_COLS || by >= TT_ROWS) return false;
            if (by >= 0 && s_board[by][bx]) return false;  // 板上方允许 / Above the board is allowed
        }
    return true;
}

static int bag_pop(void) {
    if (!s_bag_n) {
        for (int i = 0; i < 7; i++) s_bag[i] = (uint8_t)i;
        for (int i = 6; i > 0; i--) {
            const int j = (int)(esp_random() % (uint32_t)(i + 1));
            const uint8_t t = s_bag[i];
            s_bag[i] = s_bag[j];
            s_bag[j] = t;
        }
        s_bag_n = 7;
    }
    return s_bag[--s_bag_n];
}

static void save_prefs(void) {
    nvs_handle_t h;
    if (nvs_open(TT_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "best", &s_best, sizeof(s_best));
    nvs_set_blob(h, "speed", &s_speed, 1);
    if (nvs_commit(h) == ESP_OK) s_best_dirty = false;
    nvs_close(h);
}

static void load_prefs(void) {
    nvs_handle_t h;
    if (nvs_open(TT_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint32_t b = 0;
    size_t n = sizeof(b);
    if (nvs_get_blob(h, "best", &b, &n) == ESP_OK && n == sizeof(b)) s_best = b;
    uint8_t sp = 1;
    n = 1;
    if (nvs_get_blob(h, "speed", &sp, &n) == ESP_OK && sp < 3) s_speed = sp;
    nvs_close(h);
}

// 出新块；放不下就结束。/ Spawn the next piece; game over when it does not fit.
static bool spawn(void) {
    s_type = s_next;
    s_next = bag_pop();
    s_rot = 0;
    s_x = 3;
    s_y = s_type == 0 ? -1 : 0;
    if (fits(s_type, s_rot, s_x, s_y)) return true;
    s_state = G_OVER;
    if (s_score > s_best) { s_best = s_score; s_new_best = true; }
    save_prefs();
    return false;
}

static void new_game(int64_t now) {
    memset(s_board, 0, sizeof(s_board));
    s_bag_n = 0;
    s_score = 0;
    s_lines = 0;
    s_new_best = false;
    s_state = G_PLAY;
    s_next = bag_pop();
    spawn();
    s_fall_ms = now;
}

// 固定当前块并消行，返回消掉的行数。/ Lock the piece and clear lines; returns the count.
static int lock_piece(void) {
    const uint16_t m = k_shape[s_type][s_rot];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            if (cell_on(m, r, c) && s_y + r >= 0) s_board[s_y + r][s_x + c] = 1;
    int cleared = 0;
    for (int r = TT_ROWS - 1; r >= 0; r--) {
        bool full = true;
        for (int c = 0; c < TT_COLS && full; c++) full = s_board[r][c] != 0;
        if (!full) continue;
        memmove(&s_board[1][0], &s_board[0][0], (size_t)r * TT_COLS);
        memset(&s_board[0][0], 0, TT_COLS);
        cleared++;
        r++;  // 同一行再查一次 / Re-check the same row
    }
    s_lines = (uint16_t)(s_lines + cleared > 9999 ? 9999 : s_lines + cleared);
    s_score += k_line_pts[cleared];
    if (s_score > s_best) { s_best = s_score; s_best_dirty = true; }
    return cleared;
}

/* ---- 绘制 / Drawing ---- */

// 黑底按钮（纯黑白，不带灰投影）。/ Dark button, pure black and white (no gray shadow).
static void btn_dark(uint8_t* fb, EpdRect r, const char* label) {
    aj_card_dark(fb, r);
    aj_text_center_t(fb, r.x + (r.width - 6) / 2, r.y + (r.height - 6 - AJ_PX_BODY) / 2 - 3, AJ_PX_BODY, label, true, 15, 0);
}

static EpdRect cells_rect(int r0, int c0, int r1, int c1) {
    if (r0 < 0) r0 = 0;
    if (c0 < 0) c0 = 0;
    if (r1 >= TT_ROWS) r1 = TT_ROWS - 1;
    if (c1 >= TT_COLS) c1 = TT_COLS - 1;
    if (r1 < r0 || c1 < c0) return (EpdRect){ 0, 0, 0, 0 };
    return (EpdRect){ BX + c0 * CELL, BY + r0 * CELL, (c1 - c0 + 1) * CELL, (r1 - r0 + 1) * CELL };
}

// 当前块的格子外接矩形（像素）。/ Pixel bounds of the current piece's cells.
static EpdRect piece_bounds(int type, int rot, int x, int y) {
    const uint16_t m = k_shape[type][rot & 3];
    int r0 = 4, r1 = -1, c0 = 4, c1 = -1;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            if (cell_on(m, r, c)) {
                if (r < r0) r0 = r;
                if (r > r1) r1 = r;
                if (c < c0) c0 = c;
                if (c > c1) c1 = c;
            }
    return cells_rect(y + r0, x + c0, y + r1, x + c1);
}

static EpdRect union_rect(EpdRect a, EpdRect b) {
    if (!a.width) return b;
    if (!b.width) return a;
    const int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
    const int x1 = a.x + a.width > b.x + b.width ? a.x + a.width : b.x + b.width;
    const int y1 = a.y + a.height > b.y + b.height ? a.y + a.height : b.y + b.height;
    return (EpdRect){ x0, y0, x1 - x0, y1 - y0 };
}

// 实心方块（已落下）或空心方块（正在落）。/ Solid block (locked) or ring block (falling).
static void draw_block(uint8_t* fb, int x, int y, int s, bool active) {
    aj_fill(fb, (EpdRect){ x + 2, y + 2, s - 4, s - 4 }, AJ_INK);
    if (active) aj_fill(fb, (EpdRect){ x + 9, y + 9, s - 18, s - 18 }, AJ_WHITE);
}

static bool active_at(int r, int c) {
    if (s_state == G_OVER) return false;
    const int pr = r - s_y, pc = c - s_x;
    return pr >= 0 && pr < 4 && pc >= 0 && pc < 4 && cell_on(k_shape[s_type][s_rot], pr, pc);
}

// 重画矩形覆盖的格子。/ Repaint the cells covered by a cell-aligned rectangle.
static void draw_cells(uint8_t* fb, EpdRect a) {
    if (!a.width) return;
    aj_fill(fb, a, AJ_WHITE);
    const int c0 = (a.x - BX) / CELL, r0 = (a.y - BY) / CELL;
    const int c1 = (a.x + a.width - 1 - BX) / CELL, r1 = (a.y + a.height - 1 - BY) / CELL;
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++) {
            const int x = BX + c * CELL, y = BY + r * CELL;
            if (s_board[r][c]) draw_block(fb, x, y, CELL, false);
            else if (active_at(r, c)) draw_block(fb, x, y, CELL, true);
            else aj_fill(fb, (EpdRect){ x + CELL / 2 - 1, y + CELL / 2 - 1, 3, 3 }, AJ_INK);  // 格点 / Grid dot
        }
}

static void stat_box(uint8_t* fb, EpdRect r, const char* label, uint32_t v) {
    aj_card(fb, r);
    char t[16];
    snprintf(t, sizeof(t), "%lu", (unsigned long)v);
    aj_text_t(fb, r.x + 18, r.y + 10, AJ_PX_TINY, label, false, AJ_T_INK, 15);
    aj_text_fit_t(fb, r.x + 18, r.y + 40, r.width - 34, AJ_PX_H2, t, true, AJ_T_INK, 15);
}

static EpdRect panel_rect(void) { return (EpdRect){ PX, BY, PW, 560 }; }

static void draw_panel(uint8_t* fb) {
    EpdRect n = { PX, BY, PW, 196 };
    aj_card(fb, n);
    aj_text_t(fb, n.x + 18, n.y + 10, AJ_PX_TINY, "下一个", false, AJ_T_INK, 15);
    const int s = 30;
    const uint16_t m = k_shape[s_next][0];
    int r0 = 4, r1 = -1, c0 = 4, c1 = -1;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            if (cell_on(m, r, c)) {
                if (r < r0) r0 = r;
                if (r > r1) r1 = r;
                if (c < c0) c0 = c;
                if (c > c1) c1 = c;
            }
    const int ox = n.x + (n.width - 6 - (c1 - c0 + 1) * s) / 2, oy = n.y + 50 + (130 - (r1 - r0 + 1) * s) / 2;
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++)
            if (cell_on(m, r, c)) draw_block(fb, ox + (c - c0) * s, oy + (r - r0) * s, s, false);
    stat_box(fb, (EpdRect){ PX, BY + 212, PW, 104 }, "分数", s_score);
    stat_box(fb, (EpdRect){ PX, BY + 332, PW, 104 }, "消行", s_lines);
    stat_box(fb, (EpdRect){ PX, BY + 452, PW, 104 }, "最高", s_best);
}

// 实心三角箭头。dir 0 左 1 右 2 下。/ Solid triangle arrow; dir 0 left, 1 right, 2 down.
static void draw_arrow(uint8_t* fb, int cx, int cy, int s, int dir, uint8_t ink) {
    for (int k = 0; k < s; k++) {
        const int half = k * 9 / 10;
        if (dir == 0) aj_fill(fb, (EpdRect){ cx - s / 2 + k, cy - half, 1, 2 * half + 1 }, ink);
        else if (dir == 1) aj_fill(fb, (EpdRect){ cx + s / 2 - k, cy - half, 1, 2 * half + 1 }, ink);
        else aj_fill(fb, (EpdRect){ cx - half, cy + s / 2 - k, 2 * half + 1, 1 }, ink);
    }
}

static void draw_controls(uint8_t* fb) {
    const int gap = 12, w = (AJ_W - 2 * AJ_MARGIN - (B_COUNT - 1) * gap) / B_COUNT;
    for (int k = 0; k < B_COUNT; k++) {
        EpdRect r = { AJ_MARGIN + k * (w + gap), CTRL_Y, w, CTRL_H };
        s_ctrl[k] = r;
        const bool dark = k != B_ROT;
        if (dark) aj_card_dark(fb, r);
        else aj_card(fb, r);
        const int cx = r.x + (w - 6) / 2, cy = r.y + (CTRL_H - 6) / 2;
        const uint8_t ink = dark ? AJ_WHITE : AJ_INK;
        switch (k) {
            case B_LEFT: draw_arrow(fb, cx, cy, 44, 0, ink); break;
            case B_RIGHT: draw_arrow(fb, cx, cy, 44, 1, ink); break;
            case B_DOWN: draw_arrow(fb, cx, cy, 40, 2, ink); break;
            case B_DROP:
                draw_arrow(fb, cx, cy - 16, 32, 2, ink);
                draw_arrow(fb, cx, cy + 14, 32, 2, ink);
                aj_fill(fb, (EpdRect){ cx - 28, cy + 34, 56, 6 }, ink);
                break;
            default: aj_text_center_t(fb, cx, cy - AJ_PX_H2 / 2 - 4, AJ_PX_H2, "旋转", true, AJ_T_INK, 15); break;
        }
    }
}

static void tt_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "俄罗斯方块", true, NULL);
    aj_round_stroke(fb, (EpdRect){ BX - 6, BY - 6, BOARD_W + 12, BOARD_H + 12 }, 0, 4, AJ_INK);
    draw_cells(fb, cells_rect(0, 0, TT_ROWS - 1, TT_COLS - 1));
    draw_panel(fb);
    s_speed_btn = (EpdRect){ PX, BY + 584, PW, 100 };
    s_pause_btn = (EpdRect){ PX, BY + 700, PW, 100 };
    char sp[24];
    snprintf(sp, sizeof(sp), "每格 %s", k_interval_s[s_speed]);
    aj_button(fb, s_speed_btn, sp, false);
    btn_dark(fb, s_pause_btn, s_state == G_PAUSE ? "继续" : s_state == G_OVER ? "新局" : "暂停");
    draw_controls(fb);

    s_again_btn = (EpdRect){ 0, 0, 0, 0 };
    if (s_state != G_PLAY) {
        EpdRect o = { BX + 20, BY + 250, BOARD_W - 40, 290 };
        aj_fill(fb, (EpdRect){ o.x - 12, o.y - 12, o.width + 24, o.height + 24 }, AJ_WHITE);
        aj_card_dark(fb, o);
        const int cx = o.x + (o.width - 6) / 2;
        const bool fresh = s_state == G_PAUSE && !s_score && !s_lines;
        aj_text_center_t(fb, cx, o.y + 30, AJ_PX_H1, s_state == G_OVER ? "游戏结束" : fresh ? "慢速模式" : "已暂停", true, 15, 0);
        char line[40];
        if (fresh) snprintf(line, sizeof(line), "每 %s 落一格", k_interval_s[s_speed]);
        else if (s_state == G_OVER) snprintf(line, sizeof(line), s_new_best ? "%lu 分 · 新纪录" : "%lu 分", (unsigned long)s_score);
        else snprintf(line, sizeof(line), "%lu 分 · 消 %u 行", (unsigned long)s_score, (unsigned)s_lines);
        aj_text_center_t(fb, cx, o.y + 104, AJ_PX_BODY, line, false, 15, 0);
        s_again_btn = (EpdRect){ o.x + 40, o.y + 170, o.width - 86, 88 };
        aj_button(fb, s_again_btn, s_state == G_OVER ? "再来一局" : fresh ? "开始" : "继续", false);
    }
}

/* ---- 操作 / Actions ---- */

// 换了位置/朝向：重画新旧外接矩形并局刷。/ Position or rotation changed: repaint old and new bounds and push.
static app_redraw_t moved(app_ctx_t* ctx, EpdRect old) {
    const EpdRect a = union_rect(old, piece_bounds(s_type, s_rot, s_x, s_y));
    draw_cells(ctx->fb, a);
    s_area = a;
    s_gl16 = false;
    return a.width ? APP_REDRAW_AREA : APP_REDRAW_NONE;
}

// 落定：消行走 GL16 整块；否则只推老块位置、新块位置和侧栏。
// Landing: a line clear pushes the whole field with GL16; otherwise only old/new piece areas and the panel.
static app_redraw_t landed(app_ctx_t* ctx, EpdRect old) {
    const int cleared = lock_piece();
    if (!spawn()) return APP_REDRAW_PAGE;
    ui_clear_rect_fast(ctx->fb, panel_rect());
    draw_panel(ctx->fb);
    if (cleared) {
        draw_cells(ctx->fb, cells_rect(0, 0, TT_ROWS - 1, TT_COLS - 1));
        s_area = union_rect(cells_rect(0, 0, TT_ROWS - 1, TT_COLS - 1), panel_rect());
        s_gl16 = true;
        return APP_REDRAW_AREA;
    }
    const EpdRect nb = piece_bounds(s_type, s_rot, s_x, s_y);
    draw_cells(ctx->fb, nb);
    draw_cells(ctx->fb, old);
    s_area = union_rect(union_rect(old, nb), panel_rect());
    s_gl16 = false;
    return APP_REDRAW_AREA;
}

static app_redraw_t act(app_ctx_t* ctx, int b) {
    if (s_state != G_PLAY) return APP_REDRAW_NONE;
    const EpdRect old = piece_bounds(s_type, s_rot, s_x, s_y);
    switch (b) {
        case B_LEFT:
        case B_RIGHT: {
            const int nx = s_x + (b == B_LEFT ? -1 : 1);
            if (!fits(s_type, s_rot, nx, s_y)) return APP_REDRAW_NONE;
            s_x = nx;
            return moved(ctx, old);
        }
        case B_ROT: {
            static const int8_t kick_x[] = { 0, -1, 1, -2, 2, 0 }, kick_y[] = { 0, 0, 0, 0, 0, -1 };
            const int nr = (s_rot + 1) & 3;
            for (int k = 0; k < (int)sizeof(kick_x); k++)
                if (fits(s_type, nr, s_x + kick_x[k], s_y + kick_y[k])) {
                    s_rot = nr;
                    s_x += kick_x[k];
                    s_y += kick_y[k];
                    return moved(ctx, old);
                }
            return APP_REDRAW_NONE;
        }
        case B_DOWN:
            if (fits(s_type, s_rot, s_x, s_y + 1)) {
                s_y++;
                s_score += 1;
                s_fall_ms = ctx->now_ms;
                return moved(ctx, old);
            }
            s_fall_ms = ctx->now_ms;
            return landed(ctx, old);
        default: {
            int d = 0;
            while (fits(s_type, s_rot, s_x, s_y + 1)) { s_y++; d++; }
            s_score += (uint32_t)d * 2;
            s_fall_ms = ctx->now_ms;
            return landed(ctx, old);
        }
    }
}

static app_redraw_t tt_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int x = ev->x0, y = ev->y0;
    const bool on_board = x >= BX && x < BX + BOARD_W && y >= BY && y < BY + BOARD_H;
    if (ev->type == UI_GESTURE_PRESS) {
        // 控制键按下即动，不等抬手。/ Control buttons act on press, not release.
        for (int k = 0; k < B_COUNT; k++)
            if (ui_rect_hit(s_ctrl[k], x, y)) return act(ctx, k);
        return APP_REDRAW_NONE;
    }
    if (on_board && s_state == G_PLAY) {
        switch (ev->type) {
            case UI_GESTURE_SWIPE_L: return act(ctx, B_LEFT);
            case UI_GESTURE_SWIPE_R: return act(ctx, B_RIGHT);
            case UI_GESTURE_SWIPE_U: return act(ctx, B_ROT);
            case UI_GESTURE_SWIPE_D: return act(ctx, B_DROP);
            default: break;
        }
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_speed_btn, x, y)) {
        s_speed = (uint8_t)((s_speed + 1) % 3);
        save_prefs();
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_pause_btn, x, y) || (s_again_btn.width && ui_rect_hit(s_again_btn, x, y))) {
        if (s_state == G_PLAY) {
            s_state = G_PAUSE;
            if (s_best_dirty) save_prefs();
        } else if (s_state == G_PAUSE) {
            s_state = G_PLAY;
            s_fall_ms = ctx->now_ms;
        } else {
            new_game(ctx->now_ms);
        }
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

// 三键：左 = 左移，右 = 右移，中 = 旋转；暂停或结束时中键 = 继续 / 重开。下落用触摸。
// Keys: left = move left, right = move right, middle = rotate; paused / over: middle = resume / restart. Drop by touch.
static app_redraw_t tt_key(app_ctx_t* ctx, int key) {
    if (s_state == G_PLAY) {
        if (key == UI_KEY_1) return act(ctx, B_LEFT);
        if (key == UI_KEY_3) return act(ctx, B_RIGHT);
        if (key == UI_KEY_2) return act(ctx, B_ROT);
        return APP_REDRAW_NONE;
    }
    if (key != UI_KEY_2) return APP_REDRAW_NONE;
    if (s_state == G_PAUSE) { s_state = G_PLAY; s_fall_ms = ctx->now_ms; }
    else new_game(ctx->now_ms);
    return APP_REDRAW_PAGE;
}

// 到点下落一格（手指按着时等抬手）。/ Fall one row when due (wait while a finger is down).
static app_redraw_t tt_tick(app_ctx_t* ctx) {
    if (s_state != G_PLAY || (ctx->touch && ctx->touch->touched)) return APP_REDRAW_NONE;
    if (ctx->now_ms - s_fall_ms < k_interval[s_speed]) return APP_REDRAW_NONE;
    s_fall_ms = ctx->now_ms;
    const EpdRect old = piece_bounds(s_type, s_rot, s_x, s_y);
    if (fits(s_type, s_rot, s_x, s_y + 1)) {
        s_y++;
        return moved(ctx, old);
    }
    return landed(ctx, old);
}

static EpdRect tt_area(app_ctx_t* ctx) {
    (void)ctx;
    return s_area;
}

// 平时 DU；消行那一下 GL16。/ DU normally; GL16 for the line-clear push.
static bool tt_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    const enum EpdDrawMode mode = s_gl16 ? MODE_GL16 : APP_DYNAMIC_REFRESH_MODE;
    s_gl16 = false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, mode, s_area));
    return true;
}

static void tt_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    if (!s_started) {
        s_started = true;
        load_prefs();
        new_game(ctx->now_ms);
        s_state = G_PAUSE;  // 进来先暂停，点“继续”开始 / Start paused; tap Continue to begin
    }
    s_fall_ms = ctx->now_ms;
}

static void tt_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    if (s_state == G_PLAY) s_state = G_PAUSE;
    if (s_best_dirty) save_prefs();
}

const app_desc_t app_ajie_tetris = {
    .title = "俄罗斯方块 Tetris",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = tt_enter,
    .on_exit = tt_exit,
    .render = tt_render,
    .present = tt_present,
    .on_gesture = tt_gesture,
    .on_tick = tt_tick,
    .area_hint = tt_area,
    .owns_keys = true,
    .game_keys = true,
    .on_key = tt_key,
};
