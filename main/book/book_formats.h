/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：电子书格式表：按扩展名识别格式、角标文字、是否带封面元数据。不依赖界面与 ESP-IDF。
 * English: The ebook format table: format by extension, badge label, whether the format carries cover metadata.
 *          Free of UI and ESP-IDF dependencies.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    BOOK_FMT_NONE = 0,
    BOOK_FMT_TXT,
    BOOK_FMT_EPUB,
    BOOK_FMT_MOBI,  ///< .mobi .azw .azw3 .prc
    BOOK_FMT_FB2,   ///< .fb2 .fb2.zip
    BOOK_FMT_HTML,  ///< .html .htm .xhtml
    BOOK_FMT_MD,    ///< .md .markdown
    BOOK_FMT_RTF,
    BOOK_FMT_DOCX,
    BOOK_FMT_CBZ,   ///< 图片书，由阅读器自己打开 / picture book, opened by the reader itself
    BOOK_FMT_PDF,   ///< 同上 / same
    BOOK_FMT_COUNT,
} book_format_t;

/// 按文件名（或路径）的扩展名识别；不认识返回 BOOK_FMT_NONE。/ Identify by file name (or path) extension; NONE when unknown.
book_format_t book_format_of(const char* name);
/// 角标文字，如 "EPUB"、"MOBI"。/ Badge text such as "EPUB", "MOBI".
const char* book_format_label(book_format_t f);
/// 书库里能列出（含 CBZ/PDF）。/ Listable in the library (CBZ/PDF included).
bool book_format_listable(book_format_t f);
/// 能用文字阅读器（book_open）打开。/ Openable by the text reader (book_open).
bool book_format_text_readable(book_format_t f);
/// 有书名/作者/封面元数据可读（书库封面墙用）。/ Has title/author/cover metadata to read (library cover wall).
bool book_format_has_meta(book_format_t f);
/// 传书、Calibre、KOReader 同步等处使用的“是书”判断（不含 CBZ/PDF，它们走自己的路径）。
/// "Is a book" check for upload, Calibre and KOReader sync (CBZ/PDF excluded, they have their own paths).
bool book_ext_text_book(const char* name);
