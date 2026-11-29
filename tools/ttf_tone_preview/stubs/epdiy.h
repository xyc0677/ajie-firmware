/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 主机桩 / Host stub. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum EpdFontFlags { EPD_DRAW_BACKGROUND = 1, EPD_DRAW_ALIGN_LEFT = 2, EPD_DRAW_ALIGN_RIGHT = 4, EPD_DRAW_ALIGN_CENTER = 8 };
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb);
