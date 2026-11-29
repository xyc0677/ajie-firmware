#pragma once
#include "freertos/FreeRTOS.h"
static inline QueueHandle_t xQueueCreate(int n, int s) { (void)n; (void)s; return (void*)1; }
static inline int xQueueSend(QueueHandle_t q, const void* v, int t) { (void)q; (void)v; (void)t; return 1; }
static inline int xQueueReceive(QueueHandle_t q, void* v, int t) { (void)q; (void)v; (void)t; return 0; }
static inline int uxQueueMessagesWaiting(QueueHandle_t q) { (void)q; return 0; }
static inline void xQueueReset(QueueHandle_t q) { (void)q; }
