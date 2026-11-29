// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 主机预览桩 / Host preview stub
#pragma once
#include "esp_err.h"
typedef enum { AJ_NET_OFF = 0, AJ_NET_NO_WIFI, AJ_NET_CONNECTING, AJ_NET_READY, AJ_NET_FAILED } aj_net_state_t;
aj_net_state_t ajie_session_begin(void);
aj_net_state_t ajie_session_poll(void);
void ajie_session_end(void);
