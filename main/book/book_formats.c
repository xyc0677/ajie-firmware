/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：电子书格式表。
 * English: The ebook format table.
 */
#include "book_formats.h"
#include <string.h>
#include <strings.h>

static bool ends_with(const char* s, const char* suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && !strcasecmp(s + n - m, suffix);
}

book_format_t book_format_of(const char* name) {
    if (!name) return BOOK_FMT_NONE;
    if (ends_with(name, ".fb2.zip")) return BOOK_FMT_FB2;
    const char* ext = strrchr(name, '.');
    const char* slash = strrchr(name, '/');
    if (!ext || (slash && ext < slash)) return BOOK_FMT_NONE;
    static const struct { const char* e; book_format_t f; } k[] = {
        {".txt", BOOK_FMT_TXT},   {".epub", BOOK_FMT_EPUB}, {".mobi", BOOK_FMT_MOBI}, {".azw", BOOK_FMT_MOBI},
        {".azw3", BOOK_FMT_MOBI}, {".prc", BOOK_FMT_MOBI},  {".fb2", BOOK_FMT_FB2},   {".html", BOOK_FMT_HTML},
        {".htm", BOOK_FMT_HTML},  {".xhtml", BOOK_FMT_HTML}, {".md", BOOK_FMT_MD},    {".markdown", BOOK_FMT_MD},
        {".rtf", BOOK_FMT_RTF},   {".docx", BOOK_FMT_DOCX}, {".cbz", BOOK_FMT_CBZ},   {".pdf", BOOK_FMT_PDF},
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (!strcasecmp(ext, k[i].e)) return k[i].f;
    return BOOK_FMT_NONE;
}

const char* book_format_label(book_format_t f) {
    switch (f) {
    case BOOK_FMT_TXT: return "TXT";
    case BOOK_FMT_EPUB: return "EPUB";
    case BOOK_FMT_MOBI: return "MOBI";
    case BOOK_FMT_FB2: return "FB2";
    case BOOK_FMT_HTML: return "HTML";
    case BOOK_FMT_MD: return "MD";
    case BOOK_FMT_RTF: return "RTF";
    case BOOK_FMT_DOCX: return "DOCX";
    case BOOK_FMT_CBZ: return "CBZ";
    case BOOK_FMT_PDF: return "PDF";
    default: return "";
    }
}

bool book_format_listable(book_format_t f) { return f != BOOK_FMT_NONE; }
bool book_format_text_readable(book_format_t f) { return f >= BOOK_FMT_TXT && f <= BOOK_FMT_DOCX; }
bool book_format_has_meta(book_format_t f) { return f == BOOK_FMT_EPUB || f == BOOK_FMT_MOBI || f == BOOK_FMT_FB2; }
bool book_ext_text_book(const char* name) { return book_format_text_readable(book_format_of(name)); }
