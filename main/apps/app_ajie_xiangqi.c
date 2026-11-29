/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 象棋：人执红先走，电脑执黑。点自己的子选中（方框），可走的点标小方块，再点落点走子。
 * 电脑用迭代加深的 alpha-beta（吃子先搜），按难度限节点数（入门 / 普通 / 进阶），在下一轮 tick 里算，
 * 先把“电脑思考中”画出来。规则：马蹩腿、象塞眼不过河、炮隔一子吃、兵过河可横走、九宫、将帅不能照面；
 * 无子可走即输。可悔棋（退回自己上一步）。离页把棋局存进当前用户的 NVS（命名空间 "ajxq"）。
 *
 * AJie xiangqi (Chinese chess): you play red and move first, the device plays black. Tap one of your pieces
 * to select it (square frame), legal targets get small squares, tap a target to move. The device searches
 * with iterative-deepening alpha-beta (captures first) under a node budget per level (Easy / Normal / Hard),
 * run on the next tick after "thinking" is painted. Rules: hobbled horse, blocked and river-bound elephant,
 * cannon captures over one screen, pawns move sideways after the river, palace, kings may not face; having
 * no legal move loses. Undo takes back your last move. Leaving stores the game in the current user's NVS
 * (namespace "ajxq").
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区；搜索不在 render 里。
 * Frozen: Taps act on release; render paints and records hit areas only; search never runs in render.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_ui.h"
#include "ajie_userdata.h"
#include "app.h"
#include "esp_timer.h"
#include "nvs.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define NS "ajxq"
#define COLS 9
#define ROWS 10
#define CELL 68
#define BX0 ((AJ_W - (COLS - 1) * CELL) / 2)
#define BY0 (AJ_BODY_TOP + 52)
#define PR 30
#define STATUS_Y (BY0 + (ROWS - 1) * CELL + 56)
#define BTN_Y (STATUS_Y + 96)
#define HIST_MAX 200
#define MATE 30000
#define AI_MAX_MS 2500

enum { K = 1, A, B, N, R, C, P };

typedef struct { uint8_t from, to; int8_t cap; } mv_t;

static int8_t s_b[90];
static int s_side = 1;  // 轮到谁：1 红（人）/ -1 黑（电脑）/ Whose turn: 1 red (you) / -1 black (device)
static int s_level = 1, s_sel = -1, s_last_from = -1, s_last_to = -1, s_result;  // result: 1 你赢 / -1 电脑赢
static bool s_loaded, s_ai_pending;
static mv_t s_hist[HIST_MAX];
static int s_nhist;
static uint32_t s_nodes, s_budget;
static bool s_abort;
static EpdRect s_btn[3];
static int s_cur = 85;       // 按键光标（棋盘点 0..89）/ key cursor (point 0..89)
static bool s_cur_on;

static const int k_budget[3] = { 3000, 30000, 150000 };
static const char* const k_level_name[3] = { "入门", "普通", "进阶" };
static const int k_val[8] = { 0, 10000, 200, 200, 400, 900, 450, 100 };

/* ---- 规则 / Rules ---- */

static void reset_board(void) {
    static const int8_t back[9] = { R, N, B, A, K, A, B, N, R };
    memset(s_b, 0, sizeof(s_b));
    for (int c = 0; c < 9; c++) { s_b[c] = (int8_t)-back[c]; s_b[81 + c] = back[c]; }
    s_b[2 * 9 + 1] = -C; s_b[2 * 9 + 7] = -C; s_b[7 * 9 + 1] = C; s_b[7 * 9 + 7] = C;
    for (int c = 0; c < 9; c += 2) { s_b[3 * 9 + c] = -P; s_b[6 * 9 + c] = P; }
    s_side = 1;
    s_sel = s_last_from = s_last_to = -1;
    s_result = 0;
    s_nhist = 0;
    s_ai_pending = false;
}

static bool in_palace(int r, int c, int side) { return c >= 3 && c <= 5 && (side > 0 ? r >= 7 && r <= 9 : r >= 0 && r <= 2); }
static bool own_half(int r, int side) { return side > 0 ? r >= 5 : r <= 4; }
static int sgn(int v) { return v > 0 ? 1 : v < 0 ? -1 : 0; }

typedef struct { mv_t m[120]; int n; } mlist_t;

static void add(mlist_t* l, int from, int to, int side) {
    const int t = s_b[to];
    if (sgn(t) == side || l->n >= 120) return;
    l->m[l->n++] = (mv_t){ (uint8_t)from, (uint8_t)to, (int8_t)t };
}

// 伪合法着法（不查自己被将）。/ Pseudo-legal moves (own check not tested).
static void gen(int side, mlist_t* l) {
    l->n = 0;
    static const int d4[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
    static const int dd[4][2] = { { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 } };
    for (int sq = 0; sq < 90; sq++) {
        const int p = s_b[sq];
        if (sgn(p) != side) continue;
        const int r = sq / 9, c = sq % 9, t = abs(p);
        switch (t) {
        case K:
            for (int k = 0; k < 4; k++) {
                const int nr = r + d4[k][0], nc = c + d4[k][1];
                if (in_palace(nr, nc, side)) add(l, sq, nr * 9 + nc, side);
            }
            break;
        case A:
            for (int k = 0; k < 4; k++) {
                const int nr = r + dd[k][0], nc = c + dd[k][1];
                if (in_palace(nr, nc, side)) add(l, sq, nr * 9 + nc, side);
            }
            break;
        case B:
            for (int k = 0; k < 4; k++) {
                const int nr = r + 2 * dd[k][0], nc = c + 2 * dd[k][1];
                if (nr < 0 || nr > 9 || nc < 0 || nc > 8 || !own_half(nr, side)) continue;
                if (!s_b[(r + dd[k][0]) * 9 + c + dd[k][1]]) add(l, sq, nr * 9 + nc, side);
            }
            break;
        case N:
            for (int k = 0; k < 4; k++) {
                const int lr = r + d4[k][0], lc = c + d4[k][1];
                if (lr < 0 || lr > 9 || lc < 0 || lc > 8 || s_b[lr * 9 + lc]) continue;  // 蹩腿 / hobbled
                for (int s = -1; s <= 1; s += 2) {
                    const int nr = lr + (d4[k][0] ? d4[k][0] : s), nc = lc + (d4[k][1] ? d4[k][1] : s);
                    if (nr >= 0 && nr <= 9 && nc >= 0 && nc <= 8) add(l, sq, nr * 9 + nc, side);
                }
            }
            break;
        case R:
        case C:
            for (int k = 0; k < 4; k++) {
                bool screen = false;
                for (int nr = r + d4[k][0], nc = c + d4[k][1]; nr >= 0 && nr <= 9 && nc >= 0 && nc <= 8;
                     nr += d4[k][0], nc += d4[k][1]) {
                    const int to = nr * 9 + nc;
                    if (t == R) {
                        add(l, sq, to, side);
                        if (s_b[to]) break;
                    } else if (!screen) {
                        if (s_b[to]) screen = true;
                        else add(l, sq, to, side);
                    } else if (s_b[to]) {
                        if (sgn(s_b[to]) == -side) add(l, sq, to, side);
                        break;
                    }
                }
            }
            break;
        case P: {
            const int fr = r - side;
            if (fr >= 0 && fr <= 9) add(l, sq, fr * 9 + c, side);
            if (!own_half(r, side)) {
                if (c > 0) add(l, sq, sq - 1, side);
                if (c < 8) add(l, sq, sq + 1, side);
            }
            break;
        }
        }
    }
}

static int king_sq(int side) {
    for (int sq = 0; sq < 90; sq++) if (s_b[sq] == side * K) return sq;
    return -1;
}

static int at(int r, int c) { return r >= 0 && r <= 9 && c >= 0 && c <= 8 ? s_b[r * 9 + c] : 99; }

// side 的将是否被攻击：从将的位置反查车 / 炮 / 对面将 / 马 / 兵（仕象到不了对方九宫）。
// Whether side's king is attacked: look back from the king for rooks, cannons, the facing king, horses and
// pawns (advisors and elephants never reach the other palace).
static bool in_check(int side) {
    const int ks = king_sq(side);
    if (ks < 0) return true;
    const int r = ks / 9, c = ks % 9, e = -side;
    static const int d4[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
    for (int k = 0; k < 4; k++) {
        int seen = 0;
        for (int nr = r + d4[k][0], nc = c + d4[k][1]; nr >= 0 && nr <= 9 && nc >= 0 && nc <= 8;
             nr += d4[k][0], nc += d4[k][1]) {
            const int p = s_b[nr * 9 + nc];
            if (!p) continue;
            if (!seen) {
                if (p == e * R || (p == e * K && d4[k][1] == 0)) return true;
                seen = 1;
            } else {
                if (p == e * C) return true;
                break;
            }
        }
    }
    static const int nk[8][2] = { { 2, 1 }, { 2, -1 }, { -2, 1 }, { -2, -1 }, { 1, 2 }, { -1, 2 }, { 1, -2 }, { -1, -2 } };
    for (int k = 0; k < 8; k++) {
        const int hr = r + nk[k][0], hc = c + nk[k][1];
        if (at(hr, hc) != e * N) continue;
        // 马腿在马这一侧、长边方向上紧挨着马。/ The leg sits next to the horse along the long side.
        const int lr = abs(nk[k][0]) == 2 ? r + nk[k][0] / 2 : hr, lc = abs(nk[k][1]) == 2 ? c + nk[k][1] / 2 : hc;
        if (!at(lr, lc)) return true;
    }
    if (at(r - side, c) == e * P) return true;
    if (!own_half(r, e) && (at(r, c - 1) == e * P || at(r, c + 1) == e * P)) return true;
    return false;
}

static void make(mv_t m) { s_b[m.to] = s_b[m.from]; s_b[m.from] = 0; }
static void unmake(mv_t m) { s_b[m.from] = s_b[m.to]; s_b[m.to] = m.cap; }

static bool legal(mv_t m, int side) {
    make(m);
    const bool ok = !in_check(side);
    unmake(m);
    return ok;
}

static bool has_legal(int side) {
    mlist_t l;
    gen(side, &l);
    for (int i = 0; i < l.n; i++) if (legal(l.m[i], side)) return true;
    return false;
}

/* ---- 搜索 / Search ---- */

static int eval(int side) {
    int s = 0;
    for (int sq = 0; sq < 90; sq++) {
        const int p = s_b[sq];
        if (!p) continue;
        const int t = abs(p), r = sq / 9, c = sq % 9;
        int v = k_val[t];
        if (t == P && !own_half(r, sgn(p))) {
            // 过河兵：越靠近九宫越值钱。/ Crossed pawns gain value nearer the palace.
            const int depth = p > 0 ? 4 - r : r - 5;
            v += 80 + depth * 10 + (c >= 3 && c <= 5 ? 20 : 0);
        }
        if ((t == N || t == C) && c >= 2 && c <= 6) v += 10;
        s += p > 0 ? v : -v;
    }
    return s * side;
}

static int64_t s_deadline_us;

static void order_captures(mlist_t* l) {
    // 吃子先搜（按被吃子价值）。/ Captures first, by victim value.
    for (int i = 1; i < l->n; i++) {
        const mv_t m = l->m[i];
        const int v = k_val[abs(m.cap)];
        int j = i - 1;
        while (j >= 0 && k_val[abs(l->m[j].cap)] < v) { l->m[j + 1] = l->m[j]; j--; }
        l->m[j + 1] = m;
    }
}

// 静态搜索：叶子上把吃来吃去算完（最多 4 层），减少“走一步就丢子”的视界效应。
// Quiescence: settle capture exchanges at the leaves (up to 4 plies) to cut the horizon effect.
static int qsearch(int side, int alpha, int beta, int qd) {
    if (++s_nodes > s_budget) { s_abort = true; return 0; }
    const int stand = eval(side);
    if (stand >= beta || qd <= 0) return stand;
    if (stand > alpha) alpha = stand;
    mlist_t l;
    gen(side, &l);
    order_captures(&l);
    for (int i = 0; i < l.n && l.m[i].cap && !s_abort; i++) {
        const mv_t m = l.m[i];
        if (abs(m.cap) == K) return MATE;
        make(m);
        if (in_check(side)) { unmake(m); continue; }
        const int v = -qsearch(-side, -beta, -alpha, qd - 1);
        unmake(m);
        if (v >= beta) return v;
        if (v > alpha) alpha = v;
    }
    return alpha;
}

static int search(int side, int depth, int alpha, int beta, int ply) {
    if (++s_nodes > s_budget || ((s_nodes & 1023) == 0 && esp_timer_get_time() > s_deadline_us)) {
        s_abort = true;
        return 0;
    }
    if (depth <= 0) return qsearch(side, alpha, beta, 4);
    mlist_t l;
    gen(side, &l);
    order_captures(&l);
    int best = -MATE + ply, any = 0;
    for (int i = 0; i < l.n && !s_abort; i++) {
        const mv_t m = l.m[i];
        if (abs(m.cap) == K) return MATE - ply;
        make(m);
        if (in_check(side)) { unmake(m); continue; }
        any = 1;
        const int v = -search(-side, depth - 1, -beta, -alpha, ply + 1);
        unmake(m);
        if (v > best) best = v;
        if (v > alpha) alpha = v;
        if (alpha >= beta) break;
    }
    (void)any;
    return best;
}

static bool ai_pick(int side, mv_t* out) {
    mlist_t root;
    gen(side, &root);
    int n = 0;
    for (int i = 0; i < root.n; i++) if (legal(root.m[i], side)) root.m[n++] = root.m[i];
    root.n = n;
    if (!n) return false;
    s_nodes = 0;
    s_budget = (uint32_t)k_budget[s_level];
    s_deadline_us = esp_timer_get_time() + AI_MAX_MS * 1000;  // 不让主循环卡太久 / Keep the loop from stalling
    s_abort = false;
    mv_t best = root.m[0];
    for (int depth = 1; depth <= 6 && !s_abort; depth++) {
        int alpha = -MATE - 1, bi = -1;
        for (int i = 0; i < root.n && !s_abort; i++) {
            make(root.m[i]);
            const int v = -search(-side, depth - 1, -MATE - 1, -alpha, 1);
            unmake(root.m[i]);
            if (!s_abort && v > alpha) { alpha = v; bi = i; }
        }
        if (bi < 0) break;
        // 这一层完整搜完（或已找到更好的）就采用，并把它挪到最前面先搜。/ Adopt and search it first next time.
        best = root.m[bi];
        const mv_t t = root.m[0];
        root.m[0] = root.m[bi];
        root.m[bi] = t;
        if (alpha >= MATE - 10) break;
    }
    *out = best;
    return true;
}

/* ---- 存档 / Save ---- */

typedef struct { int8_t b[90]; int8_t side, level, from, to; } save_t;

static void xq_load(void) {
    s_loaded = true;
    reset_board();
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    save_t sv;
    size_t n = sizeof(sv);
    if (nvs_get_blob(h, "game", &sv, &n) == ESP_OK && n == sizeof(sv) && sv.level >= 0 && sv.level < 3) {
        memcpy(s_b, sv.b, 90);
        s_side = sv.side > 0 ? 1 : -1;
        s_level = sv.level;
        s_last_from = sv.from;
        s_last_to = sv.to;
        if (king_sq(1) < 0 || king_sq(-1) < 0) reset_board();
    }
    nvs_close(h);
}

static void xq_save(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    save_t sv = { .side = (int8_t)s_side, .level = (int8_t)s_level, .from = (int8_t)s_last_from, .to = (int8_t)s_last_to };
    memcpy(sv.b, s_b, 90);
    if (nvs_set_blob(h, "game", &sv, sizeof(sv)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

/* ---- 绘制 / Drawing ---- */

static int sq_x(int sq) { return BX0 + (sq % 9) * CELL; }
static int sq_y(int sq) { return BY0 + (sq / 9) * CELL; }

static void disc(uint8_t* fb, int cx, int cy, int r, uint8_t ink) {
    for (int dy = -r; dy <= r; dy++) {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r) dx++;
        aj_fill(fb, (EpdRect){ cx - dx, cy + dy, 2 * dx + 1, 1 }, ink);
    }
}

static void seg(uint8_t* fb, int x0, int y0, int x1, int y1) {
    const int n = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    for (int i = 0; i <= n; i++) aj_fill(fb, (EpdRect){ x0 + (x1 - x0) * i / n - 1, y0 + (y1 - y0) * i / n - 1, 2, 2 }, AJ_INK);
}

static void draw_board(uint8_t* fb) {
    const int w = 8 * CELL, h = 9 * CELL;
    aj_round_stroke(fb, (EpdRect){ BX0 - 12, BY0 - 12, w + 24, h + 24 }, 0, 4, AJ_INK);
    for (int r = 0; r < ROWS; r++) aj_fill(fb, (EpdRect){ BX0, BY0 + r * CELL - 1, w, 2 }, AJ_INK);
    for (int c = 0; c < COLS; c++) {
        if (c == 0 || c == 8) aj_fill(fb, (EpdRect){ BX0 + c * CELL - 1, BY0, 2, h }, AJ_INK);
        else {
            aj_fill(fb, (EpdRect){ BX0 + c * CELL - 1, BY0, 2, 4 * CELL }, AJ_INK);
            aj_fill(fb, (EpdRect){ BX0 + c * CELL - 1, BY0 + 5 * CELL, 2, 4 * CELL }, AJ_INK);
        }
    }
    // 九宫斜线。/ Palace diagonals.
    seg(fb, BX0 + 3 * CELL, BY0, BX0 + 5 * CELL, BY0 + 2 * CELL);
    seg(fb, BX0 + 5 * CELL, BY0, BX0 + 3 * CELL, BY0 + 2 * CELL);
    seg(fb, BX0 + 3 * CELL, BY0 + 7 * CELL, BX0 + 5 * CELL, BY0 + 9 * CELL);
    seg(fb, BX0 + 5 * CELL, BY0 + 7 * CELL, BX0 + 3 * CELL, BY0 + 9 * CELL);
    const int ry = BY0 + 4 * CELL + (CELL - AJ_PX_H2) / 2 - 4;
    aj_text_center_t(fb, BX0 + 2 * CELL, ry, AJ_PX_H2, "楚 河", true, AJ_T_INK, 15);
    aj_text_center_t(fb, BX0 + 6 * CELL, ry, AJ_PX_H2, "汉 界", true, AJ_T_INK, 15);
}

static void draw_piece(uint8_t* fb, int sq) {
    static const char* const red[8] = { "", "帅", "仕", "相", "马", "车", "炮", "兵" };
    static const char* const blk[8] = { "", "将", "士", "象", "马", "车", "炮", "卒" };
    const int p = s_b[sq], cx = sq_x(sq), cy = sq_y(sq);
    if (p > 0) {
        // 红方（你）：白子双圈。/ Red (you): white piece with a double ring.
        disc(fb, cx, cy, PR, AJ_INK);
        disc(fb, cx, cy, PR - 4, AJ_WHITE);
        disc(fb, cx, cy, PR - 7, AJ_INK);
        disc(fb, cx, cy, PR - 9, AJ_WHITE);
        aj_text_center_t(fb, cx, cy - 18 - 3, 36, red[p], true, AJ_T_INK, 15);
    } else {
        disc(fb, cx, cy, PR, AJ_INK);
        aj_text_center_t(fb, cx, cy - 18 - 3, 36, blk[-p], true, 15, 0);
    }
}

static void xq_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "象棋", true, k_level_name[s_level]);
    draw_board(fb);
    // 上一步：起止两点的角标。/ Last move: corner marks on both ends.
    for (int k = 0; k < 2; k++) {
        const int sq = k ? s_last_to : s_last_from;
        if (sq >= 0) aj_corner_marks(fb, (EpdRect){ sq_x(sq) - PR - 4, sq_y(sq) - PR - 4, 2 * PR + 8, 2 * PR + 8 }, 12, 4);
    }
    for (int sq = 0; sq < 90; sq++) if (s_b[sq]) draw_piece(fb, sq);
    if (s_cur_on) {
        // 按键光标：粗黑方框 + 内侧白框。/ Key cursor: thick black square with a white inner ring.
        EpdRect cr = { sq_x(s_cur) - PR - 10, sq_y(s_cur) - PR - 10, 2 * PR + 20, 2 * PR + 20 };
        aj_round_stroke(fb, cr, 0, 5, AJ_INK);
        aj_round_stroke(fb, (EpdRect){ cr.x + 5, cr.y + 5, cr.width - 10, cr.height - 10 }, 0, 2, AJ_WHITE);
    }
    if (s_sel >= 0) {
        aj_round_stroke(fb, (EpdRect){ sq_x(s_sel) - PR - 6, sq_y(s_sel) - PR - 6, 2 * PR + 12, 2 * PR + 12 }, 0, 4, AJ_INK);
        mlist_t l;
        gen(1, &l);
        for (int i = 0; i < l.n; i++) {
            if (l.m[i].from != s_sel || !legal(l.m[i], 1)) continue;
            const int to = l.m[i].to;
            if (s_b[to]) aj_round_stroke(fb, (EpdRect){ sq_x(to) - PR - 4, sq_y(to) - PR - 4, 2 * PR + 8, 2 * PR + 8 }, 0, 3, AJ_INK);
            else aj_fill(fb, (EpdRect){ sq_x(to) - 8, sq_y(to) - 8, 16, 16 }, AJ_INK);
        }
    }
    const char* st = s_result > 0 ? "你赢了" : s_result < 0 ? "电脑赢了" : s_ai_pending ? "电脑思考中…"
                   : in_check(1) ? "将军！轮到你" : "轮到你走";
    EpdRect sr = { AJ_MARGIN, STATUS_Y, AJ_W - 2 * AJ_MARGIN, 72 };
    if (s_result) aj_card_dark(fb, sr);
    else aj_card(fb, sr);
    aj_text_center_t(fb, sr.x + (sr.width - 6) / 2, sr.y + (sr.height - 6 - AJ_PX_BODY) / 2 - 3, AJ_PX_BODY, st, true,
                     s_result ? 15 : AJ_T_INK, s_result ? 0 : 15);
    const int gap = 16, bw = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3;
    static const char* const lbl[3] = { "新局", "悔棋", NULL };
    for (int i = 0; i < 3; i++) {
        s_btn[i] = (EpdRect){ AJ_MARGIN + i * (bw + gap), BTN_Y, bw, 88 };
        char t[16];
        if (i == 2) snprintf(t, sizeof(t), "难度 %s", k_level_name[s_level]);
        aj_button(fb, s_btn[i], i == 2 ? t : lbl[i], false);
    }
}

/* ---- 操作 / Actions ---- */

static void push_move(mv_t m) {
    if (s_nhist < HIST_MAX) s_hist[s_nhist++] = m;
    else {
        memmove(s_hist, s_hist + 1, sizeof(mv_t) * (HIST_MAX - 1));
        s_hist[HIST_MAX - 1] = m;
    }
    make(m);
    s_last_from = m.from;
    s_last_to = m.to;
    s_side = -s_side;
    if (!has_legal(s_side)) s_result = -s_side;  // 走不动的一方输 / The side with no move loses
}

static int hit_sq(int x, int y) {
    const int c = (x - BX0 + CELL / 2) / CELL, r = (y - BY0 + CELL / 2) / CELL;
    if (x < BX0 - CELL / 2 || y < BY0 - CELL / 2 || c < 0 || c > 8 || r < 0 || r > 9) return -1;
    return r * 9 + c;
}

static app_redraw_t sq_action(int sq);

static app_redraw_t xq_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_btn[0], x, y)) { reset_board(); return APP_REDRAW_FULL; }
    if (ui_rect_hit(s_btn[2], x, y)) { s_level = (s_level + 1) % 3; return APP_REDRAW_PAGE; }
    if (s_ai_pending) return APP_REDRAW_NONE;
    if (ui_rect_hit(s_btn[1], x, y)) {
        // 退回到上一次轮到你的局面。/ Back to the last position where it was your turn.
        int back = s_side > 0 ? 2 : 1;
        if (s_nhist < back) return APP_REDRAW_NONE;
        while (back--) unmake(s_hist[--s_nhist]);
        s_side = 1;
        s_result = 0;
        s_sel = -1;
        s_last_from = s_nhist ? s_hist[s_nhist - 1].from : -1;
        s_last_to = s_nhist ? s_hist[s_nhist - 1].to : -1;
        return APP_REDRAW_PAGE;
    }
    return sq_action(hit_sq(x, y));
}

// 点一个棋盘点：选子 / 走子。触摸和中键共用。/ Act on a point: select or move. Shared by touch and the middle key.
static app_redraw_t sq_action(int sq) {
    if (s_ai_pending || s_result || s_side < 0) return APP_REDRAW_NONE;
    if (sq < 0) return APP_REDRAW_NONE;
    if (s_b[sq] > 0) { s_sel = sq == s_sel ? -1 : sq; return APP_REDRAW_PAGE; }
    if (s_sel < 0) return APP_REDRAW_NONE;
    const mv_t m = { (uint8_t)s_sel, (uint8_t)sq, s_b[sq] };
    mlist_t l;
    gen(1, &l);
    for (int i = 0; i < l.n; i++) {
        if (l.m[i].from != m.from || l.m[i].to != m.to) continue;
        if (!legal(m, 1)) return APP_REDRAW_NONE;
        s_sel = -1;
        push_move(m);
        s_ai_pending = !s_result;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

// 左键 = 光标上一点，右键 = 下一点（行优先、回绕），中键 = 选子/走子；终局后中键 = 新局。
// Left/right move the cursor to the previous/next point (row-major, wrapping); middle selects or moves; restarts when over.
static app_redraw_t xq_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    if (key == UI_KEY_2) {
        if (s_result) { reset_board(); return APP_REDRAW_FULL; }
        if (!s_cur_on) { s_cur_on = true; return APP_REDRAW_PAGE; }
        return sq_action(s_cur) == APP_REDRAW_NONE ? APP_REDRAW_NONE : APP_REDRAW_PAGE;
    }
    if (key != UI_KEY_1 && key != UI_KEY_3) return APP_REDRAW_NONE;
    if (!s_cur_on) s_cur_on = true;
    else s_cur = (s_cur + (key == UI_KEY_3 ? 1 : 89)) % 90;
    return APP_REDRAW_PAGE;
}

static app_redraw_t xq_tick(app_ctx_t* ctx) {
    (void)ctx;
    if (!s_ai_pending) return APP_REDRAW_NONE;
    s_ai_pending = false;
    mv_t m;
    if (ai_pick(-1, &m)) push_move(m);
    else s_result = 1;
    return APP_REDRAW_PAGE;
}

static void xq_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_loaded) xq_load();
    s_sel = -1;
    s_ai_pending = s_side < 0 && !s_result;
}

static void xq_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    xq_save();
}

const app_desc_t app_ajie_xiangqi = {
    .title = "象棋 Xiangqi",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .game_keys = true,
    .on_key = xq_key,
    .on_enter = xq_enter,
    .on_exit = xq_exit,
    .render = xq_render,
    .on_gesture = xq_gesture,
    .on_tick = xq_tick,
};
