/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 习惯打卡：今天的习惯清单（点方块打卡，计数型每点 +1，“−”撤销），点名字看月历热力图、连续天数和
 * 本月完成率；“编辑”从预设里挑（最多 8 个），名称与次数也可在传书网页「生活」里改。还提供首页组件。
 * 打卡格与阅读热力图同一套语言：空框 / 小方 / 斜纹 / 实心。界面思路参考 Loop Habit Tracker（GPL-3.0，
 * 只参考交互，代码为自写）。
 *
 * AJie habits: today's checklist (tap the square to check; counters add one per tap, "−" undoes), tap a
 * name for its month heatmap, streak and completion rate; "edit" picks from presets (up to 8), names and
 * goals can also be changed on the transfer page's "life" tab. Also provides the home widget. Cells speak
 * the reading heatmap's language: empty frame / small square / hatching / solid. Interaction ideas from
 * Loop Habit Tracker (GPL-3.0; ideas only, code written here).
 *
 * 冻结：render 只画图并记命中区；打卡在点按时立即保存。
 * Frozen: render paints and records hit areas only; a check is saved on tap.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_habits.h"
#include "ajie_life.h"
#include "ajie_lunar.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

typedef enum { V_LIST = 0, V_DETAIL, V_EDIT } view_t;

#define ROW_H 104
#define ROW_GAP 14
#define BOX 70

static view_t s_view;
static int s_sel;              // 详情页的习惯 / Habit shown in detail
static int s_y, s_m;           // 详情页月份 / Detail month
static EpdRect s_box[AJ_HABIT_MAX], s_minus[AJ_HABIT_MAX], s_row[AJ_HABIT_MAX];
static EpdRect s_btn, s_prev, s_next;
static EpdRect s_chip[AJ_HABIT_MAX + 16];
static int s_chip_kind[AJ_HABIT_MAX + 16];  // >=0 已选下标，<0 为 -(预设下标+1) / >=0 selected, <0 preset
static int s_chips;
static char s_note[48];

static void line_info(int i, const aj_habit_t* h, char* out, size_t cap) {
    int best;
    const int st = ajie_habits_streak(i, &best), v = ajie_habits_value(i, 0);
    if (h->goal > 1) snprintf(out, cap, "%d / %d · 连续 %d 天", v, h->goal, st);
    else snprintf(out, cap, "%s · 连续 %d 天", v ? "已完成" : "未完成", st);
}

static void render_list(uint8_t* fb) {
    const int n = ajie_habits_count();
    char right[32];
    snprintf(right, sizeof(right), "今日 %d / %d", ajie_habits_done_today(), n);
    aj_header(fb, "习惯打卡", true, right);
    int today;
    const bool dated = aj_life_today(&today);
    int y = AJ_BODY_TOP + 14;
    for (int i = 0; i < n; i++) {
        aj_habit_t h;
        if (!ajie_habits_get(i, &h)) break;
        EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, ROW_H };
        aj_card(fb, r);
        s_row[i] = r;
        const int sh = aj_style() == 0 ? 6 : 0, cy = r.y + (ROW_H - sh) / 2;
        s_box[i] = (EpdRect){ r.x + 18, cy - BOX / 2, BOX, BOX };
        const int v = ajie_habits_value(i, 0);
        aj_mark_cell(fb, s_box[i], v, h.goal);
        if (v >= h.goal) aj_icon(fb, s_box[i].x + (BOX - 40) / 2, s_box[i].y + (BOX - 40) / 2, AJ_ICON_CHECK, 40, AJ_WHITE, AJ_INK);
        const int tx = s_box[i].x + BOX + 24, tw = r.x + r.width - sh - 110 - tx;
        aj_text_fit_t(fb, tx, r.y + 14, tw, AJ_PX_BODY + 4, h.name, true, AJ_T_INK, 15);
        char info[64];
        line_info(i, &h, info, sizeof(info));
        aj_text_fit_t(fb, tx, r.y + 60, tw, AJ_PX_TINY, info, false, AJ_T_INK, 15);
        s_minus[i] = (EpdRect){ 0 };
        if (v > 0) {
            s_minus[i] = (EpdRect){ r.x + r.width - sh - 92, cy - 36, 76, 72 };
            aj_button(fb, s_minus[i], "−", false);
        }
        y += ROW_H + ROW_GAP;
    }
    if (!dated) aj_text_center_t(fb, AJ_W / 2, y + 6, AJ_PX_SMALL, "联网对时后才能打卡", true, AJ_T_INK, 15);
    s_btn = (EpdRect){ AJ_MARGIN, AJ_H - 112, AJ_W - 2 * AJ_MARGIN, 88 };
    aj_button(fb, s_btn, "编辑习惯", false);
}

static void render_detail(uint8_t* fb) {
    aj_habit_t h;
    if (!ajie_habits_get(s_sel, &h)) { s_view = V_LIST; render_list(fb); return; }
    aj_header(fb, h.name, true, h.goal > 1 ? "计数型" : NULL);
    int today;
    const bool dated = aj_life_today(&today);
    // 月份切换条。/ Month switcher.
    const int top = AJ_BODY_TOP + 10;
    char title[24];
    snprintf(title, sizeof(title), "%d 年 %d 月", s_y, s_m);
    s_prev = (EpdRect){ AJ_MARGIN, top, 96, 72 };
    s_next = (EpdRect){ AJ_W - AJ_MARGIN - 96, top, 96, 72 };
    aj_button(fb, s_prev, "<", false);
    aj_button(fb, s_next, ">", false);
    aj_text_center_t(fb, AJ_W / 2, top + 14, AJ_PX_H2, title, true, AJ_T_INK, 15);
    // 月历：周一开头。/ Month grid starting on Monday.
    static const char* const wk[7] = { "一", "二", "三", "四", "五", "六", "日" };
    const int cw = (AJ_W - 2 * AJ_MARGIN) / 7, gy = top + 100, mark = 54, rh = 94;
    for (int c = 0; c < 7; c++) aj_text_center_t(fb, AJ_MARGIN + c * cw + cw / 2, gy, AJ_PX_TINY, wk[c], true, AJ_T_INK, 15);
    const int first = ajie_days_from_civil(s_y, s_m, 1);
    const int next = s_m == 12 ? ajie_days_from_civil(s_y + 1, 1, 1) : ajie_days_from_civil(s_y, s_m + 1, 1);
    const int dow0 = ((first % 7) + 7 + 3) % 7;  // 1970-01-01 是周四 / 1970-01-01 was a Thursday
    for (int d = first; d < next; d++) {
        const int k = d - first + dow0, col = k % 7, row = k / 7;
        EpdRect c = { AJ_MARGIN + col * cw + (cw - mark) / 2, gy + 40 + row * rh, mark, mark };
        const int ago = dated ? today - d : -1;
        if (ago >= 0) aj_mark_cell(fb, c, ajie_habits_value(s_sel, ago), h.goal);
        else aj_round_stroke(fb, c, 0, 1, AJ_INK);  // 未来：细框 / Future: thin frame
        if (ago == 0) aj_round_stroke(fb, (EpdRect){ c.x - 5, c.y - 5, c.width + 10, c.height + 10 }, 0, 2, AJ_INK);
        char num[12];
        snprintf(num, sizeof(num), "%d", d - first + 1);
        aj_text_center_t(fb, c.x + mark / 2, c.y + mark + 4, AJ_PX_TINY - 2, num, ago == 0, AJ_T_INK, 15);
    }
    // 统计卡。/ Stats card.
    const int sy = gy + 40 + 6 * rh + 6;
    EpdRect card = { AJ_MARGIN, sy, AJ_W - 2 * AJ_MARGIN, 190 };
    aj_card(fb, card);
    int best, done;
    const int streak = ajie_habits_streak(s_sel, &best);
    const int rate = ajie_habits_month_rate(s_sel, s_y, s_m, &done);
    const int colw = (card.width - 6) / 3;
    const char* labels[3] = { "当前连续", "最长连续", "本月完成率" };
    char vals[3][16];
    snprintf(vals[0], sizeof(vals[0]), "%d 天", streak);
    snprintf(vals[1], sizeof(vals[1]), "%d 天", best);
    snprintf(vals[2], sizeof(vals[2]), "%d%%", rate);
    for (int i = 0; i < 3; i++) {
        const int cx = card.x + i * colw + colw / 2;
        aj_text_center_t(fb, cx, card.y + 26, AJ_PX_TINY, labels[i], false, AJ_T_INK, 15);
        aj_text_center_t(fb, cx, card.y + 66, AJ_PX_H1, vals[i], true, AJ_T_INK, 15);
    }
    // 图例。/ Legend.
    static const char* const lg[4] = { "未做", "少量", "过半", "完成" };
    const int lgv[4] = { 0, 1, 3, 4 };
    int lx = card.x + 30;
    for (int i = 0; i < 4; i++) {
        aj_mark_cell(fb, (EpdRect){ lx, card.y + 140, 26, 26 }, lgv[i], 4);
        aj_text_t(fb, lx + 34, card.y + 138, AJ_PX_TINY, lg[i], false, AJ_T_INK, 15);
        lx += 34 + aj_text_w(AJ_PX_TINY, lg[i], false) + 30;
    }
}

static void render_edit(uint8_t* fb) {
    const int n = ajie_habits_count();
    char right[16];
    snprintf(right, sizeof(right), "%d / %d", n, AJ_HABIT_MAX);
    aj_header(fb, "编辑习惯", true, right);
    s_chips = 0;
    const int cw = (AJ_W - 2 * AJ_MARGIN - 2 * 16) / 3, ch = 80;
    int y = AJ_BODY_TOP + 10;
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, "已选（点一下移除）") + 14;
    for (int i = 0; i < n; i++) {
        aj_habit_t h;
        ajie_habits_get(i, &h);
        EpdRect r = { AJ_MARGIN + (i % 3) * (cw + 16), y + (i / 3) * (ch + 14), cw, ch };
        char lab[AJ_HABIT_NAME + 8];
        if (h.goal > 1) snprintf(lab, sizeof(lab), "%s ×%d", h.name, h.goal);
        else snprintf(lab, sizeof(lab), "%s", h.name);
        aj_button(fb, r, lab, true);
        s_chip[s_chips] = r;
        s_chip_kind[s_chips++] = i;
    }
    y += ((n + 2) / 3) * (ch + 14) + 20;
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, "预设（点一下加入）") + 14;
    int np;
    const aj_habit_preset_t* pre = ajie_habit_presets(&np);
    int k = 0;
    for (int p = 0; p < np; p++) {
        bool used = false;
        for (int i = 0; i < n; i++) {
            aj_habit_t h;
            if (ajie_habits_get(i, &h) && !strcmp(h.name, pre[p].name)) used = true;
        }
        if (used) continue;
        EpdRect r = { AJ_MARGIN + (k % 3) * (cw + 16), y + (k / 3) * (ch + 14), cw, ch };
        char lab[32];
        if (pre[p].goal > 1) snprintf(lab, sizeof(lab), "%s ×%d", pre[p].name, pre[p].goal);
        else snprintf(lab, sizeof(lab), "%s", pre[p].name);
        aj_button(fb, r, lab, false);
        s_chip[s_chips] = r;
        s_chip_kind[s_chips++] = -(p + 1);
        k++;
    }
    y += ((k + 2) / 3) * (ch + 14) + 16;
    aj_text_wrap_t(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, AJ_PX_TINY, AJ_PX_TINY + 12,
                   "自定义名称和每日次数：传书网页「生活」", 2, false, AJ_T_INK, 15);
    if (s_note[0]) ajie_toast_draw(fb, s_note);
}

static void habits_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    if (s_view == V_DETAIL) render_detail(fb);
    else if (s_view == V_EDIT) render_edit(fb);
    else render_list(fb);
}

static void habits_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_view = V_LIST;
    s_note[0] = 0;
}

static void habits_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static void month_step(int d) {
    s_m += d;
    if (s_m < 1) { s_m = 12; s_y--; }
    if (s_m > 12) { s_m = 1; s_y++; }
}

static app_redraw_t edit_tap(int x, int y) {
    for (int i = 0; i < s_chips; i++) {
        if (!ui_rect_hit(s_chip[i], x, y)) continue;
        aj_habit_t list[AJ_HABIT_MAX];
        int n = ajie_habits_count();
        for (int j = 0; j < n; j++) ajie_habits_get(j, &list[j]);
        const int kind = s_chip_kind[i];
        s_note[0] = 0;
        if (kind >= 0) {
            if (n <= 1) { snprintf(s_note, sizeof(s_note), "至少保留 1 个习惯"); return APP_REDRAW_PAGE; }
            memmove(&list[kind], &list[kind + 1], sizeof(list[0]) * (size_t)(n - kind - 1));
            n--;
        } else {
            if (n >= AJ_HABIT_MAX) { snprintf(s_note, sizeof(s_note), "最多 8 个习惯"); return APP_REDRAW_PAGE; }
            int np;
            const aj_habit_preset_t* pre = ajie_habit_presets(&np);
            snprintf(list[n].name, AJ_HABIT_NAME, "%s", pre[-kind - 1].name);
            list[n].goal = pre[-kind - 1].goal;
            n++;
        }
        ajie_habits_set_list(list, n);
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t habits_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_view == V_DETAIL && (ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R)) {
        month_step(ev->type == UI_GESTURE_SWIPE_L ? 1 : -1);
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) {
        if (s_view == V_LIST) ctx->request_return = true;
        else { s_view = V_LIST; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (s_view == V_EDIT) return edit_tap(x, y);
    if (s_view == V_DETAIL) {
        if (ui_rect_hit(s_prev, x, y)) { month_step(-1); return APP_REDRAW_PAGE; }
        if (ui_rect_hit(s_next, x, y)) { month_step(1); return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ui_rect_hit(s_btn, x, y)) { s_view = V_EDIT; s_note[0] = 0; return APP_REDRAW_PAGE; }
    const int n = ajie_habits_count();
    for (int i = 0; i < n; i++) {
        if (ui_rect_hit(s_minus[i], x, y)) { ajie_habits_tap(i, -1); return APP_REDRAW_PAGE; }
        // 方块左右放宽一点，好点。/ A slightly larger target around the square.
        EpdRect b = { s_box[i].x - 18, s_row[i].y, BOX + 40, ROW_H };
        if (ui_rect_hit(b, x, y)) { ajie_habits_tap(i, 1); return APP_REDRAW_PAGE; }
        if (ui_rect_hit(s_row[i], x, y)) {
            int wd, h, mi, d;
            s_sel = i;
            if (!aj_local_time(&s_y, &s_m, &d, &wd, &h, &mi)) { s_y = 2026; s_m = 1; }
            s_view = V_DETAIL;
            return APP_REDRAW_PAGE;
        }
    }
    return APP_REDRAW_NONE;
}

AJ_NAV_KEYS(habits, habits_gesture)
AJ_NAV_POWER(habits, habits_gesture, s_view == V_DETAIL)

const app_desc_t app_ajie_habits = {
    .nav_keys = true,
    .on_key = habits_key,
    .wants_power_clicks = habits_pwant,
    .on_power_click = habits_pclick,
    .title = "习惯打卡 Habits",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = habits_enter,
    .on_exit = habits_exit,
    .render = habits_render,
    .on_gesture = habits_gesture,
};

/* ---- 首页组件 / Home widget ---- */

void aj_w_habits(uint8_t* fb, EpdRect r) {
    const int n = ajie_habits_count();
    char t[32];
    snprintf(t, sizeof(t), "今日习惯 %d / %d", ajie_habits_done_today(), n);
    aj_text_t(fb, r.x, r.y - 4, AJ_PX_H2, t, true, AJ_T_INK, 15);
    int today;
    if (!aj_life_today(&today)) {
        aj_text_t(fb, r.x, r.y + 70, AJ_PX_SMALL, "联网对时后才能打卡", false, AJ_T_INK, 15);
        return;
    }
    // 两列，每行一个方块 + 名称 + 次数。/ Two columns: square, name, count.
    const int top = r.y + 62, rows = (n + 1) / 2, rh = rows ? (r.y + r.height - top) / (rows > 2 ? rows : 2) : 0;
    const int colw = r.width / 2, box = rh - 14 > 52 ? 52 : rh - 14;
    for (int i = 0; i < n && box > 12; i++) {
        aj_habit_t h;
        if (!ajie_habits_get(i, &h)) break;
        const int x = r.x + (i % 2) * colw, y = top + (i / 2) * rh;
        const int v = ajie_habits_value(i, 0);
        aj_mark_cell(fb, (EpdRect){ x, y, box, box }, v, h.goal);
        char lab[AJ_HABIT_NAME + 12];
        if (h.goal > 1) snprintf(lab, sizeof(lab), "%s %d/%d", h.name, v, h.goal);
        else snprintf(lab, sizeof(lab), "%s", h.name);
        aj_text_fit_t(fb, x + box + 16, y + (box - AJ_PX_SMALL) / 2 - 3, colw - box - 28, AJ_PX_SMALL, lab, v >= h.goal, AJ_T_INK, 15);
    }
}
