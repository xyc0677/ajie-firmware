/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 统计主机测试用的内存 NVS：按 命名空间/键 存 blob 和 u8。
 * In-memory NVS for the stats host test: blobs and u8 by namespace/key.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "esp_err.h"
typedef uint32_t nvs_handle_t;
#define NVS_READONLY 0
#define NVS_READWRITE 1
typedef struct { char key[32]; uint8_t data[2048]; size_t n; int used; } fake_nvs_entry_t;
extern fake_nvs_entry_t g_fake_nvs[16];
extern const char* g_fake_ns[8];
extern int g_fake_nvs_writes;
static inline esp_err_t nvs_open(const char* n, int m, nvs_handle_t* h) {
    (void)m;
    for (int i = 0; i < 8; i++) if (g_fake_ns[i] && strcmp(g_fake_ns[i], n) == 0) { *h = (nvs_handle_t)i; return ESP_OK; }
    for (int i = 0; i < 8; i++) if (!g_fake_ns[i]) { g_fake_ns[i] = n; *h = (nvs_handle_t)i; return ESP_OK; }
    return ESP_FAIL;
}
static inline void nvs_close(nvs_handle_t h) { (void)h; }
static inline fake_nvs_entry_t* fake_nvs_find(nvs_handle_t h, const char* k, int create) {
    char full[32];
    snprintf(full, sizeof(full), "%u/%s", (unsigned)h, k);
    for (int i = 0; i < 16; i++) if (g_fake_nvs[i].used && strcmp(g_fake_nvs[i].key, full) == 0) return &g_fake_nvs[i];
    if (!create) return NULL;
    for (int i = 0; i < 16; i++) if (!g_fake_nvs[i].used) { g_fake_nvs[i].used = 1; snprintf(g_fake_nvs[i].key, 32, "%s", full); return &g_fake_nvs[i]; }
    return NULL;
}
static inline esp_err_t nvs_get_blob(nvs_handle_t h, const char* k, void* v, size_t* n) {
    fake_nvs_entry_t* e = fake_nvs_find(h, k, 0);
    if (!e) return ESP_ERR_NOT_FOUND;
    if (*n < e->n) { *n = e->n; return ESP_FAIL; }
    memcpy(v, e->data, e->n);
    *n = e->n;
    return ESP_OK;
}
static inline esp_err_t nvs_set_blob(nvs_handle_t h, const char* k, const void* v, size_t n) {
    fake_nvs_entry_t* e = fake_nvs_find(h, k, 1);
    if (!e || n > sizeof(e->data)) return ESP_FAIL;
    memcpy(e->data, v, n);
    e->n = n;
    g_fake_nvs_writes++;
    return ESP_OK;
}
static inline esp_err_t nvs_get_u8(nvs_handle_t h, const char* k, uint8_t* v) { size_t n = 1; return nvs_get_blob(h, k, v, &n); }
static inline esp_err_t nvs_set_u8(nvs_handle_t h, const char* k, uint8_t v) { return nvs_set_blob(h, k, &v, 1); }
static inline esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
