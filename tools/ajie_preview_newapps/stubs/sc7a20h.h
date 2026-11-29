// 主机预览桩：加速度计读数由预览脚本设定。/ Host preview stub: the preview sets the accelerometer reading.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct sc7a20h_dev_t* sc7a20h_handle_t;
typedef enum { SC7A20H_ODR_50 = 0x04, SC7A20H_ODR_100 = 0x05 } sc7a20h_odr_t;
typedef enum { SC7A20H_FS_2G = 0, SC7A20H_FS_4G = 1 } sc7a20h_fs_t;
typedef struct { sc7a20h_odr_t odr; sc7a20h_fs_t fs; } sc7a20h_sensor_config_t;
typedef struct { int16_t x_mg, y_mg, z_mg, x_raw, y_raw, z_raw; uint8_t status; } sc7a20h_sample_t;
extern sc7a20h_sample_t host_acc;
static inline esp_err_t sc7a20h_read(sc7a20h_handle_t h, sc7a20h_sample_t* s) { (void)h; *s = host_acc; return ESP_OK; }
static inline const sc7a20h_sensor_config_t* sc7a20h_get_config(sc7a20h_handle_t h) {
    (void)h; static const sc7a20h_sensor_config_t c = { SC7A20H_ODR_50, SC7A20H_FS_2G }; return &c;
}
static inline esp_err_t sc7a20h_apply_config(sc7a20h_handle_t h, const sc7a20h_sensor_config_t* c) { (void)h; (void)c; return ESP_OK; }
