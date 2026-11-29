/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 待办清单：方块勾选框的列表，点一行勾选 / 取消；长按一行出“删除”；底部“新增”打开屏幕键盘
 * （英文、数字、符号；中文在传书网页“效率”页里编辑，那里还能排序、改截止日期）；“清除已完成”要连点两次。
 * 上下滑翻页。另提供首页小组件 aj_w_todo。数据见 ajie_todo.h。
 * 版式参考墨水屏阅读器上常见的清单插件：大行高、粗勾选框、已完成划线，不用灰色。
 *
 * AJie to-do list: rows with square check boxes; tap a row to tick / untick; long-press a row for
 * "删除"; "新增" opens an on-screen keyboard (English, digits, symbols; Chinese is edited on the
 * transfer page's "效率" tab, which also reorders and sets due dates); "清除已完成" needs a second tap.
 * Swipe up / down to page. Also provides the home widget aj_w_todo. Data in ajie_todo.h.
 * Layout follows common e-reader checklist plugins: tall rows, bold boxes, finished items struck through, no gray.
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区。
 * Frozen: Taps act on release; render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_todo.h"
#include "ajie_textinput.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

#define ROW_H 106
#define LIST_Y (AJ_BODY_TOP + 14)
#define ROWS 8
#define BTN_Y (AJ_H - 60 - 90)

typedef enum { V_LIST = 0, V_KEYS } view_t;

static view_t s_view;
static int s_page;
static int s_sel = -1;          ///< 长按选中、显示删除的行 / Row long-pressed to show delete
static bool s_confirm_clear;
static char s_msg[64];
static EpdRect s_hit_add, s_hit_clear, s_hit_del;

// 键盘。/ Keyboard.
static char s_text[AJ_TODO_TEXT];
static int s_kb_mode;  // 0 小写 1 大写 2 符号 / lower, upper, symbols

static int pages(void) {
    const int n = ajie_todo_count();
    return n ? (n + ROWS - 1) / ROWS : 1;
}

static void today_str(char* out, int n) {
    int y, mo, d, wd, h, mi;
    if (aj_local_time(&y, &mo, &d, &wd, &h, &mi)) snprintf(out, (size_t)n, "%04d-%02d-%02d", y, mo, d);
    else out[0] = 0;
}

// 截止日的短写法：今天 / 逾期 / MM-DD。/ Short due label: today / overdue / MM-DD.
static void due_label(const aj_todo_t* t, const char* today, char* out, int n) {
    out[0] = 0;
    if (!t->due[0]) return;
    if (today[0] && !strcmp(t->due, today)) snprintf(out, (size_t)n, "今天");
    else if (today[0] && !t->done && strcmp(t->due, today) < 0) snprintf(out, (size_t)n, "逾期 %s", t->due + 5);
    else snprintf(out, (size_t)n, "%s", t->due + 5);
}

// 方块勾选框。/ Square check box.
static void check_box(uint8_t* fb, int x, int y, int sz, bool on) {
    EpdRect b = { x, y, sz, sz };
    if (on) {
        aj_fill(fb, b, AJ_INK);
        aj_icon(fb, x + (sz - 40) / 2, y + (sz - 40) / 2, AJ_ICON_CHECK, 40, AJ_WHITE, AJ_INK);
    } else {
        aj_fill(fb, b, AJ_WHITE);
        aj_round_stroke(fb, b, 0, 4, AJ_INK);
    }
}

/* ---- 列表 / List ---- */

static void list_render(uint8_t* fb) {
    const int n = ajie_todo_count();
    char right[32];
    snprintf(right, sizeof(right), "%d 项未完成", ajie_todo_open_count());
    aj_header(fb, "待办", true, n ? right : NULL);
    if (s_page >= pages()) s_page = pages() - 1;
    char today[12];
    today_str(today, sizeof(today));
    s_hit_del = (EpdRect){ 0 };
    if (!n) {
        EpdRect c = { AJ_MARGIN, LIST_Y + 120, AJ_W - 2 * AJ_MARGIN, 300 };
        aj_card(fb, c);
        aj_icon(fb, AJ_W / 2 - 32, c.y + 40, AJ_ICON_CHECK, 64, AJ_INK, AJ_WHITE);
        aj_text_center_t(fb, AJ_W / 2, c.y + 128, AJ_PX_H2, "还没有待办", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, c.y + 190, AJ_PX_SMALL, "点下方「新增」，或在传书网页「效率」里编辑", false, AJ_T_INK, 15);
    } else {
        const int first = s_page * ROWS, cnt = n - first < ROWS ? n - first : ROWS;
        EpdRect card = { AJ_MARGIN, LIST_Y, AJ_W - 2 * AJ_MARGIN, cnt * ROW_H };
        aj_card(fb, card);
        const int sh = aj_style() == 0 ? 6 : 0;
        for (int k = 0; k < cnt; k++) {
            aj_todo_t t;
            if (!ajie_todo_get(first + k, &t)) break;
            const int ry = card.y + k * ROW_H;
            check_box(fb, card.x + 22, ry + (ROW_H - 52) / 2, 52, t.done);
            char due[24];
            due_label(&t, today, due, sizeof(due));
            const int xr = card.x + card.width - sh - 22;
            int tw = xr - (card.x + 96);
            if (first + k == s_sel) {
                s_hit_del = (EpdRect){ xr - 120, ry + (ROW_H - 64) / 2, 120, 64 };
                aj_fill(fb, s_hit_del, AJ_INK);
                aj_text_center_t(fb, s_hit_del.x + 60, s_hit_del.y + 14, AJ_PX_SMALL, "删除", true, 15, 0);
                tw -= 136;
            } else if (due[0]) {
                const int dw = aj_text_w(AJ_PX_TINY, due, true);
                const bool late = !strncmp(due, "逾期", 6) || !strcmp(due, "今天");
                if (late) {
                    EpdRect tag = { xr - dw - 16, ry + (ROW_H - 40) / 2, dw + 16, 40 };
                    aj_fill(fb, tag, AJ_INK);
                    aj_text_t(fb, tag.x + 8, tag.y + 7, AJ_PX_TINY, due, true, 15, 0);
                } else aj_text_right_t(fb, xr, ry + (ROW_H - AJ_PX_TINY) / 2 - 2, AJ_PX_TINY, due, true, AJ_T_INK, 15);
                tw -= dw + 28;
            }
            // 一行放得下居中，放不下折两行。/ One line centered, else wrap to two.
            const bool one = aj_text_w(AJ_PX_BODY, t.text, false) <= tw;
            const int ty = one ? ry + (ROW_H - AJ_PX_BODY) / 2 - 4 : ry + 12;
            aj_text_wrap_t(fb, card.x + 96, ty, tw, AJ_PX_BODY, AJ_PX_BODY + 8, t.text, 2, false, AJ_T_INK, 15);
            if (t.done) {
                // 已完成：第一行中间划一道粗线。/ Done: a bold strike through the first line.
                const int w1 = one ? aj_text_w(AJ_PX_BODY, t.text, false) : tw;
                aj_fill(fb, (EpdRect){ card.x + 92, ty + AJ_PX_BODY / 2 + 2, w1 + 8, 3 }, AJ_INK);
            }
            if (k < cnt - 1) aj_fill(fb, (EpdRect){ card.x + 22, ry + ROW_H - 1, card.width - sh - 44, 2 }, AJ_LINE);
        }
    }
    const int gap = 20, bw = (AJ_W - 2 * AJ_MARGIN - gap) / 2;
    s_hit_add = (EpdRect){ AJ_MARGIN, BTN_Y, bw, 90 };
    s_hit_clear = (EpdRect){ AJ_MARGIN + bw + gap, BTN_Y, bw, 90 };
    aj_button(fb, s_hit_add, "新增", true);
    aj_button(fb, s_hit_clear, s_confirm_clear ? "再点一次确认" : "清除已完成", false);
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, BTN_Y - 44, AJ_PX_SMALL, s_msg, false, AJ_T_INK, 15);
    aj_dots(fb, AJ_W / 2, AJ_H - 30, pages(), s_page);
}

static int row_at(int x, int y) {
    (void)x;
    const int n = ajie_todo_count(), first = s_page * ROWS;
    if (y < LIST_Y) return -1;
    const int k = (y - LIST_Y) / ROW_H;
    if (k >= ROWS || first + k >= n) return -1;
    return first + k;
}

/* ---- 键盘 / Keyboard ---- */

static const char* kb_chars(void) {
    static const char* const keys[3] = {
        "1234567890" "qwertyuiop" "asdfghjkl-" "zxcvbnm,.?",
        "1234567890" "QWERTYUIOP" "ASDFGHJKL-" "ZXCVBNM,.?",
        "!@#$%&*()+" "=:;\"'/\\_~^" "[]{}<>|`,." "1234567890",
    };
    return keys[s_kb_mode];
}

static EpdRect key_rect(int id) {
    if (id < 40) {
        const int g = 6, w = (AJ_W - 2 * AJ_MARGIN - 9 * g) / 10;
        return (EpdRect){ AJ_MARGIN + (id % 10) * (w + g), 470 + (id / 10) * 96, w, 84 };
    }
    // 40 大小写 41 符号 42 空格 43 退格；44 取消 45 保存。/ 40 case, 41 symbols, 42 space, 43 backspace; 44 cancel, 45 save.
    if (id < 44) {
        static const int xs[4] = { 0, 1, 2, 4 }, ws[4] = { 1, 1, 2, 1 };
        const int g = 10, u = (AJ_W - 2 * AJ_MARGIN - 4 * g) / 5;
        const int i = id - 40;
        return (EpdRect){ AJ_MARGIN + xs[i] * (u + g), 470 + 4 * 96, ws[i] * u + (ws[i] - 1) * g, 84 };
    }
    const int g = 20, w = (AJ_W - 2 * AJ_MARGIN - g) / 2;
    return (EpdRect){ AJ_MARGIN + (id - 44) * (w + g), BTN_Y, w, 90 };
}

static void keys_render(uint8_t* fb) {
    aj_header(fb, "新增待办", true, NULL);
    EpdRect field = { AJ_MARGIN, AJ_BODY_TOP + 30, AJ_W - 2 * AJ_MARGIN, 150 };
    aj_card(fb, field);
    if (s_text[0]) {
        // 太长只显示末尾两行。/ When long, show only the last two lines' worth.
        const char* tail = s_text;
        while (*tail && aj_text_w(AJ_PX_BODY, tail, false) > 2 * (field.width - 60)) tail++;
        aj_text_wrap_t(fb, field.x + 24, field.y + 24, field.width - 60, AJ_PX_BODY, AJ_PX_BODY + 14, tail, 2, false, AJ_T_INK, 15);
    } else {
        aj_text_t(fb, field.x + 24, field.y + 24, AJ_PX_BODY, "输入待办内容", false, AJ_T_INK, 15);
    }
    char cnt[96];
    snprintf(cnt, sizeof(cnt), "%u / %d 字节 · 中文请在传书网页输入", (unsigned)strlen(s_text), AJ_TODO_TEXT - 1);
    aj_text_t(fb, AJ_MARGIN, field.y + field.height + 22, AJ_PX_TINY, cnt, false, AJ_T_INK, 15);
    const char* k = kb_chars();
    for (int i = 0; i < 40; i++) {
        const char l[2] = { k[i], 0 };
        aj_button(fb, key_rect(i), l, false);
    }
    aj_button(fb, key_rect(40), s_kb_mode == 1 ? "abc" : "ABC", s_kb_mode == 1);
    aj_button(fb, key_rect(41), s_kb_mode == 2 ? "字母" : "#+=", s_kb_mode == 2);
    aj_button(fb, key_rect(42), "空格", false);
    aj_button(fb, key_rect(43), "退格", false);
    aj_button(fb, key_rect(44), "取消", false);
    aj_button(fb, key_rect(45), "保存", true);
}

// 输入页回来：保存待办并跳到最后一页。/ Back from the input page: save the item and jump to the last page.
static void todo_add_done(const char* text, bool ok) {
    if (!ok || !text || !text[0]) return;
    ajie_todo_reload();
    if (ajie_todo_add(text)) { ajie_toast_set("已添加"); s_page = pages() - 1; }
    else ajie_toast_set("保存失败（待办已满，或没有 TF 卡）");
}

static app_redraw_t keys_tap(app_ctx_t* ctx, int x, int y) {
    (void)ctx;
    int id = -1;
    for (int i = 0; i < 46; i++) if (ui_rect_hit(key_rect(i), x, y)) { id = i; break; }
    if (id < 0) return APP_REDRAW_NONE;
    size_t len = strlen(s_text);
    if (id < 40 || id == 42) {
        const char ch = id == 42 ? ' ' : kb_chars()[id];
        if ((unsigned char)ch < 0x80 && len + 1 < sizeof(s_text)) { s_text[len] = ch; s_text[len + 1] = 0; }
        return APP_REDRAW_PAGE;
    }
    if (id == 40) s_kb_mode = s_kb_mode == 1 ? 0 : 1;
    else if (id == 41) s_kb_mode = s_kb_mode == 2 ? 0 : 2;
    else if (id == 43) { if (len) s_text[len - 1] = 0; }
    else if (id == 44) s_view = V_LIST;
    else if (id == 45) {
        // 去掉首尾空格再存。/ Trim before saving.
        char* p = s_text;
        while (*p == ' ') p++;
        size_t n = strlen(p);
        while (n && p[n - 1] == ' ') p[--n] = 0;
        if (!*p) { s_view = V_LIST; return APP_REDRAW_PAGE; }
        if (ajie_todo_add(p)) {
            s_view = V_LIST;
            s_page = pages() - 1;
            snprintf(s_msg, sizeof(s_msg), "已添加");
        } else snprintf(s_msg, sizeof(s_msg), "保存失败（最多 %d 条，无卡时容量更小）", AJ_TODO_MAX);
        if (s_view == V_KEYS) s_view = V_LIST;
    }
    return APP_REDRAW_PAGE;
}

/* ---- 页面 / Page ---- */

static void todo_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    if (s_view == V_KEYS) keys_render(fb);
    else list_render(fb);
}

static void todo_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    ajie_todo_reload();
    s_view = V_LIST;
    s_sel = -1;
    s_confirm_clear = false;
    s_msg[0] = 0;
}

static void todo_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t todo_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int x = ev->x0, y = ev->y0;
    if (s_view == V_KEYS) {
        if (ev->type == UI_GESTURE_TAP && ui_rect_hit(aj_header_back_rect(), x, y)) { s_view = V_LIST; return APP_REDRAW_PAGE; }
        return ev->type == UI_GESTURE_TAP ? keys_tap(ctx, x, y) : APP_REDRAW_NONE;
    }
    if (ev->type == UI_GESTURE_SWIPE_U && s_page + 1 < pages()) { s_page++; s_sel = -1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_page > 0) { s_page--; s_sel = -1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type == UI_GESTURE_LONG_PRESS) {
        const int r = row_at(x, y);
        if (r >= 0) { s_sel = r; s_confirm_clear = false; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    s_msg[0] = 0;
    if (s_hit_del.height && ui_rect_hit(s_hit_del, x, y)) {
        if (!ajie_todo_remove(s_sel)) snprintf(s_msg, sizeof(s_msg), "删除失败");
        s_sel = -1;
        return APP_REDRAW_PAGE;
    }
    if (s_sel >= 0) { s_sel = -1; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_hit_add, x, y)) {  // 共用输入页：支持拼音输入中文。/ The shared input page: pinyin input for Chinese.
        s_confirm_clear = false;
        ajie_textinput_open(ctx, "新增待办", "输入待办内容", "", 40, AJ_TODO_TEXT - 1, false, todo_add_done);
        return APP_REDRAW_NONE;
    }
    if (ui_rect_hit(s_hit_clear, x, y)) {
        if (!s_confirm_clear) { s_confirm_clear = true; return APP_REDRAW_PAGE; }
        s_confirm_clear = false;
        snprintf(s_msg, sizeof(s_msg), "已清除 %d 项", ajie_todo_clear_done());
        return APP_REDRAW_PAGE;
    }
    s_confirm_clear = false;
    const int r = row_at(x, y);
    if (r >= 0 && !ajie_todo_toggle(r)) snprintf(s_msg, sizeof(s_msg), "保存失败");
    return r >= 0 || s_msg[0] ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
}

AJ_NAV_KEYS_V(todo, todo_gesture)
AJ_NAV_POWER_V(todo, todo_gesture, pages() > 1 && s_view == V_LIST)

const app_desc_t app_ajie_todo = {
    .nav_keys = true,
    .on_key = todo_key,
    .wants_power_clicks = todo_pwant,
    .on_power_click = todo_pclick,
    .title = "待办 To-do",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = todo_enter,
    .on_exit = todo_exit,
    .render = todo_render,
    .on_gesture = todo_gesture,
};

/* ---- 首页小组件 / Home widget ---- */

void aj_w_todo(uint8_t* fb, EpdRect r) {
    const int open = ajie_todo_open_count();
    char head[48];
    if (open) snprintf(head, sizeof(head), "待办 · %d 项未完成", open);
    else snprintf(head, sizeof(head), "待办");
    aj_text_t(fb, r.x, r.y, AJ_PX_TINY, head, true, AJ_T_INK, 15);
    if (!open) {
        aj_text_t(fb, r.x, r.y + 60, AJ_PX_BODY, ajie_todo_count() ? "全部完成" : "还没有待办", false, AJ_T_INK, 15);
        return;
    }
    char today[12];
    today_str(today, sizeof(today));
    const int line = 62, max = (r.height - 44) / line;
    int y = r.y + 46, shown = 0;
    for (int i = 0; i < ajie_todo_count() && shown < max; i++) {
        aj_todo_t t;
        if (!ajie_todo_get(i, &t) || t.done) continue;
        check_box(fb, r.x, y + 4, 40, false);
        char due[24];
        due_label(&t, today, due, sizeof(due));
        int tw = r.width - 60;
        if (due[0]) {
            aj_text_right_t(fb, r.x + r.width, y + 8, AJ_PX_TINY, due, true, AJ_T_INK, 15);
            tw -= aj_text_w(AJ_PX_TINY, due, true) + 16;
        }
        aj_text_fit_t(fb, r.x + 60, y + 4, tw, AJ_PX_BODY, t.text, false, AJ_T_INK, 15);
        y += line;
        shown++;
    }
}
