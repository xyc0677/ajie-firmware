/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 联网小工具：HTTPS GET 到 PSRAM 缓冲（校验证书）。只能在工作任务里调用。
 * AJie network helper: HTTPS GET into a PSRAM buffer (certificates verified). Worker tasks only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/// 取回响应正文（以 0 结尾，调用方 free）。/ Fetch the response body (NUL-terminated; caller frees).
esp_err_t ajie_https_get(const char* url, char** body, size_t* len, size_t max);
/// 设备当前是否连着 Wi-Fi（STA 有地址）。/ Whether the device has a Wi-Fi station address.
bool ajie_net_online(void);

/// 下载进度回调：done 已写字节，total 总字节（未知为 0）；返回 false 取消。
/// Download progress: done bytes written, total bytes (0 when unknown); return false to cancel.
typedef bool (*ajie_dl_progress_t)(uint64_t done, uint64_t total, void* user);
/// HTTPS 下载到文件：跟随重定向（最多 5 次），边下边写 path.part，完成后改名为 path；
/// 失败或取消删掉半截文件。取消返回 ESP_ERR_INVALID_STATE，空间不够返回 ESP_ERR_NO_MEM。只能在工作任务里调用。
/// HTTPS download to a file: follows up to 5 redirects, streams into path.part and renames to path
/// when done; failure or cancel removes the partial file. Cancel returns ESP_ERR_INVALID_STATE,
/// not enough space ESP_ERR_NO_MEM. Worker tasks only.
esp_err_t ajie_https_download(const char* url, const char* path, uint64_t free_bytes, ajie_dl_progress_t cb,
                              void* user);

/// 流式下载的接收端：先收到一次 (NULL, 0, total)（响应头已到，total 未知为 0，可据此拒绝），之后按块收到数据。
/// 返回非 ESP_OK 即中止下载。/ Streaming sink: first called once with (NULL, 0, total) when the headers arrive (total 0
/// when unknown; refuse by returning an error), then once per chunk. Any non-ESP_OK aborts the download.
typedef esp_err_t (*ajie_dl_sink_t)(const uint8_t* data, size_t n, uint64_t total, void* user);
/// HTTPS 流式下载：跟随重定向（最多 5 次），数据直接交给 sink（不落文件，固件在线升级用）。只能在工作任务里调用。
/// HTTPS streaming download: follows up to 5 redirects and hands the data to sink (no file; used by the online
/// firmware update). Worker tasks only.
esp_err_t ajie_https_stream(const char* url, ajie_dl_sink_t sink, void* sink_user, ajie_dl_progress_t cb, void* user);
