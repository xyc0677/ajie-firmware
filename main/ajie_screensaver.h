/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 屏保。按设置画锁屏画面；classic_image 是官方 4bpp 锁屏图。
 * “保留当前页”不清屏，只在右上角画月亮徽标并局刷那一块。
 * AJie screensaver. Paints the lock face per preference; classic_image is the official 4bpp lock image.
 * "Keep current page" does not clear: it only paints a moon badge top-right and pushes that area.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "epdiy.h"

void ajie_screensaver_draw(uint8_t* fb, const uint8_t* classic_image);
/// 当前屏保是否保留当前页（锁屏不清屏、唤醒不清屏）。/ Whether the saver keeps the current page (no clear on lock or wake).
bool ajie_screensaver_keeps_page(void);
/// 在 fb 右上角画休眠月亮徽标，返回要推的区域。/ Paint the sleep moon badge top-right; returns the area to push.
EpdRect ajie_screensaver_draw_badge(uint8_t* fb);
