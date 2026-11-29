/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：多格式书源后端分派。
 * English: Dispatch of the multi-format backends.
 */
#include "book_fmt_internal.h"

const book_fmt_ops_t* book_fmt_ops(book_format_t f) {
    switch (f) {
    case BOOK_FMT_MOBI: return book_fmt_mobi_ops();
    case BOOK_FMT_FB2: return book_fmt_fb2_ops();
    case BOOK_FMT_PDF: return book_fmt_pdf_ops();
    case BOOK_FMT_HTML:
    case BOOK_FMT_MD:
    case BOOK_FMT_RTF:
    case BOOK_FMT_DOCX: return book_fmt_doc_ops(f);
    default: return NULL;
    }
}
