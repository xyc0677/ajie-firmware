/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 网页与订阅解析（纯 C，不依赖 ESP-IDF，主机可测）：
 *   - RSS 2.0 / RSS 1.0(RDF) / Atom 条目扫描，日期解析（RFC 822 与 ISO 8601）；
 *   - HTML 片段转“段落行”（去标签、解实体、收图片地址）；
 *   - 简易正文提取：按段落密度给容器打分，类名 / id 加减权，链接密度惩罚，取最高分容器。
 * 思路参考 Arc90 Readability（Apache-2.0，Mozilla readability.js 的前身）与 KOReader newsdownloader
 * 插件（AGPL，只看思路：每源篇数上限、是否抓全文、是否带图），代码为自写。
 *
 * AJie web and feed parsing (plain C, no ESP-IDF, host-testable):
 *   - RSS 2.0 / RSS 1.0 (RDF) / Atom entry scanning and date parsing (RFC 822 and ISO 8601);
 *   - HTML fragments to "block lines" (tags stripped, entities decoded, image URLs collected);
 *   - simple main-content extraction: containers scored by paragraph density, class / id weights and a
 *     link-density penalty; the best container wins.
 * Ideas from Arc90 Readability (Apache-2.0, the ancestor of Mozilla readability.js) and the KOReader
 * newsdownloader plugin (AGPL, ideas only: per-feed limit, full-article fetch, images); the code is new.
 *
 * 段落行格式 / Block-line format: 每行一个块，首字符是类型，后面是 UTF-8 文本，'\n' 结尾。
 * One block per line: a type character, then UTF-8 text, then '\n'.
 *   'P' 段落 / paragraph   'H' 小标题 / heading   'Q' 引用 / quote   'L' 列表项 / list item
 *   'C' 预格式行 / preformatted line   'I' 图片绝对地址 / absolute image URL
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 增长缓冲 / Growing buffer ---- */

typedef struct {
    char* p;      ///< 0 结尾（大块由 malloc 放 PSRAM）/ NUL-terminated (large blocks land in PSRAM via malloc)
    size_t len, cap;
    size_t limit; ///< 0 不限；超过后丢弃并置 fail / 0 = none; beyond it data is dropped and fail is set
    bool fail;
} aj_sbuf_t;

void aj_sb_put(aj_sbuf_t* b, const char* s, size_t n);
void aj_sb_str(aj_sbuf_t* b, const char* s);
/// 按 XML 规则转义（& < > " '）。/ XML-escape (& < > " ').
void aj_sb_xml(aj_sbuf_t* b, const char* s, size_t n);
void aj_sb_free(aj_sbuf_t* b);

/* ---- 小工具 / Helpers ---- */

uint32_t aj_fnv1a(const char* s);
/// 解 XML/HTML 实体、去 CDATA 外壳（不去标签），结果追加到 out。/ Decode entities and unwrap CDATA (tags kept).
void aj_xml_unescape(const char* s, const char* e, aj_sbuf_t* out);
/// 相对地址按 base 解析成绝对地址（处理 //、/、?、#、./ 和 ../）。/ Resolve ref against base (//, /, ?, #, ./, ../).
void aj_url_join(const char* base, const char* ref, char* out, size_t cap);
/// 解析 RFC 822（RSS）或 ISO 8601（Atom）时间，返回 unix 秒；不认识返回 0。
/// Parse an RFC 822 (RSS) or ISO 8601 (Atom) time to unix seconds; 0 when unrecognized.
int64_t aj_parse_date(const char* s);
/// UTF-8 安全截断复制。/ UTF-8-safe truncating copy.
void aj_utf8_copy(char* out, size_t cap, const char* s, size_t n);
/// 网页前 4 KB 声明了 GBK/GB2312/GB18030 编码。/ The first 4 KB declare GBK/GB2312/GB18030.
bool aj_html_is_gbk(const char* html, size_t len);

/* ---- 订阅 / Feeds ---- */

typedef struct {
    char title[192];
    char link[400];
    char author[64];
    uint32_t id;           ///< guid（没有则链接、标题）的 FNV 哈希 / FNV hash of guid (else link, title)
    int64_t when;          ///< 发布时间，未知为 0 / Publish time, 0 when unknown
    const char* body;      ///< 正文原始 XML（content:encoded / content 优先，其次 description / summary）
    const char* body_end;  ///< Raw XML of the body (content first, then description / summary)
} aj_rss_item_t;

/// 返回 false 停止扫描。/ Return false to stop.
typedef bool (*aj_rss_cb_t)(const aj_rss_item_t* it, void* user);
/// 扫描订阅；返回条目数，不是 RSS/Atom 返回 -1。feed_title 可为 NULL。
/// Scan a feed; returns the entry count, -1 when it is not RSS/Atom. feed_title may be NULL.
int aj_rss_parse(const char* xml, size_t len, const char* base, char* feed_title, size_t tcap, aj_rss_cb_t cb, void* user);

/* ---- HTML ---- */

/// HTML 片段（整段都要）转段落行，返回追加的正文字节数（不含类型与换行）。max_images 限制 'I' 行个数。
/// Convert a whole HTML fragment to block lines; returns the text bytes appended. max_images caps 'I' lines.
size_t aj_html_blocks(const char* html, size_t len, const char* base, aj_sbuf_t* out, int max_images);
/// 整页正文提取：标题写进 title（可为 NULL），段落行追加到 out；找不到像样的正文返回 false（out 不变）。
/// Main-content extraction for a full page: title (may be NULL) and block lines into out; false when nothing
/// article-like was found (out unchanged).
bool aj_extract_article(const char* html, size_t len, const char* base, aj_sbuf_t* out, char* title, size_t tcap,
                        int max_images);
/// 段落行的文字总字节数（不计图片）。/ Text bytes in block lines (images excluded).
size_t aj_blocks_text_len(const char* blocks, size_t len);
/// 段落行转 XHTML 正文（<p>…），图片行交给 img 回调换成包内地址（返回 NULL 丢弃）。
/// Block lines to XHTML body markup; image lines go through img (return NULL to drop).
typedef const char* (*aj_img_map_t)(const char* url, void* user);
void aj_blocks_xhtml(const char* blocks, size_t len, aj_sbuf_t* out, aj_img_map_t img, void* user);
/// 段落行转纯文本（段间空行，图片丢弃）。/ Block lines to plain text (blank line between blocks, images dropped).
void aj_blocks_text(const char* blocks, size_t len, aj_sbuf_t* out);

#ifdef __cplusplus
}
#endif
