/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 * 中文：有界 JPEG/PNG 解码与灰度缩放，调用方持有输出。
 * English: Bounded JPEG/PNG decoding and grayscale resizing; caller owns output.
 * 冻结：不访问文件和显示；失败交还空输出，不影响正文阅读。
 * Frozen: No file or display access; failure leaves empty output and must not block text reading.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/// 解码到不超过648×1000灰度图；输入至多2MiB；基线JPEG至多16M像素，其余至多1M像素、解码堆至多4MiB。
/// Decode at most 648x1000 grayscale pixels; input <=2MiB; baseline JPEG <=16M pixels, others <=1M pixels with a <=4MiB decoder heap.
bool book_image_decode(const uint8_t* data, size_t len, size_t budget,
                       uint8_t** pixels, uint16_t* width, uint16_t* height);
/// AJie：同上，但缩到不超过 max_w×max_h（再夹到 648×1000），JPEG 按目标选缩放且不放大；正文插图用。
/// AJie: as above but fit within max_w x max_h (clamped to 648x1000); JPEG scaling follows the target without enlarging. For inline images.
bool book_image_decode_fit(const uint8_t* data, size_t len, size_t budget, unsigned max_w, unsigned max_h,
                           uint8_t** pixels, uint16_t* width, uint16_t* height);

/* ---- AJie 漫画 / 图片书 / AJie comics and picture books ---- */
/// 读图片原始尺寸（JPEG/PNG/其他 stb 支持的格式），不解码像素。/ Read the source size without decoding pixels.
bool book_image_size(const uint8_t* data, size_t len, unsigned* width, unsigned* height);
/// 解码原图中 (rx,ry,rw,rh) 区域（rw=0 表示整张），等比缩放到不超过 max_w×max_h（区域小时允许放大）。
/// 输入至多 8 MiB；JPEG 按区域选 1/2·1/4·1/8 缩放、只保留区域内像素；PNG 等整张解码后裁切。像素调用方 free。
/// Decode the source region (rx,ry,rw,rh) (rw=0 for the whole image) fitted within max_w x max_h (small regions may be
/// enlarged). Input up to 8 MiB; JPEG picks 1/2, 1/4 or 1/8 scaling for the region and keeps only its pixels; PNG
/// and others decode whole and crop. The caller frees the pixels.
bool book_image_decode_region(const uint8_t* data, size_t len, unsigned rx, unsigned ry, unsigned rw, unsigned rh,
                              unsigned max_w, unsigned max_h, uint8_t** pixels, uint16_t* width, uint16_t* height);
/// zlib 解压（PDF 的 FlateDecode），结果放 PSRAM、调用方 free；至多 max_out 字节。/ zlib inflate (PDF FlateDecode) into
/// PSRAM, caller frees; at most max_out bytes.
uint8_t* book_image_inflate(const uint8_t* src, size_t len, size_t max_out, size_t* out_len);

/* ---- AJie 图片显示质量 / AJie image display quality ---- */
/// 自动色阶开关（默认开）：按直方图 0.5% / 99.5% 分位拉伸黑白点；漫画再把近白推成纯白。解码出口统一处理。
/// Auto levels (default on): stretch the black/white points to the 0.5% / 99.5% percentiles; comics also push near-white to white. Applied at the decode exits.
void book_image_set_autolevel(int on);
int book_image_autolevel(void);
