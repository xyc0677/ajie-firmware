/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 五子棋：15 路棋盘，你执黑先行，电脑执白。电脑按棋型打分（连五、活四、冲四、活三……，进攻与防守相加）选点。
 * 格子小，落子分两步：点一下出现方框，再点同一处（或“落子”）才下。可悔棋（撤回你和电脑各一步）、新局。
 *
 * AJie gomoku: a 15x15 board, you play black and move first, the computer plays white. The computer
 * scores each point by line patterns (five, open four, closed four, open three, ...), adding attack
 * and defence. Points are small, so placing takes two taps: the first shows a frame, a second tap on
 * the same point (or "落子") places the stone. Undo takes back your move and the reply; new game resets.
 *
 * 冻结：落子要两步确认；点按在抬手时生效；render 只画图并记命中区。
 * Frozen: Placing needs a confirming second tap; taps act on release; render paints and records hit areas only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_ui.h"
#include "app.h"
#include "esp_random.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define N 15
#define SP 42
#define GX ((AJ_W - (N - 1) * SP) / 2)
#define GY (AJ_BODY_TOP + 90)
#define STONE 18
#define BTN_Y (GY + (N - 1) * SP + 60)

enum { EMPTY = 0, BLACK = 1, WHITE = 2 };

static uint8_t s_b[N * N];
static int16_t s_hist[N * N];
static int s_hist_n;
static int s_cand = -1;
static int s_winner;       // 0 无，BLACK/WHITE，3 和棋 / 0 none, BLACK/WHITE, 3 draw
static int s_win_a = -1, s_win_b = -1;  // 连五两端 / Ends of the winning five
static int s_wins[2];      // 你 / 电脑胜局 / Your wins and the computer's
static EpdRect s_btn[3];

static const int k_dir[4][2] = { { 1, 0 }, { 0, 1 }, { 1, 1 }, { 1, -1 } };

static bool inb(int x, int y) { return x >= 0 && x < N && y >= 0 && y < N; }

// 从 p 沿方向数同色连子，返回连子数与两端是否空着。/ Count a run through p and report open ends.
static int run(int p, int color, int d, int* open, int* end_a, int* end_b) {
    const int x = p % N, y = p / N, dx = k_dir[d][0], dy = k_dir[d][1];
    int n = 1, o = 0, k;
    for (k = 1; inb(x + dx * k, y + dy * k) && s_b[(y + dy * k) * N + x + dx * k] == color; k++) n++;
    if (end_a) *end_a = (y + dy * (k - 1)) * N + x + dx * (k - 1);
    if (inb(x + dx * k, y + dy * k) && s_b[(y + dy * k) * N + x + dx * k] == EMPTY) o++;
    for (k = 1; inb(x - dx * k, y - dy * k) && s_b[(y - dy * k) * N + x - dx * k] == color; k++) n++;
    if (end_b) *end_b = (y - dy * (k - 1)) * N + x - dx * (k - 1);
    if (inb(x - dx * k, y - dy * k) && s_b[(y - dy * k) * N + x - dx * k] == EMPTY) o++;
    if (open) *open = o;
    return n;
}

static bool check_win(int p) {
    for (int d = 0; d < 4; d++) {
        int a, b;
        if (run(p, s_b[p], d, NULL, &a, &b) >= 5) {
            s_win_a = a;
            s_win_b = b;
            return true;
        }
    }
    return false;
}

static long shape(int n, int open) {
    if (n >= 5) return 100000;
    if (open == 0) return 0;
    switch (n) {
        case 4: return open == 2 ? 20000 : 2500;
        case 3: return open == 2 ? 2000 : 200;
        case 2: return open == 2 ? 150 : 20;
        default: return open == 2 ? 10 : 2;
    }
}

// 假设 color 下在 p 的得分；两条线都成活三以上加双威胁分。/ Score if color played at p; double threats get a bonus.
static long eval_point(int p, int color) {
    s_b[p] = (uint8_t)color;
    long sum = 0;
    int strong = 0;
    for (int d = 0; d < 4; d++) {
        int open;
        int n = run(p, color, d, &open, NULL, NULL);
        long v = shape(n, open);
        if (v >= 2000) strong++;
        sum += v;
    }
    s_b[p] = EMPTY;
    if (strong >= 2 && sum < 100000) sum += 15000;
    return sum;
}

static bool near_stone(int p) {
    const int x = p % N, y = p / N;
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++)
            if (inb(x + dx, y + dy) && s_b[(y + dy) * N + x + dx]) return true;
    return false;
}

static int ai_move(void) {
    long best = -1;
    int pick = (N / 2) * N + N / 2;
    for (int p = 0; p < N * N; p++) {
        if (s_b[p] || !near_stone(p)) continue;
        const int x = p % N, y = p / N;
        long center = 14 - abs(x - N / 2) - abs(y - N / 2);
        long v = eval_point(p, WHITE) * 11 / 10 + eval_point(p, BLACK) + center + (long)(esp_random() % 3);
        if (v > best) { best = v; pick = p; }
    }
    return s_b[pick] ? -1 : pick;
}

static void place(int p, int color) {
    s_b[p] = (uint8_t)color;
    s_hist[s_hist_n++] = (int16_t)p;
    if (check_win(p)) { s_winner = color; s_wins[color == BLACK ? 0 : 1]++; }
    else if (s_hist_n == N * N) s_winner = 3;
}

static void new_game(void) {
    memset(s_b, 0, sizeof(s_b));
    s_hist_n = 0;
    s_cand = -1;
    s_winner = 0;
    s_win_a = s_win_b = -1;
}

static void undo(void) {
    if (s_winner == BLACK || s_winner == WHITE) s_wins[s_winner == BLACK ? 0 : 1]--;
    // 撤到轮到你下：撤掉电脑一步再撤你一步。/ Undo back to your turn: the reply and your move.
    if (s_hist_n && s_b[s_hist[s_hist_n - 1]] == WHITE) s_b[s_hist[--s_hist_n]] = EMPTY;
    if (s_hist_n && s_b[s_hist[s_hist_n - 1]] == BLACK) s_b[s_hist[--s_hist_n]] = EMPTY;
    s_winner = 0;
    s_win_a = s_win_b = -1;
    s_cand = -1;
}

/* ---- 绘制 / Drawing ---- */

// 连五线：沿线逐点盖方块。/ Winning line: stamp squares along the segment.
static void thick_line(uint8_t* fb, int x0, int y0, int x1, int y1, int w) {
    const int steps = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    for (int i = 0; i <= steps; i++) {
        const int x = x0 + (steps ? (x1 - x0) * i / steps : 0), y = y0 + (steps ? (y1 - y0) * i / steps : 0);
        aj_fill(fb, (EpdRect){ x - w / 2, y - w / 2, w, w }, AJ_INK);
    }
}

static int px_of(int p) { return GX + (p % N) * SP; }
static int py_of(int p) { return GY + (p / N) * SP; }

static void gomoku_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char right[32];
    snprintf(right, sizeof(right), "你 %d : %d 电脑", s_wins[0], s_wins[1]);
    aj_header(fb, "五子棋", true, right);
    const char* status = s_winner == BLACK ? "你赢了" : s_winner == WHITE ? "电脑赢了" : s_winner == 3 ? "和棋"
                         : s_cand >= 0 ? "再点一次落子" : s_hist_n ? "轮到你（黑）" : "你执黑先行";
    aj_text_center_t(fb, AJ_W / 2, AJ_BODY_TOP + 18, AJ_PX_H2, status, true, AJ_T_INK, 15);
    // 棋盘 / Board
    const int span = (N - 1) * SP;
    aj_round_stroke(fb, (EpdRect){ GX - 26, GY - 26, span + 52, span + 52 }, aj_style() == 0 ? 0 : 16, 3, AJ_INK);
    for (int i = 0; i < N; i++) {
        const int w = i == 0 || i == N - 1 ? 3 : 1;
        aj_fill(fb, (EpdRect){ GX + i * SP - w / 2, GY, w, span + 1 }, AJ_INK);
        aj_fill(fb, (EpdRect){ GX, GY + i * SP - w / 2, span + 1, w }, AJ_INK);
    }
    static const int k_star[5][2] = { { 3, 3 }, { 11, 3 }, { 7, 7 }, { 3, 11 }, { 11, 11 } };
    for (int i = 0; i < 5; i++)
        aj_round_fill(fb, (EpdRect){ GX + k_star[i][0] * SP - 5, GY + k_star[i][1] * SP - 5, 10, 10 }, 5, AJ_INK);
    for (int p = 0; p < N * N; p++) {
        if (!s_b[p]) continue;
        EpdRect r = { px_of(p) - STONE, py_of(p) - STONE, STONE * 2 + 1, STONE * 2 + 1 };
        aj_round_fill(fb, r, STONE, s_b[p] == BLACK ? AJ_INK : AJ_WHITE);
        if (s_b[p] == WHITE) aj_round_stroke(fb, r, STONE, 3, AJ_INK);
    }
    if (s_hist_n) {
        // 最后一手：中心小方块（反色）。/ Last move: a small inverted square.
        const int p = s_hist[s_hist_n - 1];
        aj_fill(fb, (EpdRect){ px_of(p) - 5, py_of(p) - 5, 11, 11 }, s_b[p] == BLACK ? AJ_WHITE : AJ_INK);
    }
    if (s_cand >= 0) {
        const int x = px_of(s_cand), y = py_of(s_cand);
        aj_round_stroke(fb, (EpdRect){ x - STONE - 2, y - STONE - 2, STONE * 2 + 5, STONE * 2 + 5 }, 0, 4, AJ_INK);
    }
    if (s_win_a >= 0) thick_line(fb, px_of(s_win_a), py_of(s_win_a), px_of(s_win_b), py_of(s_win_b), 7);
    const int gap = 20, bw = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3;
    static const char* const k_lab[3] = { "落子", "悔棋", "新局" };
    for (int i = 0; i < 3; i++) {
        s_btn[i] = (EpdRect){ AJ_MARGIN + i * (bw + gap), BTN_Y, bw, 96 };
        aj_button(fb, s_btn[i], k_lab[i], i == 0 && s_cand >= 0);
    }
}

/* ---- 操作 / Actions ---- */

static app_redraw_t human_move(int p) {
    s_cand = -1;
    place(p, BLACK);
    if (!s_winner) {
        int q = ai_move();
        if (q >= 0) place(q, WHITE);
    }
    return APP_REDRAW_PAGE;
}

static app_redraw_t gomoku_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_btn[0], x, y)) return s_cand >= 0 && !s_winner ? human_move(s_cand) : APP_REDRAW_NONE;
    if (ui_rect_hit(s_btn[1], x, y)) { if (!s_hist_n) return APP_REDRAW_NONE; undo(); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_btn[2], x, y)) { new_game(); return APP_REDRAW_PAGE; }
    if (s_winner) return APP_REDRAW_NONE;
    const int cx = (x - GX + SP / 2) / SP, cy = (y - GY + SP / 2) / SP;
    if (x < GX - SP / 2 || y < GY - SP / 2 || !inb(cx, cy)) return APP_REDRAW_NONE;
    const int p = cy * N + cx;
    if (s_b[p]) return APP_REDRAW_NONE;
    if (s_cand == p) return human_move(p);
    s_cand = p;
    return APP_REDRAW_PAGE;
}

// 左键 = 候选点上一个空位，右键 = 下一个（行优先、回绕），中键 = 在候选点落子；终局后中键 = 新局。
// Left/right move the candidate to the previous/next empty point (row-major, wrapping); middle plays it; after the game, restarts.
static app_redraw_t gomoku_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    if (key == UI_KEY_2) {
        if (s_winner) { new_game(); return APP_REDRAW_PAGE; }
        if (s_cand < 0) key = UI_KEY_3;
        else return human_move(s_cand);
    }
    if (key != UI_KEY_1 && key != UI_KEY_3) return APP_REDRAW_NONE;
    if (s_winner) return APP_REDRAW_NONE;
    const int step = key == UI_KEY_3 ? 1 : N * N - 1;
    int p = s_cand < 0 ? (key == UI_KEY_3 ? N * N - 1 - (N * N) / 2 - 1 : (N * N) / 2 + 1) : s_cand;
    if (s_cand < 0 && key == UI_KEY_3) p = (N * N) / 2 - 1;  // 从棋盘中心开始 / Start at the centre
    for (int n = 0; n < N * N; n++) {
        p = (p + step) % (N * N);
        if (!s_b[p]) { s_cand = p; return APP_REDRAW_PAGE; }
    }
    return APP_REDRAW_NONE;
}

static void gomoku_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_cand = -1;
}

static void gomoku_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

const app_desc_t app_ajie_gomoku = {
    .title = "五子棋 Gomoku",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .game_keys = true,
    .on_key = gomoku_key,
    .on_enter = gomoku_enter,
    .on_exit = gomoku_exit,
    .render = gomoku_render,
    .on_gesture = gomoku_gesture,
};
