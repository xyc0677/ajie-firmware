/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 多用户：最多 4 个用户（0 号是默认用户，不能删），头像是方块字母块。用户表与儿童模式配置存主 NVS 命名空间
 * "ajusers"（全机共用）；每个用户自己的数据经 ajie_userdata.h 分开存。切换用户：先落盘当前统计，再重新加载偏好、
 * 统计、成就、背单词，调用方随后回首页。
 *
 * AJie multi-user: up to 4 users (id 0 is the default user and cannot be deleted), avatars are block
 * letters. The user table and kid-mode configs live in the main NVS namespace "ajusers" (device-wide);
 * per-user data is split through ajie_userdata.h. Switching flushes the current stats, then reloads
 * preferences, stats, achievements and word study; the caller then goes home.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ajie_library.h"
#include "ajie_userdata.h"
#include "esp_err.h"

#define AJ_USER_MAX 4
#define AJ_USER_NAME_MAX 28   ///< UTF-8 字节（约 9 个汉字）/ UTF-8 bytes (about 9 CJK chars)
#define AJ_KID_CATS_MAX 96    ///< 允许的书架分类 id，用 '\n' 分隔 / Allowed shelf category ids, '\n'-separated

typedef struct {
    bool used;
    bool kid;                    ///< 儿童模式已打开 / Kid mode on
    char avatar;                 ///< 头像字母 A–Z / Avatar letter
    char name[AJ_USER_NAME_MAX];
} aj_user_t;

typedef struct {
    uint8_t ver;
    uint8_t eye;                 ///< 护眼提醒（每 20 分钟）/ Eye-care reminder every 20 minutes
    uint16_t limit_min;          ///< 每日阅读上限，0 不限 / Daily reading limit, 0 = none
    char cats[AJ_KID_CATS_MAX];  ///< 空 = 全部书 / Empty = all books
} aj_kid_t;

/// 当前用户 id（0..3）。/ Current user id (0..3).
int ajie_user_current(void);
/// 没有返回 NULL。/ NULL when the slot is empty.
const aj_user_t* ajie_user_get(int id);
int ajie_user_count(void);
/// nvs_ext 分区可用（老分区表没有它，此时只能用默认用户）。/ nvs_ext is available (old tables lack it: default user only).
bool ajie_user_ext_ready(void);
/// 新建用户，返回 id，失败 -1（满 4 个或没有 nvs_ext）。/ Create a user; returns the id or -1.
int ajie_user_create(const char* name);
/// 改名（UTF-8，最多 27 字节）；头像取名字里第一个英文字母。/ Rename; the avatar takes the first ASCII letter.
bool ajie_user_rename(int id, const char* name);
/// 删除用户及其全部数据（nvs_ext 命名空间、TF 目录）；0 号和当前用户不能删。
/// Delete a user and all their data (nvs_ext namespaces, TF folder); not user 0 or the current user.
bool ajie_user_delete(int id);
/// 切换当前用户并重新加载各模块；调用方随后回首页。/ Switch and reload modules; the caller then goes home.
bool ajie_user_switch(int id);

/* ---- 儿童模式 / Kid mode ---- */

/// 读配置（没设过给默认：不限时、护眼开、全部书）。/ Read the config (defaults: no limit, eye care on, all books).
void ajie_kid_get(int id, aj_kid_t* out);
bool ajie_kid_set(int id, const aj_kid_t* cfg);
bool ajie_kid_set_on(int id, bool on);
/// 当前用户在儿童模式。/ The current user is in kid mode.
bool ajie_kid_active(void);
/// 儿童模式下这本书能不能看（不在儿童模式总是 true）。/ Whether a book is visible in kid mode (always true otherwise).
bool ajie_kid_book_ok(const aj_book_t* b);
/// 分类 id 是否在允许表里。/ Whether a category id is allowed.
bool ajie_kid_cat_allowed(const aj_kid_t* k, const char* id);
void ajie_kid_cat_toggle(aj_kid_t* k, const char* id);

/* ---- 传书网页 / Transfer page ---- */

/// /ajie?k=users：{"cur":0,"ext":true,"users":[{"id","name","avatar","kid"}]}。
char* ajie_users_json(void);
/// {"rename":{"id":1,"name":"小明"}}；只改名，新建/删除/切换在设备上做。/ Rename only; create/delete/switch on device.
esp_err_t ajie_users_set_json(const char* json);
