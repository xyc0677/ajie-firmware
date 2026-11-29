/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 开书索引缓存主机测试：命中、书变了作废、标记变了作废、校验坏了作废、forget。
 * Open-cache host test: hit, invalidation on book change / tag change / corruption, forget. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include "book_open_cache.h"

#define ROOT BOOK_OPEN_CACHE_ROOT

static void write_file(const char* p, const char* s) { FILE* f = fopen(p, "wb"); assert(f); fputs(s, f); fclose(f); }

int main(void) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rm -rf %s && mkdir -p %s/books", ROOT, ROOT);
    assert(system(cmd) == 0);
    const char* book = ROOT "/books/a.mobi";
    write_file(book, "hello book");
    const char blob[] = "chapter-table-blob-0123456789";
    size_t n = 0;
    assert(book_open_cache_load(book, 7, &n) == NULL && n == 0);            // 没有缓存 / none yet
    assert(book_open_cache_save(book, 7, blob, sizeof(blob)) == 0);
    void* g = book_open_cache_load(book, 7, &n);                              // 命中 / hit
    assert(g && n == sizeof(blob) && !memcmp(g, blob, n));
    free(g);
    assert(book_open_cache_load(book, 8, &n) == NULL);                        // 标记不同 / other tag
    write_file(book, "hello book, changed size");                              // 书变了 / the book changed
    assert(book_open_cache_load(book, 7, &n) == NULL);
    assert(book_open_cache_save(book, 7, blob, sizeof(blob)) == 0);
    struct utimbuf t = {1000000000, 1000000000};
    assert(utime(book, &t) == 0);                                              // 只改时间 / only the mtime changed
    assert(book_open_cache_load(book, 7, &n) == NULL);
    assert(book_open_cache_save(book, 7, blob, sizeof(blob)) == 0);
    // 破坏载荷：校验应失败 / corrupt the payload: the checksum must fail
    char name[200];
    snprintf(cmd, sizeof(cmd), "ls %s/.ajie/cache/open/*.idx > %s/list.txt", ROOT, ROOT);
    assert(system(cmd) == 0);
    snprintf(name, sizeof(name), "%s/list.txt", ROOT);
    FILE* lf = fopen(name, "r"); assert(lf);
    char idx[200]; assert(fgets(idx, sizeof(idx), lf)); fclose(lf);
    idx[strcspn(idx, "\n")] = 0;
    FILE* f = fopen(idx, "r+b"); assert(f);
    fseek(f, -2, SEEK_END); fputc('X', f); fclose(f);
    assert(book_open_cache_load(book, 7, &n) == NULL);
    assert(book_open_cache_save(book, 7, blob, sizeof(blob)) == 0);
    g = book_open_cache_load(book, 7, &n); assert(g); free(g);
    book_open_cache_forget(book);                                              // 删书 / forget
    assert(book_open_cache_load(book, 7, &n) == NULL);
    assert(book_open_cache_save("/elsewhere/x.mobi", 7, blob, sizeof(blob)) != 0);  // 不在根目录下不缓存 / not under the root
    puts("book_open_cache: all passed");
    return 0;
}
