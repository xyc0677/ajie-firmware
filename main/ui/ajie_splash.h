/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 开机画面：标题、随机一首读书诗文、底部方格进度框。
 * AJie boot splash: title, a random reading poem and a square-cell progress box.
 */
#pragma once

#include <stdint.h>

#include "epdiy.h"

#define AJIE_SPLASH_STEPS 6

/// 画整张开机画面，进度为 step / AJIE_SPLASH_STEPS。/ Paint the whole splash at step of AJIE_SPLASH_STEPS.
void ajie_splash_draw(uint8_t* fb, int step);
/// 只重画进度框，返回要局部刷新的区域。/ Repaint the progress box only; returns the area to refresh.
EpdRect ajie_splash_progress(uint8_t* fb, int step);
