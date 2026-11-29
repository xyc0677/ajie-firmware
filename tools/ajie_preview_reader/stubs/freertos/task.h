#pragma once
#include "freertos/FreeRTOS.h"
static inline void vTaskDelay(int t) { (void)t; }
static inline void vTaskDelete(void* t) { (void)t; }
static inline int xTaskCreatePinnedToCore(void (*f)(void*), const char* n, int s, void* a, int p, TaskHandle_t* h, int c) { (void)f; (void)n; (void)s; (void)a; (void)p; (void)c; *h = (void*)1; return 1; }
static inline int xTaskCreate(void (*f)(void*), const char* n, int s, void* a, int p, TaskHandle_t* h) { (void)f; (void)n; (void)s; (void)a; (void)p; if (h) *h = (void*)1; return 1; }
