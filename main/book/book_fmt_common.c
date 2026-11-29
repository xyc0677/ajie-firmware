/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：多格式书源共用的小工具：可增长缓冲、标题截取、章节切分。
 * English: Shared helpers of the multi-format backends: growable buffer, title extraction.
 */
#include "book_fmt_internal.h"
#include "book_enc.h"
#include "esp_heap_caps.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

void* book_fmt_alloc(size_t n) { return heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

esp_err_t book_fmt_copy_title(const char* src, size_t src_len, char* buf, size_t cap) {
    if (!buf || !cap) return ESP_ERR_INVALID_ARG;
    buf[0] = 0;
    // 折叠空白并去首尾空格。/ Fold whitespace and trim.
    size_t n = 0;
    bool space = true;
    for (size_t i = 0; i < src_len && n + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { space = true; continue; }
        if (space && n) buf[n++] = ' ';
        space = false;
        if (n + 1 >= cap) break;
        buf[n++] = (char)c;
    }
    // 停在字符边界。/ Stop at a character boundary.
    if (n && (unsigned char)buf[n - 1] >= 0x80) {
        size_t k = n;
        while (k && ((unsigned char)buf[k - 1] & 0xc0) == 0x80) k--;
        if (k) {
            unsigned char lead = (unsigned char)buf[k - 1];
            size_t need = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : lead >= 0xc0 ? 2 : 1;
            if (n - (k - 1) < need) n = k - 1;
        }
    }
    buf[n] = 0;
    return n ? ESP_OK : ESP_ERR_NOT_FOUND;
}

// 跳过 <head>/<script>/<style> 整块：i 指向 '<'，返回应继续的位置，不是这三种返回 0。
// Skip a whole <head>/<script>/<style> block: i points at '<'; returns where to continue, or 0 for other tags.
static size_t skip_block(const char* html, size_t len, size_t i) {
    static const char* const k[] = {"head", "script", "style"};
    for (size_t t = 0; t < 3; t++) {
        size_t l = strlen(k[t]);
        if (i + 1 + l < len && !strncasecmp(html + i + 1, k[t], l) && (html[i + 1 + l] == '>' || html[i + 1 + l] == ' ')) {
            for (size_t j = i + 1; j + l + 2 < len; j++) {
                if (html[j] == '<' && html[j + 1] == '/' && !strncasecmp(html + j + 2, k[t], l)) {
                    while (j < len && html[j] != '>') j++;
                    return j + 1;
                }
            }
            return len;
        }
    }
    return 0;
}

size_t book_fmt_first_text(const char* html, size_t len, char* out, size_t max) {
    size_t n = 0;
    bool in_tag = false, space = false;
    for (size_t i = 0; i < len && n + 4 < max; i++) {
        char c = html[i];
        if (in_tag) { if (c == '>') in_tag = false; continue; }
        if (c == '<') {
            size_t skip = skip_block(html, len, i);
            if (skip) { i = skip - 1; if (n) space = true; continue; }
            in_tag = true;
            if (n) space = true;
            continue;
        }
        if (c == '&') {  // 实体：只处理最常见几个，其余原样跳过。/ Entities: the common few; skip the rest.
            size_t j = i + 1;
            while (j < len && j - i < 8 && html[j] != ';') j++;
            if (j < len && html[j] == ';') {
                size_t el = j - i - 1;
                const char* e = html + i + 1;
                const char* rep = el == 3 && !memcmp(e, "amp", 3) ? "&" : el == 2 && !memcmp(e, "lt", 2) ? "<" :
                                  el == 2 && !memcmp(e, "gt", 2) ? ">" : el == 4 && !memcmp(e, "nbsp", 4) ? " " :
                                  el == 4 && !memcmp(e, "quot", 4) ? "\"" : NULL;
                if (rep) { out[n++] = *rep; i = j; continue; }
                if (el > 1 && e[0] == '#') {
                    unsigned long v = e[1] == 'x' || e[1] == 'X' ? strtoul(e + 2, NULL, 16) : strtoul(e + 1, NULL, 10);
                    char b[4];
                    size_t k = book_enc_put_utf8((uint32_t)v, b);
                    if (n + k + 1 < max) { memcpy(out + n, b, k); n += k; }
                    i = j;
                    continue;
                }
            }
        }
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') { if (n) space = true; continue; }
        if (space && n) out[n++] = ' ';
        space = false;
        out[n++] = c;
    }
    out[n] = 0;
    // 截断在字符中间才回退到字符边界。/ Back up to a character boundary only when the cut split a character.
    if (n && (unsigned char)out[n - 1] >= 0x80) {
        size_t k = n;
        while (k && ((unsigned char)out[k - 1] & 0xc0) == 0x80) k--;
        if (k) {
            unsigned char lead = (unsigned char)out[k - 1];
            size_t need = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : lead >= 0xc0 ? 2 : 1;
            if (n - (k - 1) < need) { n = k - 1; out[n] = 0; }
        }
    }
    return n;
}

void book_sb_init(book_sb_t* sb, size_t limit) {
    memset(sb, 0, sizeof(*sb));
    sb->limit = limit;
}

void book_sb_add(book_sb_t* sb, const char* s, size_t n) {
    if (sb->failed || !n) return;
    if (sb->len + n + 1 > sb->limit) { sb->failed = true; return; }
    if (sb->len + n + 1 > sb->cap) {
        size_t cap = sb->cap ? sb->cap : 4096;
        while (cap < sb->len + n + 1) cap *= 2;
        if (cap > sb->limit + 1) cap = sb->limit + 1;
        char* p = heap_caps_realloc(sb->p, cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) { sb->failed = true; return; }
        sb->p = p;
        sb->cap = cap;
    }
    memcpy(sb->p + sb->len, s, n);
    sb->len += n;
    sb->p[sb->len] = 0;
}

void book_sb_str(book_sb_t* sb, const char* s) { book_sb_add(sb, s, strlen(s)); }
void book_sb_char(book_sb_t* sb, char c) { book_sb_add(sb, &c, 1); }

void book_sb_text_cp(book_sb_t* sb, uint32_t cp) {
    if (cp == '<') { book_sb_str(sb, "&lt;"); return; }
    if (cp == '>') { book_sb_str(sb, "&gt;"); return; }
    if (cp == '&') { book_sb_str(sb, "&amp;"); return; }
    char b[4];
    size_t n = book_enc_put_utf8(cp, b);
    book_sb_add(sb, b, n);
}

size_t book_fmt_chunk_title(const char* html, size_t len, char* out, size_t max) {
    // 先找第一个 h1–h3 标题，只取标题里的字；没有标题就取开头的字。
    // Prefer the first h1-h3 heading and take only its text; without one, use the first words.
    for (size_t i = 0; i + 3 < len; i++) {
        if (html[i] != '<' || (html[i + 1] != 'h' && html[i + 1] != 'H') || html[i + 2] < '1' || html[i + 2] > '3') continue;
        char c = html[i + 3];
        if (c != '>' && c != ' ') continue;
        size_t e = i;
        while (e < len && html[e] != '>') e++;
        size_t b = e + 1, f = b;
        while (f + 3 < len && !(html[f] == '<' && html[f + 1] == '/' && (html[f + 2] == 'h' || html[f + 2] == 'H'))) f++;
        size_t n = book_fmt_first_text(html + b, f - b, out, max);
        if (n) return n;
        break;
    }
    return book_fmt_first_text(html, len, out, max);
}
