/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 完整备份与恢复：一份 JSON 文件，含 NVS 里 AJie 的各命名空间（aj* 以及阅读进度 rp_books、
 * 阅读设置 read_pico 的字体字号等）、TF 卡 /sdcard/.ajie 下的数据文件（书签、书摘、统计、书架分类、订阅等，
 * 封面缓存和微信读书缓存除外）和背单词进度 /sdcard/words/.ajw。账号密码类（密码、令牌、Cookie、Wi-Fi、
 * 微信读书登录）默认不备份，可在备份页打开“包含账号密码”。备份可以存 TF 卡 /sdcard/.ajie/backup、
 * 传到 WebDAV（<备份目录>/backups/），也可以在传书网页下载和上传。恢复是覆盖写入（备份里没有的项保留），
 * 完成后由调用方重启。
 *
 * AJie full backup and restore: one JSON file with AJie's NVS namespaces (aj*, plus reading progress
 * rp_books and read_pico's font/size settings), the data files under /sdcard/.ajie (bookmarks, notes,
 * stats, shelves, subscriptions…, except cover and WeRead caches) and vocabulary progress in
 * /sdcard/words/.ajw. Credentials (passwords, tokens, cookies, Wi-Fi, WeRead login) are left out unless
 * "include accounts" is switched on. Backups go to the TF card (/sdcard/.ajie/backup), to WebDAV
 * (<backup folder>/backups/), or are downloaded/uploaded on the transfer page. Restore overwrites (items
 * missing from the backup are kept); the caller reboots afterwards.
 *
 * 网络函数阻塞，只能在工作任务里用。/ Network calls block: worker tasks only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#define AJ_BACKUP_TF_DIR "/sdcard/.ajie/backup"
#define AJ_BACKUP_NAME_MAX 64
#define AJ_BACKUP_LIST_MAX 40

typedef struct {
    char name[AJ_BACKUP_NAME_MAX];  ///< 文件名 / File name
    char label[32];                 ///< “2026-11-28 19:05” / Display time
} aj_backup_item_t;

/// 是否包含账号密码（NVS ajbk/sec，默认关）。/ Whether credentials are included (default off).
bool ajie_backup_secrets(void);
void ajie_backup_set_secrets(bool on);

/// 生成备份 JSON（PSRAM，调用方 free）。/ Build the backup JSON (PSRAM, caller frees).
esp_err_t ajie_backup_build(bool secrets, char** out, size_t* len);
/// 恢复一份备份；n_keys / n_files 回填写入个数。ESP_ERR_INVALID_ARG = 不是 AJie 备份。
/// Restore a backup; fills the written key / file counts. INVALID_ARG = not an AJie backup.
esp_err_t ajie_backup_apply(const char* json, size_t len, int* n_keys, int* n_files);

/// 存到 TF 卡，name 回填文件名。/ Save to the TF card; name receives the file name.
esp_err_t ajie_backup_to_tf(char* name, size_t cap);
/// 列出 TF 卡上的备份（新的在前），返回个数。/ List TF backups, newest first.
int ajie_backup_list_tf(aj_backup_item_t* items, int cap);
/// 读 TF 卡上的一份备份到 PSRAM。/ Read a TF backup into PSRAM.
esp_err_t ajie_backup_read_tf(const char* name, char** out, size_t* len);

/// WebDAV：上传、列出、下载（ESP_ERR_NOT_SUPPORTED = 没设置 WebDAV）。/ WebDAV upload, list and download.
esp_err_t ajie_backup_to_dav(char* name, size_t cap);
esp_err_t ajie_backup_list_dav(aj_backup_item_t* items, int cap, int* n);
esp_err_t ajie_backup_read_dav(const char* name, char** out, size_t* len);

/// 传书网页：下载当前备份 / 上传一份到 TF 卡备份目录（之后在设备上选择恢复）。
/// Transfer page: download a fresh backup / upload one into the TF backup folder (restored on the device).
char* ajie_backup_web_get(void);
esp_err_t ajie_backup_web_put(const char* json, size_t len);
