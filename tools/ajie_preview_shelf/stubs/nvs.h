#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef uint32_t nvs_handle_t;
#define NVS_READONLY 0
#define NVS_READWRITE 1
static inline esp_err_t nvs_open(const char* n, int m, nvs_handle_t* h) { (void)n; (void)m; (void)h; return ESP_FAIL; }
static inline void nvs_close(nvs_handle_t h) { (void)h; }
static inline esp_err_t nvs_get_u8(nvs_handle_t h, const char* k, uint8_t* v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_set_u8(nvs_handle_t h, const char* k, uint8_t v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_get_blob(nvs_handle_t h, const char* k, void* v, size_t* n) { (void)h; (void)k; (void)v; (void)n; return ESP_FAIL; }
static inline esp_err_t nvs_set_blob(nvs_handle_t h, const char* k, const void* v, size_t n) { (void)h; (void)k; (void)v; (void)n; return ESP_FAIL; }
static inline esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
static inline esp_err_t nvs_erase_all(nvs_handle_t h) { (void)h; return ESP_OK; }
static inline esp_err_t nvs_set_str(nvs_handle_t h, const char* k, const char* v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_get_str(nvs_handle_t h, const char* k, char* v, size_t* n) { (void)h; (void)k; (void)v; (void)n; return ESP_FAIL; }
static inline esp_err_t nvs_set_i32(nvs_handle_t h, const char* k, int32_t v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_get_i32(nvs_handle_t h, const char* k, int32_t* v) { (void)h; (void)k; (void)v; return ESP_FAIL; }

static inline esp_err_t nvs_get_u16(nvs_handle_t h, const char* k, uint16_t* v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_set_u16(nvs_handle_t h, const char* k, uint16_t v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_get_u32(nvs_handle_t h, const char* k, uint32_t* v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_set_u32(nvs_handle_t h, const char* k, uint32_t v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_erase_key(nvs_handle_t h, const char* k) { (void)h; (void)k; return ESP_OK; }
