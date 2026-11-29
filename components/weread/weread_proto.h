/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-FileCopyrightText: 2026 CrossMux / CrossPoint Reader contributors (WeReadWebApi)
 * SPDX-License-Identifier: MIT
 *
 * 微信读书协议的纯函数部分：签名、_e() 编号、章节解码、XHTML 清洗、文件名与 JSON 小工具。
 * 不碰网络、NVS 或文件，主机测试直接编译本文件。移植自 CrossMux lib/WeReadWebApi（MIT）。
 *
 * Pure WeRead protocol helpers: signing, _e() id encoding, chapter decoding, XHTML sanitising,
 * file-name and JSON helpers. No network, NVS or files, so host tests compile this file directly.
 * Ported from CrossMux lib/WeReadWebApi (MIT).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

/// 浏览器 UA；appId 由它推导，必须与请求头一致。/ Browser UA; appId derives from it and must match the header.
#define WR_USER_AGENT                                                                          \
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) " \
    "Chrome/135.0.0.0 Safari/537.36 Edg/135.0.0.0"
/// 阅读页没给 token 时网页版用的默认值。/ Default reader token the web app uses when the page has none.
#define WR_DEFAULT_READER_TOKEN "3c5c8717f3daf09iop3423zafeqoi"

// ---- 散列 / Hashes ----
void wr_md5_hex(const void* data, size_t len, char out[33]);
void wr_sha256_hex(const void* data, size_t len, char out[65]);
uint32_t wr_crc32(uint32_t crc, const void* data, size_t len);  ///< 标准 ZIP CRC32，初值 0 / Standard ZIP CRC32, start with 0
uint32_t wr_fnv1a(const char* s);

// ---- 请求签名 / Request signing ----
/// 网页版 _e()：书号、章节号、时间戳的混淆编码。/ The web app's _e() obfuscated id encoding.
bool wr_encode_id(const char* value, char* out, size_t cap);
/// 对 query 串求 s 签名（十六进制）。/ Compute the s signature (hex) over a query string.
bool wr_sign_query(const char* query, char* out, size_t cap);
/// RFC 3986 非保留字符外全部 %XX。/ Percent-encode everything except RFC 3986 unreserved chars.
bool wr_url_encode(const char* value, char* out, size_t cap);
/// 由 UA 推导 appId（wb...h<hash>）。/ Derive the appId (wb...h<hash>) from the UA.
bool wr_make_app_id(const char* user_agent, char* out, size_t cap);
/// 只含字母数字、- 和 _ 的非空串。/ Non-empty string of alnum, '-' and '_' only.
bool wr_safe_token(const char* value);
/// 阅读页地址 https://weread.qq.com/web/reader/<_e(book)>k<_e(chapter)>。
/// Reader page URL https://weread.qq.com/web/reader/<_e(book)>k<_e(chapter)>.
bool wr_reader_url(const char* book_id, const char* chapter_uid, char* out, size_t cap);
/// /web/book/chapter/e_* 与 t_* 的 JSON 请求体；ts 为 unix 秒，rnd 为 0..9999 随机数。
/// JSON body for /web/book/chapter/e_* and t_*; ts is unix seconds, rnd a 0..9999 random number.
bool wr_make_content_body(const char* book_id, const char* chapter_uid, const char* psvts, uint32_t ts, uint32_t rnd,
                          char* out, size_t cap);

typedef struct {
    const char* book_id;
    const char* chapter_uid;
    uint32_t chapter_idx;
    uint32_t chapter_offset;
    const char* chapter_title;
    uint32_t progress;    ///< 0..100
    uint32_t now;         ///< unix 秒 / unix seconds
    const char* psvts;
    const char* pclts;    ///< 可空 / may be NULL
    const char* token;    ///< 可空，空用默认 / may be NULL; default used when empty
    bool report;          ///< false=进入，true=上报 / false = enter, true = report
    uint64_t ts_ms;       ///< report 时的毫秒时间戳 / millisecond timestamp for report
    uint32_t rn;          ///< report 时的随机数 0..999 / random 0..999 for report
} wr_progress_req_t;
/// /web/book/read 的 JSON 请求体（含 s 签名）。/ JSON body (with s signature) for /web/book/read.
bool wr_make_progress_body(const wr_progress_req_t* req, char* out, size_t cap);

/// 把 wr_* cookie 合并进 "a=1; b=2" 形式的头；空值删除。移植 mergeRuntimeCookie。
/// Merge a wr_* cookie into an "a=1; b=2" header; an empty value removes it. Port of mergeRuntimeCookie.
bool wr_cookie_merge(char* header, size_t cap, const char* name, size_t name_len, const char* value, size_t value_len);

// ---- 章节解码 / Chapter decoding ----
/// 分片：前 32 字节是其后内容的 MD5（十六进制）。/ A shard: first 32 bytes are the hex MD5 of the rest.
bool wr_shard_valid(const uint8_t* data, size_t len);
/// 移植 swapPositions：从尾部字节算出交换位置对。/ Port of swapPositions: swap pairs from the tail bytes.
size_t wr_swap_positions(size_t encoded_len, const uint8_t* tail, size_t tail_len, uint32_t out[10]);
/// 原地还原交换。/ Undo the character swaps in place.
bool wr_reverse_swaps(uint8_t* data, size_t len);
/// base64url（兼容 +/，忽略其他字符）解码；out 至少 len/4*3+3。返回输出长度，失败返回 SIZE_MAX。
/// Decode base64url (accepts +/ and skips other bytes); out needs len/4*3+3. Returns length or SIZE_MAX.
size_t wr_base64url_decode(const uint8_t* in, size_t len, uint8_t* out);
/// 合并分片：去掉各自 MD5 前缀、拼接、丢首字节、还原交换、base64 解码。返回新缓冲（WR_FREE 释放）。
/// Combine shards: strip MD5 prefixes, concat, drop first byte, undo swaps, base64-decode. Returns a new buffer.
uint8_t* wr_decode_shards(const uint8_t* const* shards, const size_t* lens, size_t count, size_t* out_len);

// ---- 响应探测 / Response probes ----
/// 在 HTML/JSON 里找 "key":"value"（值只含字母数字-_）。/ Find "key":"value" (alnum-_ value) in HTML/JSON.
bool wr_find_token(const uint8_t* data, size_t len, const char* key, char* out, size_t cap);
/// 是否为 {} 空对象。/ Whether the body is an empty {} object.
bool wr_is_empty_object(const uint8_t* data, size_t len);
/// 首个非空白字符是否为 '{'。/ Whether the first non-space byte is '{'.
bool wr_is_json_object(const uint8_t* data, size_t len);
/// 是否含会话过期码 -2012。/ Whether the body contains session-expired code -2012.
bool wr_has_session_error(const uint8_t* data, size_t len);
/// 是否含允许的正文标签（判断付费试读页）。/ Whether an allowed body tag appears (paid-preview check).
bool wr_html_has_allowed_tag(const uint8_t* data, size_t len);

// ---- XHTML ----
/// 把解码出的章节 HTML 清洗成独立 XHTML 文档：去 head/script/style/脚注，图片换成 alt 文本，
/// 只留白名单标签（无属性）并补齐闭合，修正非法 UTF-8。返回新缓冲（WR_FREE 释放）。
/// Sanitise decoded chapter HTML into a standalone XHTML document: drop head/script/style/notes,
/// replace images with alt text, keep only allow-listed tags (no attributes) balanced, fix bad UTF-8.
char* wr_xhtml_from_html(const uint8_t* html, size_t len, const char* title, size_t* out_len);
/// 纯文本章节（t_0/t_1）转 XHTML：每行一个 <p>。/ Plain-text chapter (t_0/t_1) to XHTML: one <p> per line.
char* wr_xhtml_from_text(const uint8_t* text, size_t len, const char* title, size_t* out_len);

// ---- 字符串 / Strings ----
/// 按 UTF-8 边界截断复制，丢掉非法字节，总是 NUL 结尾。返回写入字节数。
/// Copy truncating on a UTF-8 boundary, dropping invalid bytes; always NUL-terminated. Returns bytes written.
size_t wr_utf8_copy(char* dst, size_t cap, const char* src);
/// FAT32 安全文件名（不含扩展名）：去掉 \/:*?"<>| 与控制字符，首尾空格点，≤max_bytes 字节。
/// FAT32-safe base name: no \/:*?"<>| or controls, trimmed, at most max_bytes bytes.
void wr_sanitize_filename(const char* title, const char* fallback, char* out, size_t cap, size_t max_bytes);
/// 写 JSON 字符串字面量（含引号）。返回写入长度，空间不够返回 SIZE_MAX。
/// Write a quoted JSON string literal. Returns bytes written, or SIZE_MAX if it does not fit.
size_t wr_json_quote(const char* s, char* out, size_t cap);

// ---- 章节映射侧车文件 / Chapter-map sidecar ----
// <书>.epub.weread.json 格式（spine 顺序，下标即 weread_*_progress 的 chapter_index）：
// Format of <book>.epub.weread.json (spine order; array index = chapter_index of weread_*_progress):
//   {"v":1,"bookId":"3300048397","title":"书名","chapters":[{"uid":"1","idx":1,"title":"第一章"},...]}
typedef struct {
    char uid[24];       ///< chapterUid（字符串化）/ chapterUid as a string
    uint32_t idx;       ///< 服务端 chapterIdx / server chapterIdx
    char title[96];     ///< 章节标题（上报 sm 字段用）/ chapter title (for the sm field)
} wr_chapter_ref_t;
/// 生成侧车 JSON，返回新缓冲（WR_FREE 释放）。/ Build sidecar JSON; returns a new buffer.
char* wr_sidecar_build(const char* book_id, const char* title, const wr_chapter_ref_t* ch, size_t n, size_t* out_len);

// ---- 内存 / Memory ----
void* wr_malloc(size_t n);
void* wr_realloc(void* p, size_t n);
#define WR_FREE(p) free(p)

#ifdef __cplusplus
}
#endif
