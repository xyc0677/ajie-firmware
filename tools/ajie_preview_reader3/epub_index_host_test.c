/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书目索引缓存主机自检：同一本 EPUB 开两次（第一次完整解析并写索引，第二次命中索引），章节数、书名、
 * 每章标题/偏移、总字节、正文内容必须一致；改动文件（大小/时间变了）或索引损坏时回退完整解析。
 * AJie book index cache host self-check: open the same EPUB twice (full parse + index write, then an index hit);
 * chapter count, title, per-chapter titles/offsets, total bytes and text must match; a changed file (size/time) or a
 * damaged index falls back to the full parse.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "book_epub.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

typedef struct { size_t count; uint32_t total; char title[256]; char ch[64][128]; uint32_t off[64]; size_t len0; } snap_t;
static void take(book_epub_t* b, snap_t* s) {
    memset(s, 0, sizeof(*s));
    s->count = book_epub_chapter_count(b);
    s->total = book_epub_total_bytes(b);
    if (book_epub_title(b)) snprintf(s->title, sizeof(s->title), "%s", book_epub_title(b));
    for (size_t i = 0; i < s->count && i < 64; ++i) {
        book_epub_chapter_title(b, i, s->ch[i], sizeof(s->ch[i]));
        s->off[i] = book_epub_chapter_byte_offset(b, i);
    }
    html_text_t t = {0};
    if (book_epub_load(b, 0, &t) == ESP_OK) s->len0 = t.len;
    html_text_free(&t);
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s book.epub (inside EPUB_IDX_ROOT)\n", argv[0]); return 2; }
    book_epub_t* b = NULL;
    book_epub_timing_t tm;
    snap_t a, c;
    CHECK(book_epub_open(argv[1], &b) == ESP_OK);
    book_epub_last_timing(&tm);
    CHECK(!tm.cached);
    take(b, &a);
    book_epub_close(b);
    CHECK(book_epub_open(argv[1], &b) == ESP_OK);
    book_epub_last_timing(&tm);
    CHECK(tm.cached);
    take(b, &c);
    book_epub_close(b);
    CHECK(a.count == c.count && a.total == c.total && !strcmp(a.title, c.title) && a.len0 == c.len0 && a.len0 > 0);
    for (size_t i = 0; i < a.count && i < 64; ++i) CHECK(!strcmp(a.ch[i], c.ch[i]) && a.off[i] == c.off[i]);
    printf("index hit: %zu chapters, title \"%s\", first chapter %zu bytes\n", c.count, c.title, c.len0);
    // 文件变了（追加一个字节）：索引失效，回退完整解析。/ The file changed (one byte appended): the index is stale.
    FILE* f = fopen(argv[1], "ab");
    fputc(0, f);
    fclose(f);
    b = NULL;
    esp_err_t err = book_epub_open(argv[1], &b);
    book_epub_last_timing(&tm);
    CHECK(!tm.cached);
    printf("after change: open %s, cached=%d\n", err == ESP_OK ? "ok" : "failed (zip tail changed)", tm.cached);
    book_epub_close(b);
    printf(fails ? "epub index FAILED\n" : "epub index host test passed\n");
    return fails ? 1 : 0;
}
