// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 快速绘制回归用的 epdiy 桩：在预览桩之上补旋转与物理尺寸（真实 4bpp 物理帧缓冲、四种旋转）。
// epdiy stub for the fast-drawing regression: adds rotation and physical size on top of the preview stub
// (a real 4bpp physical framebuffer, all four rotations).
#pragma once
#include "../ajie_preview/stubs/epdiy.h"
#ifndef AJ_STUB_EPD_ROTATION  // 预览桩已经定义就不再重复 / the preview stub may already define it
enum EpdRotation {
    EPD_ROT_LANDSCAPE = 0,
    EPD_ROT_PORTRAIT = 1,
    EPD_ROT_INVERTED_LANDSCAPE = 2,
    EPD_ROT_INVERTED_PORTRAIT = 3,
};
#endif
int epd_width(void);
int epd_height(void);
enum EpdRotation epd_get_rotation(void);
void epd_set_rotation(enum EpdRotation rotation);
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* framebuffer);
