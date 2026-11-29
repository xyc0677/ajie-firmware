/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 棋盘规则移植自 CrossMux（MIT 许可）的 MinesweeperBoard / MinesweeperGenerator。
 * Board rules ported from CrossMux (MIT License) MinesweeperBoard / MinesweeperGenerator.
 *
 * AJie 扫雷：9×9（10 雷）、12×12（24 雷）、16×16（50 雷）。首次挖开时才布雷，点下格及周围一圈必定无雷；
 * 零格连片展开；点已翻开的数字且周围旗数相等时一次翻开其余邻格。底部大号分段键切换“挖开 / 插旗”，
 * 长按棋盘做另一种动作。计时从第一下开始，每秒用 DU 局刷计时框；各难度最佳用时存 NVS（命名空间 "ajmines"）。
 *
 * AJie minesweeper: 9x9 (10 mines), 12x12 (24) and 16x16 (50). Mines are placed on the first dig and
 * the tapped cell plus its ring are always safe; zero cells flood open; tapping an opened number whose
 * flag count matches opens the remaining neighbours. A large segmented control switches dig / flag and
 * a long press does the other action. The clock starts on the first dig and its box is pushed with DU
 * once a second; best times per size are kept in NVS (namespace "ajmines").
 *
 * 冻结：右滑不返回，返回用页头箭头；render 只画图并记命中区；离页暂停计时，棋局留在内存。
 * Frozen: Swiping right does not go back; use the header arrow. render paints and records hit areas
 * only. Leaving the page pauses the clock and keeps the game in RAM.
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

#define MS_MAX 16
#define MS_CELLS (MS_MAX * MS_MAX)
#define MS_NS "ajmines"

// 每格一字节：低 4 位邻雷数，高位为状态。/ One byte per cell: low nibble neighbour count, high bits state.
#define MS_N_MASK 0x0F
#define MS_MINE 0x10
#define MS_OPEN 0x20
#define MS_FLAG 0x40
#define MS_BOOM 0x80

typedef struct {
    uint8_t rows, cols;
    uint16_t mines, flags, opened;
    bool placed, exploded;
    uint8_t cell[MS_CELLS];
} ms_board_t;

static const uint8_t k_side[3] = { 9, 12, 16 };
static const uint16_t k_mines[3] = { 10, 24, 50 };

/* ---- 规则 / Rules ---- */

static bool ms_in(const ms_board_t* b, int r, int c) { return r >= 0 && c >= 0 && r < b->rows && c < b->cols; }

static void ms_init(ms_board_t* b, int level) {
    memset(b, 0, sizeof(*b));
    b->rows = b->cols = k_side[level];
    b->mines = k_mines[level];
}

// 布雷：避开 (sr,sc) 周围 3×3，部分洗牌取前 mines 个。/ Place mines outside the 3x3 around (sr,sc) by a partial shuffle.
static void ms_place(ms_board_t* b, int sr, int sc) {
    uint8_t pool[MS_CELLS];
    int n = 0;
    for (int r = 0; r < b->rows; r++)
        for (int c = 0; c < b->cols; c++) {
            const int dr = r - sr, dc = c - sc;
            if (dr >= -1 && dr <= 1 && dc >= -1 && dc <= 1) continue;
            pool[n++] = (uint8_t)(r * b->cols + c);
        }
    const int k = b->mines < n ? b->mines : n;
    for (int i = 0; i < k; i++) {
        const int j = i + (int)(esp_random() % (uint32_t)(n - i));
        const uint8_t t = pool[i];
        pool[i] = pool[j];
        pool[j] = t;
        b->cell[pool[i]] |= MS_MINE;
    }
    for (int r = 0; r < b->rows; r++)
        for (int c = 0; c < b->cols; c++) {
            uint8_t* p = &b->cell[r * b->cols + c];
            if (*p & MS_MINE) continue;
            int m = 0;
            for (int dr = -1; dr <= 1; dr++)
                for (int dc = -1; dc <= 1; dc++)
                    if ((dr || dc) && ms_in(b, r + dr, c + dc) && (b->cell[(r + dr) * b->cols + c + dc] & MS_MINE)) m++;
            *p = (uint8_t)((*p & ~MS_N_MASK) | m);
        }
    b->placed = true;
}

// 零格展开：显式栈，256 字节在任务栈上。/ Zero flood with an explicit 256-byte stack on the task stack.
static void ms_flood(ms_board_t* b, int r0, int c0) {
    uint8_t stack[MS_CELLS];
    int sp = 0;
    stack[sp++] = (uint8_t)(r0 * b->cols + c0);
    while (sp > 0) {
        const int idx = stack[--sp], cr = idx / b->cols, cc = idx % b->cols;
        for (int dr = -1; dr <= 1; dr++)
            for (int dc = -1; dc <= 1; dc++) {
                const int nr = cr + dr, nc = cc + dc;
                if ((!dr && !dc) || !ms_in(b, nr, nc)) continue;
                uint8_t* p = &b->cell[nr * b->cols + nc];
                if (*p & (MS_OPEN | MS_FLAG | MS_MINE)) continue;
                *p |= MS_OPEN;
                b->opened++;
                if (!(*p & MS_N_MASK) && sp < MS_CELLS) stack[sp++] = (uint8_t)(nr * b->cols + nc);
            }
    }
}

// 挖开一格；第一次挖时布雷。踩雷返回 true。/ Open one cell, placing mines on the first dig. Returns true on a mine.
static bool ms_dig(ms_board_t* b, int r, int c) {
    if (!ms_in(b, r, c)) return false;
    if (!b->placed) ms_place(b, r, c);
    uint8_t* p = &b->cell[r * b->cols + c];
    if (*p & (MS_OPEN | MS_FLAG)) return false;
    *p |= MS_OPEN;
    if (*p & MS_MINE) {
        *p |= MS_BOOM;
        b->exploded = true;
        return true;
    }
    b->opened++;
    if (!(*p & MS_N_MASK)) ms_flood(b, r, c);
    return false;
}

static void ms_flag(ms_board_t* b, int r, int c) {
    if (!ms_in(b, r, c)) return;
    uint8_t* p = &b->cell[r * b->cols + c];
    if (*p & MS_OPEN) return;
    *p ^= MS_FLAG;
    if (*p & MS_FLAG) b->flags++;
    else if (b->flags) b->flags--;
}

// 数字格周围旗数等于数字时翻开其余邻格。/ When the flags around a number match it, open the other neighbours.
static bool ms_chord(ms_board_t* b, int r, int c) {
    if (!ms_in(b, r, c)) return false;
    const uint8_t v = b->cell[r * b->cols + c];
    if (!(v & MS_OPEN) || !(v & MS_N_MASK)) return false;
    int f = 0;
    for (int dr = -1; dr <= 1; dr++)
        for (int dc = -1; dc <= 1; dc++)
            if ((dr || dc) && ms_in(b, r + dr, c + dc) && (b->cell[(r + dr) * b->cols + c + dc] & MS_FLAG)) f++;
    if (f != (v & MS_N_MASK)) return false;
    bool boom = false;
    for (int dr = -1; dr <= 1; dr++)
        for (int dc = -1; dc <= 1; dc++)
            if (dr || dc) boom |= ms_dig(b, r + dr, c + dc);
    return boom;
}

static bool ms_won(const ms_board_t* b) {
    return b->placed && !b->exploded && b->opened + b->mines == b->rows * b->cols;
}

/* ---- 页面状态 / Page state ---- */

typedef enum { G_READY = 0, G_PLAY, G_WON, G_LOST } ms_state_t;

static ms_board_t s_b;
static ms_state_t s_state;
static bool s_started, s_flag_mode, s_new_best;
static int s_level;
static int64_t s_elapsed_ms, s_run_ms;  // 已累计 / 本次开始 / accumulated, this run's start
static uint16_t s_best[3];              // 秒，0 = 无 / seconds, 0 = none
static int s_shown_sec = -1;
static int s_cur;          // 按键光标（行优先格下标）/ key cursor (row-major cell index)
static bool s_cur_on;      // 用过按键后才画光标 / drawn only after a key was used
static EpdRect s_new_btn, s_mode_btn[2], s_level_btn[3], s_again_btn;

#define STAT_Y (AJ_BODY_TOP + 12)
#define STAT_H 112
#define BOARD_Y (STAT_Y + STAT_H + 22)
#define BOARD_W (AJ_W - 2 * AJ_MARGIN)
#define MODE_Y (BOARD_Y + BOARD_W + 24)
#define MODE_H 100
#define LEVEL_Y (MODE_Y + MODE_H + 20)
#define LEVEL_H 88

static int cell_px(void) { return BOARD_W / s_b.cols; }
static int board_x(void) { return (AJ_W - cell_px() * s_b.cols) / 2; }

static int elapsed_sec(int64_t now) {
    int64_t ms = s_elapsed_ms + (s_state == G_PLAY ? now - s_run_ms : 0);
    int sec = (int)(ms / 1000);
    return sec > 5999 ? 5999 : sec;
}

static void load_best(void) {
    nvs_handle_t h;
    if (nvs_open(MS_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint16_t v[3];
    size_t n = sizeof(v);
    if (nvs_get_blob(h, "best", v, &n) == ESP_OK && n == sizeof(v)) memcpy(s_best, v, sizeof(v));
    nvs_close(h);
}

static void save_best(void) {
    nvs_handle_t h;
    if (nvs_open(MS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "best", s_best, sizeof(s_best)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static void new_game(int level) {
    s_level = level;
    ms_init(&s_b, level);
    s_state = G_READY;
    s_cur = 0;
    s_elapsed_ms = 0;
    s_new_best = false;
    s_shown_sec = -1;
}

static void finish(int64_t now, bool won) {
    s_elapsed_ms += now - s_run_ms;
    s_state = won ? G_WON : G_LOST;
    if (!won) {
        // 亮出所有雷。/ Show every mine.
        for (int i = 0; i < s_b.rows * s_b.cols; i++)
            if (s_b.cell[i] & MS_MINE) s_b.cell[i] |= MS_OPEN;
        return;
    }
    // 赢了把剩下的雷都插上旗。/ On a win, flag every remaining mine.
    for (int i = 0; i < s_b.rows * s_b.cols; i++)
        if (s_b.cell[i] & MS_MINE) s_b.cell[i] |= MS_FLAG;
    s_b.flags = s_b.mines;
    const int sec = elapsed_sec(now) < 1 ? 1 : elapsed_sec(now);
    if (!s_best[s_level] || sec < s_best[s_level]) {
        s_best[s_level] = (uint16_t)sec;
        s_new_best = true;
        save_best();
    }
}

/* ---- 绘制 / Drawing ---- */

static void fmt_time(char* out, size_t n, int sec) { snprintf(out, n, "%d:%02d", sec / 60, sec % 60); }

static void stat_box(uint8_t* fb, EpdRect r, const char* label, const char* value) {
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    aj_text_t(fb, r.x + 22, r.y + 14, AJ_PX_TINY, label, false, AJ_T_INK, 15);
    aj_text_fit_t(fb, r.x + 22, r.y + 48, r.width - sh - 36, AJ_PX_H1, value, true, AJ_T_INK, 15);
}

static EpdRect timer_rect(void) {
    const int gap = 20, bw = (BOARD_W - 2 * gap) / 3;
    return (EpdRect){ AJ_MARGIN + bw + gap, STAT_Y, bw, STAT_H };
}

static void draw_timer(uint8_t* fb, int64_t now) {
    char t[16];
    fmt_time(t, sizeof(t), elapsed_sec(now));
    stat_box(fb, timer_rect(), "用时", t);
}

// 旗：竖杆 + 向右的三角旗面 + 底座。/ Flag: pole, right-pointing pennant and base.
static void draw_flag(uint8_t* fb, int x, int y, int s, uint8_t ink) {
    const int pw = s / 14 < 2 ? 2 : s / 14;
    const int pole = x + s * 34 / 100, top = y + s * 18 / 100, bot = y + s * 74 / 100;
    aj_fill(fb, (EpdRect){ pole, top, pw, bot - top }, ink);
    const int fh = s * 36 / 100, fw = s * 42 / 100;
    for (int k = 0; k <= fh; k++) {
        const int d = 2 * k - fh, w = fw * (fh - (d < 0 ? -d : d)) / fh;
        if (w > 0) aj_fill(fb, (EpdRect){ pole + pw, top + k, w, 1 }, ink);
    }
    aj_fill(fb, (EpdRect){ x + s * 22 / 100, bot, s * 42 / 100, pw + 1 }, ink);
}

static void fill_disc(uint8_t* fb, int cx, int cy, int rad, uint8_t ink) {
    for (int dy = -rad; dy <= rad; dy++) {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= rad * rad) dx++;
        aj_fill(fb, (EpdRect){ cx - dx, cy + dy, 2 * dx + 1, 1 }, ink);
    }
}

// 雷：实心圆 + 十字尖刺 + 高光。/ Mine: filled disc, cross spikes and a highlight.
static void draw_mine(uint8_t* fb, int x, int y, int s, uint8_t ink, uint8_t bg) {
    const int cx = x + s / 2, cy = y + s / 2, rad = s * 22 / 100, sp = s * 34 / 100, w = s / 12 < 2 ? 2 : s / 12;
    aj_fill(fb, (EpdRect){ cx - sp, cy - w / 2, 2 * sp + 1, w }, ink);
    aj_fill(fb, (EpdRect){ cx - w / 2, cy - sp, w, 2 * sp + 1 }, ink);
    fill_disc(fb, cx, cy, rad, ink);
    fill_disc(fb, cx - rad / 3, cy - rad / 3, rad / 4 > 1 ? rad / 4 : 1, bg);
}

static void draw_cell(uint8_t* fb, int x, int y, int s, uint8_t v, bool over) {
    const bool blocks = aj_style() == 0;
    const int in = s >= 50 ? 4 : 3;
    EpdRect t = { x + in, y + in, s - 2 * in, s - 2 * in };
    if (!(v & MS_OPEN)) {
        // 未翻开：黑框方块；方块风格带右下实影。/ Hidden: outlined tile; Blocks adds a solid lower-right shadow.
        if (blocks) {
            aj_fill(fb, (EpdRect){ t.x + 3, t.y + 3, t.width, t.height }, AJ_INK);
            aj_fill(fb, (EpdRect){ t.x, t.y, t.width, t.height }, AJ_WHITE);
            aj_round_stroke(fb, (EpdRect){ t.x, t.y, t.width, t.height }, 0, 3, AJ_INK);
        } else {
            aj_round_stroke(fb, t, s / 6, 3, AJ_INK);
        }
        if (v & MS_FLAG) {
            draw_flag(fb, x, y, s, AJ_INK);
            if (over && !(v & MS_MINE)) {
                // 插错的旗打叉。/ Cross out a wrong flag.
                for (int k = in + 4; k < s - in - 4; k++) {
                    aj_fill(fb, (EpdRect){ x + k, y + k, 3, 3 }, AJ_INK);
                    aj_fill(fb, (EpdRect){ x + s - k - 3, y + k, 3, 3 }, AJ_INK);
                }
            }
        }
        return;
    }
    if (v & MS_MINE) {
        if (v & MS_BOOM) {
            aj_round_fill(fb, t, blocks ? 0 : s / 6, AJ_INK);
            draw_mine(fb, x, y, s, AJ_WHITE, AJ_INK);
        } else if (v & MS_FLAG) {
            draw_flag(fb, x, y, s, AJ_INK);
        } else {
            draw_mine(fb, x, y, s, AJ_INK, AJ_WHITE);
        }
        return;
    }
    const int n = v & MS_N_MASK;
    if (!n) return;
    char d[2] = { (char)('0' + n), 0 };
    const int px = s * 70 / 100;
    aj_text_center_t(fb, x + s / 2, y + (s - px) / 2 - 3, px, d, true, AJ_T_INK, 15);
}

static void ms_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char right[24] = "";
    if (s_best[s_level]) {
        char t[16];
        fmt_time(t, sizeof(t), s_best[s_level]);
        snprintf(right, sizeof(right), "最佳 %s", t);
    }
    aj_header(fb, "扫雷", true, right[0] ? right : NULL);

    const int gap = 20, bw = (BOARD_W - 2 * gap) / 3;
    char left[8];
    snprintf(left, sizeof(left), "%d", (int)s_b.mines - (int)s_b.flags);
    stat_box(fb, (EpdRect){ AJ_MARGIN, STAT_Y, bw, STAT_H }, "剩余雷", left);
    draw_timer(fb, ctx->now_ms);
    s_new_btn = (EpdRect){ AJ_MARGIN + 2 * (bw + gap), STAT_Y + 14, bw, 92 };
    aj_button(fb, s_new_btn, "新局", true);

    const int s = cell_px(), bx = board_x(), side = s * s_b.cols;
    const bool over = s_state == G_WON || s_state == G_LOST;
    // 浅格线只当分隔，方块靠黑框。/ Mid-gray hairlines only separate; tiles carry the black outlines.
    for (int k = 1; k < s_b.cols; k++) {
        aj_fill(fb, (EpdRect){ bx + k * s, BOARD_Y, 1, side }, AJ_LINE);
        aj_fill(fb, (EpdRect){ bx, BOARD_Y + k * s, side, 1 }, AJ_LINE);
    }
    for (int r = 0; r < s_b.rows; r++)
        for (int c = 0; c < s_b.cols; c++) draw_cell(fb, bx + c * s, BOARD_Y + r * s, s, s_b.cell[r * s_b.cols + c], over);
    aj_round_stroke(fb, (EpdRect){ bx - 4, BOARD_Y - 4, side + 8, side + 8 }, aj_style() == 0 ? 0 : 12, 3, AJ_INK);
    if (s_cur_on && !over) {
        // 光标：粗黑框 + 内圈白框，黑白格上都看得清。/ Cursor: thick black frame plus a white inner ring.
        const int cr = s_cur / s_b.cols, cc = s_cur % s_b.cols;
        EpdRect cr_ = { bx + cc * s + 1, BOARD_Y + cr * s + 1, s - 2, s - 2 };
        aj_round_stroke(fb, cr_, 0, 5, AJ_INK);
        aj_round_stroke(fb, (EpdRect){ cr_.x + 5, cr_.y + 5, cr_.width - 10, cr_.height - 10 }, 0, 2, AJ_WHITE);
    }

    // 挖开 / 插旗 分段键。/ Dig / flag segmented control.
    const int mw = BOARD_W / 2;
    for (int k = 0; k < 2; k++) {
        s_mode_btn[k] = (EpdRect){ AJ_MARGIN + k * mw, MODE_Y, mw, MODE_H };
        const bool on = (k == 1) == s_flag_mode;
        EpdRect r = s_mode_btn[k];
        if (on) aj_round_fill(fb, r, aj_style() == 0 ? 0 : MODE_H / 2, AJ_INK);
        const int cx = r.x + r.width / 2;
        aj_text_center_t(fb, cx, r.y + (MODE_H - AJ_PX_H2) / 2 - 4, AJ_PX_H2, k ? "插旗" : "挖开", true, on ? 15 : AJ_T_INK, on ? 0 : 15);
    }
    aj_round_stroke(fb, (EpdRect){ AJ_MARGIN, MODE_Y, BOARD_W, MODE_H }, aj_style() == 0 ? 0 : MODE_H / 2, 3, AJ_INK);

    static const char* const k_names[3] = { "9×9", "12×12", "16×16" };
    const int lw = (BOARD_W - 2 * gap) / 3;
    for (int k = 0; k < 3; k++) {
        s_level_btn[k] = (EpdRect){ AJ_MARGIN + k * (lw + gap), LEVEL_Y, lw, LEVEL_H };
        aj_button(fb, s_level_btn[k], k_names[k], k == s_level);
    }

    s_again_btn = (EpdRect){ 0, 0, 0, 0 };
    if (over) {
        EpdRect o = { AJ_MARGIN + 50, BOARD_Y + BOARD_W / 2 - 150, BOARD_W - 100, 300 };
        aj_fill(fb, (EpdRect){ o.x - 12, o.y - 12, o.width + 24, o.height + 24 }, AJ_WHITE);
        aj_card_dark(fb, o);
        const int sh = aj_style() == 0 ? 6 : 0, cx = o.x + (o.width - sh) / 2;
        aj_text_center_t(fb, cx, o.y + 34, AJ_PX_H1, s_state == G_WON ? "扫雷成功" : "踩到雷了", true, 15, 0);
        char line[40] = "", t[16];
        if (s_state == G_WON) {
            fmt_time(t, sizeof(t), elapsed_sec(ctx->now_ms));
            snprintf(line, sizeof(line), s_new_best ? "用时 %s · 新纪录" : "用时 %s", t);
        } else {
            snprintf(line, sizeof(line), "翻开 %d / %d", s_b.opened, s_b.rows * s_b.cols - s_b.mines);
        }
        aj_text_center_t(fb, cx, o.y + 112, AJ_PX_BODY, line, false, 15, 0);
        s_again_btn = (EpdRect){ o.x + 60, o.y + 180, o.width - sh - 120, 88 };
        aj_button(fb, s_again_btn, "再来一局", false);
    }
}

/* ---- 操作 / Actions ---- */

static app_redraw_t act_cell(app_ctx_t* ctx, int r, int c, bool flag) {
    const uint8_t v = s_b.cell[r * s_b.cols + c];
    if (flag) {
        if (v & MS_OPEN) return APP_REDRAW_NONE;
        ms_flag(&s_b, r, c);
        return APP_REDRAW_PAGE;
    }
    if (v & MS_FLAG) return APP_REDRAW_NONE;
    if (s_state == G_READY) {
        s_state = G_PLAY;
        s_run_ms = ctx->now_ms;
    }
    const bool boom = (v & MS_OPEN) ? ms_chord(&s_b, r, c) : ms_dig(&s_b, r, c);
    if (boom) finish(ctx->now_ms, false);
    else if (ms_won(&s_b)) finish(ctx->now_ms, true);
    return APP_REDRAW_PAGE;
}

static bool board_hit(int x, int y, int* r, int* c) {
    const int s = cell_px(), bx = board_x();
    if (x < bx || y < BOARD_Y || x >= bx + s * s_b.cols || y >= BOARD_Y + s * s_b.rows) return false;
    *r = (y - BOARD_Y) / s;
    *c = (x - bx) / s;
    return true;
}

static app_redraw_t ms_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int x = ev->x0, y = ev->y0;
    const bool over = s_state == G_WON || s_state == G_LOST;
    int r, c;
    if (ev->type == UI_GESTURE_LONG_PRESS) {
        if (over || !board_hit(x, y, &r, &c)) return APP_REDRAW_NONE;
        return act_cell(ctx, r, c, !s_flag_mode);
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_new_btn, x, y) || (over && ui_rect_hit(s_again_btn, x, y))) { new_game(s_level); return APP_REDRAW_PAGE; }
    for (int k = 0; k < 2; k++)
        if (ui_rect_hit(s_mode_btn[k], x, y)) {
            if (s_flag_mode == (k == 1)) return APP_REDRAW_NONE;
            s_flag_mode = k == 1;
            return APP_REDRAW_PAGE;
        }
    for (int k = 0; k < 3; k++)
        if (ui_rect_hit(s_level_btn[k], x, y)) { new_game(k); return APP_REDRAW_PAGE; }
    if (over || !board_hit(x, y, &r, &c)) return APP_REDRAW_NONE;
    return act_cell(ctx, r, c, s_flag_mode);
}

// 左键 = 上一格，右键 = 下一格（行优先、回绕），中键 = 挖开（已翻开的数字 = 连开）；结束后中键再来一局。
// Left = previous cell, right = next (row-major, wrapping), middle = dig (chord on a number); middle restarts when over.
static app_redraw_t ms_key(app_ctx_t* ctx, int key) {
    const bool over = s_state == G_WON || s_state == G_LOST;
    const int total = s_b.rows * s_b.cols;
    if (key == UI_KEY_2) {
        if (over) { new_game(s_level); s_cur = 0; return APP_REDRAW_PAGE; }
        if (!s_cur_on) { s_cur_on = true; return APP_REDRAW_PAGE; }
        return act_cell(ctx, s_cur / s_b.cols, s_cur % s_b.cols, s_flag_mode);
    }
    if (key != UI_KEY_1 && key != UI_KEY_3) return APP_REDRAW_NONE;
    if (over) return APP_REDRAW_NONE;
    if (!s_cur_on) s_cur_on = true;
    else s_cur = (s_cur + (key == UI_KEY_3 ? 1 : total - 1)) % total;
    return APP_REDRAW_PAGE;
}

// 每秒局刷计时框（按住屏幕时不刷）。/ Push the clock box once a second (not while a finger is down).
static app_redraw_t ms_tick(app_ctx_t* ctx) {
    if (s_state != G_PLAY || (ctx->touch && ctx->touch->touched)) return APP_REDRAW_NONE;
    const int sec = elapsed_sec(ctx->now_ms);
    if (sec == s_shown_sec) return APP_REDRAW_NONE;
    s_shown_sec = sec;
    ui_clear_rect_fast(ctx->fb, timer_rect());
    draw_timer(ctx->fb, ctx->now_ms);
    return APP_REDRAW_AREA;
}

static EpdRect ms_area(app_ctx_t* ctx) {
    (void)ctx;
    return timer_rect();
}

static void ms_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    if (!s_started) {
        s_started = true;
        load_best();
        new_game(0);
    }
    s_run_ms = ctx->now_ms;
    s_shown_sec = elapsed_sec(ctx->now_ms);
}

static void ms_exit(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(true);
    if (s_state == G_PLAY) {
        s_elapsed_ms += ctx->now_ms - s_run_ms;
        s_run_ms = ctx->now_ms;
    }
}

const app_desc_t app_ajie_minesweeper = {
    .title = "扫雷 Minesweeper",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .game_keys = true,
    .on_key = ms_key,
    .on_enter = ms_enter,
    .on_exit = ms_exit,
    .render = ms_render,
    .on_gesture = ms_gesture,
    .on_tick = ms_tick,
    .area_hint = ms_area,
};
