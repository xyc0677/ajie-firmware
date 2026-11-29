#pragma once
#include <stdint.h>
#include "esp_err.h"
#define ESP_MAC_WIFI_STA 0
static inline esp_err_t esp_read_mac(uint8_t* m, int t) { (void)t; uint8_t v[6] = {0x14,0xC1,0x9F,0xD1,0x56,0x84}; for (int i = 0; i < 6; i++) m[i] = v[i]; return 0; }
