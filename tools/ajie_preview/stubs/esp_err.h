#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#ifndef ESP_ERR_NOT_SUPPORTED
#define ESP_ERR_NOT_SUPPORTED 0x106
#endif
#define ESP_ERR_NOT_FINISHED 0x10C
#define ESP_ERR_NOT_ALLOWED 0x10D
#define ESP_ERR_INVALID_RESPONSE 0x108
static inline const char* esp_err_to_name(esp_err_t e) { (void)e; return "err"; }
#ifndef ESP_ERR_NVS_NOT_ENOUGH_SPACE
#define ESP_ERR_NVS_NOT_ENOUGH_SPACE 0x110d
#define ESP_ERR_NVS_PAGE_FULL 0x110e
#define ESP_ERR_NVS_NO_FREE_PAGES 0x110b
#endif
