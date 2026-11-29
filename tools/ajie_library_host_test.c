/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书库扫描缓存（A6）主机测试：真实目录 + 计数桩。检查：无变化时不碰文件系统；书库版本、文件变动计数、
 * invalidate、换卡签名都会重扫；只有进度变了只重读进度；重扫时已知的书不再读封面缓存头；CBZ/PDF 被列出。
 *
 * AJie library scan cache (A6) host test: a real folder plus counting stubs. Checks: no file-system work when
 * nothing changed; store revision, file-change counter, invalidate and card signature trigger rescans; a
 * progress-only change reloads progress only; rescans skip the cover-header read for known books; CBZ/PDF listed.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_library.h"
#include "ajie_prefs.h"
#include "book_epub.h"
#include "book_image.h"
#include "book_progress.h"
#include "read_pico_sd.h"

static char s_root[256];
static unsigned s_rev, s_save_gen, s_forget_gen;
static int s_loads;
static uint64_t s_cap = 32ull << 30;

esp_err_t book_store_roots(book_store_root_t out[2], int* n) {
    memset(out, 0, sizeof(*out) * 2);
    snprintf(out[0].path, sizeof(out[0].path), "%s", s_root);
    *n = 1;
    return ESP_OK;
}
unsigned book_store_revision(void) { return s_rev; }
void book_store_notify_changed(void) { s_rev++; }
esp_err_t book_store_delete(const char* p, bool* removed) { *removed = unlink(p) == 0; return ESP_OK; }
unsigned book_progress_generation(void) { return s_save_gen; }
unsigned book_progress_forget_generation(void) { return s_forget_gen; }
bool book_progress_load(const char* path, uint32_t size, book_progress_t* out) {
    (void)size;
    s_loads++;
    if (!strstr(path, "read")) return false;
    memset(out, 0, sizeof(*out));
    out->pct = (uint8_t)(10 + s_save_gen);
    out->last_open_s = 100 + s_save_gen;
    return true;
}
esp_err_t book_progress_forget(const char* p) { (void)p; s_forget_gen++; return ESP_OK; }
bool book_progress_last_path(char* out, size_t cap) { (void)cap; out[0] = 0; return false; }
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* i) {
    memset(i, 0, sizeof(*i));
    i->present = i->mounted = true;
    i->capacity_bytes = s_cap;
    return ESP_OK;
}
esp_err_t book_epub_info(const char* p, char* t, size_t tc, char* a, size_t ac, uint8_t** c, size_t* cl, size_t lim) {
    (void)p; (void)t; (void)tc; (void)a; (void)ac; (void)lim; *c = NULL; *cl = 0; return ESP_FAIL;
}
esp_err_t book_epub_info_ex(const char* p, char* t, size_t tc, char* a, size_t ac, char* se, size_t sc, char* pu, size_t pc,
                            uint8_t** c, size_t* cl, size_t lim) {
    (void)p; (void)t; (void)tc; (void)a; (void)ac; (void)se; (void)sc; (void)pu; (void)pc; (void)lim; *c = NULL; *cl = 0; return ESP_FAIL;
}
bool book_image_decode(const uint8_t* d, size_t l, size_t b, uint8_t** p, uint16_t* w, uint16_t* h) {
    (void)d; (void)l; (void)b; *p = NULL; *w = *h = 0; return false;
}
aj_sort_t ajie_prefs_sort(void) { return AJ_SORT_RECENT; }
int64_t esp_timer_get_time(void) { return 0; }

// 计 fopen 次数（封面缓存头）与 stat 次数。/ Count fopen (cover headers) and stat calls.
static int s_fopens, s_stats;
FILE* counted_fopen(const char* p, const char* m) { s_fopens++; return fopen(p, m); }
int counted_stat(const char* p, struct stat* st) { s_stats++; return stat(p, st); }

static void touch(const char* name) {
    char p[512];
    snprintf(p, sizeof(p), "%s/%s", s_root, name);
    FILE* f = fopen(p, "wb");
    fputs("x", f);
    fclose(f);
}

int main(void) {
    snprintf(s_root, sizeof(s_root), "build/ajie-library-host/books");
    mkdir("build", 0755);
    mkdir("build/ajie-library-host", 0755);
    mkdir(s_root, 0755);
    const char* names[] = { "a.txt", "read-b.epub", "c.cbz", "d.pdf", "e.xyz" };
    for (int i = 0; i < 5; i++) touch(names[i]);

    assert(ajie_library_scan() == 4);  // .xyz 不收（.mobi 现在收了）/ .xyz is not listed (.mobi is listed now)
    const int fopen_first = s_fopens;
    assert(fopen_first == 1);  // 只有 EPUB 读封面缓存头 / only the EPUB reads a cover header

    // 无变化：不 stat、不 fopen、不读进度。/ No change: no stat, fopen or progress loads.
    s_stats = s_fopens = s_loads = 0;
    assert(ajie_library_scan() == 4);
    assert(s_stats == 0 && s_fopens == 0 && s_loads == 0);

    // 只有进度变了：重读进度，不碰文件系统。/ Progress-only change: reload progress, no file system.
    s_save_gen++;
    assert(ajie_library_scan() == 4);
    assert(s_stats == 0 && s_fopens == 0 && s_loads == 4);
    assert(ajie_library_recent(0) && ajie_library_recent(0)->pct == 11);

    // 文件变动（上传/删除走 forget）：重扫，已知 EPUB 不再读封面头。/ File change: rescan, known EPUB skips its header.
    touch("f.txt");
    s_forget_gen++;
    s_stats = s_fopens = s_loads = 0;
    assert(ajie_library_scan() == 5);
    assert(s_stats == 5 && s_fopens == 0);

    // 书库版本、invalidate、换卡都重扫。/ Store revision, invalidate and a card swap all rescan.
    s_stats = 0; book_store_notify_changed(); assert(ajie_library_scan() == 5); assert(s_stats == 5);
    s_stats = 0; ajie_library_invalidate(); assert(ajie_library_scan() == 5); assert(s_stats == 5);
    s_stats = 0; s_cap = 64ull << 30; assert(ajie_library_scan() == 5); assert(s_stats == 5);
    s_stats = 0; assert(ajie_library_scan() == 5); assert(s_stats == 0);
    s_stats = 0; assert(ajie_library_rescan() == 5); assert(s_stats == 5);
    printf("ajie_library host test passed\n");
    return 0;
}
