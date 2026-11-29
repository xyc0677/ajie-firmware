/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：开书索引缓存。有些格式（MOBI 要把全书解压一遍才知道章节边界）第一次打开很慢，之后直接读缓存。
 *       缓存文件在 TF 卡 /sdcard/.ajie/cache/open/，名字由书路径哈希加格式标记（tag）组成；文件头记书的大小和修改时间，
 *       书变了、标记（格式版本）变了、校验不符就当没有缓存。只缓存 /sdcard 下的书；写失败不影响打开。
 * English: Open-time index cache. Some formats (MOBI must decompress the whole book to find chapter edges) are slow on the
 *          first open and then read the cache. Files live in /sdcard/.ajie/cache/open/, named by a hash of the book path plus
 *          a format tag; the header records the book's size and mtime, so a changed book, a changed tag (format version) or a
 *          bad checksum counts as no cache. Only books under /sdcard are cached; a failed write never blocks opening.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/// 取缓存：成功返回新分配的数据（调用方 free），*len 是长度；没有或无效返回 NULL。
/// Load the cache: returns a newly allocated buffer (caller frees) with its length in *len, or NULL when absent/invalid.
void* book_open_cache_load(const char* path, uint32_t tag, size_t* len);
/// 存缓存（先写临时文件再改名）。/ Save the cache (temp file then rename).
esp_err_t book_open_cache_save(const char* path, uint32_t tag, const void* data, size_t len);
/// 删掉这本书的全部缓存（删书时调用，可选）。/ Remove every cache file of this book (call when deleting a book; optional).
void book_open_cache_forget(const char* path);
