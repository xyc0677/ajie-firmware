/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书库：扫描 TF 卡和内置存储里的 TXT / EPUB（CBZ / PDF 只列出），读书名作者与阅读进度，并提供封面。
 * EPUB 封面解码一次后缩成 AJ_COVER_W×AJ_COVER_H 灰度图，缓存在 TF 卡 /sdcard/.ajie/covers。
 *
 * AJie library: scans TXT / EPUB (CBZ / PDF listed only) on the TF card and internal storage, reads title, author and
 * progress, and provides covers. EPUB covers are decoded once, scaled to AJ_COVER_W×AJ_COVER_H
 * grayscale and cached on the card in /sdcard/.ajie/covers.
 *
 * 冻结：只在主循环里调用（图片解码器不可重入）；不画屏。
 * Frozen: Main loop only (the image decoder is not reentrant); never draws.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "book_store.h"

#define AJ_COVER_W 180
#define AJ_COVER_H 252
#define AJ_LIBRARY_MAX 600

typedef struct {
    char path[BOOK_STORE_PATH_MAX];
    char title[120];
    char author[64];
    char series[64];     ///< 系列（calibre:series），可空 / Series, may be empty
    char publisher[48];  ///< 出版社，可空 / Publisher, may be empty
    uint32_t size;
    uint32_t recent;   ///< 最近打开时间（秒），没读过为 0 / Last opened (seconds), 0 if never
    uint32_t added;    ///< 文件修改时间（秒，近似“加入时间”）/ File mtime in seconds (approximates when it was added)
    uint8_t pct;       ///< 阅读进度百分比 / Reading percent
    bool has_progress;
    bool epub;         ///< 有书名/作者/封面元数据可读（EPUB、MOBI、FB2）/ Has title/author/cover metadata (EPUB, MOBI, FB2)
    uint8_t fmt;       ///< book_format_t，角标用 / book_format_t, for the badge
    bool meta_ready;   ///< 书名作者已从 OPF 或缓存读到 / Title and author resolved from OPF or cache
} aj_book_t;

typedef enum {
    AJ_COVER_IMAGE = 0,  ///< 有封面图 / A cover image is available
    AJ_COVER_NONE,       ///< 书里没有封面，画生成封面 / No embedded cover; draw a generated one
    AJ_COVER_PENDING,    ///< 还没处理，需要调用 ajie_cover_prepare / Not processed yet; call ajie_cover_prepare
} aj_cover_state_t;

/// 取书库并按偏好排序，返回本数。有变化（书库版本、文件变动、书目录根/换卡、invalidate）才真正扫文件系统，
/// 只是进度变了就只重读进度；否则直接用内存里的结果。
/// Get the library sorted per preference; returns the count. The file system is scanned only when something
/// changed (store revision, file changes, roots/card swap, invalidate); progress-only changes reload progress;
/// otherwise the in-memory result is reused.
int ajie_library_scan(void);
/// 强制重扫（手动刷新用）。/ Force a rescan (manual refresh).
int ajie_library_rescan(void);
/// 标记下次 ajie_library_scan 必须重扫；任何线程可调用。/ Mark the next ajie_library_scan to rescan; any thread.
void ajie_library_invalidate(void);
int ajie_library_count(void);
const aj_book_t* ajie_library_at(int index);
/// 上次读的那本，没有则 NULL。/ The book read last, or NULL.
const aj_book_t* ajie_library_last(void);
/// 最近读过的第 n 本（按最近打开排序，不受书架排序影响）。/ n-th most recently read book, independent of shelf sort.
const aj_book_t* ajie_library_recent(int n);
/// 重新排序（偏好变化后调用）。/ Re-sort after the preference changes.
void ajie_library_sort(void);

/// 查封面状态；有图时复制到 out（AJ_COVER_W*AJ_COVER_H 字节，255 为白）。
/// Query cover state; copies pixels into out (AJ_COVER_W*AJ_COVER_H bytes, 255 = white) when present.
aj_cover_state_t ajie_cover_get(int index, uint8_t* out);
/// 处理一本的封面与书名（可能要几百毫秒）；返回 true 表示有变化需要重画。
/// Resolve one book's cover and metadata (may take hundreds of ms); true when a redraw is needed.
bool ajie_cover_prepare(int index);
/// 书在当前列表里的下标，不在则 -1。/ Index of a book in the current list, -1 if absent.
int ajie_library_index(const aj_book_t* b);
/// 释放内存里的封面缓存（进阅读器前调用，给解析书腾出 PSRAM）。/ Free the in-RAM cover cache (before the reader, to leave PSRAM for parsing).
void ajie_library_release_cache(void);
/// 删除第 index 本：书文件、进度、封面缓存、微信读书进度附件；成功后通知书库重扫。
/// Delete book `index`: file, progress, cover cache and WeRead sidecar; notifies a rescan on success.
esp_err_t ajie_library_delete(int index);
/// 灰度图居中裁剪缩放成封面尺寸。/ Center-crop and scale a gray image to the cover size.
void ajie_cover_fit(const uint8_t* src, int sw, int sh, uint8_t* out);
