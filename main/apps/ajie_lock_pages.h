/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 用户/儿童模式/密码页面之间的内部接口（只给 ajie_guard.c、app_ajie_lock.c、app_ajie_users.c 用）。
 * Internal interface between the users / kid-mode / passcode pages (ajie_guard.c, app_ajie_lock.c,
 * app_ajie_users.c only).
 */
#pragma once

#include "ajie_secure.h"
#include "app.h"

extern const app_desc_t app_ajie_pinpad, app_ajie_rest, app_ajie_eyes, app_ajie_security;
extern const app_desc_t app_ajie_users, app_ajie_namekb, app_ajie_kid;

typedef enum {
    AJ_PP_UNLOCK = 0,  ///< 开机/唤醒解锁，不能取消 / Boot or wake unlock, cannot be cancelled
    AJ_PP_VERIFY,      ///< 校验 slot 的密码 / Verify the slot's passcode
    AJ_PP_SET,         ///< 设新密码（输两次）/ Set a new passcode (entered twice)
    AJ_PP_RECOVER,     ///< 输恢复码 / Enter the recovery code
    AJ_PP_SHOW_CODE,   ///< 显示新恢复码 / Show a new recovery code
} aj_pp_mode_t;

typedef enum {
    AJ_ACT_NONE = 0,
    AJ_ACT_OPEN,       ///< 通过后打开 target / Open target afterwards
    AJ_ACT_CLEAR,      ///< 通过后清除这个 slot 的密码 / Clear this slot's passcode afterwards
    AJ_ACT_SET,        ///< 通过后改设新密码 / Then set a new passcode
    AJ_ACT_REST_15,    ///< 休息页：再读 15 分钟 / Rest page: 15 more minutes
    AJ_ACT_REST_DAY,   ///< 休息页：今天不限 / Rest page: no limit today
    AJ_ACT_NEW_CODE,   ///< 通过后生成新恢复码 / Then make a new recovery code
} aj_pp_act_t;

/// 准备密码页（不切页）；ajie_pinpad_start 再加上切页请求。/ Prepare the passcode page; _start also requests it.
void ajie_pinpad_prepare(aj_pp_mode_t mode, aj_pin_slot_t slot, aj_pp_act_t act, const app_desc_t* target);
void ajie_pinpad_start(app_ctx_t* ctx, aj_pp_mode_t mode, aj_pin_slot_t slot, aj_pp_act_t act, const app_desc_t* target);
/// 家长关卡：儿童模式或已设家长密码时先验证，再打开 target。/ Parent gate: verify first when needed, then open target.
void ajie_parent_gate(app_ctx_t* ctx, const app_desc_t* target);

/* ---- ajie_guard.c ---- */
void ajie_guard_unlocked(void);
void ajie_guard_parent_ok(void);
bool ajie_guard_parent_window(void);
/// 下一轮再打开（等返回请求先回到来源页）。/ Open next tick, after the pending return lands.
void ajie_guard_after(const app_desc_t* page);
/// 休息页解除：加 minutes 分钟，0 = 今天不限。/ Lift the rest page: add minutes, 0 = no limit today.
void ajie_guard_rest_extend(int minutes);
bool ajie_guard_rest_due(void);
void ajie_guard_eyes_done(void);
int ajie_guard_used_min(void);
int ajie_guard_limit_min(void);

/* ---- app_ajie_users.c ---- */
/// 改名键盘：id = -1 新建用户。/ Name keyboard: id -1 creates a user.
/// id >= 0 改该用户名，-1 新建用户，-2 改设备名称。/ id >= 0 renames that user, -1 creates one, -2 edits the device name.
void ajie_namekb_for(int id);
/// 打开共用输入页改名：id -1 新建用户，-2 设备名称，>=0 改这个用户。/ Open the shared input page: id -1 creates a user, -2 edits the device name, >=0 renames that user.
void ajie_namekb_open(app_ctx_t* ctx, int id);
/// 儿童模式设置页的目标用户。/ Target user of the kid settings page.
void ajie_kid_page_for(int id);
