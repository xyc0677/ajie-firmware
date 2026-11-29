// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 主机预览桩 / Host preview stub
#pragma once
#include <stdint.h>
#include "sc7a20h.h"
typedef enum { APP_WAKE_NONE = 0, APP_WAKE_KEY, APP_WAKE_PICKUP, APP_WAKE_TIMER, APP_WAKE_ALARM } app_wake_source_t;
void app_light_sleep_set_timer(int64_t ms);
app_wake_source_t app_light_sleep_wait(sc7a20h_handle_t acc);
