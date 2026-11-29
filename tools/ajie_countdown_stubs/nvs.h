// 主机测试用内存 NVS：单个 blob，可模拟写失败。/ In-memory NVS for host tests: one blob, can fail writes.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "esp_err.h"
typedef uint32_t nvs_handle_t;
#define NVS_READONLY 0
#define NVS_READWRITE 1
extern uint8_t g_nvs_blob[4096];
extern size_t g_nvs_len;
extern int g_nvs_fail;
static inline esp_err_t nvs_open(const char* n, int m, nvs_handle_t* h) { (void)n; (void)m; *h = 1; return ESP_OK; }
static inline void nvs_close(nvs_handle_t h) { (void)h; }
static inline esp_err_t nvs_get_blob(nvs_handle_t h, const char* k, void* v, size_t* n) {
    (void)h; (void)k;
    if (!g_nvs_len) return ESP_ERR_NOT_FOUND;
    if (*n < g_nvs_len) return ESP_FAIL;
    memcpy(v, g_nvs_blob, g_nvs_len); *n = g_nvs_len; return ESP_OK;
}
static inline esp_err_t nvs_set_blob(nvs_handle_t h, const char* k, const void* v, size_t n) {
    (void)h; (void)k;
    if (g_nvs_fail || n > sizeof(g_nvs_blob)) return ESP_FAIL;
    memcpy(g_nvs_blob, v, n); g_nvs_len = n; return ESP_OK;
}
static inline esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
