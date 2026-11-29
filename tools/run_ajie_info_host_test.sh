#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 信息屏解析器主机测试（ICS、行情、JSON 路径、TRMNL 图片）。/ AJie info-screen parser host tests.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=build/ajie-info-host-test
mkdir -p "$OUT"
cc -std=gnu11 -O1 -g -w -c managed_components/espressif__cjson/cJSON/cJSON.c -o "$OUT/cJSON.o"
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -DAJ_HOST_ZLIB \
    -Itools/ajie_preview_apps/stubs -Imain -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_info_host_test.c main/ajie_ics.c main/ajie_market.c main/ajie_jpath.c main/ajie_trmnl_img.c \
    "$OUT/cJSON.o" -o "$OUT/test" -lm -lz
"$OUT/test" tools/ajie_info_fixtures "$@"
