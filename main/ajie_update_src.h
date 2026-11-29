/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 在线更新的“来源选择”逻辑：备用清单地址、清单里的 mirrors 解析、按来源依次重试。不依赖 ESP-IDF（只用 cJSON），
 * 所以可以在主机上直接测试（tools/run_ajie_update_host_test.sh）。
 *
 * Source selection for the online update: fallback manifest URLs, parsing "mirrors" from the manifest, and retrying
 * source by source. No ESP-IDF dependency (cJSON only), so it runs on the host (tools/run_ajie_update_host_test.sh).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"

#define AJ_UPD_URL_MAX 512
/// 清单里每个文件最多记几个镜像地址；加上主地址，每个文件最多尝试 1 + 这么多个来源，每个来源只试一次。
/// Mirror URLs kept per file; with the primary URL each file is tried from at most 1 + this many sources, once each.
#define AJ_UPD_MAX_MIRRORS 3

/// 清单候选地址：先是 url；只有 url 等于默认地址时再依次加上两个备用清单。返回个数（0..3），out 指向传入或常量字符串。
/// Manifest candidates: url first; the two fallback manifests follow only when url equals the default. Returns 0..3.
int ajie_upd_manifest_candidates(const char* url, const char* default_url, const char* fb1, const char* fb2,
                                 const char* out[3]);

/// 解析一个文件对象里的 "mirrors": [url,...]：只收 http(s)、长度合法、与主地址和彼此不重复的，最多 max 个。返回个数。
/// Parse "mirrors" of a file object: keep valid http(s) URLs that differ from the primary and each other, up to max.
int ajie_upd_parse_mirrors(const cJSON* part, const char* primary, char urls[][AJ_UPD_URL_MAX], int max);

/// 单个来源的尝试结果。/ Result of trying one source.
typedef enum {
    AJ_SRC_OK = 0,     ///< 成功，停止 / Success, stop
    AJ_SRC_RETRY = 1,  ///< 这个来源失败（连接、超时、HTTP 错误、校验不符），换下一个 / This source failed, try the next
    AJ_SRC_ABORT = 2,  ///< 不再尝试（用户取消、内存不足等）/ Stop (user cancel, out of memory ...)
} aj_src_result_t;

typedef aj_src_result_t (*ajie_upd_try_fn)(const char* url, int index, void* user);

/// 依次尝试主地址和各镜像，每个来源只试一次。*tried 返回已试个数；返回最后一次结果（成功为 AJ_SRC_OK）。
/// Try the primary URL and then each mirror, once each. *tried gets the attempt count; returns the last result.
aj_src_result_t ajie_upd_try_sources(const char* primary, char mirrors[][AJ_UPD_URL_MAX], int n_mirrors,
                                     ajie_upd_try_fn fn, void* user, int* tried);
