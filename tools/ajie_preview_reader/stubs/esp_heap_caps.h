#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
static inline void* heap_caps_malloc(size_t n, unsigned caps) { (void)caps; return malloc(n); }
static inline void* heap_caps_calloc(size_t a, size_t b, unsigned caps) { (void)caps; return calloc(a, b); }
static inline void* heap_caps_realloc(void* p, size_t n, unsigned caps) { (void)caps; return realloc(p, n); }
