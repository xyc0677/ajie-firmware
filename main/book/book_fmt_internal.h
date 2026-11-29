/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：EPUB/TXT 之外的书源后端接口（MOBI、FB2、HTML、Markdown、RTF、DOCX）。每个后端把章节交成 html_text_t，
 *       走现有排版管线，进度用章节累计字节偏移。
 * English: Backend interface for the sources besides EPUB/TXT (MOBI, FB2, HTML, Markdown, RTF, DOCX). Each backend
 *          hands chapters over as html_text_t into the existing layout pipeline; progress uses cumulative chapter byte offsets.
 */
#pragma once
#include <stdint.h>
#include "book_formats.h"
#include "esp_err.h"
#include "html_text.h"

/// 书有 DRM（MOBI/AZW 的加密）。上层把它显示成“该书有 DRM，无法打开”。
/// The book is DRM-protected (MOBI/AZW encryption). The reader shows "该书有 DRM，无法打开".
#define BOOK_ERR_DRM ESP_ERR_NOT_ALLOWED

typedef struct {
    esp_err_t (*open)(const char* path, void** ctx);
    void (*close)(void* ctx);
    size_t (*chapter_count)(void* ctx);
    esp_err_t (*chapter_title)(void* ctx, size_t i, char* buf, size_t cap);
    esp_err_t (*chapter_load)(void* ctx, size_t i, html_text_t* out);
    /// 可为 NULL（该格式没有插图）。/ May be NULL (the format has no images).
    esp_err_t (*image_fit)(void* ctx, size_t i, const char* ref, unsigned max_w, unsigned max_h, uint8_t** px, uint16_t* w, uint16_t* h);
    esp_err_t (*probe_image)(void* ctx, blk_t* block);
    const char* (*title)(void* ctx);
    uint32_t (*total_bytes)(void* ctx);
    uint32_t (*chapter_offset)(void* ctx, size_t i);
    /// 只读元数据与封面原图字节（调用方 free）。可为 NULL。/ Read metadata and raw cover bytes (caller frees). May be NULL.
    esp_err_t (*info)(const char* path, char* title, size_t title_cap, char* author, size_t author_cap, uint8_t** cover,
                      size_t* cover_len, size_t cover_limit);
} book_fmt_ops_t;

/// 该格式的后端；不是这几种返回 NULL。/ The backend for a format; NULL for formats not handled here.
const book_fmt_ops_t* book_fmt_ops(book_format_t f);

/* ---- 共用小工具 / Shared helpers ---- */
/// 在 PSRAM（主机上是堆）分配。/ Allocate in PSRAM (heap on the host).
void* book_fmt_alloc(size_t n);
/// 把正文块的 [html, len) 交给 html_to_blocks；html 必须以 NUL 结尾不必。/ Hand [html, len) to html_to_blocks.
/// 复制并截断标题到 cap（UTF-8 字符边界），空标题返回 ESP_ERR_NOT_FOUND 由调用方补默认名。
esp_err_t book_fmt_copy_title(const char* src, size_t src_len, char* buf, size_t cap);
/// 从 HTML 片段里取第一段可见文字作标题（跳过标签，折叠空白，最多 max 字节，停在字符边界）。
/// Take the first visible text of an HTML fragment as a title (tags skipped, whitespace folded, at most max bytes).
size_t book_fmt_first_text(const char* html, size_t len, char* out, size_t max);
/// 章标题：优先取开头的 h1-h3 标题文字，否则取开头的字。/ Chapter title: the leading h1-h3 heading text, else the first words.
size_t book_fmt_chunk_title(const char* html, size_t len, char* out, size_t max);
/// 追加到可增长缓冲（PSRAM）。/ Append to a growable buffer (PSRAM).
typedef struct { char* p; size_t len, cap; bool failed; size_t limit; } book_sb_t;
void book_sb_init(book_sb_t* sb, size_t limit);
void book_sb_add(book_sb_t* sb, const char* s, size_t n);
void book_sb_str(book_sb_t* sb, const char* s);
void book_sb_char(book_sb_t* sb, char c);
/// 以 UTF-8 码点追加并转义 < > &。/ Append a code point as UTF-8, escaping < > &.
void book_sb_text_cp(book_sb_t* sb, uint32_t cp);

/// 各后端的分派入口（book_fmt.c 汇总）。/ Per-backend dispatch entries (collected in book_fmt.c).
const book_fmt_ops_t* book_fmt_doc_ops(book_format_t f);   ///< HTML / MD / RTF / DOCX
const book_fmt_ops_t* book_fmt_fb2_ops(void);
const book_fmt_ops_t* book_fmt_mobi_ops(void);
const book_fmt_ops_t* book_fmt_pdf_ops(void);   ///< 文字型 PDF / text PDF
