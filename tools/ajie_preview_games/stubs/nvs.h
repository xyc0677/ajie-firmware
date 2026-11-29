// 小应用预览用的内存 NVS：按命名空间+键存 u8 与 blob。/ In-memory NVS for the apps preview: u8 and blobs by namespace and key.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "esp_err.h"
typedef uint32_t nvs_handle_t;
#ifndef ESP_ERR_NVS_NOT_ENOUGH_SPACE
#define ESP_ERR_NVS_NOT_ENOUGH_SPACE 0x110e
#define ESP_ERR_NVS_PAGE_FULL 0x110c
#define ESP_ERR_NVS_NO_FREE_PAGES 0x110d
#endif
#define NVS_READONLY 0
#define NVS_READWRITE 1
esp_err_t nvs_open(const char* ns, int mode, nvs_handle_t* h);
void nvs_close(nvs_handle_t h);
esp_err_t nvs_get_u8(nvs_handle_t h, const char* k, uint8_t* v);
esp_err_t nvs_set_u8(nvs_handle_t h, const char* k, uint8_t v);
esp_err_t nvs_get_blob(nvs_handle_t h, const char* k, void* v, size_t* n);
esp_err_t nvs_set_blob(nvs_handle_t h, const char* k, const void* v, size_t n);
esp_err_t nvs_commit(nvs_handle_t h);
esp_err_t nvs_erase_all(nvs_handle_t h);

static inline esp_err_t nvs_get_u16(nvs_handle_t h, const char* k, uint16_t* v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_set_u16(nvs_handle_t h, const char* k, uint16_t v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_get_u32(nvs_handle_t h, const char* k, uint32_t* v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_set_u32(nvs_handle_t h, const char* k, uint32_t v) { (void)h; (void)k; (void)v; return ESP_FAIL; }
static inline esp_err_t nvs_erase_key(nvs_handle_t h, const char* k) { (void)h; (void)k; return ESP_OK; }
