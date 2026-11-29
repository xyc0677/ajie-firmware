/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie TRMNL 图片：把服务器给的 BMP（1/4/8/24/32 位，不压缩）或 PNG（非交错，灰度/调色板/RGB/带透明，
 * 1–16 位）解成 8 位灰度，再按屏幕算旋转与缩放（800×480 横图默认顺时针转 90° 铺满竖屏）。纯 C，
 * 解压在真机走 ROM miniz，主机测试走 zlib。大块内存走 PSRAM。
 *
 * AJie TRMNL images: decode the server's BMP (1/4/8/24/32-bit, uncompressed) or PNG (non-interlaced
 * gray/palette/RGB/alpha, 1-16 bit) into 8-bit gray, then plan rotation and scaling for the panel
 * (an 800x480 landscape image is turned 90 degrees clockwise to fill the portrait screen by default).
 * Plain C; inflate uses ROM miniz on the device and zlib in host tests. Large buffers live in PSRAM.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    AJ_IMG_ROTATE_AUTO = 0,   ///< 横图顺时针转 90° / Landscape images turn 90 degrees clockwise
    AJ_IMG_ROTATE_AUTO_CCW,   ///< 横图逆时针转 90° / Landscape images turn counter-clockwise
    AJ_IMG_ROTATE_NONE,       ///< 不转，等比缩放 / No rotation, scale to fit
} aj_img_rot_t;

typedef struct {
    bool rotate, ccw;
    int dx, dy, dw, dh;   ///< 目标区域 / Target rectangle
} aj_img_fit_t;

/// 解码；成功返回 0，*gray 由 PSRAM 分配（调用方 free），255 为白。负数是错误码（-2 格式不支持）。
/// Decode; 0 on success with *gray allocated in PSRAM (caller frees), 255 = white. Negative on error (-2 unsupported).
int aj_img_decode(const uint8_t* data, size_t len, uint8_t** gray, int* w, int* h);
/// 算放置：sw×sh 的图放进 W×H。/ Plan placing an sw x sh image into W x H.
void aj_img_plan(int sw, int sh, int W, int H, aj_img_rot_t mode, aj_img_fit_t* f);
/// 按放置把源图画进 W×H 的 8 位目标缓冲（先整片涂白）；放大取最近点，缩小取面积平均。
/// Render into a W x H 8-bit buffer (cleared to white): nearest neighbour when enlarging, area average when shrinking.
void aj_img_render(const uint8_t* src, int sw, int sh, const aj_img_fit_t* f, uint8_t* dst, int W, int H);
