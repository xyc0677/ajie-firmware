/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 用户页：四个用户卡片（方块字母头像），选中后切换 / 改名 / 儿童模式 / 删除（连点两次确认），空位新建。
 * 改名用英文屏幕键盘；中文名在传书网页「设备」页改。儿童模式页：开关、护眼提醒、每日上限、可看的书架分类。
 *
 * AJie users page: four user cards (block-letter avatars); select one to switch / rename / kid mode /
 * delete (tap twice to confirm), create in an empty slot. Renaming uses an English on-screen keyboard;
 * Chinese names are set on the transfer page's Device tab. Kid page: switch, eye care, daily limit and
 * the allowed shelf categories.
 */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "ajie_prefs.h"
#include "ajie_common.h"
#include "ajie_guard.h"
#include "ajie_life.h"
#include "ajie_lock_pages.h"
#include "ajie_shelves.h"
#include "ajie_textinput.h"
#include "ajie_ui.h"
#include "ajie_user.h"
#include "app.h"
#include "app_registry.h"
#include "read_pico_sd.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

void ajie_lp_avatar(uint8_t* fb, EpdRect r, char letter, bool current);
void ajie_lp_row(uint8_t* fb, EpdRect card, int ry, int rh, aj_icon_t icon, const char* label, const char* value,
                 int kind, bool on, bool last);

static void plain_enter(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(false); }
static void plain_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

/* ---- 用户页 / Users page ---- */

#define CARD_Y (AJ_BODY_TOP + 20)
#define CARD_H 140
#define CARD_GAP 16
#define ACT_Y (CARD_Y + AJ_USER_MAX * (CARD_H + CARD_GAP) + 10)

enum { A_SWITCH = 0, A_RENAME, A_KID, A_DELETE, A_N };
static int s_sel = -1;
static bool s_del_confirm;
static char s_toast[64];
static EpdRect s_act_r[A_N];

static EpdRect card_rect(int i) { return (EpdRect){ AJ_MARGIN, CARD_Y + i * (CARD_H + CARD_GAP), AJ_W - 2 * AJ_MARGIN, CARD_H }; }

static void users_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char right[24];
    snprintf(right, sizeof(right), "%d / %d", ajie_user_count(), AJ_USER_MAX);
    aj_header(fb, "用户", true, right);
    memset(s_act_r, 0, sizeof(s_act_r));
    const int cur = ajie_user_current();
    for (int i = 0; i < AJ_USER_MAX; i++) {
        EpdRect r = card_rect(i);
        const aj_user_t* u = ajie_user_get(i);
        if (!u) {
            // 空位：斜纹块 + 新建。/ Empty slot: a hatched block and "new".
            aj_card(fb, r);
            EpdRect a = { r.x + 18, r.y + 15, 104, 104 };
            aj_round_stroke(fb, a, 0, 3, AJ_INK);
            aj_text_center_t(fb, a.x + a.width / 2, a.y + 18, 60, "+", true, AJ_T_INK, 15);
            aj_text_t(fb, r.x + 150, r.y + 34, AJ_PX_H2, ajie_user_ext_ready() ? "新建用户" : "不能新建", true, AJ_T_INK, 15);
            aj_text_fit_t(fb, r.x + 150, r.y + 86, r.width - 180, AJ_PX_TINY,
                          ajie_user_ext_ready() ? "进度、统计、书签各自独立" : "需要 USB 刷机更新分区表", false, AJ_T_INK, 15);
            continue;
        }
        const bool sel = i == s_sel;
        if (sel) aj_card_dark(fb, r);
        else aj_card(fb, r);
        const int fg = sel ? 15 : 0, bg = sel ? 0 : 15;
        EpdRect a = { r.x + 18, r.y + 15, 110, 110 };
        if (sel) { aj_fill(fb, (EpdRect){ a.x, a.y, a.width - 6, a.height - 6 }, AJ_WHITE); char s[2] = { u->avatar, 0 };
            aj_text_center_t(fb, a.x + (a.width - 6) / 2, a.y + 20, 60, s, true, 0, 15); }
        else ajie_lp_avatar(fb, a, u->avatar, i == cur);
        aj_text_fit_t(fb, r.x + 150, r.y + 26, r.width - 300, AJ_PX_H2, u->name, true, fg, bg);
        char sub[48];
        snprintf(sub, sizeof(sub), "%s%s%s", i == cur ? "当前用户" : (i == 0 ? "默认用户" : "点一下选中"),
                 u->kid ? " · " : "", u->kid ? "儿童模式" : "");
        aj_text_t(fb, r.x + 150, r.y + 84, AJ_PX_SMALL, sub, false, fg, bg);
        if (i == cur) {
            // 当前用户右侧一枚小方块标记。/ A small block tag on the current user.
            EpdRect t = { r.x + r.width - 6 - 110, r.y + 44, 86, 46 };
            aj_fill(fb, t, sel ? AJ_WHITE : AJ_INK);
            aj_text_center_t(fb, t.x + t.width / 2, t.y + 8, AJ_PX_TINY, "使用中", true, sel ? 0 : 15, sel ? 15 : 0);
        }
    }
    if (s_sel >= 0 && ajie_user_get(s_sel)) {
        const int gap = 18, w = (AJ_W - 2 * AJ_MARGIN - gap) / 2, h = 100;
        static const char* const labels[A_N] = { "切换到 TA", "改名", "儿童模式", "删除" };
        for (int k = 0; k < A_N; k++) {
            s_act_r[k] = (EpdRect){ AJ_MARGIN + (k % 2) * (w + gap), ACT_Y + (k / 2) * (h + gap), w, h };
            const char* l = k == A_DELETE && s_del_confirm ? "再点一次删除" : labels[k];
            if ((k == A_SWITCH && s_sel == cur) || (k == A_DELETE && (s_sel == 0 || s_sel == cur))) {
                aj_round_stroke(fb, (EpdRect){ s_act_r[k].x, s_act_r[k].y, w - 6, h - 6 }, 0, 2, AJ_LINE);
                aj_text_center_t(fb, s_act_r[k].x + (w - 6) / 2, s_act_r[k].y + (h - 6 - AJ_PX_BODY) / 2 - 3, AJ_PX_BODY, l, false, AJ_T_INK, 15);
                s_act_r[k] = (EpdRect){ 0 };
                continue;
            }
            aj_button(fb, s_act_r[k], l, k == A_SWITCH || (k == A_DELETE && s_del_confirm));
        }
    }
    ajie_toast_draw(fb, s_toast);
}

static app_redraw_t users_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (s_toast[0]) s_toast[0] = 0;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int k = 0; k < A_N; k++) {
        if (!s_act_r[k].width || !ui_rect_hit(s_act_r[k], ev->x0, ev->y0)) continue;
        if (k != A_DELETE) s_del_confirm = false;
        switch (k) {
            case A_SWITCH: {
                // 从儿童模式切走要家长密码（进这页时已验过或在 5 分钟窗口内）。/ Leaving a kid user needs the parent passcode.
                if (ajie_kid_active() && !ajie_guard_parent_window()) {
                    ajie_pinpad_start(ctx, AJ_PP_VERIFY, AJ_PIN_PARENT, AJ_ACT_OPEN, &app_ajie_users);
                    return APP_REDRAW_NONE;
                }
                if (!ajie_user_switch(s_sel)) { snprintf(s_toast, sizeof(s_toast), "切换失败"); return APP_REDRAW_PAGE; }
                const aj_user_t* u = ajie_user_get(s_sel);
                char t[64];
                snprintf(t, sizeof(t), "已切换到 %s", u ? u->name : "");
                ajie_toast_set(t);
                s_sel = -1;
                ctx->request_app = app_home_page();
                return APP_REDRAW_NONE;
            }
            case A_RENAME: ajie_namekb_open(ctx, s_sel); return APP_REDRAW_NONE;
            case A_KID: ajie_kid_page_for(s_sel); ajie_parent_gate(ctx, &app_ajie_kid); return APP_REDRAW_NONE;
            case A_DELETE:
                if (!s_del_confirm) { s_del_confirm = true; return APP_REDRAW_PAGE; }
                s_del_confirm = false;
                snprintf(s_toast, sizeof(s_toast), "%s", ajie_user_delete(s_sel) ? "已删除，数据一并清除" : "删除失败");
                s_sel = -1;
                return APP_REDRAW_PAGE;
        }
    }
    for (int i = 0; i < AJ_USER_MAX; i++) {
        if (!ui_rect_hit(card_rect(i), ev->x0, ev->y0)) continue;
        s_del_confirm = false;
        if (!ajie_user_get(i)) {
            if (!ajie_user_ext_ready()) { snprintf(s_toast, sizeof(s_toast), "旧分区表没有 nvs_ext，请先 USB 刷机"); return APP_REDRAW_PAGE; }
            ajie_namekb_open(ctx, -1);
            return APP_REDRAW_NONE;
        }
        s_sel = s_sel == i ? -1 : i;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static void users_enter(app_ctx_t* ctx) {
    plain_enter(ctx);
    s_del_confirm = false;
    if (s_sel >= 0 && !ajie_user_get(s_sel)) s_sel = -1;
    if (!ajie_toast_take(s_toast, sizeof(s_toast))) s_toast[0] = 0;
}

const app_desc_t app_ajie_users = {
    .title = "用户 Users",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = users_enter,
    .on_exit = plain_exit,
    .render = users_render,
    .on_gesture = users_gesture,
};

/* ---- 改名 / 新建用户 / 设备名称：共用的文字输入页（中英拼音）/ Rename, new user and device name via the shared input page ---- */

static int s_ti_id;
static void ti_done(const char* text, bool ok) {
    if (!ok || !text) return;
    if (s_ti_id == -2) {  // 设备名称；留空 = 恢复默认 / device name; empty restores the default
        ajie_prefs_set_device_name(text);
        ajie_toast_set(text[0] ? "已改设备名称" : "已恢复默认名称");
        return;
    }
    if (!text[0]) return;
    if (s_ti_id < 0) {
        const int id = ajie_user_create(text);
        ajie_toast_set(id >= 0 ? "已新建用户，选中后可切换" : "新建失败");
    } else ajie_toast_set(ajie_user_rename(s_ti_id, text) ? "已改名" : "改名失败");
}

void ajie_namekb_open(app_ctx_t* ctx, int id) {
    s_ti_id = id;
    const aj_user_t* u = id >= 0 ? ajie_user_get(id) : NULL;
    const char* cur = u ? u->name : (id == -2 ? ajie_prefs_device_name() : "");
    if (id == -2) ajie_textinput_open(ctx, "设备名称", "留空恢复默认名称", cur, 16, 0, true, ti_done);
    else ajie_textinput_open(ctx, id < 0 ? "新建用户" : "改名", "用户名最多 9 个汉字", cur, 16, AJ_USER_NAME_MAX - 1, false, ti_done);
}

/* ---- 旧的英文名键盘（已不再入口，保留给 ajie_guard 的页面表）/ The old English name keyboard (no longer reachable; kept for ajie_guard's page table) ---- */

#define KB_NAME_MAX 16
#define KB_Y 470
#define NAMEKB_DEVICE (-2)  // 键盘的用途：改设备名称（-1 新建用户，>=0 改用户名）/ Keyboard purpose: edit the device name (-1 new user, >=0 rename a user)
static int s_kb_id;
static char s_kb[AJ_USER_NAME_MAX];
static bool s_caps = true;
static char s_lab[40][8];
static const char* s_labp[40];
static EpdRect s_kb_r[40], s_kb_act[2];
static const char* const k_rows = "1234567890qwertyuiopasdfghjkl-#zxcvbnm_ ";

void ajie_namekb_for(int id) {
    s_kb_id = id;
    s_kb[0] = 0;
    const aj_user_t* u = id >= 0 ? ajie_user_get(id) : NULL;
    // 原名是纯英文就带进来接着改。/ Keep an ASCII name for editing.
    const char* cur = u ? u->name : (id == NAMEKB_DEVICE ? ajie_prefs_device_name() : NULL);
    if (cur) {
        bool ascii = true;
        for (const char* p = cur; *p; p++) if ((unsigned char)*p >= 0x80) ascii = false;
        if (ascii) snprintf(s_kb, sizeof(s_kb), "%s", cur);
    }
    s_caps = s_kb[0] == 0;
}

static void kb_labels(void) {
    for (int i = 0; i < 40; i++) {
        const char c = k_rows[i];
        if (c == '#') snprintf(s_lab[i], sizeof(s_lab[i]), "%s", s_caps ? "小写" : "大写");
        else if (c == ' ') snprintf(s_lab[i], sizeof(s_lab[i]), "空格");
        else snprintf(s_lab[i], sizeof(s_lab[i]), "%c", s_caps && isalpha((unsigned char)c) ? toupper((unsigned char)c) : c);
        s_labp[i] = s_lab[i];
    }
}

static void kb_field(uint8_t* fb) {
    EpdRect f = { AJ_MARGIN, AJ_BODY_TOP + 40, AJ_W - 2 * AJ_MARGIN, 120 };
    aj_card(fb, f);
    const int w = aj_text_w(AJ_PX_H1, s_kb, true);
    aj_text_t(fb, f.x + 30, f.y + 28, AJ_PX_H1, s_kb, true, AJ_T_INK, 15);
    aj_fill(fb, (EpdRect){ f.x + 34 + w, f.y + 26, 6, 60 }, AJ_INK);  // 光标块 / cursor block
    char n[16];
    snprintf(n, sizeof(n), "%d/%d", (int)strlen(s_kb), KB_NAME_MAX);
    aj_text_right_t(fb, f.x + f.width - 30, f.y + 44, AJ_PX_TINY, n, false, AJ_T_INK, 15);
}

static void kb_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, s_kb_id == NAMEKB_DEVICE ? "设备名称" : s_kb_id < 0 ? "新建用户" : "改名", true, NULL);
    kb_field(fb);
    aj_text_t(fb, AJ_MARGIN, AJ_BODY_TOP + 190, AJ_PX_SMALL,
              s_kb_id == NAMEKB_DEVICE ? "中文名称请在传书网页「设备 · 偏好」里改，留空恢复默认" : "中文名请在传书网页「设备 · 用户」里改",
              false, AJ_T_INK, 15);
    kb_labels();
    // 10×4 细框方键（窄键用粗投影会挤）。/ 10x4 thin-frame square keys (shadows crowd narrow keys).
    const int gap = 8, kw = (AJ_W - 2 * AJ_MARGIN + 16 - 9 * gap) / 10, kh = 96;
    for (int i = 0; i < 40; i++) {
        EpdRect k = { AJ_MARGIN - 8 + (i % 10) * (kw + gap), KB_Y + (i / 10) * (kh + 12), kw, kh };
        s_kb_r[i] = k;
        aj_round_stroke(fb, k, 0, 2, AJ_INK);
        const int px = strlen(s_lab[i]) > 2 ? AJ_PX_TINY - 4 : AJ_PX_BODY;
        aj_text_center_t(fb, k.x + kw / 2, k.y + (kh - px) / 2 - 3, px, s_lab[i], strlen(s_lab[i]) <= 2, AJ_T_INK, 15);
    }
    static const char* const act[2] = { "退格", "完成" };
    aj_keypad(fb, (EpdRect){ AJ_MARGIN, KB_Y + 4 * 96 + 60, AJ_W - 2 * AJ_MARGIN, 110 }, 2, 1, act, 2u, s_kb_act);
}

static app_redraw_t kb_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    static const char* const act[2] = { "退格", "完成" };
    const int a = aj_keypad_hit(s_kb_act, act, 2, ev->x0, ev->y0);
    size_t n = strlen(s_kb);
    if (a == 0) { if (n) s_kb[n - 1] = 0; }
    else if (a == 1) {
        while (n && s_kb[n - 1] == ' ') s_kb[--n] = 0;
        if (s_kb_id == NAMEKB_DEVICE) {  // 留空 = 恢复默认名称 / empty restores the default name
            ajie_prefs_set_device_name(s_kb);
            ajie_toast_set(n ? "已改设备名称" : "已恢复默认名称");
            ctx->request_return = true;
            return APP_REDRAW_NONE;
        }
        if (!n) return APP_REDRAW_NONE;
        if (s_kb_id < 0) {
            const int id = ajie_user_create(s_kb);
            ajie_toast_set(id >= 0 ? "已新建用户，选中后可切换" : "新建失败");
        } else ajie_toast_set(ajie_user_rename(s_kb_id, s_kb) ? "已改名" : "改名失败");
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    } else {
        const int k = aj_keypad_hit(s_kb_r, s_labp, 40, ev->x0, ev->y0);
        if (k < 0) return APP_REDRAW_NONE;
        const char c = k_rows[k];
        if (c == '#') { s_caps = !s_caps; return APP_REDRAW_PAGE; }
        if (n >= KB_NAME_MAX || (c == ' ' && (!n || s_kb[n - 1] == ' '))) return APP_REDRAW_NONE;
        s_kb[n] = s_caps && isalpha((unsigned char)c) ? (char)toupper((unsigned char)c) : c;
        s_kb[n + 1] = 0;
        // 打完第一个字母自动换小写。/ Drop to lowercase after the first capital.
        if (s_caps && n == 0 && isalpha((unsigned char)c)) { s_caps = false; return APP_REDRAW_PAGE; }
    }
    ui_clear_rect_fast(ctx->fb, (EpdRect){ 0, AJ_BODY_TOP + 30, AJ_W, 140 });
    kb_field(ctx->fb);
    return APP_REDRAW_AREA;
}

static EpdRect kb_area(app_ctx_t* ctx) { (void)ctx; return (EpdRect){ 0, AJ_BODY_TOP + 30, AJ_W, 140 }; }

const app_desc_t app_ajie_namekb = {
    .title = "改名 Name",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = plain_enter,
    .on_exit = plain_exit,
    .render = kb_render,
    .on_gesture = kb_gesture,
    .area_hint = kb_area,
};

/* ---- 儿童模式设置 / Kid settings ---- */

static int s_kid_id;
static aj_kid_t s_kid;
static int s_cat_page;
static EpdRect s_k_on, s_k_eye, s_k_lim[7], s_k_cat[8];
static int s_k_cat_idx[8], s_k_cat_n;
static const uint16_t k_limits[7] = { 0, 15, 30, 45, 60, 90, 120 };
#define CATS_PER_PAGE 6

void ajie_kid_page_for(int id) { s_kid_id = id; }

static void kid_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    const aj_user_t* u = ajie_user_get(s_kid_id);
    aj_header(fb, "儿童模式", true, u ? u->name : NULL);
    const int W = AJ_W - 2 * AJ_MARGIN;
    int y = AJ_BODY_TOP + 20;
    const int rh = 96;
    EpdRect card = { AJ_MARGIN, y, W, 2 * rh };
    aj_card(fb, card);
    ajie_lp_row(fb, card, y, rh, AJ_ICON_USER, "儿童模式", NULL, 1, u && u->kid, false);
    ajie_lp_row(fb, card, y + rh, rh, AJ_ICON_TIMER, "护眼提醒（每 20 分钟）", NULL, 1, s_kid.eye, true);
    s_k_on = (EpdRect){ card.x, y, card.width, rh };
    s_k_eye = (EpdRect){ card.x, y + rh, card.width, rh };
    y += card.height + 24;
    y += aj_group_title(fb, AJ_MARGIN, y, W - 6, "每日阅读上限");
    const int gap = 10, cw = (W - 6 * gap) / 7;
    for (int i = 0; i < 7; i++) {
        EpdRect c = { AJ_MARGIN + i * (cw + gap), y + 6, cw, 76 };
        const bool on = s_kid.limit_min == k_limits[i];
        char l[8];
        if (k_limits[i]) snprintf(l, sizeof(l), "%d", k_limits[i]); else snprintf(l, sizeof(l), "不限");
        if (on) aj_fill(fb, c, AJ_INK);
        else aj_round_stroke(fb, c, 0, 3, AJ_INK);
        aj_text_center_t(fb, c.x + cw / 2, c.y + 20, AJ_PX_SMALL, l, true, on ? 15 : 0, on ? 0 : 15);
        s_k_lim[i] = c;
    }
    y += 76 + 6 + 8;
    aj_text_t(fb, AJ_MARGIN, y, AJ_PX_TINY, "分钟；到点显示休息页，家长密码可再读 15 分钟或今天不限", false, AJ_T_INK, 15);
    y += AJ_PX_TINY + 26;
    y += aj_group_title(fb, AJ_MARGIN, y, W - 6, "可以看的书架分类");
    const int nc = ajie_shelves_count();
    s_k_cat_n = 0;
    memset(s_k_cat, 0, sizeof(s_k_cat));
    if (nc == 0) {
        aj_text_wrap_t(fb, AJ_MARGIN, y + 16, W, AJ_PX_SMALL, AJ_PX_SMALL + 12,
                       "还没有分类：在 books 下建子文件夹，或在书架长按书本加分类。不选分类 = 全部书都能看。", 3, false, AJ_T_INK, 15);
        return;
    }
    const int pages = (nc + CATS_PER_PAGE - 1) / CATS_PER_PAGE;
    if (s_cat_page >= pages) s_cat_page = pages - 1;
    const int first = s_cat_page * CATS_PER_PAGE, n = nc - first < CATS_PER_PAGE ? nc - first : CATS_PER_PAGE;
    const int crh = 80;
    card = (EpdRect){ AJ_MARGIN, y, W, n * crh };
    aj_card(fb, card);
    for (int k = 0; k < n; k++) {
        const int i = first + k, ry = y + k * crh, cy = ry + crh / 2;
        char id[AJ_SHELF_ID_MAX], name[AJ_SHELF_ID_MAX + AJ_SHELF_NAME_MAX];
        if (!ajie_shelves_id(i, id, sizeof(id))) id[0] = 0;
        if (!ajie_shelves_name(i, name, sizeof(name)) || !name[0]) snprintf(name, sizeof(name), "%s", id);
        const bool on = ajie_kid_cat_allowed(&s_kid, id);
        EpdRect box = { card.x + 24, cy - 20, 40, 40 };
        if (on) { aj_fill(fb, box, AJ_INK); aj_fill(fb, (EpdRect){ box.x + 11, box.y + 11, 18, 18 }, AJ_WHITE); }
        else aj_round_stroke(fb, box, 0, 3, AJ_INK);
        aj_text_fit_t(fb, card.x + 88, cy - AJ_PX_BODY / 2 - 3, card.width - 120, AJ_PX_BODY, name, on, AJ_T_INK, 15);
        if (k < n - 1) aj_fill(fb, (EpdRect){ card.x + 88, ry + crh - 1, card.width - 118, 2 }, AJ_LINE);
        s_k_cat[k] = (EpdRect){ card.x, ry, card.width, crh };
        s_k_cat_idx[k] = i;
        s_k_cat_n++;
    }
    aj_text_t(fb, AJ_MARGIN, y + card.height + 14, AJ_PX_TINY, s_kid.cats[0] ? "只显示勾选分类里的书" : "没勾选 = 全部书都能看",
              false, AJ_T_INK, 15);
    aj_dots(fb, AJ_W / 2, AJ_H - 40, pages, s_cat_page);
}

static app_redraw_t kid_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int nc = ajie_shelves_count(), pages = nc ? (nc + CATS_PER_PAGE - 1) / CATS_PER_PAGE : 1;
    if ((ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_L) && s_cat_page + 1 < pages) { s_cat_page++; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_cat_page > 0) { s_cat_page--; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    const aj_user_t* u = ajie_user_get(s_kid_id);
    if (!u) return APP_REDRAW_NONE;
    if (ui_rect_hit(s_k_on, ev->x0, ev->y0)) {
        ajie_kid_set_on(s_kid_id, !u->kid);
        ajie_kid_set(s_kid_id, &s_kid);
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_k_eye, ev->x0, ev->y0)) { s_kid.eye = !s_kid.eye; ajie_kid_set(s_kid_id, &s_kid); return APP_REDRAW_PAGE; }
    for (int i = 0; i < 7; i++) {
        if (!ui_rect_hit(s_k_lim[i], ev->x0, ev->y0)) continue;
        s_kid.limit_min = k_limits[i];
        ajie_kid_set(s_kid_id, &s_kid);
        return APP_REDRAW_PAGE;
    }
    for (int k = 0; k < s_k_cat_n; k++) {
        if (!ui_rect_hit(s_k_cat[k], ev->x0, ev->y0)) continue;
        char id[AJ_SHELF_ID_MAX];
        if (!ajie_shelves_id(s_k_cat_idx[k], id, sizeof(id)) || !id[0]) return APP_REDRAW_NONE;
        ajie_kid_cat_toggle(&s_kid, id);
        ajie_kid_set(s_kid_id, &s_kid);
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static void kid_enter(app_ctx_t* ctx) {
    plain_enter(ctx);
    ajie_kid_get(s_kid_id, &s_kid);
    s_cat_page = 0;
    // 分类来自书库扫描。/ Categories come from a library scan.
    read_pico_sd_info_t info = {0};
    if (read_pico_sd_get_info(&info) == ESP_OK && info.mounted) {
        ajie_library_scan();
        ajie_shelves_refresh();
    }
}

const app_desc_t app_ajie_kid = {
    .title = "儿童模式 Kid mode",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = kid_enter,
    .on_exit = plain_exit,
    .render = kid_render,
    .on_gesture = kid_gesture,
};
