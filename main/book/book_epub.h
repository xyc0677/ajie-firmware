/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：独立 EPUB 书源，按 OPF spine 顺序提供章节与文本块。
 * English: Independent EPUB source exposing chapters and text blocks in OPF spine order.
 *
 * 冻结：进度使用 spine 原始 HTML 未压缩字节的累计值，不是 ZIP 物理偏移；不接入主循环。
 * Frozen: Progress uses cumulative uncompressed source HTML bytes, not physical ZIP offsets; no event-loop integration.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "html_text.h"

typedef struct book_epub book_epub_t;
/// 打开 EPUB；失败时 out 置空，成功后由 close 释放。/ Open EPUB; clear out on failure, close owns successful cleanup.
esp_err_t book_epub_open(const char *path, book_epub_t **out);
/// 关闭 ZIP 并释放目录，可传 NULL。/ Close ZIP and free the index; NULL is allowed.
void book_epub_close(book_epub_t *book);
/// 返回 spine 章节数，上限 32768。/ Return the spine chapter count, at most 32768.
size_t book_epub_chapter_count(const book_epub_t *book);
/// 复制 UTF-8 标题，容量不足报错而不截断。/ Copy a UTF-8 title; report insufficient capacity instead of truncating.
esp_err_t book_epub_chapter_title(const book_epub_t *book, size_t index, char *buf, size_t cap);
/// 加载 UTF-8、标题/段落及图片引用，不解码图片；调用方 html_text_free。/ Load UTF-8, styled blocks and image references without decoding images; caller uses html_text_free.
esp_err_t book_epub_load(book_epub_t *book, size_t index, html_text_t *out);
/// 明确请求或正文显示插图时解码本章单幅本地图片；失败输出清空，成功像素由调用方 free，不修改正文或分页。
/// Decode one local image on explicit request; clear outputs on failure, caller frees successful pixels; text and pagination stay unchanged.
esp_err_t book_epub_load_image(book_epub_t *book, size_t index, const char *reference,
                              uint8_t **pixels, uint16_t *width, uint16_t *height);
/// AJie：渐进读图头（4 KB 起、至多 32 KB）取块里插图的原图宽高并置 image_probed；成败都不再重试。
/// AJie: read the header progressively (4 KB up to 32 KB) for the block's source image size and set image_probed; never retried.
esp_err_t book_epub_probe_image(book_epub_t *book, blk_t *block);
/// AJie：开书时从 OPF 取到的书名，没有为 NULL；随书关闭失效。/ AJie: OPF title captured while opening, NULL when absent; valid until close.
const char *book_epub_title(const book_epub_t *book);
/// AJie：同 load_image，但缩到不超过 max_w×max_h（0 表示全屏预览尺寸）；正文插图用。
/// AJie: like load_image but fit within max_w x max_h (0 means the full-screen preview size); for inline images.
esp_err_t book_epub_load_image_fit(book_epub_t *book, size_t index, const char *reference, unsigned max_w, unsigned max_h,
                                   uint8_t **pixels, uint16_t *width, uint16_t *height);
/// spine 原始 HTML 未压缩字节总量，不等于 EPUB 文件大小。/ Total uncompressed source HTML bytes in the spine, not EPUB file size.
uint32_t book_epub_total_bytes(const book_epub_t *book);
/// 该章之前所有 spine 原始 HTML 字节累计值。/ Sum of source HTML bytes preceding this chapter in the spine.
uint32_t book_epub_chapter_byte_offset(const book_epub_t *book, size_t index);
/// AJie：只读 OPF 取书名、作者和封面原图（JPEG/PNG 字节，调用方 free），不打开章节。
/// cover_limit 限制封面大小；任一输出可为 NULL。
/// AJie: read title, author and raw cover bytes (JPEG/PNG, caller frees) from the OPF without opening chapters.
/// cover_limit bounds the cover size; any output may be NULL.
esp_err_t book_epub_info(const char *path, char *title, size_t title_cap, char *author, size_t author_cap,
                         uint8_t **cover, size_t *cover_len, size_t cover_limit);
/// 同上，另读系列（calibre:series 或 EPUB3 belongs-to-collection）和出版社；这两项可为 NULL。
/// Same, plus the series (calibre:series or EPUB3 belongs-to-collection) and the publisher; either may be NULL.
esp_err_t book_epub_info_ex(const char *path, char *title, size_t title_cap, char *author, size_t author_cap,
                            char *series, size_t series_cap, char *publisher, size_t publisher_cap,
                            uint8_t **cover, size_t *cover_len, size_t cover_limit);

/// AJie：EPUB 3 的固定版式 / 朗读同步标记（只用于提示，阅读照常）。 / EPUB 3 fixed-layout / media-overlay flags (a hint only; reading works as usual).
#define BOOK_EPUB_FIXED_LAYOUT 1u
#define BOOK_EPUB_MEDIA_OVERLAY 2u
unsigned book_epub_layout_flags(const char *path);

/* ---- AJie 书目索引缓存 / AJie book index cache ----
 * TF 卡上的 EPUB 第一次打开后，把 ZIP 中央目录、spine 章节表（ZIP 序号、累计字节、目录标题）和书名写进
 * /sdcard/.ajie/bookidx/<路径哈希>.bin；下次按文件大小 + 修改时间 + 完整路径校验命中就直接装回，跳过读结尾、扫目录、
 * 解 container/OPF/NCX/NAV。校验不过或读坏就照常完整解析并重写。
 * After an EPUB on the card opens for the first time, its ZIP central directory, the spine chapter table (ZIP index,
 * cumulative bytes, TOC titles) and the title go to /sdcard/.ajie/bookidx/<path hash>.bin; next time a match on file
 * size + mtime + full path loads it straight back, skipping the tail read, directory scan and container/OPF/NCX/NAV
 * parsing. A mismatch or a damaged file falls back to the full parse and rewrites it. */
typedef struct {
    bool cached;        ///< 命中索引 / Index hit
    int zip_ms;         ///< ZIP 目录（或读索引）/ ZIP directory (or the index read)
    int opf_ms;         ///< container + OPF
    int nav_ms;         ///< NCX + NAV
    int save_ms;        ///< 写索引 / Index write
} book_epub_timing_t;
/// 最近一次 book_epub_open 的分段耗时（主机上全为 0）。/ Stage times of the last book_epub_open (all 0 on the host).
void book_epub_last_timing(book_epub_timing_t *out);
