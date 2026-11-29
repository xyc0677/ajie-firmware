/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 * 中文：宿主布局测试的显示类型。/ English: Display types for host layout tests.
 * 冻结：仅供测试。/ Frozen: Tests only.
 */
#pragma once
#include <stdint.h>
typedef struct { int x, y, width, height; } EpdRect;
enum EpdFontFlags { EPD_DRAW_ALIGN_LEFT = 0, EPD_DRAW_ALIGN_CENTER = 1 };
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* framebuffer);
// 竖排标点/西文旋转用的旋转与矩形填充接口：测试里只记录调用，不真画。
// Rotation and rect-fill hooks used by the vertical layout; the test only records the calls.
enum EpdRotation { EPD_ROT_LANDSCAPE = 0, EPD_ROT_PORTRAIT = 1, EPD_ROT_INVERTED_LANDSCAPE = 2, EPD_ROT_INVERTED_PORTRAIT = 3 };
enum EpdRotation epd_get_rotation(void);
void epd_set_rotation(enum EpdRotation r);
int epd_rotated_display_width(void);
void epd_fill_rect(EpdRect rect, uint8_t color, uint8_t* framebuffer);
