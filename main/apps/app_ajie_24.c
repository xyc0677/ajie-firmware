/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 24 点：随机四张牌（1–10 或 1–13 可切），出题时用穷举求解器保证有解。逐步合并：点一张牌、点运算符、
 * 再点另一张牌，两张合成一张新牌（分数精确计算，不许除以 0），剩一张等于 24 即过关。可撤销、重来、
 * 提示（当前局面下第一步该算什么）、看答案（本题算放弃，连胜清零）、换题。每题计时；连胜与最佳连胜、
 * 累计解题数存 NVS（命名空间 "aj24"）。选牌选符号只用 DU 局刷那一块，计时框每秒局刷，过关整页重画。
 *
 * AJie 24: four random cards (1-10 or 1-13, switchable), dealt only when an exhaustive solver finds a
 * solution. Merge step by step: tap a card, an operator and another card, and the two become one new
 * card (exact fractions, no division by zero); one card equal to 24 wins. Undo, restart, hint (what to
 * compute first from the current position), show answer (counts as giving up and resets the streak)
 * and skip. Each puzzle is timed; the streak, best streak and total solved are kept in NVS (namespace
 * "aj24"). Picking a card or operator pushes that box with DU, the clock box once a second, a win the page.
 *
 * 冻结：右滑不返回，返回用页头箭头；render 只画图并记命中区；离页暂停计时，题目留在内存。
 * Frozen: Swiping right does not go back; use the header arrow. render paints and records hit areas
 * only. Leaving the page pauses the clock and keeps the puzzle in RAM.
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

#define T24_NS "aj24"
#define T24_EXPR 28

typedef struct { int32_t n, d; } q_t;

enum { OP_ADD = 0, OP_SUB, OP_MUL, OP_DIV, OP_COUNT };
static const char* const k_op_s[OP_COUNT] = { "+", "-", "×", "÷" };

/* ---- 分数 / Fractions ---- */

static int32_t gcd32(int32_t a, int32_t b) {
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    while (b) { const int32_t t = a % b; a = b; b = t; }
    return a ? a : 1;
}

static q_t q_make(int32_t n, int32_t d) {
    if (d < 0) { n = -n; d = -d; }
    const int32_t g = gcd32(n, d);
    return (q_t){ n / g, d / g };
}

// 失败（除 0 或溢出风险）返回 false。四张不超过 13 的牌，中间值远小于 int32 上限。
// Returns false on division by zero. With four cards up to 13, intermediates stay far inside int32.
static bool q_apply(q_t a, q_t b, int op, q_t* out) {
    switch (op) {
        case OP_ADD: *out = q_make(a.n * b.d + b.n * a.d, a.d * b.d); return true;
        case OP_SUB: *out = q_make(a.n * b.d - b.n * a.d, a.d * b.d); return true;
        case OP_MUL: *out = q_make(a.n * b.n, a.d * b.d); return true;
        default:
            if (!b.n) return false;
            *out = q_make(a.n * b.d, a.d * b.n);
            return true;
    }
}

static void q_str(q_t v, char* out, size_t n) {
    if (v.d == 1) snprintf(out, n, "%ld", (long)v.n);
    else snprintf(out, n, "%ld/%ld", (long)v.n, (long)v.d);
}

/* ---- 求解器 / Solver ---- */

typedef struct { int a, b, op; } t24_step_t;

// 穷举：每次取两个数做一种运算（减和除两种顺序都试）。first 记下顶层第一步。
// Exhaustive search: combine two numbers with one operation each time (both orders for - and ÷).
// `first` records the top-level first step.
static bool solve(const q_t* v, char (*e)[T24_EXPR], int n, char* answer, size_t an, t24_step_t* first) {
    if (n == 1) {
        if (v[0].n != 24 || v[0].d != 1) return false;
        if (answer) snprintf(answer, an, "%s", e[0]);
        return true;
    }
    q_t nv[4];
    char ne[4][T24_EXPR];
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            if (i == j) continue;
            for (int op = 0; op < OP_COUNT; op++) {
                if ((op == OP_ADD || op == OP_MUL) && j < i) continue;  // 交换律去重 / Skip commuted duplicates
                q_t r;
                if (!q_apply(v[i], v[j], op, &r)) continue;
                int k = 0;
                for (int m = 0; m < n; m++)
                    if (m != i && m != j) { nv[k] = v[m]; memcpy(ne[k], e[m], T24_EXPR); k++; }
                nv[k] = r;
                // 最后一步不加外层括号。/ No outer parentheses on the final step.
                snprintf(ne[k], T24_EXPR, n == 2 ? "%s%s%s" : "(%s%s%s)", e[i], k_op_s[op], e[j]);
                if (solve(nv, ne, n - 1, answer, an, NULL)) {
                    if (first) *first = (t24_step_t){ i, j, op };
                    return true;
                }
            }
        }
    return false;
}

/* ---- 页面状态 / Page state ---- */

typedef struct { q_t v[4]; uint8_t alive; char e[4][T24_EXPR]; } t24_pos_t;

static uint8_t s_card[4];
static t24_pos_t s_pos;
static t24_pos_t s_hist[3];
static int s_hist_n;
static int s_sel = -1, s_op = -1;
static bool s_started, s_won, s_gave_up, s_range13 = true, s_new_best;
static uint16_t s_streak, s_best, s_total;
static int64_t s_elapsed_ms, s_run_ms;
static int s_shown_sec = -1;
static char s_msg[64];
static EpdRect s_area;
static EpdRect s_card_r[4], s_op_r[OP_COUNT], s_range_btn, s_btn[5], s_next_btn;

#define STAT_Y (AJ_BODY_TOP + 12)
#define STAT_H 100
#define CARD_Y (STAT_Y + STAT_H + 24)
#define CARD_H 230
#define CARD_GAP 24
#define MSG_Y (CARD_Y + 2 * CARD_H + CARD_GAP + 18)
#define OP_Y (MSG_Y + 64)
#define OP_H 120
#define BTN_Y (OP_Y + OP_H + 28)
#define BTN_H 100
#define FIELD_W (AJ_W - 2 * AJ_MARGIN)

static int alive_count(void) {
    int n = 0;
    for (int i = 0; i < 4; i++) n += (s_pos.alive >> i) & 1;
    return n;
}

static int elapsed_sec(int64_t now) {
    const int64_t ms = s_elapsed_ms + (!s_won && !s_gave_up ? now - s_run_ms : 0);
    const int sec = (int)(ms / 1000);
    return sec > 5999 ? 5999 : sec;
}

static void save_stats(void) {
    nvs_handle_t h;
    if (nvs_open(T24_NS, NVS_READWRITE, &h) != ESP_OK) return;
    const uint16_t v[4] = { s_streak, s_best, s_total, (uint16_t)s_range13 };
    nvs_set_blob(h, "stats", v, sizeof(v));
    nvs_commit(h);
    nvs_close(h);
}

static void load_stats(void) {
    nvs_handle_t h;
    if (nvs_open(T24_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint16_t v[4];
    size_t n = sizeof(v);
    if (nvs_get_blob(h, "stats", v, &n) == ESP_OK && n == sizeof(v)) {
        s_streak = v[0];
        s_best = v[1];
        s_total = v[2];
        s_range13 = v[3] != 0;
    }
    nvs_close(h);
}

static void face(int v, char* out, size_t n) {
    static const char* const k_face[14] = { "", "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K" };
    snprintf(out, n, "%s", v >= 1 && v <= 13 ? k_face[v] : "?");
}

static void reset_pos(void) {
    for (int i = 0; i < 4; i++) {
        s_pos.v[i] = (q_t){ s_card[i], 1 };
        snprintf(s_pos.e[i], T24_EXPR, "%d", s_card[i]);
    }
    s_pos.alive = 0x0F;
    s_hist_n = 0;
    s_sel = s_op = -1;
}

static void deal(int64_t now) {
    const int top = s_range13 ? 13 : 10;
    for (int tries = 0; tries < 200; tries++) {
        for (int i = 0; i < 4; i++) s_card[i] = (uint8_t)(1 + esp_random() % (uint32_t)top);
        reset_pos();
        if (solve(s_pos.v, s_pos.e, 4, NULL, 0, NULL)) break;
    }
    reset_pos();
    s_won = s_gave_up = s_new_best = false;
    s_msg[0] = 0;
    s_elapsed_ms = 0;
    s_run_ms = now;
    s_shown_sec = -1;
}

/* ---- 绘制 / Drawing ---- */

// 黑底按钮（纯黑白，不带灰投影）。/ Dark button, pure black and white (no gray shadow).
static void btn_dark(uint8_t* fb, EpdRect r, const char* label) {
    aj_card_dark(fb, r);
    aj_text_center_t(fb, r.x + (r.width - 6) / 2, r.y + (r.height - 6 - AJ_PX_BODY) / 2 - 3, AJ_PX_BODY, label, true, 15, 0);
}

static void stat_box(uint8_t* fb, EpdRect r, const char* label, const char* value) {
    aj_card(fb, r);
    aj_text_t(fb, r.x + 20, r.y + 12, AJ_PX_TINY, label, false, AJ_T_INK, 15);
    aj_text_fit_t(fb, r.x + 20, r.y + 42, r.width - 38, AJ_PX_H2, value, true, AJ_T_INK, 15);
}

static EpdRect timer_rect(void) {
    const int gap = 16, bw = (FIELD_W - 3 * gap) / 4;
    return (EpdRect){ AJ_MARGIN, STAT_Y, bw, STAT_H };
}

static void draw_timer(uint8_t* fb, int64_t now) {
    char t[16];
    const int s = elapsed_sec(now);
    snprintf(t, sizeof(t), "%d:%02d", s / 60, s % 60);
    stat_box(fb, timer_rect(), "用时", t);
}

static int s_cur;      // 按键光标：0..3 牌，4..7 运算符 / key cursor: 0..3 cards, 4..7 operators
static bool s_cur_on;

// 光标：粗黑框 + 内侧白线（深色格里也看得见）。/ Cursor: thick black frame plus an inner white line (visible on dark tiles).
static void draw_cursor(uint8_t* fb, EpdRect r) {
    if (s_won) return;
    const EpdRect in = { r.x + 8, r.y + 8, r.width - 22, r.height - 22 };
    aj_round_stroke(fb, in, 0, 5, AJ_INK);
    aj_round_stroke(fb, (EpdRect){ in.x + 5, in.y + 5, in.width - 10, in.height - 10 }, 0, 2, AJ_WHITE);
}

static EpdRect card_rect(int i) {
    const int w = (FIELD_W - CARD_GAP) / 2;
    return (EpdRect){ AJ_MARGIN + (i % 2) * (w + CARD_GAP), CARD_Y + (i / 2) * (CARD_H + CARD_GAP), w, CARD_H };
}

static void draw_card(uint8_t* fb, int i) {
    const EpdRect r = card_rect(i);
    s_card_r[i] = (EpdRect){ 0, 0, 0, 0 };
    if (!((s_pos.alive >> i) & 1)) {
        // 合并掉的位置：只留四角标记。/ Merged-away slot: corner marks only.
        aj_corner_marks(fb, (EpdRect){ r.x + 10, r.y + 10, r.width - 26, r.height - 26 }, 28, 4);
        return;
    }
    s_card_r[i] = r;
    const bool sel = i == s_sel;
    if (sel) aj_card_dark(fb, r);
    else aj_card(fb, r);
    const int ink = sel ? 15 : 0, bg = sel ? 0 : 15, cw = r.width - 6, ch = r.height - 6;
    char t[24];
    q_str(s_pos.v[i], t, sizeof(t));
    const bool merged = strchr(s_pos.e[i], '+') || strchr(s_pos.e[i], '-') || strstr(s_pos.e[i], "×") ||
                        strstr(s_pos.e[i], "÷");
    int px = 120;
    while (px > 48 && aj_text_w(px, t, true) > cw - 40) px -= 12;
    aj_text_center_t(fb, r.x + cw / 2, r.y + (ch - px) / 2 - 10, px, t, true, ink, bg);
    if (!merged) {
        // 原牌是 A J Q K 时左上角标牌面。/ Original A, J, Q or K: face label in the top-left corner.
        const int v = s_pos.v[i].n;
        if (v == 1 || v > 10) {
            face(v, t, sizeof(t));
            aj_text_t(fb, r.x + 18, r.y + 12, AJ_PX_H2, t, true, ink, bg);
        }
    } else {
        aj_text_fit_t(fb, r.x + 18, r.y + ch - 46, cw - 36, AJ_PX_TINY, s_pos.e[i], false, ink, bg);
    }
    if (s_cur_on && s_cur == i) draw_cursor(fb, r);
}

// 运算符画成实心几何形，不依赖字库。/ Operators are drawn as solid shapes, independent of the font.
static void draw_op_glyph(uint8_t* fb, int cx, int cy, int s, int op, uint8_t ink) {
    const int t = s / 7 < 6 ? 6 : s / 7;
    switch (op) {
        case OP_ADD:
            aj_fill(fb, (EpdRect){ cx - s / 2, cy - t / 2, s, t }, ink);
            aj_fill(fb, (EpdRect){ cx - t / 2, cy - s / 2, t, s }, ink);
            break;
        case OP_SUB: aj_fill(fb, (EpdRect){ cx - s / 2, cy - t / 2, s, t }, ink); break;
        case OP_MUL:
            for (int k = -s * 4 / 10; k <= s * 4 / 10; k++) {
                aj_fill(fb, (EpdRect){ cx + k - t / 2, cy + k - t / 2, t, t }, ink);
                aj_fill(fb, (EpdRect){ cx + k - t / 2, cy - k - t / 2, t, t }, ink);
            }
            break;
        default:
            aj_fill(fb, (EpdRect){ cx - s / 2, cy - t / 2, s, t }, ink);
            aj_fill(fb, (EpdRect){ cx - t * 3 / 4, cy - s / 2 + 2, t * 3 / 2, t * 3 / 2 }, ink);
            aj_fill(fb, (EpdRect){ cx - t * 3 / 4, cy + s / 2 - t * 3 / 2 - 2, t * 3 / 2, t * 3 / 2 }, ink);
            break;
    }
}

static EpdRect op_rect(int k) {
    const int gap = 16, w = (FIELD_W - 3 * gap) / 4;
    return (EpdRect){ AJ_MARGIN + k * (w + gap), OP_Y, w, OP_H };
}

static void draw_op(uint8_t* fb, int k) {
    const EpdRect r = op_rect(k);
    s_op_r[k] = r;
    const bool on = k == s_op;
    if (on) aj_card_dark(fb, r);
    else aj_card(fb, r);
    draw_op_glyph(fb, r.x + (r.width - 6) / 2, r.y + (r.height - 6) / 2, 52, k, on ? AJ_WHITE : AJ_INK);
    if (s_cur_on && s_cur == 4 + k) draw_cursor(fb, r);
}

static EpdRect msg_rect(void) { return (EpdRect){ 0, MSG_Y - 6, AJ_W, OP_Y - MSG_Y }; }

static void draw_msg(uint8_t* fb) {
    const char* m = s_msg;
    char tip[48];
    if (!m[0]) {
        if (s_sel < 0) m = "点一张牌";
        else if (s_op < 0) m = "再点一个运算符";
        else {
            char a[16];
            q_str(s_pos.v[s_sel], a, sizeof(a));
            snprintf(tip, sizeof(tip), "%s %s ？ 点另一张牌", a, k_op_s[s_op]);
            m = tip;
        }
    }
    aj_text_center_t(fb, AJ_W / 2, MSG_Y, AJ_PX_BODY, m, s_msg[0] != 0, AJ_T_INK, 15);
}

static void t24_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char right[24];
    snprintf(right, sizeof(right), "已解 %u", (unsigned)s_total);
    aj_header(fb, "24 点", true, right);
    const int gap = 16, bw = (FIELD_W - 3 * gap) / 4;
    draw_timer(fb, ctx->now_ms);
    char t[12];
    snprintf(t, sizeof(t), "%u", (unsigned)s_streak);
    stat_box(fb, (EpdRect){ AJ_MARGIN + bw + gap, STAT_Y, bw, STAT_H }, "连胜", t);
    snprintf(t, sizeof(t), "%u", (unsigned)s_best);
    stat_box(fb, (EpdRect){ AJ_MARGIN + 2 * (bw + gap), STAT_Y, bw, STAT_H }, "最佳连胜", t);
    s_range_btn = (EpdRect){ AJ_MARGIN + 3 * (bw + gap), STAT_Y + 6, bw, STAT_H - 6 };
    aj_button(fb, s_range_btn, s_range13 ? "1-13" : "1-10", false);

    for (int i = 0; i < 4; i++) draw_card(fb, i);
    draw_msg(fb);
    for (int k = 0; k < OP_COUNT; k++) draw_op(fb, k);

    static const char* const k_btn[5] = { "撤销", "重来", "提示", "答案", "换题" };
    const int g2 = 12, w2 = (FIELD_W - 4 * g2) / 5;
    for (int k = 0; k < 5; k++) {
        s_btn[k] = (EpdRect){ AJ_MARGIN + k * (w2 + g2), BTN_Y, w2, BTN_H };
        if (k == 4) btn_dark(fb, s_btn[k], k_btn[k]);
        else aj_button(fb, s_btn[k], k_btn[k], false);
    }

    s_next_btn = (EpdRect){ 0, 0, 0, 0 };
    if (s_won) {
        EpdRect o = { AJ_MARGIN, CARD_Y, FIELD_W, 2 * CARD_H + CARD_GAP };
        aj_fill(fb, o, AJ_WHITE);
        o = (EpdRect){ AJ_MARGIN + 30, CARD_Y + 60, FIELD_W - 60, 360 };
        aj_card_dark(fb, o);
        const int cx = o.x + (o.width - 6) / 2;
        aj_text_center_t(fb, cx, o.y + 30, AJ_PX_H1, "算出 24", true, 15, 0);
        for (int i = 0; i < 4; i++)
            if ((s_pos.alive >> i) & 1) aj_text_center_t(fb, cx, o.y + 102, AJ_PX_BODY, s_pos.e[i], true, 15, 0);
        o.y += 50;
        char line[48];
        const int s = elapsed_sec(ctx->now_ms);
        snprintf(line, sizeof(line), s_new_best ? "用时 %d:%02d · 连胜 %u 新纪录" : "用时 %d:%02d · 连胜 %u", s / 60, s % 60,
                 (unsigned)s_streak);
        aj_text_center_t(fb, cx, o.y + 106, AJ_PX_BODY, line, false, 15, 0);
        s_next_btn = (EpdRect){ o.x + 60, o.y + 176, o.width - 126, 88 };
        aj_button(fb, s_next_btn, "下一题", false);
    }
}

/* ---- 操作 / Actions ---- */

static app_redraw_t push_area(app_ctx_t* ctx, EpdRect a) {
    (void)ctx;
    s_area = a;
    return APP_REDRAW_AREA;
}

static EpdRect play_rect(void) { return (EpdRect){ 0, CARD_Y, AJ_W, OP_Y + OP_H - CARD_Y }; }

static void redraw_play(uint8_t* fb) {
    const EpdRect a = play_rect();
    aj_fill(fb, a, AJ_WHITE);
    for (int i = 0; i < 4; i++) draw_card(fb, i);
    draw_msg(fb);
    for (int k = 0; k < OP_COUNT; k++) draw_op(fb, k);
}

static void lose_streak(void) {
    if (!s_streak) return;
    s_streak = 0;
    save_stats();
}

static app_redraw_t merge(app_ctx_t* ctx, int b) {
    q_t r;
    if (!q_apply(s_pos.v[s_sel], s_pos.v[b], s_op, &r)) {
        snprintf(s_msg, sizeof(s_msg), "不能除以 0");
        s_op = -1;
        redraw_play(ctx->fb);
        return push_area(ctx, play_rect());
    }
    if (s_hist_n == 3) { memmove(s_hist, s_hist + 1, sizeof(s_hist[0]) * 2); s_hist_n = 2; }
    s_hist[s_hist_n++] = s_pos;
    char e[T24_EXPR];
    snprintf(e, sizeof(e), alive_count() == 2 ? "%s%s%s" : "(%s%s%s)", s_pos.e[s_sel], k_op_s[s_op], s_pos.e[b]);
    s_pos.v[b] = r;
    memcpy(s_pos.e[b], e, T24_EXPR);
    s_pos.alive &= (uint8_t)~(1u << s_sel);
    s_sel = s_op = -1;
    s_msg[0] = 0;
    if (alive_count() == 1) {
        if (r.n == 24 && r.d == 1) {
            s_elapsed_ms += ctx->now_ms - s_run_ms;
            s_run_ms = ctx->now_ms;
            s_won = true;
            if (!s_gave_up) {
                s_streak++;
                if (s_total < 65535) s_total++;
                if (s_streak > s_best) { s_best = s_streak; s_new_best = true; }
                save_stats();
            }
            return APP_REDRAW_PAGE;
        }
        char v[16];
        q_str(r, v, sizeof(v));
        snprintf(s_msg, sizeof(s_msg), "得 %s，不是 24，撤销再试", v);
    }
    redraw_play(ctx->fb);
    return push_area(ctx, play_rect());
}

static app_redraw_t tap_card(app_ctx_t* ctx, int i) {
    if (s_sel < 0 || s_op < 0) {
        const int old = s_sel;
        s_sel = i == s_sel ? -1 : i;
        s_msg[0] = 0;
        // 只重画变了的牌和提示行，推它们的外接矩形。/ Repaint the changed cards and the tip line; push their bounds.
        int top = card_rect(i).y;
        ui_clear_rect_fast(ctx->fb, card_rect(i));
        draw_card(ctx->fb, i);
        if (old >= 0 && old != i) {
            ui_clear_rect_fast(ctx->fb, card_rect(old));
            draw_card(ctx->fb, old);
            if (card_rect(old).y < top) top = card_rect(old).y;
        }
        ui_clear_rect_fast(ctx->fb, msg_rect());
        draw_msg(ctx->fb);
        return push_area(ctx, (EpdRect){ 0, top, AJ_W, OP_Y - top });
    }
    if (i == s_sel) {
        s_op = -1;
        s_sel = -1;
        redraw_play(ctx->fb);
        return push_area(ctx, play_rect());
    }
    return merge(ctx, i);
}

static app_redraw_t tap_op(app_ctx_t* ctx, int k) {
    if (s_sel < 0) {
        snprintf(s_msg, sizeof(s_msg), "先点一张牌");
        ui_clear_rect_fast(ctx->fb, msg_rect());
        draw_msg(ctx->fb);
        return push_area(ctx, msg_rect());
    }
    const int old = s_op;
    s_op = k == s_op ? -1 : k;
    s_msg[0] = 0;
    ui_clear_rect_fast(ctx->fb, msg_rect());
    draw_msg(ctx->fb);
    for (int j = 0; j < OP_COUNT; j++)
        if (j == k || j == old) { ui_clear_rect_fast(ctx->fb, op_rect(j)); draw_op(ctx->fb, j); }
    return push_area(ctx, (EpdRect){ 0, MSG_Y - 6, AJ_W, OP_Y + OP_H - MSG_Y + 6 });
}

static void hint(void) {
    q_t v[4];
    char e[4][T24_EXPR];
    int map[4], n = 0;
    for (int i = 0; i < 4; i++)
        if ((s_pos.alive >> i) & 1) { v[n] = s_pos.v[i]; memcpy(e[n], s_pos.e[i], T24_EXPR); map[n++] = i; }
    t24_step_t st;
    if (n < 2 || !solve(v, e, n, NULL, 0, &st)) {
        snprintf(s_msg, sizeof(s_msg), "这条路走不通，撤销试试");
        return;
    }
    char a[16], b[16];
    q_str(s_pos.v[map[st.a]], a, sizeof(a));
    q_str(s_pos.v[map[st.b]], b, sizeof(b));
    snprintf(s_msg, sizeof(s_msg), "提示：先算 %s %s %s", a, k_op_s[st.op], b);
}

static void answer(int64_t now) {
    t24_pos_t p;
    for (int i = 0; i < 4; i++) {
        p.v[i] = (q_t){ s_card[i], 1 };
        snprintf(p.e[i], T24_EXPR, "%d", s_card[i]);
    }
    char ans[48];
    if (solve(p.v, p.e, 4, ans, sizeof(ans), NULL)) snprintf(s_msg, sizeof(s_msg), "%s = 24", ans);
    else snprintf(s_msg, sizeof(s_msg), "这题无解");
    if (!s_gave_up) {
        s_elapsed_ms += now - s_run_ms;
        s_run_ms = now;
        s_gave_up = true;
        lose_streak();
    }
}

static app_redraw_t t24_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (s_won) {
        if (!ui_rect_hit(s_next_btn, x, y)) return APP_REDRAW_NONE;
        deal(ctx->now_ms);
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_range_btn, x, y)) {
        s_range13 = !s_range13;
        save_stats();
        deal(ctx->now_ms);
        return APP_REDRAW_PAGE;
    }
    for (int i = 0; i < 4; i++)
        if (s_card_r[i].width && ui_rect_hit(s_card_r[i], x, y)) return tap_card(ctx, i);
    for (int k = 0; k < OP_COUNT; k++)
        if (ui_rect_hit(s_op_r[k], x, y)) return tap_op(ctx, k);
    for (int k = 0; k < 5; k++) {
        if (!ui_rect_hit(s_btn[k], x, y)) continue;
        switch (k) {
            case 0:
                if (!s_hist_n) return APP_REDRAW_NONE;
                s_pos = s_hist[--s_hist_n];
                s_sel = s_op = -1;
                s_msg[0] = 0;
                break;
            case 1:
                if (s_pos.alive == 0x0F && s_sel < 0) return APP_REDRAW_NONE;
                reset_pos();
                s_msg[0] = 0;
                break;
            case 2: hint(); break;
            case 3: answer(ctx->now_ms); return APP_REDRAW_PAGE;
            default:
                if (!s_gave_up) lose_streak();
                deal(ctx->now_ms);
                return APP_REDRAW_PAGE;
        }
        redraw_play(ctx->fb);
        return push_area(ctx, play_rect());
    }
    return APP_REDRAW_NONE;
}

// 左键 = 光标上一个（4 张牌 → 4 个运算符，跳过已合并的牌，回绕），右键 = 下一个，中键 = 点它（选牌 / 选运算符 / 和另一张牌合并）；
// 算出后中键 = 下一题。/ Left/right move over the 4 cards then the 4 operators (skipping merged cards, wrapping); middle taps; next puzzle after a win.
static app_redraw_t t24_key(app_ctx_t* ctx, int key) {
    if (key == UI_KEY_2) {
        if (s_won) { deal(ctx->now_ms); return APP_REDRAW_PAGE; }
        if (!s_cur_on || (s_cur < 4 && !((s_pos.alive >> s_cur) & 1))) {
            s_cur_on = true;
            if (s_cur < 4 && !((s_pos.alive >> s_cur) & 1)) {
                for (int n = 0; n < 4; n++) if ((s_pos.alive >> n) & 1) { s_cur = n; break; }
            }
            redraw_play(ctx->fb);
            return push_area(ctx, play_rect());
        }
        return s_cur < 4 ? tap_card(ctx, s_cur) : tap_op(ctx, s_cur - 4);
    }
    if ((key != UI_KEY_1 && key != UI_KEY_3) || s_won) return APP_REDRAW_NONE;
    if (!s_cur_on) s_cur_on = true;
    else {
        for (int n = 0; n < 8; n++) {
            s_cur = (s_cur + (key == UI_KEY_3 ? 1 : 7)) % 8;
            if (s_cur >= 4 || ((s_pos.alive >> s_cur) & 1)) break;
        }
    }
    redraw_play(ctx->fb);
    return push_area(ctx, play_rect());
}

// 每秒局刷计时框（按住屏幕时不刷）。/ Push the clock box once a second (not while a finger is down).
static app_redraw_t t24_tick(app_ctx_t* ctx) {
    if (s_won || s_gave_up || (ctx->touch && ctx->touch->touched)) return APP_REDRAW_NONE;
    const int sec = elapsed_sec(ctx->now_ms);
    if (sec == s_shown_sec) return APP_REDRAW_NONE;
    s_shown_sec = sec;
    ui_clear_rect_fast(ctx->fb, timer_rect());
    draw_timer(ctx->fb, ctx->now_ms);
    s_area = timer_rect();
    return APP_REDRAW_AREA;
}

static EpdRect t24_area(app_ctx_t* ctx) {
    (void)ctx;
    return s_area;
}

static void t24_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    if (!s_started) {
        s_started = true;
        load_stats();
        deal(ctx->now_ms);
    }
    s_run_ms = ctx->now_ms;
    s_shown_sec = elapsed_sec(ctx->now_ms);
}

static void t24_exit(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(true);
    if (!s_won && !s_gave_up) {
        s_elapsed_ms += ctx->now_ms - s_run_ms;
        s_run_ms = ctx->now_ms;
    }
}

const app_desc_t app_ajie_24 = {
    .title = "24 点 Make 24",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .game_keys = true,
    .on_key = t24_key,
    .on_enter = t24_enter,
    .on_exit = t24_exit,
    .render = t24_render,
    .on_gesture = t24_gesture,
    .on_tick = t24_tick,
    .area_hint = t24_area,
};
