/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 板级温度来源替身：没有 SY7636A 状态时 display.c 按 25 °C。
 * Board temperature shim: without an SY7636A status display.c uses 25 C.
 */
#pragma once
#include <stdint.h>
typedef struct { int8_t temperature_c; } sy7636a_status_t;
typedef void* sy7636a_handle_t;
sy7636a_handle_t read_pico_sy7636a(void);
const sy7636a_status_t* sy7636a_last(sy7636a_handle_t h);
