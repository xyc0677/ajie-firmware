/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 */
#include "book_open_cache.h"

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

#ifndef BOOK_OPEN_CACHE_ROOT
#define BOOK_OPEN_CACHE_ROOT "/sdcard"  /* 主机测试里改成临时目录 / host tests point this at a temp dir */
#endif
#define OC_DIR BOOK_OPEN_CACHE_ROOT "/.ajie/cache/open"
#define OC_MAGIC 0x434F4A41u  /* "AJOC" little endian */
#define OC_VERSION 1u
#define OC_MAX_LEN (1024u * 1024u)

typedef struct {
    uint32_t magic, version, file_size, mtime, tag, len, crc;
} oc_head_t;

static uint32_t fnv1a(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; }
    return h;
}

static uint32_t crc32_calc(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(c & 1u));
    }
    return ~c;
}

static void* oc_alloc(size_t n) {
#ifdef ESP_PLATFORM
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(n);
#endif
}

static bool cacheable(const char* path) {
    const size_t n = strlen(BOOK_OPEN_CACHE_ROOT);
    return path && !strncmp(path, BOOK_OPEN_CACHE_ROOT "/", n + 1);
}

static bool cache_name(const char* path, uint32_t tag, char* out, size_t cap) {
    int n = snprintf(out, cap, OC_DIR "/%08x-%08x.idx", (unsigned)fnv1a(path), (unsigned)tag);
    return n > 0 && (size_t)n < cap;
}

static bool book_stat(const char* path, uint32_t* size, uint32_t* mtime) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    *size = (uint32_t)st.st_size;
    *mtime = (uint32_t)st.st_mtime;
    return true;
}

void* book_open_cache_load(const char* path, uint32_t tag, size_t* len) {
    if (len) *len = 0;
    if (!cacheable(path) || !len) return NULL;
    uint32_t size, mtime;
    char name[192];
    if (!book_stat(path, &size, &mtime) || !cache_name(path, tag, name, sizeof(name))) return NULL;
    FILE* f = fopen(name, "rb");
    if (!f) return NULL;
    oc_head_t h;
    void* buf = NULL;
    if (fread(&h, sizeof(h), 1, f) == 1 && h.magic == OC_MAGIC && h.version == OC_VERSION && h.file_size == size &&
        h.mtime == mtime && h.tag == tag && h.len > 0 && h.len <= OC_MAX_LEN) {
        buf = oc_alloc(h.len);
        if (buf && fread(buf, 1, h.len, f) == h.len && crc32_calc(buf, h.len) == h.crc) *len = h.len;
        else { free(buf); buf = NULL; }
    }
    fclose(f);
    return buf;
}

static void ensure_dirs(void) {
    mkdir(BOOK_OPEN_CACHE_ROOT "/.ajie", 0775);
    mkdir(BOOK_OPEN_CACHE_ROOT "/.ajie/cache", 0775);
    mkdir(OC_DIR, 0775);
}

esp_err_t book_open_cache_save(const char* path, uint32_t tag, const void* data, size_t len) {
    if (!cacheable(path) || !data || len == 0 || len > OC_MAX_LEN) return ESP_ERR_INVALID_ARG;
    uint32_t size, mtime;
    char name[192], tmp[200];
    if (!book_stat(path, &size, &mtime) || !cache_name(path, tag, name, sizeof(name))) return ESP_ERR_NOT_FOUND;
    snprintf(tmp, sizeof(tmp), "%s.tmp", name);
    ensure_dirs();
    FILE* f = fopen(tmp, "wb");
    if (!f) return ESP_FAIL;
    const oc_head_t h = {OC_MAGIC, OC_VERSION, size, mtime, tag, (uint32_t)len, crc32_calc(data, len)};
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(data, 1, len, f) == len;
    ok = (fclose(f) == 0) && ok;
    if (!ok) { unlink(tmp); return ESP_FAIL; }
    unlink(name);  // FAT 的 rename 不覆盖已有文件 / FAT rename does not overwrite
    if (rename(tmp, name) != 0) { unlink(tmp); return ESP_FAIL; }
    return ESP_OK;
}

void book_open_cache_forget(const char* path) {
    if (!cacheable(path)) return;
    DIR* d = opendir(OC_DIR);
    if (!d) return;
    char prefix[16];
    snprintf(prefix, sizeof(prefix), "%08x-", (unsigned)fnv1a(path));
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, prefix, 9) != 0) continue;
        char f[192];
        if (snprintf(f, sizeof(f), OC_DIR "/%s", e->d_name) < (int)sizeof(f)) unlink(f);
    }
    closedir(d);
}
