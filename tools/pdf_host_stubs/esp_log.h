/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：主机测试用的 esp_log.h 替身（只打到 stderr 的 ESP_LOGI/W/E）。 / English: Host-test stand-in for esp_log.h (ESP_LOGI/W/E to stderr). */
#pragma once
#include <stdio.h>
#ifdef BOOK_HOST_LOG
#define ESP_LOGI(t, ...) do { fprintf(stderr, "I %s: ", t); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#else
#define ESP_LOGI(t, ...) ((void)(t))
#endif
#define ESP_LOGW(t, ...) ((void)(t))
#define ESP_LOGE(t, ...) ((void)(t))
