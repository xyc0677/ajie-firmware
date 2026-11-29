/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 * 中文：宿主布局测试的字体契约。/ English: Font contract for host layout tests.
 * 冻结：仅供测试。/ Frozen: Tests only.
 */
#pragma once
#include "epdiy.h"
int ttf_text_width_px(int px, const char* text);
int ttf_ascender_px(int px);
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* text, enum EpdFontFlags align, uint8_t fg, uint8_t bg);
// 阅读槽切换：测试里只有一套字体，空操作。/ Reading-slot switch: tests have one font, so it is a no-op.
#define TTF_SLOT_READ 1
typedef struct { int prev; } ttf_scope_t;
static inline void ttf_scope_begin(ttf_scope_t* scope, int slot) { scope->prev = slot; }
static inline void ttf_scope_end(ttf_scope_t* scope) { (void)scope; }
