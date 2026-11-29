// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 主机预览桩 / Host preview stub
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#define AJ_SYNC_URL_MAX 256
typedef enum { AJ_SRC_KOSYNC = 0, AJ_SRC_OPDS1, AJ_SRC_OPDS2, AJ_SRC_DAV, AJ_SRC_COUNT } aj_src_t;
typedef struct { char url[257]; char user[65]; char pass[65]; } aj_src_cfg_t;
bool ajie_sync_cfg_get(aj_src_t src, aj_src_cfg_t* out);
void ajie_sync_cfg_label(aj_src_t src, char* out, size_t cap);
