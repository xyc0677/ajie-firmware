/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 用户数据根：各模块取“NVS 命名空间 / TF 卡数据目录”只走这里，换用户时数据自然分开。
 *   - NVS：默认用户（0 号）沿用主 NVS 里的原命名空间（升级无感）；1–3 号用户放 nvs_ext 分区，命名空间为
 *     "u<id>_<原名>"（截到 15 字节），例如 u1_rp_books、u2_ajstat。
 *   - TF 卡：默认用户沿用 /sdcard/.ajie；其他用户为 /sdcard/.ajie/users/<id>。
 * 主机预览/测试（没有 ESP_PLATFORM）里这些函数退化为原来的固定名字与路径，不需要额外链接。
 *
 * AJie user data root: modules take their NVS namespace / TF data folder only from here, so data
 * splits per user automatically.
 *   - NVS: the default user (id 0) keeps the original namespaces in the main NVS (seamless upgrade);
 *     users 1-3 live in the nvs_ext partition as "u<id>_<name>" (cut to 15 bytes), e.g. u1_rp_books.
 *   - TF card: the default user keeps /sdcard/.ajie; others use /sdcard/.ajie/users/<id>.
 * Host previews/tests (no ESP_PLATFORM) fall back to the fixed names and paths, no extra linking needed.
 */
#pragma once

#include <stddef.h>
#include <stdio.h>

#include "nvs.h"

#define AJ_DATA_ROOT "/sdcard/.ajie"

#ifdef ESP_PLATFORM
/// 按当前用户打开命名空间（语义同 nvs_open）。/ Open a namespace for the current user (same contract as nvs_open).
esp_err_t ajie_user_nvs_open(const char* ns, nvs_open_mode_t mode, nvs_handle_t* h);
/// 同上，但放扩展 NVS 分区（按书的小数据用；扩展分区不可用时退回主 NVS）。/ Same, in the extra NVS partition (per-book small data; main NVS when unavailable).
esp_err_t ajie_user_nvs_open_ext(const char* ns, nvs_open_mode_t mode, nvs_handle_t* h);
/// 当前用户的 TF 数据目录（不建目录）。/ The current user's TF data folder (not created).
const char* ajie_user_dir(void);
/// 拼当前用户数据目录下的路径并建好用户目录；返回 snprintf 的长度。/ Join a path under the user folder (creating it).
int ajie_user_path(char* out, size_t cap, const char* rel);
#else
#define ajie_user_nvs_open nvs_open
#define ajie_user_nvs_open_ext nvs_open
static inline const char* ajie_user_dir(void) { return AJ_DATA_ROOT; }
static inline int ajie_user_path(char* out, size_t cap, const char* rel) {
    return snprintf(out, cap, AJ_DATA_ROOT "/%s", rel);
}
#endif
