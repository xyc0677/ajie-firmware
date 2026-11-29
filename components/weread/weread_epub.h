/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-FileCopyrightText: 2026 CrossMux / CrossPoint Reader contributors (WeReadWebApi)
 * SPDX-License-Identifier: MIT
 *
 * 只存储（不压缩）的 EPUB 写入器：mimetype 第一个、本地头里直接写 CRC 与大小（不用数据描述符），
 * 与 main/book/zip_reader.c 的要求一致。包结构参照 CrossMux WeReadStore/packageBook（MIT）。
 *
 * Store-only EPUB writer: mimetype first, CRC and sizes in the local header (no data descriptors),
 * matching main/book/zip_reader.c. Package layout follows CrossMux WeReadStore/packageBook (MIT).
 *
 * 包内文件 / Entries:
 *   mimetype, META-INF/container.xml, OEBPS/c00000.xhtml..., OEBPS/nav.xhtml, OEBPS/toc.ncx, OEBPS/content.opf
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct wr_epub wr_epub_t;

/// 打开 path 开始写（覆盖已有文件）。/ Start writing path (overwrites an existing file).
wr_epub_t* wr_epub_begin(const char* path, const char* book_id, const char* title, const char* author);
/// 追加一章 XHTML（完整文档），按调用顺序进 spine。/ Append one chapter XHTML document in spine order.
bool wr_epub_add_chapter(wr_epub_t* e, const char* chapter_title, const void* xhtml, size_t len);
/// 已写章节数。/ Chapters written so far.
size_t wr_epub_chapter_count(const wr_epub_t* e);
/// 写目录、OPF、中央目录并关闭；失败时文件已删除。/ Write TOC, OPF and central directory; on failure the file is removed.
bool wr_epub_finish(wr_epub_t* e);
/// 放弃：关闭并删除文件。/ Abort: close and delete the file.
void wr_epub_abort(wr_epub_t* e);

/// 给定 unix 秒的 ZIP DOS 时间；0 用固定时间。/ ZIP DOS time for unix seconds; 0 uses a fixed time.
void wr_epub_set_time(wr_epub_t* e, int64_t unix_seconds);

#ifdef __cplusplus
}
#endif
