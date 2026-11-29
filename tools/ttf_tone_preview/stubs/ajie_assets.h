/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 主机桩：内置字体从文件读进内存。/ Host stub: the built-in font is read from a file. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define AJIE_ASSET_FONT "builtin.ttf"
bool ajie_assets_find(const char* name, const uint8_t** data, size_t* len);
static inline bool ajie_assets_readable(void) { return true; }
static inline int ajie_assets_status(void) { return 0; }
static inline const char* ajie_assets_status_text(int s) { (void)s; return "ok"; }
