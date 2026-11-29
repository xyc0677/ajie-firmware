/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：文字型 PDF 书源。解析与取字在 book_comic.c（共用它的 xref / 对象流 / 页树解析），这里把页分成章（每 8 页一章），
 *       把每页的段落转成 HTML 交给排版管线。进度用“章序号 × 8192”这样的合成偏移（PDF 没有可用的字节偏移）。
 * English: Text-PDF source. Parsing and text extraction live in book_comic.c (sharing its xref / object-stream / page-tree
 *          parser); this file groups pages into chapters (8 pages each) and turns each page's paragraphs into HTML for the layout
 *          pipeline. Progress uses a synthetic offset (chapter index × 8192) because a PDF has no usable byte offset.
 */
#include "book_comic.h"
#include "book_enc.h"
#include "book_fmt_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PDFB_PER_CH 8u
#define PDFB_OFF_STEP 8192u

typedef struct {
    size_t pages, count;
    char title[64];
} pdfb_t;

static esp_err_t pdfb_open(const char* path, void** ctx) {
    esp_err_t err = book_pdf_text_open(path);
    if (err) return err;
    pdfb_t* d = book_fmt_alloc(sizeof(*d));
    if (!d) { book_pdf_text_close(); return ESP_ERR_NO_MEM; }
    memset(d, 0, sizeof(*d));
    d->pages = book_pdf_text_pages();
    d->count = (d->pages + PDFB_PER_CH - 1) / PDFB_PER_CH;
    if (!d->count) { free(d); book_pdf_text_close(); return ESP_ERR_INVALID_RESPONSE; }
    // 书名：不带扩展名的文件名。 / Title: the file name without its extension.
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    size_t n = strlen(base);
    const char* dot = strrchr(base, '.');
    if (dot) n = (size_t)(dot - base);
    (void)book_fmt_copy_title(base, n, d->title, sizeof(d->title));
    *ctx = d;
    return ESP_OK;
}

static void pdfb_close(void* ctx) {
    free(ctx);
    book_pdf_text_close();
}

static size_t pdfb_count(void* ctx) { return ((pdfb_t*)ctx)->count; }

static esp_err_t pdfb_title_of(void* ctx, size_t i, char* buf, size_t cap) {
    pdfb_t* d = ctx;
    if (!buf || !cap || i >= d->count) return ESP_ERR_INVALID_ARG;
    size_t a = i * PDFB_PER_CH + 1, b = (i + 1) * PDFB_PER_CH;
    if (b > d->pages) b = d->pages;
    int w = a == b ? snprintf(buf, cap, "第 %u 页", (unsigned)a) : snprintf(buf, cap, "第 %u-%u 页", (unsigned)a, (unsigned)b);
    return w > 0 && (size_t)w < cap ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

// 一页文字（段落以 \n 分隔）→ <p>…</p>。 / One page of text (paragraphs separated by \n) → <p>...</p>.
static void pdfb_add_page(book_sb_t* sb, const char* t, size_t n) {
    size_t i = 0;
    while (i < n && !sb->failed) {
        size_t e = i;
        while (e < n && t[e] != '\n') e++;
        if (e > i) {
            book_sb_str(sb, "<p>");
            for (size_t k = i; k < e;) {
                uint32_t cp;
                size_t q = book_enc_next(BOOK_ENC_UTF8, (const uint8_t*)t + k, e - k, &cp);
                if (!q) break;
                book_sb_text_cp(sb, cp);
                k += q;
            }
            book_sb_str(sb, "</p>\n");
        }
        i = e + 1;
    }
}

static esp_err_t pdfb_load(void* ctx, size_t i, html_text_t* out) {
    pdfb_t* d = ctx;
    if (i >= d->count) return ESP_ERR_INVALID_ARG;
    book_sb_t sb;
    book_sb_init(&sb, 2u * 1024u * 1024u - 1024u);
    for (size_t p = i * PDFB_PER_CH; p < (i + 1) * PDFB_PER_CH && p < d->pages && !sb.failed; p++) {
        char* t = NULL;
        size_t n = 0;
        if (book_pdf_text_page(p, &t, &n) == ESP_OK && t) pdfb_add_page(&sb, t, n);
        free(t);
    }
    if (!sb.len) book_sb_str(&sb, "<p>（这几页没有可提取的文字）</p>\n");
    esp_err_t err = sb.failed ? ESP_ERR_INVALID_SIZE : html_to_blocks(sb.p ? sb.p : "", sb.len, out);
    free(sb.p);
    return err;
}

static const char* pdfb_book_title(void* ctx) { return ((pdfb_t*)ctx)->title; }
static uint32_t pdfb_total(void* ctx) { return (uint32_t)(((pdfb_t*)ctx)->count * PDFB_OFF_STEP); }
static uint32_t pdfb_offset(void* ctx, size_t i) { pdfb_t* d = ctx; return i < d->count ? (uint32_t)(i * PDFB_OFF_STEP) : 0; }

static const book_fmt_ops_t k_pdf_ops = {pdfb_open, pdfb_close, pdfb_count, pdfb_title_of, pdfb_load, NULL, NULL, pdfb_book_title, pdfb_total, pdfb_offset, NULL};
const book_fmt_ops_t* book_fmt_pdf_ops(void) { return &k_pdf_ops; }
