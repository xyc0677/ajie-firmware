/* SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 * 中文：TXT 与 EPUB 单实例书源分派，不依赖界面。
 * English: Singleton TXT and EPUB source dispatch without UI dependencies.
 * 冻结：TXT 保留源字节偏移，EPUB 采用累计 spine HTML 字节；兼容纯文本加载，不写文件。
 * Frozen: TXT retains source offsets; EPUB uses cumulative spine HTML bytes; retain plain-text loading and never write files.
 */
#include "book_source_internal.h"
#include "book_epub.h"
#include "book_fmt_internal.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
static book_txt_t s_book;
static book_epub_t *s_epub;
static const book_fmt_ops_t *s_ops; ///< MOBI/FB2/HTML/MD/RTF/DOCX 后端 / backend for the other formats
static void *s_fctx;
esp_err_t book_open(const char *path) {
    book_close();
    if (!path || !*path) return ESP_ERR_INVALID_ARG;
    const char *ext = strrchr(path, '.');
    if (ext && !strcasecmp(ext, ".epub")) return book_epub_open(path, &s_epub);
    {
        const book_fmt_ops_t *ops = book_fmt_ops(book_format_of(path));
        if (ops) {
            void *ctx = NULL;
            esp_err_t err = ops->open(path, &ctx);
            if (err == ESP_OK) { s_ops = ops; s_fctx = ctx; }
            return err;
        }
    }
    if (!ext || strcasecmp(ext, ".txt")) return ESP_ERR_NOT_SUPPORTED;
    esp_err_t err = book_txt_open(&s_book, path);
    if (err != ESP_OK) book_close();
    return err;
}
void book_close(void) {
    book_epub_close(s_epub); s_epub = NULL;
    if (s_ops) s_ops->close(s_fctx);
    s_ops = NULL; s_fctx = NULL;
    if (s_book.file) fclose(s_book.file);
    free(s_book.entries); memset(&s_book, 0, sizeof(s_book));
}
size_t book_chapter_count(void) { return s_ops ? s_ops->chapter_count(s_fctx) : s_epub ? book_epub_chapter_count(s_epub) : s_book.count; }
esp_err_t book_chapter_title(size_t i, char *buf, size_t cap) {
    if (s_ops) return s_ops->chapter_title(s_fctx, i, buf, cap);
    if (s_epub) return book_epub_chapter_title(s_epub, i, buf, cap);
    if (!buf || !cap || i >= s_book.count) return ESP_ERR_INVALID_ARG;
    size_t n = strlen(s_book.entries[i].title);
    if (n >= cap) { buf[0] = 0; return ESP_ERR_INVALID_SIZE; }
    memcpy(buf, s_book.entries[i].title, n + 1); return ESP_OK;
}
esp_err_t book_chapter_load(size_t i, char **utf8, size_t *len) {
    if (!utf8 || !len) return ESP_ERR_INVALID_ARG;
    *utf8 = NULL; *len = 0;
    if (s_ops) {
        html_text_t text = {0}; esp_err_t err = s_ops->chapter_load(s_fctx, i, &text);
        if (err != ESP_OK) return err;
        *utf8 = text.utf8; *len = text.len; text.utf8 = NULL;
        html_text_free(&text); return ESP_OK;
    }
    if (s_epub) {
        html_text_t text = {0}; esp_err_t err = book_epub_load(s_epub, i, &text);
        if (err != ESP_OK) return err;
        *utf8 = text.utf8; *len = text.len; text.utf8 = NULL;
        html_text_free(&text); return ESP_OK;
    }
    if (!s_book.file || i >= s_book.count) return ESP_ERR_INVALID_ARG;
    return book_txt_load(&s_book, i, utf8, len);
}
esp_err_t book_chapter_load_blocks(size_t i, html_text_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (s_ops) return s_ops->chapter_load(s_fctx, i, out);
    if (s_epub) return book_epub_load(s_epub, i, out);
    return book_chapter_load(i, &out->utf8, &out->len);
}
esp_err_t book_chapter_load_image(size_t i, const char *reference, uint8_t **pixels, uint16_t *width, uint16_t *height) {
    if (!pixels || !width || !height) return ESP_ERR_INVALID_ARG;
    *pixels = NULL; *width = *height = 0;
    if (s_ops) return s_ops->image_fit ? s_ops->image_fit(s_fctx, i, reference, 0, 0, pixels, width, height) : ESP_ERR_NOT_SUPPORTED;
    if (!s_epub) return ESP_ERR_NOT_SUPPORTED;
    return book_epub_load_image(s_epub, i, reference, pixels, width, height);
}
esp_err_t book_chapter_load_image_fit(size_t i, const char *reference, unsigned max_w, unsigned max_h,
                                      uint8_t **pixels, uint16_t *width, uint16_t *height) {
    if (!pixels || !width || !height) return ESP_ERR_INVALID_ARG;
    *pixels = NULL; *width = *height = 0;
    if (s_ops) return s_ops->image_fit ? s_ops->image_fit(s_fctx, i, reference, max_w, max_h, pixels, width, height) : ESP_ERR_NOT_SUPPORTED;
    if (!s_epub) return ESP_ERR_NOT_SUPPORTED;
    return book_epub_load_image_fit(s_epub, i, reference, max_w, max_h, pixels, width, height);
}
esp_err_t book_probe_image(blk_t *block) {
    if (!block) return ESP_ERR_INVALID_ARG;
    if (s_ops) {
        if (!s_ops->probe_image) { block->image_probed = true; return ESP_ERR_NOT_SUPPORTED; }
        return s_ops->probe_image(s_fctx, block);
    }
    if (!s_epub) { block->image_probed = true; return ESP_ERR_NOT_SUPPORTED; }
    return book_epub_probe_image(s_epub, block);
}
esp_err_t book_title(char *buf, size_t cap) {
    if (!buf || !cap) return ESP_ERR_INVALID_ARG;
    buf[0] = 0;
    const char *title = s_ops ? s_ops->title(s_fctx) : book_epub_title(s_epub);
    if (!title || !title[0]) return ESP_ERR_NOT_FOUND;
    size_t n = strlen(title);
    if (n >= cap) {
        // 停在 UTF-8 字符边界。/ Stop at a UTF-8 boundary.
        n = cap - 1;
        while (n && ((unsigned char)title[n] & 0xc0) == 0x80) --n;
    }
    memcpy(buf, title, n); buf[n] = 0;
    return ESP_OK;
}
uint32_t book_total_bytes(void) { return s_ops ? s_ops->total_bytes(s_fctx) : s_epub ? book_epub_total_bytes(s_epub) : s_book.total; }
uint32_t book_chapter_byte_offset(size_t i) {
    return s_ops ? s_ops->chapter_offset(s_fctx, i) : s_epub ? book_epub_chapter_byte_offset(s_epub, i) : i < s_book.count ? s_book.entries[i].offset : 0;
}
book_kind_t book_kind(void) { return s_ops ? BOOK_KIND_OTHER : s_epub ? BOOK_KIND_EPUB : BOOK_KIND_TXT; }

// 书库与屏保取书名、作者、封面原图：EPUB 走 OPF，其余格式走各自后端。/ Library and screensaver read title, author and raw cover: EPUB via its OPF, the other formats via their backends.
esp_err_t book_any_info(const char *path, char *title, size_t title_cap, char *author, size_t author_cap, uint8_t **cover,
                        size_t *cover_len, size_t cover_limit) {
    const book_format_t f = book_format_of(path);
    if (f == BOOK_FMT_EPUB) return book_epub_info(path, title, title_cap, author, author_cap, cover, cover_len, cover_limit);
    const book_fmt_ops_t *ops = book_fmt_ops(f);
    if (!ops || !ops->info) return ESP_ERR_NOT_SUPPORTED;
    return ops->info(path, title, title_cap, author, author_cap, cover, cover_len, cover_limit);
}
