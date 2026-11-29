#pragma once
#include "FreeRTOS.h"
typedef struct { int held; } StaticSemaphore_t;
typedef StaticSemaphore_t* SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* b) { b->held = 0; return b; }
static inline int xSemaphoreTake(SemaphoreHandle_t s, uint32_t t) { (void)t; if (s->held) __builtin_trap(); s->held = 1; return 1; }
static inline int xSemaphoreGive(SemaphoreHandle_t s) { s->held = 0; return 1; }
