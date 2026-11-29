/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 记账本：本月支出、分类占比（方块条，实心 / 斜纹交替区分，不用灰色）、最近记录；“记一笔”用数字键盘
 * 和预设分类快速录入（日期可前后调）；“全部记录”按月翻看，点一笔可删除。备注与批量录入、CSV 导出在传书网页
 * 「生活」里。数据在 TF 卡 /sdcard/.ajie/ledger.csv。
 *
 * AJie ledger: this month's spending, category shares (block bars alternating solid / hatched, no gray)
 * and recent entries; "add" records one with a number pad and preset categories (date adjustable);
 * "all entries" pages through a month and deletes on tap. Notes, bulk entry and CSV export live on the
 * transfer page's "life" tab. Data is /sdcard/.ajie/ledger.csv.
 *
 * 冻结：render 只画图并记命中区。/ Frozen: render paints and records hit areas only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_ledger.h"
#include "ajie_life.h"
#include "ajie_lunar.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

typedef enum { V_MAIN = 0, V_ADD, V_LIST } view_t;

#define LIST_PER 9

static view_t s_view;
static int s_y, s_m;                 // 查看的月份 / Month shown
static int s_page, s_pick = -1;      // 全部记录的页与选中 / List page and selection
static EpdRect s_prev, s_next, s_all, s_add, s_del;
static EpdRect s_rows[LIST_PER];
static uint32_t s_row_id[LIST_PER];
// 记一笔 / Add form
static char s_amt[16];
static int s_cat, s_day_off;
static EpdRect s_cats[AJ_LEDGER_CATS], s_dprev, s_dnext;
static EpdRect s_keys[16];
static char s_note[64];
static const char* const k_keys[16] = {
    "7", "8", "9", "退格", "4", "5", "6", "清零", "1", "2", "3", "取消", "0", "00", ".", "保存",
};

static void money(int64_t cents, char* out, size_t cap) {
    char d[24];
    snprintf(d, sizeof(d), "%lld", (long long)(cents / 100));
    char g[32];
    size_t o = 0, n = strlen(d);
    for (size_t i = 0; i < n && o + 2 < sizeof(g); i++) {
        if (i && (n - i) % 3 == 0) g[o++] = ',';
        g[o++] = d[i];
    }
    g[o] = 0;
    snprintf(out, cap, "%.28s.%02u", g, (unsigned)((cents < 0 ? -cents : cents) % 100));
}

static bool today_ymd(int* y, int* m, int* d) {
    int wd, h, mi;
    return aj_local_time(y, m, d, &wd, &h, &mi);
}

static void month_bar(uint8_t* fb, int top) {
    char t[24];
    snprintf(t, sizeof(t), "%d 年 %d 月", s_y, s_m);
    s_prev = (EpdRect){ AJ_MARGIN, top, 96, 72 };
    s_next = (EpdRect){ AJ_W - AJ_MARGIN - 96, top, 96, 72 };
    aj_button(fb, s_prev, "<", false);
    aj_button(fb, s_next, ">", false);
    aj_text_center_t(fb, AJ_W / 2, top + 14, AJ_PX_H2, t, true, AJ_T_INK, 15);
}

static void render_main(uint8_t* fb) {
    aj_header(fb, "记账本", true, NULL);
    if (!ajie_ledger_ready()) {
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 60, AJ_PX_H2, "记账需要 TF 卡", true, AJ_T_INK, 15);
        return;
    }
    int top = AJ_BODY_TOP + 10;
    month_bar(fb, top);
    int64_t sums[AJ_LEDGER_CATS];
    int n;
    const int64_t total = ajie_ledger_month(s_y, s_m, sums, &n);
    EpdRect c = { AJ_MARGIN, top + 92, AJ_W - 2 * AJ_MARGIN, 176 };
    aj_card(fb, c);
    char t[80], m[32];
    money(total, m, sizeof(m));
    aj_text_t(fb, c.x + 26, c.y + 18, AJ_PX_TINY, "本月支出", false, AJ_T_INK, 15);
    snprintf(t, sizeof(t), "¥%s", m);
    aj_text_t(fb, c.x + 26, c.y + 50, 72, t, true, AJ_T_INK, 15);
    // 日均按已过天数（本月）或整月天数。/ Daily average over elapsed days (this month) or the whole month.
    int ty, tm, td;
    const int first = ajie_days_from_civil(s_y, s_m, 1);
    const int next = s_m == 12 ? ajie_days_from_civil(s_y + 1, 1, 1) : ajie_days_from_civil(s_y, s_m + 1, 1);
    int days = next - first;
    if (today_ymd(&ty, &tm, &td) && ty == s_y && tm == s_m) days = td;
    money(days ? total / days : 0, m, sizeof(m));
    snprintf(t, sizeof(t), "共 %d 笔 · 日均 ¥%s", n, m);
    aj_text_t(fb, c.x + 26, c.y + 128, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    // 分类条：从多到少，最多 6 类。/ Category bars, largest first, up to 6.
    int y = c.y + c.height + 20;
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, "分类") + 10;
    int order[AJ_LEDGER_CATS];
    for (int i = 0; i < AJ_LEDGER_CATS; i++) order[i] = i;
    for (int i = 0; i < AJ_LEDGER_CATS; i++)
        for (int j = i + 1; j < AJ_LEDGER_CATS; j++)
            if (sums[order[j]] > sums[order[i]]) { int k = order[i]; order[i] = order[j]; order[j] = k; }
    const int bx = AJ_MARGIN + 90, bwmax = AJ_W - AJ_MARGIN - 200 - bx;
    int shown = 0;
    for (int i = 0; i < AJ_LEDGER_CATS && shown < 6; i++) {
        const int k = order[i];
        if (!sums[k]) break;
        aj_text_t(fb, AJ_MARGIN, y + 6, AJ_PX_SMALL, ajie_ledger_cat_name(k), true, AJ_T_INK, 15);
        const int w = (int)(sums[k] * bwmax / (sums[order[0]] ? sums[order[0]] : 1));
        aj_block_bar(fb, (EpdRect){ bx, y + 6, w < 6 ? 6 : w, 34 }, shown % 2 == 1);
        money(sums[k], m, sizeof(m));
        snprintf(t, sizeof(t), "%s %d%%", m, total ? (int)(sums[k] * 100 / total) : 0);
        aj_text_right_t(fb, AJ_W - AJ_MARGIN, y + 8, AJ_PX_TINY, t, false, AJ_T_INK, 15);
        y += 52;
        shown++;
    }
    if (!shown) { aj_text_t(fb, AJ_MARGIN, y + 6, AJ_PX_SMALL, "这个月还没有记录", false, AJ_T_INK, 15); y += 52; }
    // 最近记录。/ Recent entries.
    y += 10;
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, "最近") + 6;
    for (int i = 0; i < 4 && y + 60 < AJ_H - 130; i++) {
        aj_ledger_item_t it;
        if (!ajie_ledger_at(i, &it)) break;
        int yy, mm, dd;
        ajie_civil_from_days(it.day, &yy, &mm, &dd);
        snprintf(t, sizeof(t), "%02d-%02d  %s", mm, dd, ajie_ledger_cat_name(it.cat));
        aj_text_t(fb, AJ_MARGIN, y + 12, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
        money(it.cents, m, sizeof(m));
        const int aw = aj_text_w(AJ_PX_BODY, m, true);
        aj_text_right_t(fb, AJ_W - AJ_MARGIN, y + 10, AJ_PX_BODY, m, true, AJ_T_INK, 15);
        const int nx = AJ_MARGIN + aj_text_w(AJ_PX_SMALL, t, false) + 20;
        if (it.note[0]) aj_text_fit_t(fb, nx, y + 14, AJ_W - AJ_MARGIN - aw - 20 - nx, AJ_PX_TINY, it.note, false, AJ_T_INK, 15);
        aj_hline(fb, AJ_MARGIN, y + 58, AJ_W - 2 * AJ_MARGIN, AJ_INK);
        y += 62;
    }
    const int bw = (AJ_W - 2 * AJ_MARGIN - 20) / 2;
    s_all = (EpdRect){ AJ_MARGIN, AJ_H - 112, bw, 88 };
    s_add = (EpdRect){ AJ_MARGIN + bw + 20, AJ_H - 112, bw, 88 };
    aj_button(fb, s_all, "全部记录", false);
    aj_button(fb, s_add, "记一笔", true);
    if (s_note[0]) ajie_toast_draw(fb, s_note);
}

static void render_add(uint8_t* fb) {
    aj_header(fb, "记一笔", true, NULL);
    const int sh = aj_style() == 0 ? 6 : 0;
    EpdRect c = { AJ_MARGIN, AJ_BODY_TOP + 10, AJ_W - 2 * AJ_MARGIN, 190 };
    aj_card(fb, c);
    char t[40];
    snprintf(t, sizeof(t), "¥ %s", s_amt[0] ? s_amt : "0");
    aj_text_right_t(fb, c.x + c.width - sh - 26, c.y + 14, 96, t, true, AJ_T_INK, 15);
    int y, m, d, wd, h, mi;
    if (aj_local_time(&y, &m, &d, &wd, &h, &mi)) {
        int yy, mm, dd;
        const int day = ajie_days_from_civil(y, m, d) + s_day_off;
        ajie_civil_from_days(day, &yy, &mm, &dd);
        snprintf(t, sizeof(t), "%d月%d日 周%s%s", mm, dd, aj_wday_names[((day % 7) + 7 + 4) % 7],
                 s_day_off == 0 ? " · 今天" : s_day_off == -1 ? " · 昨天" : "");
    } else snprintf(t, sizeof(t), "未对时");
    s_dprev = (EpdRect){ c.x + 20, c.y + 120, 70, 56 };
    s_dnext = (EpdRect){ c.x + 100, c.y + 120, 70, 56 };
    aj_button(fb, s_dprev, "<", false);
    aj_button(fb, s_dnext, ">", false);
    aj_text_t(fb, c.x + 190, c.y + 132, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
    // 分类 2 行 × 5。/ Categories, 2 rows of 5.
    const int cw = (AJ_W - 2 * AJ_MARGIN - 4 * 12) / 5, cy = c.y + c.height + 20;
    for (int i = 0; i < AJ_LEDGER_CATS; i++) {
        s_cats[i] = (EpdRect){ AJ_MARGIN + (i % 5) * (cw + 12), cy + (i / 5) * 88, cw, 76 };
        aj_button(fb, s_cats[i], ajie_ledger_cat_name(i), i == s_cat);
    }
    const int ky = cy + 2 * 88 + 16;
    aj_keypad(fb, (EpdRect){ AJ_MARGIN, ky, AJ_W - 2 * AJ_MARGIN, AJ_H - 24 - ky }, 4, 4, k_keys, 1u << 15, s_keys);
    if (s_note[0]) ajie_toast_draw(fb, s_note);
}

// 当月的第 k 笔（新的在前）。/ The k-th entry of the month, newest first.
static bool month_entry(int k, aj_ledger_item_t* out) {
    const int first = ajie_days_from_civil(s_y, s_m, 1);
    const int next = s_m == 12 ? ajie_days_from_civil(s_y + 1, 1, 1) : ajie_days_from_civil(s_y, s_m + 1, 1);
    for (int i = 0, seen = 0; ajie_ledger_at(i, out); i++) {
        if (out->day < first || out->day >= next) continue;
        if (seen++ == k) return true;
    }
    return false;
}

static void render_list(uint8_t* fb) {
    aj_header(fb, "全部记录", true, NULL);
    month_bar(fb, AJ_BODY_TOP + 10);
    int n;
    ajie_ledger_month(s_y, s_m, NULL, &n);
    const int pages = n ? (n + LIST_PER - 1) / LIST_PER : 1;
    if (s_page >= pages) s_page = pages - 1;
    int y = AJ_BODY_TOP + 100;
    s_del = (EpdRect){ 0 };
    for (int i = 0; i < LIST_PER; i++) {
        s_rows[i] = (EpdRect){ 0 };
        aj_ledger_item_t it;
        if (!month_entry(s_page * LIST_PER + i, &it)) break;
        EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 92 };
        s_rows[i] = r;
        s_row_id[i] = it.id;
        const bool sel = s_pick == (int)it.id;
        int yy, mm, dd;
        ajie_civil_from_days(it.day, &yy, &mm, &dd);
        char t[48], m[32];
        snprintf(t, sizeof(t), "%02d-%02d  %s", mm, dd, ajie_ledger_cat_name(it.cat));
        aj_text_t(fb, r.x, r.y + 10, AJ_PX_SMALL, t, true, AJ_T_INK, 15);
        if (it.note[0]) aj_text_fit_t(fb, r.x, r.y + 52, r.width - 220, AJ_PX_TINY, it.note, false, AJ_T_INK, 15);
        money(it.cents, m, sizeof(m));
        if (sel) {
            s_del = (EpdRect){ r.x + r.width - 140, r.y + 12, 140, 68 };
            aj_button(fb, s_del, "删除", true);
            aj_text_right_t(fb, s_del.x - 16, r.y + 26, AJ_PX_SMALL, m, true, AJ_T_INK, 15);
        } else aj_text_right_t(fb, r.x + r.width, r.y + 24, AJ_PX_BODY, m, true, AJ_T_INK, 15);
        aj_hline(fb, r.x, r.y + r.height - 2, r.width, AJ_INK);
        y += 96;
    }
    if (!n) aj_text_center_t(fb, AJ_W / 2, y + 40, AJ_PX_SMALL, "这个月还没有记录", false, AJ_T_INK, 15);
    aj_dots(fb, AJ_W / 2, AJ_H - 30, pages > 12 ? 12 : pages, s_page > 11 ? 11 : s_page);
}

static void ledger_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    if (s_view == V_ADD) render_add(fb);
    else if (s_view == V_LIST) render_list(fb);
    else render_main(fb);
}

static void ledger_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_view = V_MAIN;
    s_note[0] = 0;
    int d;
    if (!today_ymd(&s_y, &s_m, &d)) { s_y = 2026; s_m = 1; }
}

static void ledger_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static void month_step(int d) {
    s_m += d;
    if (s_m < 1) { s_m = 12; s_y--; }
    if (s_m > 12) { s_m = 1; s_y++; }
    s_page = 0;
    s_pick = -1;
}

static app_redraw_t add_key(const char* k) {
    s_note[0] = 0;
    if (!strcmp(k, "取消")) { s_view = V_MAIN; return APP_REDRAW_PAGE; }
    if (!strcmp(k, "保存")) {
        int y, m, d, wd, h, mi;
        const int32_t cents = (int32_t)(strtod(s_amt, NULL) * 100 + 0.5);
        if (!aj_local_time(&y, &m, &d, &wd, &h, &mi)) { snprintf(s_note, sizeof(s_note), "联网对时后才能记账"); return APP_REDRAW_PAGE; }
        if (cents <= 0) { snprintf(s_note, sizeof(s_note), "先输入金额"); return APP_REDRAW_PAGE; }
        if (ajie_ledger_add(ajie_days_from_civil(y, m, d) + s_day_off, cents, s_cat, "") != ESP_OK) {
            snprintf(s_note, sizeof(s_note), "保存失败，检查 TF 卡");
            return APP_REDRAW_PAGE;
        }
        char mm[32];
        money(cents, mm, sizeof(mm));
        snprintf(s_note, sizeof(s_note), "已记 %s ¥%s", ajie_ledger_cat_name(s_cat), mm);
        s_view = V_MAIN;
        return APP_REDRAW_PAGE;
    }
    if (!strcmp(k, "00")) { aj_num_edit(s_amt, sizeof(s_amt), "0", 7, 2); aj_num_edit(s_amt, sizeof(s_amt), "0", 7, 2); }
    else aj_num_edit(s_amt, sizeof(s_amt), k, 7, 2);
    return APP_REDRAW_PAGE;
}

static app_redraw_t ledger_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_view != V_ADD && (ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R)) {
        month_step(ev->type == UI_GESTURE_SWIPE_L ? 1 : -1);
        return APP_REDRAW_PAGE;
    }
    if (s_view == V_LIST && (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D)) {
        if (ev->type == UI_GESTURE_SWIPE_U) s_page++;
        else if (s_page > 0) s_page--;
        s_pick = -1;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) {
        if (s_view == V_MAIN) ctx->request_return = true;
        else { s_view = V_MAIN; s_note[0] = 0; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (s_view == V_ADD) {
        if (ui_rect_hit(s_dprev, x, y)) { if (s_day_off > -60) s_day_off--; return APP_REDRAW_PAGE; }
        if (ui_rect_hit(s_dnext, x, y)) { if (s_day_off < 0) s_day_off++; return APP_REDRAW_PAGE; }
        for (int i = 0; i < AJ_LEDGER_CATS; i++) if (ui_rect_hit(s_cats[i], x, y)) { s_cat = i; return APP_REDRAW_PAGE; }
        const int k = aj_keypad_hit(s_keys, k_keys, 16, x, y);
        return k >= 0 ? add_key(k_keys[k]) : APP_REDRAW_NONE;
    }
    if (ui_rect_hit(s_prev, x, y)) { month_step(-1); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_next, x, y)) { month_step(1); return APP_REDRAW_PAGE; }
    if (s_view == V_LIST) {
        if (s_del.width && ui_rect_hit(s_del, x, y)) {
            ajie_ledger_del((uint32_t)s_pick);
            s_pick = -1;
            return APP_REDRAW_PAGE;
        }
        for (int i = 0; i < LIST_PER; i++)
            if (s_rows[i].width && ui_rect_hit(s_rows[i], x, y)) {
                s_pick = s_pick == (int)s_row_id[i] ? -1 : (int)s_row_id[i];
                return APP_REDRAW_PAGE;
            }
        return APP_REDRAW_NONE;
    }
    if (ui_rect_hit(s_add, x, y)) { s_view = V_ADD; s_amt[0] = 0; s_day_off = 0; s_note[0] = 0; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_all, x, y)) { s_view = V_LIST; s_page = 0; s_pick = -1; s_note[0] = 0; return APP_REDRAW_PAGE; }
    return APP_REDRAW_NONE;
}

AJ_NAV_KEYS(ledger, ledger_gesture)
AJ_NAV_POWER(ledger, ledger_gesture, s_view != V_ADD)

const app_desc_t app_ajie_ledger = {
    .nav_keys = true,
    .on_key = ledger_key,
    .wants_power_clicks = ledger_pwant,
    .on_power_click = ledger_pclick,
    .title = "记账本 Ledger",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = ledger_enter,
    .on_exit = ledger_exit,
    .render = ledger_render,
    .on_gesture = ledger_gesture,
};
