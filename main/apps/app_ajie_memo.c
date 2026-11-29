/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 便签：在传书网页“效率”页里写（支持中文），设备上浏览。列表每张卡显示前两行，置顶的在前并带黑底“置顶”签；
 * 点一张看全文，全文页可置顶 / 取消置顶、删除（连点两次）。上下滑翻页。另提供首页小组件 aj_w_memo。
 *
 * AJie sticky notes: written on the transfer page's "效率" tab (Chinese supported), browsed on the device.
 * Each list card shows the first two lines; pinned notes come first with a black "置顶" tag. Tap one for
 * the full text, where it can be pinned / unpinned or deleted (second tap confirms). Swipe up / down to
 * page. Also provides the home widget aj_w_memo.
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区。
 * Frozen: Taps act on release; render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_prefs.h"
#include "ajie_todo.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

#define CARD_H 178
#define CARD_GAP 18
#define LIST_Y (AJ_BODY_TOP + 14)
#define PER_PAGE 5
#define BTN_Y (AJ_H - 60 - 90)

static int s_page;
static int s_open = -1;   ///< 正在看的便签，-1 为列表 / Note being viewed, -1 for the list
static bool s_confirm;
static char s_msg[48];
static EpdRect s_hit_pin, s_hit_del;

static int pages(void) {
    const int n = ajie_memo_count();
    return n ? (n + PER_PAGE - 1) / PER_PAGE : 1;
}

static EpdRect card_rect(int k) {
    return (EpdRect){ AJ_MARGIN, LIST_Y + k * (CARD_H + CARD_GAP), AJ_W - 2 * AJ_MARGIN, CARD_H };
}

// 写下的日期（本地）。/ Local date the note was written.
static void note_date(const aj_memo_t* n, char* out, int len) {
    out[0] = 0;
    if (n->time < 1577836800u) return;
    int64_t t = (int64_t)n->time + (int64_t)ajie_prefs_tz_offset_min() * 60;
    int32_t z = (int32_t)(t / 86400) + 719468;
    const int32_t era = z / 146097, doe = z - era * 146097;
    const int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const int d = (int)(doy - (153 * mp + 2) / 5 + 1), m = (int)(mp < 10 ? mp + 3 : mp - 9);
    snprintf(out, (size_t)len, "%04d-%02d-%02d", (int)(yoe + era * 400 + (m <= 2)), m, d);
}

static int pin_tag(uint8_t* fb, int xr, int y) {
    const int w = aj_text_w(AJ_PX_TINY, "置顶", true) + 20;
    EpdRect tag = { xr - w, y, w, 40 };
    aj_fill(fb, tag, AJ_INK);
    aj_text_t(fb, tag.x + 10, tag.y + 7, AJ_PX_TINY, "置顶", true, 15, 0);
    return w;
}

static void list_render(uint8_t* fb) {
    const int n = ajie_memo_count();
    char right[24];
    snprintf(right, sizeof(right), "%d 张", n);
    aj_header(fb, "便签", true, n ? right : NULL);
    if (s_page >= pages()) s_page = pages() - 1;
    if (!n) {
        EpdRect c = { AJ_MARGIN, LIST_Y + 120, AJ_W - 2 * AJ_MARGIN, 300 };
        aj_card(fb, c);
        aj_icon(fb, AJ_W / 2 - 32, c.y + 40, AJ_ICON_FONT, 64, AJ_INK, AJ_WHITE);
        aj_text_center_t(fb, AJ_W / 2, c.y + 128, AJ_PX_H2, "还没有便签", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, c.y + 190, AJ_PX_SMALL, "在传书网页「效率」里写便签，支持中文", false, AJ_T_INK, 15);
        return;
    }
    const int sh = aj_style() == 0 ? 6 : 0;
    for (int k = 0; k < PER_PAGE; k++) {
        aj_memo_t note;
        if (!ajie_memo_get(s_page * PER_PAGE + k, &note)) break;
        EpdRect c = card_rect(k);
        aj_card(fb, c);
        const int xr = c.x + c.width - sh - 20;
        char date[24];
        note_date(&note, date, sizeof(date));
        int tw = c.width - sh - 48;
        if (note.pinned) pin_tag(fb, xr, c.y + 16);
        if (date[0]) aj_text_t(fb, c.x + 24, c.y + c.height - sh - 42, AJ_PX_TINY, date, false, AJ_T_INK, 15);
        aj_text_wrap_t(fb, c.x + 24, c.y + 18, tw - (note.pinned ? 90 : 0), AJ_PX_BODY, AJ_PX_BODY + 10, note.text, 2, false, AJ_T_INK, 15);
    }
    aj_dots(fb, AJ_W / 2, AJ_H - 30, pages(), s_page);
}

static void detail_render(uint8_t* fb) {
    aj_memo_t note;
    if (!ajie_memo_get(s_open, &note)) { s_open = -1; list_render(fb); return; }
    char date[24];
    note_date(&note, date, sizeof(date));
    aj_header(fb, "便签", true, date[0] ? date : NULL);
    EpdRect c = { AJ_MARGIN, LIST_Y, AJ_W - 2 * AJ_MARGIN, BTN_Y - 30 - LIST_Y };
    aj_card(fb, c);
    const int sh = aj_style() == 0 ? 6 : 0;
    int y = c.y + 24;
    if (note.pinned) { pin_tag(fb, c.x + c.width - sh - 20, y); y += 56; }
    const int lh = AJ_PX_BODY + 14, lines = (c.y + c.height - sh - 20 - y) / lh;
    aj_text_wrap_t(fb, c.x + 26, y, c.width - sh - 52, AJ_PX_BODY, lh, note.text, lines, false, AJ_T_INK, 15);
    const int gap = 20, bw = (AJ_W - 2 * AJ_MARGIN - gap) / 2;
    s_hit_pin = (EpdRect){ AJ_MARGIN, BTN_Y, bw, 90 };
    s_hit_del = (EpdRect){ AJ_MARGIN + bw + gap, BTN_Y, bw, 90 };
    aj_button(fb, s_hit_pin, note.pinned ? "取消置顶" : "置顶", true);
    aj_button(fb, s_hit_del, s_confirm ? "再点一次确认" : "删除", false);
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, BTN_Y - 26, AJ_PX_TINY, s_msg, false, AJ_T_INK, 15);
}

static void notes_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    if (s_open >= 0) detail_render(fb);
    else list_render(fb);
}

static void notes_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    ajie_todo_reload();
    s_open = -1;
    s_confirm = false;
    s_msg[0] = 0;
}

static void notes_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t notes_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int x = ev->x0, y = ev->y0;
    if (s_open >= 0) {
        if (ev->type == UI_GESTURE_SWIPE_R) { s_open = -1; return APP_REDRAW_PAGE; }
        if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
        if (ui_rect_hit(aj_header_back_rect(), x, y)) { s_open = -1; return APP_REDRAW_PAGE; }
        s_msg[0] = 0;
        if (ui_rect_hit(s_hit_pin, x, y)) {
            aj_memo_t note;
            s_confirm = false;
            if (ajie_memo_get(s_open, &note)) {
                // 置顶后顺序会变：跟着这张便签走。/ Pinning reorders the list: follow this note.
                if (!ajie_memo_set_pinned(s_open, !note.pinned)) snprintf(s_msg, sizeof(s_msg), "保存失败");
                else for (int i = 0; i < ajie_memo_count(); i++) {
                    aj_memo_t o;
                    if (ajie_memo_get(i, &o) && o.time == note.time && !strcmp(o.text, note.text)) { s_open = i; break; }
                }
            }
            return APP_REDRAW_PAGE;
        }
        if (ui_rect_hit(s_hit_del, x, y)) {
            if (!s_confirm) { s_confirm = true; return APP_REDRAW_PAGE; }
            s_confirm = false;
            if (ajie_memo_remove(s_open)) s_open = -1;
            else snprintf(s_msg, sizeof(s_msg), "删除失败");
            return APP_REDRAW_PAGE;
        }
        if (s_confirm) { s_confirm = false; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ev->type == UI_GESTURE_SWIPE_U && s_page + 1 < pages()) { s_page++; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_page > 0) { s_page--; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int k = 0; k < PER_PAGE; k++) {
        const int i = s_page * PER_PAGE + k;
        if (i < ajie_memo_count() && ui_rect_hit(card_rect(k), x, y) && ui_rect_hit(card_rect(k), ev->x, ev->y)) {
            s_open = i;
            s_confirm = false;
            return APP_REDRAW_PAGE;
        }
    }
    return APP_REDRAW_NONE;
}

AJ_NAV_KEYS_V(memo, notes_gesture)
AJ_NAV_POWER_V(memo, notes_gesture, pages() > 1 && s_open < 0)

const app_desc_t app_ajie_memo = {
    .nav_keys = true,
    .on_key = memo_key,
    .wants_power_clicks = memo_pwant,
    .on_power_click = memo_pclick,
    .title = "便签 Notes",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = notes_enter,
    .on_exit = notes_exit,
    .render = notes_render,
    .on_gesture = notes_gesture,
};

/* ---- 首页小组件 / Home widget ---- */

void aj_w_memo(uint8_t* fb, EpdRect r) {
    aj_memo_t note;
    const bool any = ajie_memo_get(0, &note);
    aj_text_t(fb, r.x, r.y, AJ_PX_TINY, "便签", true, AJ_T_INK, 15);
    if (!any) {
        aj_text_t(fb, r.x, r.y + 60, AJ_PX_BODY, "还没有便签", false, AJ_T_INK, 15);
        return;
    }
    if (note.pinned) pin_tag(fb, r.x + r.width, r.y - 6);
    const int lh = AJ_PX_BODY + 12, lines = (r.height - 50) / lh;
    aj_text_wrap_t(fb, r.x, r.y + 50, r.width, AJ_PX_BODY, lh, note.text, lines, false, AJ_T_INK, 15);
}
