/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 主机桩 / Host stub. */
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
static inline void* heap_caps_malloc(size_t n, unsigned c) { (void)c; return malloc(n); }
static inline void* heap_caps_calloc(size_t a, size_t b, unsigned c) { (void)c; return calloc(a, b); }
static inline void heap_caps_free(void* p) { free(p); }
static inline size_t heap_caps_get_largest_free_block(unsigned c) { (void)c; return 64u << 20; }
