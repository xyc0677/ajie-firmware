#pragma once
#include <stdint.h>
typedef uint32_t nvs_handle_t;
#define ESP_OK 0
#define NVS_READONLY 0
#define NVS_READWRITE 1
typedef int esp_err_t;
static inline esp_err_t nvs_open(const char* n,int m,nvs_handle_t* h){(void)n;(void)m;(void)h;return 1;}
static inline esp_err_t nvs_get_u8(nvs_handle_t h,const char* k,uint8_t* v){(void)h;(void)k;(void)v;return 1;}
static inline esp_err_t nvs_set_u8(nvs_handle_t h,const char* k,uint8_t v){(void)h;(void)k;(void)v;return 0;}
static inline esp_err_t nvs_commit(nvs_handle_t h){(void)h;return 0;}
static inline void nvs_close(nvs_handle_t h){(void)h;}
