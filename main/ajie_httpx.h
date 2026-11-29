/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 通用 HTTP 请求：任意方法、Basic 认证、自定义头、请求体，响应收进 PSRAM 或直接写文件，手动跟随重定向。
 * 给进度同步、OPDS、WebDAV 用。阻塞调用，只能在工作任务里用。
 *
 * AJie generic HTTP request: any method, Basic auth, custom headers and a body; the response goes to a
 * PSRAM buffer or straight to a file, following redirects by hand. Used by progress sync, OPDS and WebDAV.
 * Blocking: worker tasks only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "esp_err.h"

typedef struct {
    const char* method;            ///< "GET" / "PUT" / "POST" / "PROPFIND" / "MKCOL"，NULL 为 GET
    const char* url;
    const char* user;              ///< 非空则加 Basic 认证 / Basic auth when non-empty
    const char* pass;
    const char* const* headers;    ///< 名、值成对，NULL 结尾，可为 NULL / Name/value pairs ending in NULL
    const char* body;              ///< 请求体，可为 NULL / Request body or NULL
    size_t body_len;
    const char* content_type;
    size_t max;                    ///< 内存响应上限（字节）/ In-memory response limit
    FILE* sink;                    ///< 非空则把正文写进文件（不进内存）/ Write the body to this file instead of memory
    size_t sink_limit;             ///< 写文件上限，0 不限 / File size limit, 0 = none
    void (*progress)(size_t done, size_t total, void* user);
    void* progress_user;
    volatile bool* cancel;
    int timeout_ms;                ///< 0 用默认 15 秒 / 0 = default 15 s
    /// 断点续传：sink 里已有的字节数，>0 时发 Range: bytes=N-。服务器回 206 就接着写；回 200 就把 sink
    /// 截断重写。进度回调里的 done/total 含这部分。
    /// Resume: bytes already in the sink; >0 sends Range: bytes=N-. On 206 the body is appended; on 200 the
    /// sink is truncated and rewritten. Progress done/total include these bytes.
    size_t resume_from;
} ajx_req_t;

typedef struct {
    int status;     ///< HTTP 状态码，连不上为 0 / HTTP status, 0 when unreachable
    char* body;     ///< 正文（0 结尾，调用方 free），写文件时为 NULL / Body (NUL-terminated, caller frees); NULL with a sink
    size_t len;
    bool partial;   ///< 服务器按 Range 回了 206（续传成功）/ Server answered the Range with 206 (resumed)
} ajx_resp_t;

/// 发请求。网络层失败返回错误；任何 HTTP 状态都算 ESP_OK，由调用方看 status。
/// Send a request. Transport failures return an error; any HTTP status is ESP_OK and left to the caller.
esp_err_t ajx_request(const ajx_req_t* req, ajx_resp_t* resp);
void ajx_resp_free(ajx_resp_t* resp);
/// 把相对地址按 base 解析成绝对地址（不处理 ..）。/ Resolve ref against base (no .. handling).
void ajx_resolve(const char* base, const char* ref, char* out, size_t cap);
/// 地址里的主机名（显示用）。/ Host part of a URL, for display.
void ajx_host(const char* url, char* out, size_t cap);
/// 百分号解码。/ Percent-decode.
void ajx_url_decode(const char* in, char* out, size_t cap);
