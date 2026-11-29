/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书签：每本书一份二进制文件 /sdcard/.ajie/bookmarks/<路径哈希>.bm，记章节、章内字节偏移
 * （与 book_progress 同口径）、进度百分比和一小段正文。卡不可用时只留在内存里（本次开机有效）。
 * 一次只装载当前这本书的书签（最多 AJ_BM_MAX 条，放 PSRAM）。
 *
 * AJie bookmarks: one binary file per book, /sdcard/.ajie/bookmarks/<path hash>.bm, holding the
 * chapter, the in-chapter byte offset (same meaning as book_progress), the percent and a short
 * text snippet. Without a usable card they stay in RAM for this boot only. Only the current book's
 * list is loaded at a time (at most AJ_BM_MAX entries, in PSRAM).
 *
 * 文件格式（小端）/ File format (little endian):
 *   "AJBM" u8 版本=1 u8 保留 u16 条数 u32 书文件字节数 u16 路径长度 路径字节（不含 0）
 *   "AJBM" u8 version=1 u8 reserved u16 count u32 book file size u16 path length path bytes (no NUL)
 *   然后 count 条 aj_bookmark_t（固定 AJ_BM_RECORD 字节）/ then count aj_bookmark_t records (AJ_BM_RECORD bytes each)
 *
 * 冻结：只在主循环里调用；不画屏。书文件大小变了就不认旧书签（偏移已失效），但不主动删文件。
 * Frozen: Main loop only; never draws. A changed book size invalidates old bookmarks (stale offsets),
 * but the file is not deleted proactively.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define AJ_BM_MAX 64
#define AJ_BM_SNIPPET 72
/// 当前用户的书签目录（0 号用户为 /sdcard/.ajie/bookmarks，其他用户在 users/<id>/ 下）。
/// The current user's bookmark folder (/sdcard/.ajie/bookmarks for user 0, under users/<id>/ for others).
const char* ajie_bm_dir(void);
#define AJ_BM_DIR ajie_bm_dir()

typedef struct {
    uint16_t chapter;   ///< 章节索引 / Chapter index
    uint8_t pct;        ///< 全书百分比 / Whole-book percent
    uint8_t flags;      ///< 保留 / Reserved
    uint32_t byte_off;  ///< 章内 UTF-8 字节偏移（页首）/ In-chapter UTF-8 byte offset (page start)
    uint32_t seq;       ///< 添加顺序 / Insertion order
    char snippet[AJ_BM_SNIPPET];  ///< 页首正文摘录（UTF-8，0 结尾）/ Page-start excerpt (UTF-8, NUL-terminated)
} aj_bookmark_t;

#define AJ_BM_RECORD ((int)sizeof(aj_bookmark_t))

/// 装载这本书的书签（先卸载上一本）。读不到文件就是空列表；返回 true 表示能写到卡上。
/// Load this book's bookmarks (unloading the previous book). A missing file is an empty list; true when the card is writable.
bool ajie_bookmarks_load(const char* path, uint32_t file_size);
/// 卸载当前书（内存回退的书签保留到下次装载同一本）。/ Unload the current book (RAM fallback entries survive until the same book loads again).
void ajie_bookmarks_unload(void);
/// 当前书的条数，按章节、偏移排序。/ Count for the current book, sorted by chapter and offset.
int ajie_bookmarks_count(void);
const aj_bookmark_t* ajie_bookmarks_at(int index);
/// 找 chapter 章内偏移落在 [off_lo, off_hi) 的书签，返回下标或 -1。/ Find a bookmark in chapter with offset in [off_lo, off_hi); index or -1.
int ajie_bookmarks_find(uint16_t chapter, uint32_t off_lo, uint32_t off_hi);
/// 加一条（满了返回 ESP_ERR_NO_MEM）。写卡失败仍留在内存里，返回 ESP_ERR_INVALID_STATE。
/// Add one (ESP_ERR_NO_MEM when full). If the card write fails the entry stays in RAM and ESP_ERR_INVALID_STATE is returned.
esp_err_t ajie_bookmarks_add(const aj_bookmark_t* bm);
/// 删一条；写卡失败同上。/ Remove one; card failures as above.
esp_err_t ajie_bookmarks_remove(int index);
/// 所有书的书签总数（成就用；首次调用扫一遍目录，之后随增删更新）。/ Bookmarks across all books (for achievements; scans once, then tracks changes).
int ajie_bookmarks_total(void);
/// 读任意一本书的书签（不影响当前装载的那本）；返回条数。/ Read any book's bookmarks (the loaded book is untouched); the count.
int ajie_bookmarks_read_for(const char* path, aj_bookmark_t* out, int max);
/// 书签目录里某个 .bm 文件属于哪本书（读文件头）；空文件返回 false。 / The book a .bm file belongs to (reads the header); false for an empty file.
bool ajie_bookmarks_file_path(const char* file_name, char* path, size_t cap);
/// 从章节正文 off 处摘一小段（跳过开头空白，换行变空格，按字符边界截断）。
/// Take a short excerpt at off in the chapter text (skips leading blanks, newlines become spaces, cut on char boundaries).
void ajie_bookmark_snippet(const char* text, size_t len, size_t off, char* out, size_t cap);
