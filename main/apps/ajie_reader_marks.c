/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读器选词卡片、屏幕键盘与搜索结果的绘制和命中，说明见 ajie_reader_marks.h。
 * Drawing and hit tests for the AJie reader selection card, keyboard and search results; see ajie_reader_marks.h.
 */
#include "ajie_reader_marks.h"

#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "ttf_font.h"
#include "ui_kit.h"

static int shade(void) { return aj_style() == 0 ? 6 : 0; }
static bool hit(EpdRect r, int x, int y) { return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height; }

/* ---- 选词卡片 / Selection card ---- */

#define CARD_H 496

EpdRect aj_rm_card_rect(bool top) {
    return top ? (EpdRect){ 20, 36, AJ_W - 40, CARD_H } : (EpdRect){ 20, AJ_H - 40 - CARD_H, AJ_W - 40, CARD_H };
}

static EpdRect card_button(bool top, int item) {
    const EpdRect c = aj_rm_card_rect(top);
    const int inner = c.width - shade(), pad = 24, gap = 12;
    if (item <= AJ_RM_C_FIND) {
        const int w = (inner - 2 * pad - 3 * gap) / 4;
        return (EpdRect){ c.x + pad + item * (w + gap), c.y + 312, w, 80 };
    }
    const int k = item - AJ_RM_C_LESS, w = (inner - 2 * pad - 2 * gap) / 3;
    return (EpdRect){ c.x + pad + k * (w + gap), c.y + 404, w, 68 };
}

void aj_rm_draw_card(uint8_t* fb, const aj_rm_card_t* c) {
    const EpdRect r = aj_rm_card_rect(c->top);
    aj_fill(fb, (EpdRect){ r.x - 8, r.y - 8, r.width + 16, r.height + 16 }, AJ_WHITE);
    aj_card(fb, r);
    const int sh = shade(), x = r.x + 28, w = r.width - sh - 56;
    // 书里的字用阅读字体（选中文字、释义也可能有生僻字）。/ Book text in the reading font.
    ttf_scope_t scope;
    ttf_scope_begin(&scope, TTF_SLOT_READ);
    int y = aj_text_wrap_t(fb, x, r.y + 22, w, AJ_PX_BODY, 42, c->text ? c->text : "", 2, true, AJ_T_INK, 15);
    if (y < r.y + 22 + 42) y = r.y + 22 + 42;
    y += 6;
    aj_fill(fb, (EpdRect){ x, y, 64, 4 }, AJ_INK);
    y += 18;
    const int info_bottom = r.y + 296;
    if (c->phon && c->phon[0]) {
        char t[112];
        snprintf(t, sizeof(t), "/%s/", c->phon);
        aj_text_fit_t(fb, x, y, w, AJ_PX_TINY, t, false, AJ_T_INK, 15);
        y += AJ_PX_TINY + 12;
    }
    int lines_left = (info_bottom - y - (c->info && c->info[0] ? AJ_PX_TINY + 10 : 0)) / 36;
    if (c->note && c->note[0] && lines_left > 0) {
        char t[300];
        snprintf(t, sizeof(t), "批注：%s", c->note);
        int n = c->mean && c->mean[0] && lines_left > 1 ? 1 : lines_left;
        y = aj_text_wrap_t(fb, x, y, w, AJ_PX_SMALL, 36, t, n, false, AJ_T_INK, 15);
        lines_left -= n;
    }
    if (c->mean && c->mean[0] && lines_left > 0)
        y = aj_text_wrap_t(fb, x, y, w, AJ_PX_SMALL, 36, c->mean, lines_left, false, AJ_T_INK, 15);
    ttf_scope_end(&scope);
    if (c->info && c->info[0]) aj_text_fit_t(fb, x, info_bottom - AJ_PX_TINY - 4, w, AJ_PX_TINY, c->info, true, AJ_T_INK, 15);
    aj_hline(fb, x, r.y + 298, w, AJ_INK);
    const char* labels[AJ_RM_C_COUNT] = {
        c->in_vocab ? "已记生词" : "生词本", c->marked ? "删划线" : "划线", c->marked && c->note && c->note[0] ? "改批注" : "批注", "搜全书",
        c->word ? "少一词" : "少一字", c->word ? "多一词" : "多一字", "关闭",
    };
    for (int i = 0; i < AJ_RM_C_COUNT; ++i) aj_button(fb, card_button(c->top, i), labels[i], i == AJ_RM_C_MARK && !c->marked);
}

int aj_rm_card_hit(int x, int y, bool top, EpdRect* rect) {
    for (int i = 0; i < AJ_RM_C_COUNT; ++i) {
        EpdRect b = card_button(top, i);
        if (hit(b, x, y)) { if (rect) *rect = b; return i; }
    }
    return hit(aj_rm_card_rect(top), x, y) ? -1 : -2;
}

void aj_rm_underline(uint8_t* fb, EpdRect span, int baseline, int px) {
    int gap = px / 7 > 3 ? px / 7 : 3, thick = px >= 48 ? 4 : 3;
    int y = baseline + gap;
    if (y + thick > span.y + span.height + 4) y = span.y + span.height + 4 - thick;
    aj_fill(fb, (EpdRect){ span.x, y, span.width, thick }, AJ_INK);
}

void aj_rm_note_mark(uint8_t* fb, EpdRect span, int baseline, int px) {
    const int s = px / 5 > 7 ? px / 5 : 7;
    aj_fill(fb, (EpdRect){ span.x + span.width - s / 2, baseline - px * 3 / 4 - s / 2, s, s }, AJ_INK);
}

/* ---- 屏幕键盘 / On-screen keyboard ---- */

#define KEY_CHARS 40
#define K_SPACE 40
#define K_BACK 41
#define K_CLEAR 42
#define K_QUICK 43
#define QUICK_N 5
#define K_CANCEL (K_QUICK + QUICK_N)
#define K_DONE (K_CANCEL + 1)
#define K_COUNT (K_DONE + 1)
#define KEY_Y 326
#define KEY_H 92
#define KEY_GAP 14

static const char* keys(aj_rm_input_mode_t mode) {
    return mode == AJ_RM_IN_NOTE ? "1234567890" "qwertyuiop" "asdfghjkl?" "zxcvbnm,.!"
                                 : "1234567890" "qwertyuiop" "asdfghjkl'" "zxcvbnm-.&";
}
static const char* const k_quick[QUICK_N] = { "重要", "金句", "存疑", "待查", "喜欢" };

static EpdRect key_rect(int id, aj_rm_input_mode_t mode) {
    const int left = UI_MARGIN - 8, width = AJ_W - 2 * left;
    if (id < KEY_CHARS) {
        const int w = (width - 9 * 6) / 10;
        return (EpdRect){ left + id % 10 * (w + 6), KEY_Y + id / 10 * (KEY_H + KEY_GAP), w, KEY_H };
    }
    if (id <= K_CLEAR) {
        // 空格占一半，退格与清空各四分之一。/ Space takes half, backspace and clear a quarter each.
        const int y = KEY_Y + 4 * (KEY_H + KEY_GAP), half = (width - 12) / 2, q = (half - 12) / 2;
        if (id == K_SPACE) return (EpdRect){ left, y, half, KEY_H };
        return (EpdRect){ left + half + 12 + (id - K_BACK) * (q + 12), y, q, KEY_H };
    }
    if (id < K_CANCEL) {
        if (mode != AJ_RM_IN_NOTE) return (EpdRect){ 0, 0, 0, 0 };
        const int w = (width - (QUICK_N - 1) * 10) / QUICK_N;
        return (EpdRect){ left + (id - K_QUICK) * (w + 10), KEY_Y + 5 * (KEY_H + KEY_GAP) + 58, w, KEY_H };
    }
    return ui_bar_rect(id - K_CANCEL, 2);
}

EpdRect aj_rm_input_area(void) { return (EpdRect){ 0, 160, AJ_W, KEY_Y - 160 }; }

void aj_rm_draw_input(uint8_t* fb, aj_rm_input_mode_t mode, const char* quote, const char* text, size_t cap) {
    const bool note = mode == AJ_RM_IN_NOTE;
    aj_text_t(fb, UI_MARGIN, 28, AJ_PX_H2, note ? "写批注" : "全书搜索", true, AJ_T_INK, 15);
    aj_rule_deco(fb, UI_MARGIN, 84, 120);
    if (note && quote && quote[0]) {
        ttf_scope_t scope;
        ttf_scope_begin(&scope, TTF_SLOT_READ);
        char q[200];
        snprintf(q, sizeof(q), "「%s」", quote);
        aj_text_fit_t(fb, UI_MARGIN, 104, AJ_W - 2 * UI_MARGIN, AJ_PX_TINY, q, false, AJ_T_INK, 15);
        ttf_scope_end(&scope);
    } else if (!note) aj_text_fit_t(fb, UI_MARGIN, 104, AJ_W - 2 * UI_MARGIN, AJ_PX_TINY,
                                    "英文、数字；中文请在正文长按选词后点“搜全书”", false, AJ_T_INK, 15);
    // 输入框：显示末尾放得下的部分，后面跟光标。/ Field: the tail that fits, followed by a cursor.
    EpdRect field = { UI_MARGIN - 8, 160, AJ_W - 2 * (UI_MARGIN - 8), 96 };
    aj_card(fb, field);
    const int sh = shade(), fw = field.width - sh - 48;
    char shown[AJ_W];
    snprintf(shown, sizeof(shown), "%s_", text ? text : "");
    const char* tail = shown;
    ttf_scope_t scope;
    ttf_scope_begin(&scope, TTF_SLOT_READ);
    while (*tail && aj_text_w(AJ_PX_BODY, tail, false) > fw) {
        ++tail;
        while ((*tail & 0xc0) == 0x80) ++tail;
    }
    aj_text_t(fb, field.x + 24, field.y + (field.height - sh - AJ_PX_BODY) / 2 - 4, AJ_PX_BODY, tail, false, AJ_T_INK, 15);
    ttf_scope_end(&scope);
    char count[48];
    snprintf(count, sizeof(count), "%u/%u", (unsigned)(text ? strlen(text) : 0), (unsigned)(cap ? cap - 1 : 0));
    aj_text_right_t(fb, AJ_W - UI_MARGIN, 270, AJ_PX_TINY, count, false, AJ_T_INK, 15);
    const char* k = keys(mode);
    for (int i = 0; i < KEY_CHARS; ++i) {
        char label[2] = { k[i], 0 };
        aj_button(fb, key_rect(i, mode), label, false);
    }
    aj_button(fb, key_rect(K_SPACE, mode), "空格", false);
    aj_button(fb, key_rect(K_BACK, mode), "退格", false);
    aj_button(fb, key_rect(K_CLEAR, mode), "清空", false);
    if (note) {
        aj_group_title(fb, UI_MARGIN - 8, KEY_Y + 5 * (KEY_H + KEY_GAP) + 6, 200, "常用批注");
        for (int i = 0; i < QUICK_N; ++i) aj_button(fb, key_rect(K_QUICK + i, mode), k_quick[i], false);
    }
    aj_button(fb, key_rect(K_CANCEL, mode), "取消", false);
    aj_button(fb, key_rect(K_DONE, mode), note ? "保存" : "搜索", true);
}

int aj_rm_input_hit(int x, int y, aj_rm_input_mode_t mode, EpdRect* rect) {
    for (int i = 0; i < K_COUNT; ++i) {
        EpdRect r = key_rect(i, mode);
        if (r.width && hit(r, x, y)) { if (rect) *rect = r; return i; }
    }
    return -1;
}

static void append(char* buf, size_t cap, const char* s) {
    size_t n = strlen(buf), k = strlen(s);
    if (n + k < cap) memcpy(buf + n, s, k + 1);
}

int aj_rm_input_apply(int id, aj_rm_input_mode_t mode, char* buf, size_t cap) {
    size_t n = strlen(buf);
    if (id >= 0 && id < KEY_CHARS) { char c[2] = { keys(mode)[id], 0 }; append(buf, cap, c); return AJ_RM_IN_EDIT; }
    if (id == K_SPACE) { if (n && buf[n - 1] != ' ') append(buf, cap, " "); return AJ_RM_IN_EDIT; }
    if (id == K_BACK) {
        if (!n) return AJ_RM_IN_NONE;
        do --n; while (n && ((unsigned char)buf[n] & 0xc0) == 0x80);
        buf[n] = 0;
        return AJ_RM_IN_EDIT;
    }
    if (id == K_CLEAR) { if (!n) return AJ_RM_IN_NONE; buf[0] = 0; return AJ_RM_IN_EDIT; }
    if (id >= K_QUICK && id < K_CANCEL) {
        if (mode != AJ_RM_IN_NOTE) return AJ_RM_IN_NONE;
        if (n && buf[n - 1] != ' ') append(buf, cap, " ");
        append(buf, cap, k_quick[id - K_QUICK]);
        return AJ_RM_IN_EDIT;
    }
    if (id == K_CANCEL) return AJ_RM_IN_CANCEL;
    if (id == K_DONE) return AJ_RM_IN_DONE;
    return AJ_RM_IN_NONE;
}

/* ---- 搜索结果 / Search results ---- */

#define FIND_TOP 188

EpdRect aj_rm_find_row_rect(int row) {
    const int span = UI_BAR_TOP - 10 - FIND_TOP;
    const int y0 = FIND_TOP + row * span / AJ_RM_FIND_ROWS, y1 = FIND_TOP + (row + 1) * span / AJ_RM_FIND_ROWS;
    return (EpdRect){ UI_MARGIN, y0, AJ_W - 2 * UI_MARGIN, y1 - y0 - 6 };
}
EpdRect aj_rm_find_status_rect(void) { return (EpdRect){ 0, 96, AJ_W, FIND_TOP - 96 }; }
EpdRect aj_rm_find_edit_rect(void) { return (EpdRect){ AJ_W - UI_MARGIN - 132, 18, 132, 64 }; }

// 上下文：前面截到命中不晚于行宽四分之一处，命中下面划线。/ Context: trim the front so the match starts within the
// first quarter of the row, and underline the match.
static void draw_context(uint8_t* fb, int x, int y, int w, const char* ctx, int pre, int len) {
    const int px = AJ_PX_SMALL;
    int start = 0;
    char head[AJ_W];
    for (;;) {
        int k = pre - start;
        if (k <= 0 || k >= (int)sizeof(head)) break;
        memcpy(head, ctx + start, (size_t)k);
        head[k] = 0;
        if (aj_text_w(px, head, false) <= w / 4) break;
        ++start;
        while (((unsigned char)ctx[start] & 0xc0) == 0x80) ++start;
    }
    const char* s = ctx + start;
    const int k = pre - start;
    int x0 = x;
    if (k > 0) {
        memcpy(head, s, (size_t)k);
        head[k] = 0;
        x0 += aj_text_w(px, head, false);
    }
    char m[200];
    int ml = len < (int)sizeof(m) - 1 ? len : (int)sizeof(m) - 1;
    memcpy(m, ctx + pre, (size_t)ml);
    m[ml] = 0;
    int mw = aj_text_w(px, m, false);
    aj_text_fit_t(fb, x, y, w, px, s, false, AJ_T_INK, 15);
    if (x0 < x + w) {
        if (x0 + mw > x + w) mw = x + w - x0;
        aj_fill(fb, (EpdRect){ x0, y + px + 6, mw, 3 }, AJ_INK);
    }
}

void aj_rm_draw_find(uint8_t* fb, const aj_rm_find_t* f, aj_rm_find_row_fn row_fn, void* user) {
    char t[160];
    ttf_scope_t scope;
    ttf_scope_begin(&scope, TTF_SLOT_READ);
    snprintf(t, sizeof(t), "搜索「%s」", f->query ? f->query : "");
    aj_text_fit_t(fb, UI_MARGIN, 26, aj_rm_find_edit_rect().x - UI_MARGIN - 16, AJ_PX_H2, t, true, AJ_T_INK, 15);
    ttf_scope_end(&scope);
    aj_button(fb, aj_rm_find_edit_rect(), "改词", false);
    const EpdRect st = aj_rm_find_status_rect();
    const int pages = f->count ? 1 + (f->count - 1) / AJ_RM_FIND_ROWS : 1;
    if (f->running) snprintf(t, sizeof(t), "正在搜索 第 %d/%d 章 · 找到 %d 处", f->scanned, f->chapters, f->count);
    else if (!f->count) snprintf(t, sizeof(t), "全书 %d 章都没有找到", f->chapters);
    else snprintf(t, sizeof(t), "找到 %d 处%s · %d/%d", f->count, f->truncated ? "（太多，只列前面的）" : "", f->leaf + 1, pages);
    aj_text_fit_t(fb, UI_MARGIN, st.y + 12, AJ_W - 2 * UI_MARGIN, AJ_PX_TINY, t, true, AJ_T_INK, 15);
    // 进度条：方框加实心已扫部分。/ Progress: a frame with the scanned part filled.
    EpdRect bar = { UI_MARGIN, st.y + 54, AJ_W - 2 * UI_MARGIN, 18 };
    aj_fill(fb, bar, AJ_INK);
    aj_fill(fb, (EpdRect){ bar.x + 3, bar.y + 3, bar.width - 6, bar.height - 6 }, AJ_WHITE);
    const int done = f->chapters ? (bar.width - 6) * (f->running ? f->scanned : f->chapters) / f->chapters : bar.width - 6;
    aj_fill(fb, (EpdRect){ bar.x + 3, bar.y + 3, done, bar.height - 6 }, AJ_INK);
    if (f->failed) {
        snprintf(t, sizeof(t), "%d 章读取失败", f->failed);
        aj_text_right_t(fb, AJ_W - UI_MARGIN, st.y + 12, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    }
    if (!f->count && !f->running) {
        aj_hatch(fb, (EpdRect){ UI_MARGIN, 420, AJ_W - 2 * UI_MARGIN, 24 }, 12, 3);
        aj_text_center_t(fb, AJ_W / 2, 480, AJ_PX_BODY, "换个词试试", false, AJ_T_INK, 15);
    }
    char chap[120];
    ttf_scope_begin(&scope, TTF_SLOT_READ);
    for (int r = 0; r < AJ_RM_FIND_ROWS; ++r) {
        const int i = f->leaf * AJ_RM_FIND_ROWS + r;
        if (i >= f->count) break;
        const char* ctx = "";
        int pre = 0, len = 0;
        chap[0] = 0;
        row_fn(i, chap, sizeof(chap), &ctx, &pre, &len, user);
        EpdRect rr = aj_rm_find_row_rect(r);
        aj_hline(fb, rr.x, rr.y + rr.height + 2, rr.width, AJ_LINE);
        const int ty = rr.y + (rr.height - AJ_PX_TINY - 10 - AJ_PX_SMALL) / 2 - 4;
        aj_text_fit_t(fb, rr.x + 8, ty, rr.width - 16, AJ_PX_TINY, chap, true, AJ_T_INK, 15);
        draw_context(fb, rr.x + 8, ty + AJ_PX_TINY + 10, rr.width - 16, ctx, pre, len);
    }
    ttf_scope_end(&scope);
    static const char* const nav[] = { "上一页", NULL, "下一页" };
    for (int i = 0; i < 3; ++i) aj_button(fb, ui_bar_rect(i, 3), i == 1 ? (f->running ? "停止" : "返回阅读") : nav[i], i == 1 && f->running);
}
