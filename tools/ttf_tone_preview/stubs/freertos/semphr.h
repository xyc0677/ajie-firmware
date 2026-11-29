/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 主机桩（单线程）/ Host stub (single thread). */
#pragma once
#include "freertos/FreeRTOS.h"
static inline SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void) { return (void*)1; }
static inline int xSemaphoreTakeRecursive(SemaphoreHandle_t s, unsigned t) { (void)s; (void)t; return 1; }
static inline int xSemaphoreGiveRecursive(SemaphoreHandle_t s) { (void)s; return 1; }
