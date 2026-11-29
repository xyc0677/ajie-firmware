/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 密码与儿童模式的几张页：方块数字键盘密码页（解锁 / 校验 / 设置 / 恢复码）、儿童休息页、护眼提醒页、
 * 密码与安全设置页。密码页接管三键（中键整屏刷新，右键在可取消时返回），解锁前门卫拦下其它切页。
 *
 * AJie passcode and kid-mode pages: the block number-pad passcode page (unlock / verify / set / recovery),
 * the kid rest page, the eye-care reminder and the passcode & security settings page. The passcode page
 * owns the keys (middle = full refresh, right = back when cancellable); the guard blocks other switches
 * until it unlocks.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_guard.h"
#include "ajie_life.h"
#include "ajie_lock_pages.h"
#include "ajie_secure.h"
#include "ajie_ui.h"
#include "ajie_user.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

/* ---- 公用画法 / Shared drawing ---- */

// 头像：黑底方块 + 白字母（带方块投影）。/ Avatar: a black block with a white letter (with the block shadow).
void ajie_lp_avatar(uint8_t* fb, EpdRect r, char letter, bool current);
void ajie_lp_avatar(uint8_t* fb, EpdRect r, char letter, bool current) {
    char s[2] = { letter ? letter : 'A', 0 };
    if (current) aj_card_dark(fb, r);
    else aj_card(fb, r);
    const int px = r.height * 11 / 20;
    aj_text_center_t(fb, r.x + (r.width - 6) / 2, r.y + (r.height - 6 - px) / 2 - 4, px, s, true, current ? 15 : 0,
                     current ? 0 : 15);
}

/* ---- 密码页 / Passcode page ---- */

static const char* const k_keys[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "退格", "0", "确定" };

static aj_pp_mode_t s_mode;
static aj_pin_slot_t s_slot;
static aj_pp_act_t s_act;
static const app_desc_t* s_target;
static int s_stage;              ///< 设置时：0 输新密码，1 再输一次 / Setting: 0 new, 1 confirm
static char s_buf[AJ_RECOVERY_LEN + 1];
static char s_first[AJ_RECOVERY_LEN + 1];
static char s_code[AJ_RECOVERY_LEN + 1];
static char s_msg[64];
static EpdRect s_key_r[12], s_forgot_r, s_ok_r;
static int s_last_lock_s;
static bool s_from_unlock;  ///< 恢复码是从解锁页进来的，返回回到解锁 / Recovery came from unlock; back returns to it

#define PAD_Y 600
#define PAD_H 470

void ajie_pinpad_prepare(aj_pp_mode_t mode, aj_pin_slot_t slot, aj_pp_act_t act, const app_desc_t* target) {
    s_mode = mode;
    s_slot = slot;
    s_act = act;
    s_target = target;
    s_stage = 0;
    s_from_unlock = false;
    s_buf[0] = s_first[0] = s_msg[0] = 0;
}

void ajie_pinpad_start(app_ctx_t* ctx, aj_pp_mode_t mode, aj_pin_slot_t slot, aj_pp_act_t act, const app_desc_t* target) {
    ajie_pinpad_prepare(mode, slot, act, target);
    ctx->request_app = &app_ajie_pinpad;
}

void ajie_parent_gate(app_ctx_t* ctx, const app_desc_t* target) {
    const bool kid_page = target == &app_ajie_kid;
    if (!ajie_pin_is_set(AJ_PIN_PARENT)) {
        // 第一次进儿童模式设置：先设家长密码。/ First visit to kid settings: set the parent passcode first.
        if (kid_page) ajie_pinpad_start(ctx, AJ_PP_SET, AJ_PIN_PARENT, AJ_ACT_OPEN, target);
        else ctx->request_app = target;
        return;
    }
    if (ajie_guard_parent_window() || (!ajie_kid_active() && !kid_page)) { ctx->request_app = target; return; }
    ajie_pinpad_start(ctx, AJ_PP_VERIFY, AJ_PIN_PARENT, AJ_ACT_OPEN, target);
}

static int want_len(void) { return s_mode == AJ_PP_RECOVER ? AJ_RECOVERY_LEN : AJ_PIN_MAX; }
static bool cancellable(void) { return s_mode != AJ_PP_UNLOCK; }

// 返回：从解锁页进的恢复码回到输密码，其余离开本页。/ Back: recovery from unlock returns to the passcode, else leave.
static app_redraw_t cancel(app_ctx_t* ctx) {
    if (s_mode == AJ_PP_RECOVER && s_from_unlock) {
        s_mode = AJ_PP_UNLOCK;
        s_from_unlock = false;
        s_buf[0] = s_msg[0] = 0;
        return APP_REDRAW_PAGE;
    }
    ctx->request_return = true;
    return APP_REDRAW_NONE;
}

static const char* title(void) {
    switch (s_mode) {
        case AJ_PP_UNLOCK: return "解锁";
        case AJ_PP_SET: return s_slot == AJ_PIN_BOOT ? "设置开机密码" : "设置家长密码";
        case AJ_PP_RECOVER: return "恢复码";
        case AJ_PP_SHOW_CODE: return "记下恢复码";
        default: return s_slot == AJ_PIN_BOOT ? "开机密码" : "家长密码";
    }
}

static const char* prompt(void) {
    switch (s_mode) {
        case AJ_PP_UNLOCK: return "输入开机密码";
        case AJ_PP_SET: return s_stage ? "再输一次确认" : "输入 4 到 6 位新密码";
        case AJ_PP_RECOVER: return "输入 8 位恢复码";
        case AJ_PP_SHOW_CODE: return "忘记密码时用它清除密码";
        default: return s_slot == AJ_PIN_BOOT ? "输入开机密码" : "输入家长密码";
    }
}

static void draw_slots(uint8_t* fb, int y) {
    const int n = s_mode == AJ_PP_RECOVER ? AJ_RECOVERY_LEN : AJ_PIN_MAX;
    const int box = n > 6 ? 58 : 72, gap = n > 6 ? 12 : 18;
    const int w = n * box + (n - 1) * gap;
    int x = (AJ_W - w) / 2;
    const int len = (int)strlen(s_buf);
    for (int i = 0; i < n; i++, x += box + gap) {
        EpdRect b = { x, y, box, box + 8 };
        if (i < len) {
            aj_fill(fb, b, AJ_INK);
            // 恢复码不算秘密，显示数字方便核对；密码只画实心块。/ Recovery digits show for checking; passcodes are solid blocks.
            if (s_mode == AJ_PP_RECOVER) {
                char d[2] = { s_buf[i], 0 };
                aj_text_center_t(fb, x + box / 2, y + 10, AJ_PX_H2, d, true, 15, 0);
            }
        } else {
            // 第 5、6 位可选：细框；必填位：粗框。/ Optional 5th/6th digits get a thin frame, required ones a thick frame.
            aj_round_stroke(fb, b, 0, i >= AJ_PIN_MIN && s_mode != AJ_PP_RECOVER ? 1 : 3, AJ_INK);
        }
    }
}

static void pin_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, title(), cancellable(), NULL);
    memset(s_key_r, 0, sizeof(s_key_r));
    s_forgot_r = s_ok_r = (EpdRect){ 0 };
    // 头像与用户名。/ Avatar and user name.
    const aj_user_t* u = ajie_user_get(ajie_user_current());
    ajie_lp_avatar(fb, (EpdRect){ AJ_W / 2 - 56, AJ_BODY_TOP + 30, 112, 112 }, u ? u->avatar : 'A', true);
    if (u) aj_text_center_t(fb, AJ_W / 2, AJ_BODY_TOP + 160, AJ_PX_SMALL, u->name, false, AJ_T_INK, 15);
    aj_text_center_t(fb, AJ_W / 2, AJ_BODY_TOP + 214, AJ_PX_H2, prompt(), true, AJ_T_INK, 15);
    if (s_mode == AJ_PP_SHOW_CODE) {
        EpdRect c = { AJ_MARGIN, 470, AJ_W - 2 * AJ_MARGIN, 170 };
        aj_card_dark(fb, c);
        char spaced[24];
        snprintf(spaced, sizeof(spaced), "%.4s %.4s", s_code, s_code + 4);
        aj_text_center_t(fb, c.x + (c.width - 6) / 2, c.y + 40, 80, spaced, true, 15, 0);
        aj_text_wrap_t(fb, AJ_MARGIN, 680, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 14,
                       "只显示这一次。抄在纸上收好：在密码页点「忘记密码」输入它，会清除开机密码和家长密码，并关闭所有儿童模式。",
                       4, false, AJ_T_INK, 15);
        s_ok_r = (EpdRect){ AJ_MARGIN, 900, AJ_W - 2 * AJ_MARGIN, 110 };
        aj_button(fb, s_ok_r, "我记下了", true);
        return;
    }
    draw_slots(fb, 440);
    const int left = ajie_pin_lock_left_s();
    char msg[64];
    if (left > 0) snprintf(msg, sizeof(msg), "错误次数过多，请 %d 秒后再试", left);
    else snprintf(msg, sizeof(msg), "%s", s_msg);
    if (msg[0]) aj_text_center_t(fb, AJ_W / 2, 540, AJ_PX_SMALL, msg, true, AJ_T_INK, 15);
    s_last_lock_s = left;
    aj_keypad(fb, (EpdRect){ AJ_MARGIN, PAD_Y, AJ_W - 2 * AJ_MARGIN, PAD_H }, 3, 4, k_keys, 1u << 11, s_key_r);
    if ((s_mode == AJ_PP_UNLOCK || s_mode == AJ_PP_VERIFY) && ajie_pin_has_recovery()) {
        s_forgot_r = (EpdRect){ AJ_W / 2 - 130, PAD_Y + PAD_H + 22, 260, 70 };
        aj_text_center_t(fb, AJ_W / 2, s_forgot_r.y + 16, AJ_PX_SMALL, "忘记密码", true, AJ_T_INK, 15);
        aj_fill(fb, (EpdRect){ AJ_W / 2 - 60, s_forgot_r.y + 16 + AJ_PX_SMALL + 10, 120, 3 }, AJ_INK);
    }
}

static void finish_ok(app_ctx_t* ctx) {
    if (s_slot == AJ_PIN_PARENT) ajie_guard_parent_ok();
    switch (s_act) {
        case AJ_ACT_OPEN: ajie_guard_after(s_target); break;
        case AJ_ACT_CLEAR:
            ajie_pin_clear(s_slot);
            if (s_slot == AJ_PIN_PARENT) {
                // 没有家长密码，儿童模式就形同虚设：一起关掉。/ Kid mode means nothing without a parent passcode: turn it off too.
                for (int i = 0; i < AJ_USER_MAX; i++) ajie_kid_set_on(i, false);
                ajie_toast_set("已清除家长密码，儿童模式已关闭");
            } else ajie_toast_set("已关闭开机密码");
            break;
        case AJ_ACT_SET:
            s_mode = AJ_PP_SET;
            s_act = AJ_ACT_NONE;
            s_stage = 0;
            s_buf[0] = s_msg[0] = 0;
            return;
        case AJ_ACT_NEW_CODE:
            if (ajie_pin_new_recovery(s_code)) { s_mode = AJ_PP_SHOW_CODE; s_act = AJ_ACT_NONE; return; }
            ajie_toast_set("生成失败，请重试");
            break;
        case AJ_ACT_REST_15: ajie_guard_rest_extend(15); break;
        case AJ_ACT_REST_DAY: ajie_guard_rest_extend(0); break;
        default: break;
    }
    ctx->request_return = true;
}

static app_redraw_t submit(app_ctx_t* ctx) {
    const int len = (int)strlen(s_buf);
    if (ajie_pin_lock_left_s() > 0) return APP_REDRAW_PAGE;
    if (s_mode == AJ_PP_RECOVER) {
        if (len != AJ_RECOVERY_LEN) { snprintf(s_msg, sizeof(s_msg), "恢复码是 8 位数字"); return APP_REDRAW_PAGE; }
        aj_pin_result_t r = ajie_pin_recover(s_buf);
        s_buf[0] = 0;
        if (r == AJ_PIN_OK) {
            ajie_guard_unlocked();
            ajie_toast_set("已清除全部密码，儿童模式已关闭");
            ctx->request_return = true;
            return APP_REDRAW_NONE;
        }
        snprintf(s_msg, sizeof(s_msg), "恢复码不对（已错 %d 次）", ajie_pin_fails());
        return APP_REDRAW_PAGE;
    }
    if (len < AJ_PIN_MIN) { snprintf(s_msg, sizeof(s_msg), "至少 4 位"); return APP_REDRAW_PAGE; }
    if (s_mode == AJ_PP_SET) {
        if (s_stage == 0) {
            snprintf(s_first, sizeof(s_first), "%s", s_buf);
            s_stage = 1;
            s_buf[0] = s_msg[0] = 0;
            return APP_REDRAW_PAGE;
        }
        const bool same = !strcmp(s_first, s_buf);
        memset(s_first, 0, sizeof(s_first));
        if (!same) { s_stage = 0; s_buf[0] = 0; snprintf(s_msg, sizeof(s_msg), "两次不一致，请重新输入"); return APP_REDRAW_PAGE; }
        const bool ok = ajie_pin_set(s_slot, s_buf);
        memset(s_buf, 0, sizeof(s_buf));
        if (!ok) { s_stage = 0; snprintf(s_msg, sizeof(s_msg), "保存失败，请重试"); return APP_REDRAW_PAGE; }
        if (s_slot == AJ_PIN_PARENT) ajie_guard_parent_ok();
        // 第一次设密码时给出恢复码。/ The first passcode comes with a recovery code.
        if (!ajie_pin_has_recovery() && ajie_pin_new_recovery(s_code)) {
            s_mode = AJ_PP_SHOW_CODE;
            return APP_REDRAW_PAGE;
        }
        ajie_toast_set(s_slot == AJ_PIN_BOOT ? "开机密码已设置" : "家长密码已设置");
        if (s_act == AJ_ACT_OPEN) ajie_guard_after(s_target);
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    aj_pin_result_t r = ajie_pin_check(s_slot, s_buf);
    memset(s_buf, 0, sizeof(s_buf));
    if (r == AJ_PIN_OK) {
        s_msg[0] = 0;
        if (s_mode == AJ_PP_UNLOCK) { ajie_guard_unlocked(); ctx->request_return = true; return APP_REDRAW_NONE; }
        finish_ok(ctx);
        return ctx->request_return ? APP_REDRAW_NONE : APP_REDRAW_PAGE;
    }
    if (r == AJ_PIN_WRONG) snprintf(s_msg, sizeof(s_msg), "密码不对，还能再试 %d 次", AJ_PIN_TRIES - ajie_pin_fails());
    else s_msg[0] = 0;
    return APP_REDRAW_PAGE;
}

static app_redraw_t pin_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (cancellable() && ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) return cancel(ctx);
    if (s_mode == AJ_PP_SHOW_CODE) {
        if (!ui_rect_hit(s_ok_r, ev->x0, ev->y0)) return APP_REDRAW_NONE;
        memset(s_code, 0, sizeof(s_code));
        ajie_toast_set(s_slot == AJ_PIN_BOOT ? "开机密码已设置" : "密码已设置");
        if (s_act == AJ_ACT_OPEN || s_target) ajie_guard_after(s_target);
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    if (s_forgot_r.width && ui_rect_hit(s_forgot_r, ev->x0, ev->y0)) {
        s_from_unlock = s_mode == AJ_PP_UNLOCK;
        s_mode = AJ_PP_RECOVER;
        s_buf[0] = s_msg[0] = 0;
        return APP_REDRAW_PAGE;
    }
    const int k = aj_keypad_hit(s_key_r, k_keys, 12, ev->x0, ev->y0);
    if (k < 0 || ajie_pin_lock_left_s() > 0) return APP_REDRAW_NONE;
    const size_t len = strlen(s_buf);
    if (k == 9) { if (len) s_buf[len - 1] = 0; }
    else if (k == 11) return submit(ctx);
    else if ((int)len < want_len()) { s_buf[len] = k_keys[k][0]; s_buf[len + 1] = 0; }
    s_msg[0] = 0;
    // 只刷数字格那一条。/ Push only the digit row.
    ui_clear_rect_fast(ctx->fb, (EpdRect){ 0, 430, AJ_W, 160 });
    draw_slots(ctx->fb, 440);
    return APP_REDRAW_AREA;
}

static EpdRect pin_area(app_ctx_t* ctx) { (void)ctx; return (EpdRect){ 0, 430, AJ_W, 160 }; }

static app_redraw_t pin_key(app_ctx_t* ctx, int key) {
    if (key == UI_KEY_2) return APP_REDRAW_CLEAN;
    if (key == UI_KEY_3 && cancellable()) return cancel(ctx);
    return APP_REDRAW_NONE;
}

// 锁定倒计时每秒走一下。/ Tick the lockout countdown every second.
static app_redraw_t pin_tick(app_ctx_t* ctx) {
    (void)ctx;
    const int left = ajie_pin_lock_left_s();
    if (left == s_last_lock_s || s_mode == AJ_PP_SHOW_CODE) return APP_REDRAW_NONE;
    return APP_REDRAW_PAGE;
}

static void pin_enter(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(false); s_buf[0] = 0; }
static void pin_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    memset(s_buf, 0, sizeof(s_buf));
    memset(s_first, 0, sizeof(s_first));
}

const app_desc_t app_ajie_pinpad = {
    .title = "密码 Passcode",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .on_enter = pin_enter,
    .on_exit = pin_exit,
    .render = pin_render,
    .on_gesture = pin_gesture,
    .on_key = pin_key,
    .on_tick = pin_tick,
    .area_hint = pin_area,
};

/* ---- 休息页 / Rest page ---- */

static EpdRect s_rest_more, s_rest_day;

static void rest_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    EpdRect hero = { AJ_MARGIN, AJ_STATUS_H + 40, AJ_W - 2 * AJ_MARGIN, 420 };
    aj_card_dark(fb, hero);
    aj_text_center_t(fb, hero.x + (hero.width - 6) / 2, hero.y + 70, 96, "休息一下", true, 15, 0);
    char line[64];
    snprintf(line, sizeof(line), "今天读了 %d 分钟", ajie_guard_used_min());
    aj_text_center_t(fb, hero.x + (hero.width - 6) / 2, hero.y + 220, AJ_PX_H2, line, false, 15, 0);
    snprintf(line, sizeof(line), "每日上限 %d 分钟", ajie_guard_limit_min());
    aj_text_center_t(fb, hero.x + (hero.width - 6) / 2, hero.y + 290, AJ_PX_SMALL, line, false, 15, 0);
    // 十格方块：满格。/ Ten full block cells.
    const int cw = 44, gap = 10, w = 10 * cw + 9 * gap;
    for (int i = 0; i < 10; i++) aj_fill(fb, (EpdRect){ (AJ_W - w) / 2 + i * (cw + gap), hero.y + 350, cw, 30 }, AJ_WHITE);
    aj_text_wrap_t(fb, AJ_MARGIN, hero.y + hero.height + 40, AJ_W - 2 * AJ_MARGIN, AJ_PX_BODY, AJ_PX_BODY + 16,
                   "眼睛和身体都需要休息。明天再接着读吧！", 2, false, AJ_T_INK, 15);
    s_rest_more = (EpdRect){ AJ_MARGIN, 820, AJ_W - 2 * AJ_MARGIN, 110 };
    s_rest_day = (EpdRect){ AJ_MARGIN, 960, AJ_W - 2 * AJ_MARGIN, 110 };
    aj_button(fb, s_rest_more, "家长解锁：再读 15 分钟", true);
    aj_button(fb, s_rest_day, "家长解锁：今天不限", false);
}

static app_redraw_t rest_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(s_rest_more, ev->x0, ev->y0)) ajie_pinpad_start(ctx, AJ_PP_VERIFY, AJ_PIN_PARENT, AJ_ACT_REST_15, NULL);
    else if (ui_rect_hit(s_rest_day, ev->x0, ev->y0)) ajie_pinpad_start(ctx, AJ_PP_VERIFY, AJ_PIN_PARENT, AJ_ACT_REST_DAY, NULL);
    return APP_REDRAW_NONE;
}

static app_redraw_t rest_tick(app_ctx_t* ctx) {
    if (!ajie_guard_rest_due()) ctx->request_return = true;
    return APP_REDRAW_NONE;
}

static app_redraw_t rest_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    return key == UI_KEY_2 ? APP_REDRAW_CLEAN : APP_REDRAW_NONE;
}

static void plain_enter(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(false); }
static void plain_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

const app_desc_t app_ajie_rest = {
    .title = "休息 Rest",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .on_enter = plain_enter,
    .on_exit = plain_exit,
    .render = rest_render,
    .on_gesture = rest_gesture,
    .on_key = rest_key,
    .on_tick = rest_tick,
};

/* ---- 护眼提醒 / Eye care ---- */

#define EYE_SECONDS 20
static int64_t s_eye_t0;
static int s_eye_shown = -1;

static int eye_left(int64_t now) {
    const int left = EYE_SECONDS - (int)((now - s_eye_t0) / 1000);
    return left < 0 ? 0 : left;
}

static void eye_number(uint8_t* fb, int left) {
    EpdRect b = { AJ_W / 2 - 150, 640, 300, 240 };
    aj_card(fb, b);
    char s[12];
    snprintf(s, sizeof(s), "%d", left);
    aj_text_center_t(fb, b.x + (b.width - 6) / 2, b.y + 40, AJ_PX_HERO, s, true, AJ_T_INK, 15);
}

static void eye_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    EpdRect hero = { AJ_MARGIN, AJ_STATUS_H + 40, AJ_W - 2 * AJ_MARGIN, 300 };
    aj_card_dark(fb, hero);
    aj_text_center_t(fb, hero.x + (hero.width - 6) / 2, hero.y + 60, 88, "看看远处", true, 15, 0);
    aj_text_center_t(fb, hero.x + (hero.width - 6) / 2, hero.y + 190, AJ_PX_BODY, "已经读了 20 分钟", false, 15, 0);
    aj_text_wrap_t(fb, AJ_MARGIN, hero.y + hero.height + 50, AJ_W - 2 * AJ_MARGIN, AJ_PX_BODY, AJ_PX_BODY + 16,
                   "抬起头，看 6 米外的东西 20 秒，眨眨眼。", 2, false, AJ_T_INK, 15);
    s_eye_shown = eye_left(ctx->now_ms);
    eye_number(fb, s_eye_shown);
    // 三块方块装饰：远、中、近。/ Three blocks: far, middle, near.
    for (int i = 0; i < 3; i++) {
        const int sz = 40 + i * 24;
        aj_fill(fb, (EpdRect){ AJ_W / 2 - 150 + i * 110, 1000 - sz, sz, sz }, AJ_INK);
    }
}

static app_redraw_t eye_tick(app_ctx_t* ctx) {
    const int left = eye_left(ctx->now_ms);
    if (left == 0) { ajie_guard_eyes_done(); ctx->request_return = true; return APP_REDRAW_NONE; }
    if (left == s_eye_shown) return APP_REDRAW_NONE;
    s_eye_shown = left;
    ui_clear_rect_fast(ctx->fb, (EpdRect){ AJ_W / 2 - 150, 640, 300, 240 });
    eye_number(ctx->fb, left);
    return APP_REDRAW_AREA;
}

static EpdRect eye_area(app_ctx_t* ctx) { (void)ctx; return (EpdRect){ AJ_W / 2 - 150, 640, 300, 240 }; }

static void eye_enter(app_ctx_t* ctx) { s_eye_t0 = ctx->now_ms; plain_enter(ctx); }

const app_desc_t app_ajie_eyes = {
    .title = "护眼 Eyes",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .on_enter = eye_enter,
    .on_exit = plain_exit,
    .render = eye_render,
    .on_key = rest_key,
    .on_tick = eye_tick,
    .area_hint = eye_area,
};

/* ---- 密码与安全 / Passcodes & security ---- */

enum { S_BOOT = 0, S_BOOT_CHANGE, S_PARENT, S_PARENT_CLEAR, S_CODE, S_N };
static EpdRect s_sec_hit[S_N];

// 设置页同款的一行：黑底图标块、名称、右侧开关/取值/箭头。/ A settings-style row.
void ajie_lp_row(uint8_t* fb, EpdRect card, int ry, int rh, aj_icon_t icon, const char* label, const char* value,
                 int kind, bool on, bool last);
void ajie_lp_row(uint8_t* fb, EpdRect card, int ry, int rh, aj_icon_t icon, const char* label, const char* value,
                 int kind, bool on, bool last) {
    const int cy = ry + rh / 2;
    aj_fill(fb, (EpdRect){ card.x + 22, cy - 28, 56, 56 }, AJ_INK);
    aj_icon(fb, card.x + 30, cy - 20, icon, 40, AJ_WHITE, AJ_INK);
    aj_text_t(fb, card.x + 100, cy - AJ_PX_BODY / 2 - 3, AJ_PX_BODY, label, false, AJ_T_INK, 15);
    const int xr = card.x + card.width - 30;
    if (kind == 1) aj_switch(fb, xr, cy, on);
    else {
        int vx = xr;
        if (kind == 0) { aj_icon(fb, xr - 30, cy - 20, AJ_ICON_CHEVRON, 40, AJ_INK, AJ_WHITE); vx -= 40; }
        if (value && value[0]) aj_text_right_t(fb, vx, cy - AJ_PX_SMALL / 2 - 2, AJ_PX_SMALL, value, false, AJ_T_INK, 15);
    }
    if (!last) aj_fill(fb, (EpdRect){ card.x + 100, ry + rh - 1, card.width - 130, 2 }, AJ_LINE);
}

static void sec_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "密码与安全", true, NULL);
    memset(s_sec_hit, 0, sizeof(s_sec_hit));
    const bool boot = ajie_pin_is_set(AJ_PIN_BOOT), parent = ajie_pin_is_set(AJ_PIN_PARENT);
    const int rh = 100, W = AJ_W - 2 * AJ_MARGIN - 6;
    int y = AJ_BODY_TOP + 20;
    y += aj_group_title(fb, AJ_MARGIN, y, W, "开机密码");
    int n = boot ? 2 : 1;
    EpdRect card = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, n * rh };
    aj_card(fb, card);
    ajie_lp_row(fb, card, y, rh, AJ_ICON_LOCK, "开机与唤醒要密码", NULL, 1, boot, n == 1);
    s_sec_hit[S_BOOT] = (EpdRect){ card.x, y, card.width, rh };
    if (boot) {
        ajie_lp_row(fb, card, y + rh, rh, AJ_ICON_LOCK, "修改开机密码", NULL, 0, false, true);
        s_sec_hit[S_BOOT_CHANGE] = (EpdRect){ card.x, y + rh, card.width, rh };
    }
    y += card.height + 24;
    y += aj_group_title(fb, AJ_MARGIN, y, W, "家长密码（儿童模式）");
    n = parent ? 2 : 1;
    card = (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, n * rh };
    aj_card(fb, card);
    ajie_lp_row(fb, card, y, rh, AJ_ICON_USER, parent ? "修改家长密码" : "设置家长密码", parent ? "已设置" : "未设置", 0, false, n == 1);
    s_sec_hit[S_PARENT] = (EpdRect){ card.x, y, card.width, rh };
    if (parent) {
        ajie_lp_row(fb, card, y + rh, rh, AJ_ICON_TRASH, "清除家长密码", NULL, 2, false, true);
        s_sec_hit[S_PARENT_CLEAR] = (EpdRect){ card.x, y + rh, card.width, rh };
    }
    y += card.height + 24;
    if (boot || parent) {
        y += aj_group_title(fb, AJ_MARGIN, y, W, "恢复码");
        card = (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, rh };
        aj_card(fb, card);
        ajie_lp_row(fb, card, y, rh, AJ_ICON_REFRESH, "生成新恢复码", ajie_pin_has_recovery() ? "旧码作废" : "还没有", 0, false, true);
        s_sec_hit[S_CODE] = card;
        y += card.height + 24;
    }
    aj_text_wrap_t(fb, AJ_MARGIN, y + 6, AJ_W - 2 * AJ_MARGIN, AJ_PX_TINY, AJ_PX_TINY + 12,
                   "连续错 5 次锁 1 分钟。忘记密码：在密码页点「忘记密码」输入 8 位恢复码。恢复码也丢了，只能用 USB 擦除设置分区（Wi-Fi 与默认用户的进度会一起清空）。",
                   5, false, AJ_T_INK, 15);
}

static app_redraw_t sec_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    const bool boot = ajie_pin_is_set(AJ_PIN_BOOT), parent = ajie_pin_is_set(AJ_PIN_PARENT);
    int hit = -1;
    for (int i = 0; i < S_N; i++) if (s_sec_hit[i].height && ui_rect_hit(s_sec_hit[i], ev->x0, ev->y0)) hit = i;
    switch (hit) {
        case S_BOOT:
            if (boot) ajie_pinpad_start(ctx, AJ_PP_VERIFY, AJ_PIN_BOOT, AJ_ACT_CLEAR, NULL);
            else ajie_pinpad_start(ctx, AJ_PP_SET, AJ_PIN_BOOT, AJ_ACT_NONE, NULL);
            break;
        case S_BOOT_CHANGE: ajie_pinpad_start(ctx, AJ_PP_VERIFY, AJ_PIN_BOOT, AJ_ACT_SET, NULL); break;
        case S_PARENT:
            if (parent) ajie_pinpad_start(ctx, AJ_PP_VERIFY, AJ_PIN_PARENT, AJ_ACT_SET, NULL);
            else ajie_pinpad_start(ctx, AJ_PP_SET, AJ_PIN_PARENT, AJ_ACT_NONE, NULL);
            break;
        case S_PARENT_CLEAR: ajie_pinpad_start(ctx, AJ_PP_VERIFY, AJ_PIN_PARENT, AJ_ACT_CLEAR, NULL); break;
        case S_CODE:
            ajie_pinpad_start(ctx, AJ_PP_VERIFY, boot ? AJ_PIN_BOOT : AJ_PIN_PARENT, AJ_ACT_NEW_CODE, NULL);
            break;
        default: break;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_security = {
    .title = "密码与安全 Security",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = plain_enter,
    .on_exit = plain_exit,
    .render = sec_render,
    .on_gesture = sec_gesture,
};
