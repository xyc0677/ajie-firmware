/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 同步与书源的配置：KOReader 进度同步、两个 OPDS 书库、WebDAV。存在 NVS 命名空间 "ajsync"。
 * 地址和账号只在传书网页里填（这里提供网页设置项），设备上只显示和开关。密码不回显；KOReader 只存密码的 MD5。
 *
 * AJie sync and book-source settings: KOReader progress sync, two OPDS catalogs and WebDAV, in NVS
 * namespace "ajsync". Addresses and accounts are entered on the transfer page (items provided here);
 * the device only shows and toggles them. Passwords are never echoed; KOReader keeps only the MD5.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "esp_err.h"

#define AJ_SYNC_URL_MAX 256
#define AJ_SYNC_USER_MAX 64
#define AJ_SYNC_PASS_MAX 64
#define AJ_KOSYNC_DEFAULT_URL "https://sync.koreader.rocks"

typedef enum { AJ_SRC_KOSYNC = 0, AJ_SRC_OPDS1, AJ_SRC_OPDS2, AJ_SRC_DAV, AJ_SRC_COUNT } aj_src_t;

typedef struct {
    char url[AJ_SYNC_URL_MAX + 1];
    char user[AJ_SYNC_USER_MAX + 1];
    char pass[AJ_SYNC_PASS_MAX + 1];  ///< KOReader 为密码 MD5 / MD5 of the password for KOReader
} aj_src_cfg_t;

/// 读某个来源的地址和账号；地址为空返回 false（KOReader 地址空时用默认服务器，按用户名判断）。
/// Read a source's address and account; false when unset (KOReader falls back to the default server and checks the user).
bool ajie_sync_cfg_get(aj_src_t src, aj_src_cfg_t* out);
/// 显示用：主机名或“未设置”。/ For display: host name or "未设置".
void ajie_sync_cfg_label(aj_src_t src, char* out, size_t cap);

/// KOReader 同步总开关。/ KOReader sync master switch.
bool ajie_kosync_enabled(void);
void ajie_kosync_set_enabled(bool on);
/// 开书拉取、合书上传。/ Pull on open, push on close.
bool ajie_kosync_auto(void);
void ajie_kosync_set_auto(bool on);
/// 书籍标识：0 文件内容局部 MD5（与 KOReader 一致），1 文件名 MD5。/ Document id: 0 partial content MD5, 1 filename MD5.
int ajie_kosync_id_mode(void);
/// 开书时别的设备的进度更新（比本机新）怎么处理：0 询问（默认）1 自动跳转 2 忽略。
/// What to do on open when another device holds a newer position: 0 ask (default), 1 jump automatically, 2 ignore.
int ajie_kosync_conflict_mode(void);
void ajie_kosync_set_conflict_mode(int mode);
/// WebDAV 备份目录（相对 WebDAV 地址），默认 AJie。/ WebDAV backup folder relative to the address, default AJie.
void ajie_dav_backup_dir(char* out, size_t cap);

/// 给传书网页的设置项追加到 items 数组。/ Append transfer-page setting items.
void ajie_sync_settings_items(cJSON* items);
/// 应用网页修改；未知键忽略，非法值返回 ESP_ERR_INVALID_ARG。/ Apply page changes; unknown keys ignored.
esp_err_t ajie_sync_settings_apply(cJSON* root);

/// 32 位小写十六进制 MD5。/ Lower-case hex MD5.
void ajie_md5_hex(const void* data, size_t len, char out[33]);
