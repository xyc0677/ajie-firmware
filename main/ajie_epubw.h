/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 小型 EPUB 写入器（纯 C，主机可测）：只存储不压缩，本地头里直接写 CRC 和大小（不用数据描述符），
 * 和 main/book/zip_reader.c 的要求一致；支持章节和插图。包结构与 components/weread/weread_epub.c
 * （MIT，源自 CrossMux）相同：mimetype、META-INF/container.xml、OEBPS/ 下的章节、nav、ncx、opf。
 * 给订阅、稍后读用。
 *
 * AJie small EPUB writer (plain C, host-testable): store-only, CRC and sizes in the local header (no data
 * descriptors) as main/book/zip_reader.c requires; chapters plus images. Same package layout as
 * components/weread/weread_epub.c (MIT, from CrossMux): mimetype, META-INF/container.xml, chapters, nav,
 * ncx and opf under OEBPS/. Used by feeds and read-later.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct aj_epub aj_epub_t;

/// 开始写 path（先写 path.part，完成后改名）。modified 形如 "2026-11-28T08:00:00Z"，可为 NULL。
/// Start writing path (via path.part, renamed on finish). modified like "2026-11-28T08:00:00Z", may be NULL.
aj_epub_t* aj_epub_begin(const char* path, const char* title, const char* author, const char* modified);
/// 追加一章；body 是 <body> 里面的 XHTML 片段（已转义）。/ Append a chapter; body is escaped XHTML for <body>.
bool aj_epub_chapter(aj_epub_t* e, const char* title, const char* body, size_t len);
/// 追加插图，返回包内相对地址（如 "img/i003.jpg"，供 <img src> 用），失败 NULL。
/// Add an image; returns its href (e.g. "img/i003.jpg") for <img src>, NULL on failure.
const char* aj_epub_image(aj_epub_t* e, const void* data, size_t len, bool png);
size_t aj_epub_chapters(const aj_epub_t* e);
/// 写目录、OPF、中央目录并改名；失败时删掉文件。/ Write TOC, OPF and the central directory; removes the file on failure.
bool aj_epub_finish(aj_epub_t* e);
void aj_epub_abort(aj_epub_t* e);

#ifdef __cplusplus
}
#endif
