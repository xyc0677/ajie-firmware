/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 图片书书源：CBZ（ZIP 里的 JPG/PNG）、图片目录、纯图片 PDF（每页一个 DCTDecode 图像的扫描版/漫画）。
 * 页按文件名自然排序（CBZ、目录）或 PDF 页树顺序；只给出每页的压缩图片字节，解码与显示由阅读页负责。
 * PDF 只解析 xref（表或流，含增量更新）、对象流和页树，找每页 /XObject 里最大的 JPEG 图；没有 JPEG 页的
 * PDF 判为文字型，明确报不支持；加密 PDF 也不支持。
 * AJie picture-book source: CBZ (JPG/PNG inside ZIP), image folders and image-only PDFs (one DCTDecode image per
 * page, as in scans and comics). Pages follow natural file-name order (CBZ, folders) or the PDF page tree; this
 * module only yields each page's compressed image bytes, decoding and display belong to the reader. For PDF it
 * parses the xref (table or stream, incremental updates included), object streams and the page tree, taking the
 * largest JPEG in each page's /XObject; a PDF with no JPEG page is reported as a text PDF and refused, as are
 * encrypted PDFs.
 *
 * 冻结：单实例，只在主任务调用；不画屏、不写文件。/ Frozen: singleton, main task only; never draws or writes files.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define BOOK_COMIC_PAGES_MAX 4096
#define BOOK_COMIC_PAGE_BYTES_MAX (8u * 1024u * 1024u)

typedef enum { BOOK_COMIC_CBZ = 0, BOOK_COMIC_DIR, BOOK_COMIC_PDF } book_comic_kind_t;

/// 路径看起来是图片书（.cbz/.pdf，或含图片的目录）。/ The path looks like a picture book (.cbz/.pdf or a folder of images).
bool book_comic_path(const char* path);
/// 目录里至少有一张 JPG/PNG（只看前 64 项）。/ The folder holds at least one JPG/PNG (first 64 entries only).
bool book_comic_dir_has_images(const char* path);
/// 打开；失败时 book_comic_error() 给出中文原因。/ Open; on failure book_comic_error() gives the reason in Chinese.
esp_err_t book_comic_open(const char* path);
void book_comic_close(void);
bool book_comic_is_open(void);
book_comic_kind_t book_comic_kind(void);
size_t book_comic_pages(void);
/// 进度校验用的“大小”：文件字节（CBZ/PDF）或图片张数（目录）。/ Progress validation "size": file bytes or image count.
uint32_t book_comic_size_key(void);
/// 第 i 页的压缩图片（PSRAM，调用方 free）；PDF 里不是 JPEG 的页返回 ESP_ERR_NOT_SUPPORTED。
/// Page i's compressed image (PSRAM, caller frees); a non-JPEG PDF page returns ESP_ERR_NOT_SUPPORTED.
esp_err_t book_comic_page_bytes(size_t i, uint8_t** data, size_t* len);
const char* book_comic_error(void);
/// 自然排序比较（数字段按数值）。主机可测。/ Natural-order compare (digit runs by value). Host-testable.
int book_comic_natcmp(const char* a, const char* b);

/* ---- 文字型 PDF / Text PDF ----
 * 页数 book_pdf_text_pages()，每页的文字 book_pdf_text_page()（UTF-8，PSRAM，调用方 free，段落以 '\n' 分隔，可能为空）。
 * book_pdf_text_probe 先试着当文字型打开并保持（后面的 book_pdf_text_open 同一路径直接复用）；扫描版/漫画/加密/损坏返回 false 且不保持。
 * Pages via book_pdf_text_pages(), each page's text via book_pdf_text_page() (UTF-8, PSRAM, caller frees, paragraphs separated by '\n', may be empty).
 * book_pdf_text_probe tries to open the file as a text PDF and keeps it open (a later book_pdf_text_open of the same path reuses it); a scanned,
 * comic, encrypted or broken PDF returns false and nothing is kept. */
bool book_pdf_text_probe(const char* path);
esp_err_t book_pdf_text_open(const char* path);
void book_pdf_text_close(void);
size_t book_pdf_text_pages(void);
esp_err_t book_pdf_text_page(size_t i, char** utf8, size_t* len);
/// 取不出字的字符码个数（没有 ToUnicode 的 CID 字体）。/ How many character codes could not be decoded (CID fonts without ToUnicode).
size_t book_pdf_text_undecoded(void);
