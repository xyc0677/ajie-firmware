/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 计算状态机移植自 CrossMux（MIT 许可）的 CalculatorState。
 * The calculator state machine is ported from CrossMux (MIT License) CalculatorState.
 *
 * AJie 计算器：+ − × ÷、百分号、正负号、小数点、退格、连续运算（按输入顺序逐步算，不分先后级）、AC / C。
 * 输入最多 12 位有效数字，结果按 %.12g 显示；除以零显示“错误”。顶部大号显示区，下面 4×5 键盘。
 * 加减后的百分号按左数取百分比（200 + 10% = 220），其余情况除以 100。
 *
 * AJie calculator: + − × ÷, percent, sign, decimal point, backspace, chained operations (evaluated
 * left to right as entered, no precedence) and AC / C. Input takes up to 12 significant digits and
 * results show as %.12g; dividing by zero shows "错误". A big display on top, a 4x5 keypad below.
 * Percent after + or − takes that percent of the left operand (200 + 10% = 220); otherwise it divides by 100.
 *
 * 冻结：C 只清当前输入，AC 全清；右滑不返回，返回用页头箭头；render 只画图并记命中区。
 * Frozen: C clears the current entry only and AC clears everything; swiping right does not go back,
 * use the header arrow; render paints and records hit areas only.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

typedef enum {
    CK_0 = 0, CK_1, CK_2, CK_3, CK_4, CK_5, CK_6, CK_7, CK_8, CK_9,
    CK_DOT, CK_ADD, CK_SUB, CK_MUL, CK_DIV, CK_PCT, CK_NEG, CK_BACK, CK_CLEAR, CK_EQ,
} calc_key_t;

typedef enum { OP_NONE = 0, OP_ADD, OP_SUB, OP_MUL, OP_DIV } calc_op_t;

#define CALC_DIGITS 12
#define CALC_NUM 32
#define CALC_EXPR 80

typedef struct {
    double acc;
    calc_op_t pending;
    bool entering, just_eval, pct, error;
    char input[CALC_NUM], left[CALC_NUM], pct_label[CALC_NUM + 2];
    // 算式里运算符用 ASCII：+ - * /，绘制时换成 + − × ÷。/ Operators stay ASCII (+ - * /) and become + − × ÷ when drawn.
    char expr[CALC_EXPR];
} calc_t;

/* ---- 状态机 / State machine ---- */

static void calc_reset(calc_t* c) {
    memset(c, 0, sizeof(*c));
    strcpy(c->input, "0");
}

static int sig_digits(const char* s) {
    int n = 0;
    bool sig = false;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') continue;
        if (*s != '0') sig = true;
        if (sig) n++;
    }
    return n;
}

static bool fmt_num(double v, char* out, size_t n) {
    if (!isfinite(v)) return false;
    if (v == 0.0) v = 0.0;  // 去掉 -0 / Drop negative zero
    const int w = snprintf(out, n, "%.12g", v);
    return w > 0 && (size_t)w < n;
}

static const char* op_text(calc_op_t op) {
    static const char* const k[5] = { "", "+", "-", "*", "/" };
    return k[op];
}

static void calc_error(calc_t* c) {
    calc_reset(c);
    c->error = true;
}

static void calc_expr(calc_t* c, bool eq) {
    if (c->pending == OP_NONE) {
        if (!eq) c->expr[0] = 0;
        return;
    }
    const char* right = c->pct ? c->pct_label : c->input;
    if (c->entering) snprintf(c->expr, sizeof(c->expr), "%s %s %s%s", c->left, op_text(c->pending), right, eq ? " =" : "");
    else snprintf(c->expr, sizeof(c->expr), "%s %s", c->left, op_text(c->pending));
}

static bool calc_set_value(calc_t* c, double v) {
    if (!fmt_num(v, c->input, sizeof(c->input))) {
        calc_error(c);
        return false;
    }
    c->entering = true;
    return true;
}

static bool calc_apply(calc_t* c, double right) {
    double v = c->acc;
    switch (c->pending) {
        case OP_NONE: v = right; break;
        case OP_ADD: v += right; break;
        case OP_SUB: v -= right; break;
        case OP_MUL: v *= right; break;
        case OP_DIV:
            if (right == 0.0) {
                calc_error(c);
                return false;
            }
            v /= right;
            break;
    }
    if (!calc_set_value(c, v)) return false;
    c->acc = v;
    return true;
}

static double calc_input(const calc_t* c) { return strtod(c->input, NULL); }

static void calc_digit(calc_t* c, char d) {
    if (c->error || c->just_eval) calc_reset(c);
    if (c->pct) {
        c->entering = false;
        c->pct = false;
    }
    if (!c->entering) {
        c->input[0] = d;
        c->input[1] = 0;
        c->entering = true;
    } else if (!strcmp(c->input, "0")) {
        c->input[0] = d;
    } else if (!strcmp(c->input, "-0")) {
        c->input[1] = d;
    } else {
        const size_t n = strlen(c->input);
        if (sig_digits(c->input) >= CALC_DIGITS || n + 1 >= CALC_NUM) return;
        c->input[n] = d;
        c->input[n + 1] = 0;
    }
    calc_expr(c, false);
}

static void calc_dot(calc_t* c) {
    if (c->error || c->just_eval) calc_reset(c);
    if (c->pct) {
        c->entering = false;
        c->pct = false;
    }
    if (!c->entering) {
        strcpy(c->input, "0.");
        c->entering = true;
    } else if (!strchr(c->input, '.')) {
        const size_t n = strlen(c->input);
        if (n + 1 >= CALC_NUM) return;
        c->input[n] = '.';
        c->input[n + 1] = 0;
    }
    calc_expr(c, false);
}

static void calc_op(calc_t* c, calc_op_t op) {
    if (c->error) return;
    c->just_eval = false;
    if (c->pending != OP_NONE) {
        if (!c->entering) {
            // 连按运算符只换符号。/ Pressing operators in a row only swaps the symbol.
            c->pending = op;
            calc_expr(c, false);
            return;
        }
        if (!calc_apply(c, calc_input(c))) return;
    } else {
        c->acc = calc_input(c);
    }
    if (!fmt_num(c->acc, c->left, sizeof(c->left))) {
        calc_error(c);
        return;
    }
    c->pending = op;
    c->entering = false;
    c->pct = false;
    calc_expr(c, false);
}

static void calc_eq(calc_t* c) {
    if (c->error || c->pending == OP_NONE || !c->entering) return;
    calc_expr(c, true);
    if (!calc_apply(c, calc_input(c))) return;
    c->pending = OP_NONE;
    c->entering = false;
    c->just_eval = true;
    c->pct = false;
}

static void calc_pct(calc_t* c) {
    if (c->error || (c->pending != OP_NONE && !c->entering)) return;
    c->just_eval = false;
    c->entering = true;
    snprintf(c->pct_label, sizeof(c->pct_label), "%s%%", c->input);
    const double raw = calc_input(c);
    const bool rel = c->pending == OP_ADD || c->pending == OP_SUB;
    if (!calc_set_value(c, rel ? c->acc * raw / 100.0 : raw / 100.0)) return;
    c->pct = true;
    calc_expr(c, false);
}

static void calc_neg(calc_t* c) {
    if (c->error) return;
    if (c->just_eval) {
        c->just_eval = false;
        c->entering = true;
    }
    if (!c->entering) {
        strcpy(c->input, "0");
        c->entering = true;
    }
    c->pct = false;
    const size_t n = strlen(c->input);
    if (c->input[0] == '-') memmove(c->input, c->input + 1, n);
    else if (n + 1 < CALC_NUM) {
        memmove(c->input + 1, c->input, n + 1);
        c->input[0] = '-';
    }
    calc_expr(c, false);
}

static void calc_back(calc_t* c) {
    if (c->error || c->just_eval) {
        calc_reset(c);
        return;
    }
    if (!c->entering) return;
    c->pct = false;
    const size_t n = strlen(c->input);
    if (n <= 1 || (n == 2 && c->input[0] == '-')) strcpy(c->input, "0");
    else c->input[n - 1] = 0;
    calc_expr(c, false);
}

// 键上显示 C（有输入可清）还是 AC。/ Whether the clear key shows C (an entry to clear) or AC.
static bool calc_shows_c(const calc_t* c) {
    return !c->error && !c->just_eval && c->entering && strcmp(c->input, "0") != 0;
}

static void calc_clear(calc_t* c) {
    if (!calc_shows_c(c)) {
        calc_reset(c);
        return;
    }
    // C：只清当前输入，留着左数和运算符。/ C: clear the entry only, keeping the left operand and operator.
    strcpy(c->input, "0");
    c->pct = false;
    if (c->pending == OP_NONE) c->entering = false;
    calc_expr(c, false);
}

static void calc_press(calc_t* c, calc_key_t k) {
    if (k <= CK_9) calc_digit(c, (char)('0' + k));
    else switch (k) {
        case CK_DOT: calc_dot(c); break;
        case CK_ADD: calc_op(c, OP_ADD); break;
        case CK_SUB: calc_op(c, OP_SUB); break;
        case CK_MUL: calc_op(c, OP_MUL); break;
        case CK_DIV: calc_op(c, OP_DIV); break;
        case CK_PCT: calc_pct(c); break;
        case CK_NEG: calc_neg(c); break;
        case CK_BACK: calc_back(c); break;
        case CK_CLEAR: calc_clear(c); break;
        case CK_EQ: calc_eq(c); break;
        default: break;
    }
}

/* ---- 页面 / Page ---- */

static calc_t s_c;
static bool s_started;
static EpdRect s_key_rect[20];

// 键盘 4×5，按行排。/ The 4x5 keypad, row by row.
static const calc_key_t k_grid[20] = {
    CK_CLEAR, CK_NEG, CK_PCT, CK_DIV,
    CK_7, CK_8, CK_9, CK_MUL,
    CK_4, CK_5, CK_6, CK_SUB,
    CK_1, CK_2, CK_3, CK_ADD,
    CK_0, CK_DOT, CK_BACK, CK_EQ,
};

#define DISP_Y (AJ_BODY_TOP + 12)
#define DISP_H 272
#define KEY_GAP 14
#define KEY_Y (DISP_Y + DISP_H + 22)
#define KEY_H ((AJ_H - 18 - KEY_Y - 4 * KEY_GAP) / 5)
#define KEY_W ((AJ_W - 2 * AJ_MARGIN - 3 * KEY_GAP) / 4)

/* ---- 绘制 / Drawing ---- */

// 内置字体没有 ÷，用横线加两点画出来。/ The built-in font lacks ÷; draw it as a bar and two dots.
static int div_w(int px) { return px * 62 / 100; }

static void draw_div(uint8_t* fb, int x, int y_top, int px, uint8_t ink) {
    const int w = div_w(px), cy = y_top + px * 58 / 100, t = px / 12 < 2 ? 2 : px / 12, d = px / 9 < 3 ? 3 : px / 9;
    aj_fill(fb, (EpdRect){ x + w / 8, cy - t / 2, w * 3 / 4, t }, ink);
    aj_round_fill(fb, (EpdRect){ x + w / 2 - d / 2, cy - t / 2 - d - px / 8, d, d }, d / 2, ink);
    aj_round_fill(fb, (EpdRect){ x + w / 2 - d / 2, cy + t - t / 2 + px / 8, d, d }, d / 2, ink);
}

// 把 ASCII 运算符换成显示字符；"/" 单独画。/ Map ASCII operators to display glyphs; "/" is drawn separately.
static const char* glyph_of(char ch) {
    switch (ch) {
        case '*': return "×";
        case '-': return "−";
        default: return NULL;
    }
}

// 按段走：普通字符整段交给字体（UTF-8 不拆开），运算符单独处理；draw 为假时只量宽。
// Walk in runs: plain text goes to the font as a whole run (UTF-8 kept intact), operators are handled
// one by one; with draw false it only measures.
static int calc_text_run(uint8_t* fb, int x, int y_top, int px, const char* s, bool bold, int tone, int bg, bool draw) {
    const int x0 = x;
    char run[CALC_EXPR];
    while (*s) {
        if (*s == '/' || glyph_of(*s)) {
            if (*s == '/') {
                if (draw) draw_div(fb, x, y_top, px, tone ? AJ_WHITE : AJ_INK);
                x += div_w(px);
            } else {
                if (draw) aj_text_t(fb, x, y_top, px, glyph_of(*s), bold, tone, bg);
                x += aj_text_w(px, glyph_of(*s), bold);
            }
            s++;
            continue;
        }
        size_t n = 0;
        while (s[n] && s[n] != '/' && !glyph_of(s[n]) && n + 1 < sizeof(run)) n++;
        memcpy(run, s, n);
        run[n] = 0;
        if (draw) aj_text_t(fb, x, y_top, px, run, bold, tone, bg);
        x += aj_text_w(px, run, bold);
        s += n;
    }
    return x - x0;
}

static int calc_text_w(const char* s, int px, bool bold) { return calc_text_run(NULL, 0, 0, px, s, bold, 0, 0, false); }

static void calc_text(uint8_t* fb, int x, int y_top, int px, const char* s, bool bold, int tone, int bg) {
    calc_text_run(fb, x, y_top, px, s, bold, tone, bg, true);
}

// 退格键：左尖的标签形，里面一个叉。/ Backspace key: a left-pointing tag with a cross inside.
static void draw_backspace(uint8_t* fb, int cx, int cy, uint8_t ink, uint8_t bg) {
    const int w = 64, h = 44, x0 = cx - w / 2, tip = h / 2;
    for (int dy = -h / 2; dy <= h / 2; dy++) {
        const int ady = dy < 0 ? -dy : dy;
        aj_fill(fb, (EpdRect){ x0 + ady, cy + dy, w - ady, 1 }, ink);
        const int in = 5;
        if (ady <= h / 2 - in) aj_fill(fb, (EpdRect){ x0 + ady + in + 2, cy + dy, w - ady - 2 * in - 2, 1 }, bg);
    }
    const int xc = x0 + tip + (w - tip) / 2 - 2;
    for (int k = -10; k <= 10; k++) {
        aj_fill(fb, (EpdRect){ xc + k - 2, cy + k - 2, 4, 4 }, ink);
        aj_fill(fb, (EpdRect){ xc - k - 2, cy + k - 2, 4, 4 }, ink);
    }
}

static void calc_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "计算器", true, NULL);

    EpdRect d = { AJ_MARGIN, DISP_Y, AJ_W - 2 * AJ_MARGIN, DISP_H };
    aj_card(fb, d);
    const int sh = aj_style() == 0 ? 6 : 0, xr = d.x + d.width - sh - 30, maxw = d.width - sh - 60;
    if (s_c.expr[0]) {
        int px = AJ_PX_BODY + 4;
        while (px > AJ_PX_TINY && calc_text_w(s_c.expr, px, false) > maxw) px -= 2;
        calc_text(fb, xr - calc_text_w(s_c.expr, px, false), d.y + 28, px, s_c.expr, false, AJ_T_INK, 15);
    }
    const char* shown = s_c.error ? "错误" : s_c.input;
    int px = 120;
    while (px > 48 && calc_text_w(shown, px, true) > maxw) px -= 4;
    calc_text(fb, xr - calc_text_w(shown, px, true), d.y + d.height - sh - px - 34, px, shown, true, AJ_T_INK, 15);

    for (int k = 0; k < 20; k++) {
        const calc_key_t key = k_grid[k];
        EpdRect r = { AJ_MARGIN + (k % 4) * (KEY_W + KEY_GAP), KEY_Y + (k / 4) * (KEY_H + KEY_GAP), KEY_W, KEY_H };
        s_key_rect[k] = r;
        // 等待右数时亮出当前运算符；等号常亮。/ Highlight the pending operator while waiting; = is always dark.
        const bool op_key = key >= CK_ADD && key <= CK_DIV;
        const bool dark = key == CK_EQ || (op_key && s_c.pending == (calc_op_t)(key - CK_ADD + 1) && !s_c.entering);
        aj_button(fb, r, "", dark);
        const int cx = r.x + (r.width - sh) / 2, cy = r.y + (r.height - sh) / 2;
        const int tone = dark ? 15 : AJ_T_INK, bg = dark ? 0 : 15;
        if (key == CK_BACK) {
            draw_backspace(fb, cx, cy, dark ? AJ_WHITE : AJ_INK, dark ? AJ_INK : AJ_WHITE);
            continue;
        }
        char lab[8];
        int lpx = 60;
        switch (key) {
            case CK_CLEAR: snprintf(lab, sizeof(lab), "%s", calc_shows_c(&s_c) ? "C" : "AC"); lpx = 48; break;
            case CK_NEG: snprintf(lab, sizeof(lab), "±"); break;
            case CK_PCT: snprintf(lab, sizeof(lab), "%%"); lpx = 52; break;
            case CK_DIV: snprintf(lab, sizeof(lab), "/"); lpx = 72; break;
            case CK_MUL: snprintf(lab, sizeof(lab), "*"); lpx = 72; break;
            case CK_SUB: snprintf(lab, sizeof(lab), "-"); lpx = 72; break;
            case CK_ADD: snprintf(lab, sizeof(lab), "+"); lpx = 72; break;
            case CK_EQ: snprintf(lab, sizeof(lab), "="); lpx = 72; break;
            case CK_DOT: snprintf(lab, sizeof(lab), "."); lpx = 72; break;
            default: snprintf(lab, sizeof(lab), "%d", (int)key); break;
        }
        calc_text(fb, cx - calc_text_w(lab, lpx, true) / 2, cy - lpx / 2 - 6, lpx, lab, true, tone, bg);
    }
}

static app_redraw_t calc_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int k = 0; k < 20; k++)
        if (ui_rect_hit(s_key_rect[k], x, y)) {
            calc_press(&s_c, k_grid[k]);
            return APP_REDRAW_PAGE;
        }
    return APP_REDRAW_NONE;
}

static void calc_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_started) {
        s_started = true;
        calc_reset(&s_c);
    }
}

static void calc_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

const app_desc_t app_ajie_calculator = {
    .title = "计算器 Calculator",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = calc_enter,
    .on_exit = calc_exit,
    .render = calc_render,
    .on_gesture = calc_gesture,
};
