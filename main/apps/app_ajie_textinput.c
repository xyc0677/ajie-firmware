/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 共用文字输入页，见 ajie_textinput.h。布局（684x1216）：输入框 → 拼音行 → 候选条（6 个字 + 翻页箭头）→ 10x4 字母键 →
 * 中/英、退格、完成。方块风格，纯黑白，每个键 >= 88 px 命中区（按钮外扩）。
 *
 * Shared text input page, see ajie_textinput.h. Layout (684x1216): text field, pinyin line, candidate bar (6 hanzi plus
 * paging arrows), a 10x4 letter grid, then Chinese/English, backspace and done. Blocks style, pure black and white.
 */
#include "ajie_textinput.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_ime.h"
#include "ajie_life.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define TI_BYTES 96          // 文本缓冲 / Text buffer
#define CAND_PER_PAGE 6
#define KB_Y 480
#define KEY_H 96
#define KEY_GAP 12
#define FIELD_H 104
#define PY_H 44
#define CAND_H 88

static char s_title[32];
static char s_hint[96];
static char s_text[TI_BYTES];
static int s_max_chars = 16;
static int s_max_bytes;  // 0 = 不限 / no cap
static bool s_allow_empty = true;
static ajie_textinput_done_fn s_done;
static bool s_zh;
static bool s_caps;
static int s_page;  // 候选页 / Candidate page
static bool s_had_py;  // 上次重绘时拼音串是否非空 / Whether the pinyin buffer was non-empty at the last redraw
static char s_lab[40][8];
static const char* s_labp[40];
static EpdRect s_key_r[40], s_act_r[3], s_cand_r[CAND_PER_PAGE], s_prev_r, s_next_r;
static const char* const k_rows = "1234567890qwertyuiopasdfghjkl-#zxcvbnm_ ";

/* ---- UTF-8 工具 / UTF-8 helpers ---- */

static int char_count(const char* s) {
    int n = 0;
    for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}

static void delete_last_char(void) {
    size_t n = strlen(s_text);
    if (!n) return;
    while (n && ((unsigned char)s_text[n - 1] & 0xC0) == 0x80) n--;
    if (n) n--;
    s_text[n] = 0;
}

static bool append_utf8(const char* u) {
    const size_t n = strlen(s_text), m = strlen(u);
    if (n + m >= sizeof(s_text) || char_count(s_text) + char_count(u) > s_max_chars) return false;
    if (s_max_bytes > 0 && (int)(n + m) > s_max_bytes) return false;
    memcpy(s_text + n, u, m + 1);
    return true;
}

/* ---- 打开 / Open ---- */

void ajie_textinput_open(app_ctx_t* ctx, const char* title, const char* hint, const char* initial, int max_chars,
                         int max_bytes, bool allow_empty, ajie_textinput_done_fn done) {
    snprintf(s_title, sizeof(s_title), "%s", title ? title : "输入");
    snprintf(s_hint, sizeof(s_hint), "%s", hint ? hint : "");
    snprintf(s_text, sizeof(s_text), "%s", initial ? initial : "");
    s_max_chars = max_chars > 0 ? (max_chars > TI_BYTES / 3 ? TI_BYTES / 3 : max_chars) : 16;
    s_max_bytes = max_bytes > 0 ? max_bytes : 0;
    while (char_count(s_text) > s_max_chars || (s_max_bytes > 0 && (int)strlen(s_text) > s_max_bytes)) delete_last_char();
    s_allow_empty = allow_empty;
    s_done = done;
    s_zh = ajie_prefs_ime_zh();
    s_caps = s_text[0] == 0;
    s_page = 0;
    s_had_py = false;
    ajie_ime_reset();
    if (ctx) ctx->request_app = &app_ajie_textinput;
}

/* ---- 绘制 / Drawing ---- */

static EpdRect field_rect(void) { return (EpdRect){ AJ_MARGIN, AJ_BODY_TOP + 24, AJ_W - 2 * AJ_MARGIN, FIELD_H }; }
static int py_y(void) { return AJ_BODY_TOP + 24 + FIELD_H + 8; }
static int cand_y(void) { return py_y() + PY_H + 4; }
static EpdRect top_area(void) { return (EpdRect){ 0, AJ_BODY_TOP + 12, AJ_W, cand_y() + CAND_H - (AJ_BODY_TOP + 12) + 10 }; }

static void draw_top(uint8_t* fb) {
    const EpdRect f = field_rect();
    aj_card(fb, f);
    // 文本太宽就缩字号。/ Shrink the text when it is too wide.
    int px = AJ_PX_H2;
    const int room = f.width - 140;
    while (px > AJ_PX_SMALL && aj_text_w(px, s_text, true) > room) px -= 2;
    const int w = aj_text_w(px, s_text, true);
    aj_text_t(fb, f.x + 28, f.y + (f.height - px) / 2 - 3, px, s_text, true, AJ_T_INK, 15);
    aj_fill(fb, (EpdRect){ f.x + 32 + w, f.y + (f.height - px) / 2 - 2, 5, px + 4 }, AJ_INK);  // 光标 / cursor
    char n[16];
    snprintf(n, sizeof(n), "%d/%d", char_count(s_text), s_max_chars);
    aj_text_right_t(fb, f.x + f.width - 24, f.y + f.height - 34, AJ_PX_TINY, n, false, AJ_T_INK, 15);

    // 拼音行与候选条（只有中文模式）。/ Pinyin line and candidate bar (Chinese mode only).
    s_prev_r = s_next_r = (EpdRect){ 0 };
    for (int i = 0; i < CAND_PER_PAGE; i++) s_cand_r[i] = (EpdRect){ 0 };
    if (!s_zh) {
        aj_text_t(fb, AJ_MARGIN, py_y() + 4, AJ_PX_SMALL, s_hint[0] ? s_hint : "点下面的「英文」键，切换到拼音输入", false, AJ_T_INK, 15);
        return;
    }
    const char* py = ajie_ime_pinyin();
    if (py[0]) aj_text_t(fb, AJ_MARGIN, py_y() + 4, AJ_PX_BODY, py, true, AJ_T_INK, 15);
    else aj_text_t(fb, AJ_MARGIN, py_y() + 4, AJ_PX_SMALL, s_hint[0] ? s_hint : "输入拼音，点字上屏；空格选第一个", false, AJ_T_INK, 15);
    const int total = ajie_ime_count();
    const int pages = (total + CAND_PER_PAGE - 1) / CAND_PER_PAGE;
    if (s_page >= pages) s_page = pages ? pages - 1 : 0;
    const int arrow_w = 56, gap = 6;
    const int cw = (AJ_W - 2 * AJ_MARGIN - 2 * arrow_w - 2 * gap - (CAND_PER_PAGE - 1) * 4) / CAND_PER_PAGE;
    int x = AJ_MARGIN;
    const int y = cand_y();
    s_prev_r = (EpdRect){ x, y, arrow_w, CAND_H };
    if (total > CAND_PER_PAGE) {
        aj_round_stroke(fb, s_prev_r, 0, 2, AJ_INK);
        aj_text_center_t(fb, s_prev_r.x + arrow_w / 2, y + (CAND_H - AJ_PX_H2) / 2 - 3, AJ_PX_H2, "<", true, s_page > 0 ? AJ_T_INK : 15, 15);
    }
    x += arrow_w + gap;
    for (int i = 0; i < CAND_PER_PAGE; i++) {
        const int idx = s_page * CAND_PER_PAGE + i;
        EpdRect r = { x + i * (cw + 4), y, cw, CAND_H };
        if (idx < total) {
            char b[8];
            ajie_ime_get(idx, b);
            s_cand_r[i] = r;
            aj_round_stroke(fb, r, 0, 2, AJ_INK);
            aj_text_center_t(fb, r.x + cw / 2, y + (CAND_H - AJ_PX_H2) / 2 - 3, AJ_PX_H2, b, true, AJ_T_INK, 15);
        }
    }
    x += CAND_PER_PAGE * (cw + 4) - 4 + gap;
    s_next_r = (EpdRect){ x, y, arrow_w, CAND_H };
    if (total > CAND_PER_PAGE) {
        aj_round_stroke(fb, s_next_r, 0, 2, AJ_INK);
        aj_text_center_t(fb, s_next_r.x + arrow_w / 2, y + (CAND_H - AJ_PX_H2) / 2 - 3, AJ_PX_H2, ">", true, s_page + 1 < pages ? AJ_T_INK : 15, 15);
    }
}

static void labels(void) {
    for (int i = 0; i < 40; i++) {
        const char c = k_rows[i];
        if (c == '#') snprintf(s_lab[i], sizeof(s_lab[i]), "%s", s_zh ? "，" : (s_caps ? "小写" : "大写"));
        else if (c == ' ') snprintf(s_lab[i], sizeof(s_lab[i]), "%s", s_zh && ajie_ime_pinyin_len() ? "选一" : "空格");
        else snprintf(s_lab[i], sizeof(s_lab[i]), "%c", (!s_zh && s_caps && isalpha((unsigned char)c)) ? toupper((unsigned char)c) : c);
        s_labp[i] = s_lab[i];
    }
}

static void render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, s_title, true, NULL);
    draw_top(fb);
    labels();
    const int gap = 8, kw = (AJ_W - 2 * AJ_MARGIN + 16 - 9 * gap) / 10;
    for (int i = 0; i < 40; i++) {
        EpdRect k = { AJ_MARGIN - 8 + (i % 10) * (kw + gap), KB_Y + (i / 10) * (KEY_H + KEY_GAP), kw, KEY_H };
        s_key_r[i] = k;
        aj_round_stroke(fb, k, 0, 2, AJ_INK);
        const int px = strlen(s_lab[i]) > 3 ? AJ_PX_TINY - 4 : AJ_PX_BODY;
        aj_text_center_t(fb, k.x + kw / 2, k.y + (KEY_H - px) / 2 - 3, px, s_lab[i], strlen(s_lab[i]) <= 3, AJ_T_INK, 15);
    }
    static char mode_label[8];
    snprintf(mode_label, sizeof(mode_label), "%s", s_zh ? "拼音" : "英文");
    static const char* act[3];
    act[0] = mode_label;
    act[1] = "退格";
    act[2] = "完成";
    aj_keypad(fb, (EpdRect){ AJ_MARGIN, KB_Y + 4 * (KEY_H + KEY_GAP) + 16, AJ_W - 2 * AJ_MARGIN, 110 }, 3, 1, act, 4u, s_act_r);
}

/* ---- 手势 / Gestures ---- */

static void finish(app_ctx_t* ctx, bool ok) {
    ajie_textinput_done_fn cb = s_done;
    s_done = NULL;
    ajie_ime_reset();
    if (cb) {
        if (ok) cb(s_text, true); else cb(NULL, false);
    }
    ctx->request_return = true;
}

static app_redraw_t on_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { finish(ctx, false); return APP_REDRAW_NONE; }
    static const char* const act[3] = { "拼音", "退格", "完成" };
    const int a = aj_keypad_hit(s_act_r, act, 3, ev->x0, ev->y0);
    bool top_changed = false;
    if (a == 0) {  // 中/英 / mode
        s_zh = !s_zh;
        ajie_prefs_set_ime_zh(s_zh);
        ajie_ime_reset();
        s_page = 0;
        return APP_REDRAW_PAGE;
    } else if (a == 1) {  // 退格：先删拼音，再删已上屏的文字。/ Backspace: pinyin first, then committed text.
        if (s_zh && ajie_ime_backspace()) { s_page = 0; top_changed = true; }
        else { delete_last_char(); top_changed = true; }
    } else if (a == 2) {  // 完成 / Done
        if (s_zh && ajie_ime_pinyin_len()) {  // 把没选完的拼音当英文字母留下？不：先清掉，避免误存拼音。/ Drop the unfinished pinyin rather than commit it.
            ajie_ime_reset();
        }
        size_t n = strlen(s_text);
        while (n && s_text[n - 1] == ' ') s_text[--n] = 0;
        if (!n && !s_allow_empty) return APP_REDRAW_NONE;
        finish(ctx, true);
        return APP_REDRAW_NONE;
    } else {
        // 候选与翻页。/ Candidates and paging.
        if (s_zh) {
            if (s_prev_r.width && ui_rect_hit(s_prev_r, ev->x0, ev->y0)) {
                if (s_page > 0) { s_page--; top_changed = true; } else return APP_REDRAW_NONE;
            } else if (s_next_r.width && ui_rect_hit(s_next_r, ev->x0, ev->y0)) {
                const int pages = (ajie_ime_count() + CAND_PER_PAGE - 1) / CAND_PER_PAGE;
                if (s_page + 1 < pages) { s_page++; top_changed = true; } else return APP_REDRAW_NONE;
            } else {
                for (int i = 0; i < CAND_PER_PAGE; i++) {
                    if (s_cand_r[i].width && ui_rect_hit(s_cand_r[i], ev->x0, ev->y0)) {
                        char u[8];
                        if (ajie_ime_pick(s_page * CAND_PER_PAGE + i, u) > 0) append_utf8(u);
                        s_page = 0;
                        top_changed = true;
                        break;
                    }
                }
            }
        }
        if (!top_changed) {
            const int k = aj_keypad_hit(s_key_r, s_labp, 40, ev->x0, ev->y0);
            if (k < 0) return APP_REDRAW_NONE;
            const char c = k_rows[k];
            if (s_zh) {
                if (c >= 'a' && c <= 'z') { if (ajie_ime_push(c)) { s_page = 0; top_changed = true; } }
                else if (c == ' ') {
                    if (ajie_ime_pinyin_len()) {  // 空格：选第一个候选。/ Space picks the first candidate.
                        char u[8];
                        if (ajie_ime_pick(0, u) > 0) append_utf8(u);
                        s_page = 0;
                        top_changed = true;
                    } else { if (append_utf8(" ")) top_changed = true; }
                } else if (c >= '1' && c <= '6' && ajie_ime_pinyin_len()) {  // 数字选候选 / digits pick a candidate
                    char u[8];
                    if (ajie_ime_pick(s_page * CAND_PER_PAGE + (c - '1'), u) > 0) { append_utf8(u); s_page = 0; top_changed = true; }
                } else if (c == '#') { if (append_utf8("，")) top_changed = true; }
                else if (c == '-') { if (append_utf8("－")) top_changed = true; }
                else if (append_utf8((char[]){ c, 0 })) top_changed = true;
            } else {
                if (c == '#') { s_caps = !s_caps; return APP_REDRAW_PAGE; }
                if (c == ' ' && (!s_text[0] || s_text[strlen(s_text) - 1] == ' ')) return APP_REDRAW_NONE;
                const char out = (s_caps && isalpha((unsigned char)c)) ? (char)toupper((unsigned char)c) : c;
                if (append_utf8((char[]){ out, 0 })) {
                    top_changed = true;
                    if (s_caps && char_count(s_text) == 1 && isalpha((unsigned char)c)) { s_caps = false; return APP_REDRAW_PAGE; }
                }
            }
        }
    }
    if (!top_changed) return APP_REDRAW_NONE;
    // 空格键的标签随拼音串变化（“选一”/“空格”），所以拼音串空/非空切换时整页重画。
    // The space key's label follows the pinyin buffer ("pick 1" / "space"), so redraw the page when it flips between empty and not.
    const bool has_py = s_zh && ajie_ime_pinyin_len() > 0;
    if (has_py != s_had_py) { s_had_py = has_py; return APP_REDRAW_PAGE; }
    ui_clear_rect_fast(ctx->fb, top_area());
    draw_top(ctx->fb);
    return APP_REDRAW_AREA;
}

static EpdRect area_hint(app_ctx_t* ctx) { (void)ctx; return top_area(); }
static void ti_enter(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(false); }
static void ti_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); ajie_ime_reset(); }

const app_desc_t app_ajie_textinput = {
    .title = "输入 Input",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = ti_enter,
    .on_exit = ti_exit,
    .render = render,
    .on_gesture = on_gesture,
    .area_hint = area_hint,
};
