#pragma once
#include "freertos/FreeRTOS.h"
typedef struct { int held; } StaticSemaphore_t;
typedef void* SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return (void*)1; }
static inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* b) { return b; }
static inline int xSemaphoreTake(SemaphoreHandle_t s, unsigned t) { (void)s; (void)t; return 1; }
static inline int xSemaphoreGive(SemaphoreHandle_t s) { (void)s; return 1; }
