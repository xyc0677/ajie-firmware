#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct { bool present, mounted, needs_format; char name[8]; uint64_t capacity_bytes, free_bytes; esp_err_t error; } read_pico_sd_info_t;
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* info);
