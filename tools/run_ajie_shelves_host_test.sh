#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 书架分类整理主机测试（顺序、改名、删除、批量、旧格式兼容）。
# AJie shelf organizing host test (order, rename, delete, batch, old-format compatibility).
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/ajie-shelves-test}
mkdir -p "$OUT"
INC="-Itools/ajie_preview/stubs -Imain -Imain/book -Imain/ui -Imanaged_components/espressif__cjson/cJSON"
cc -std=gnu11 -w -g -c managed_components/espressif__cjson/cJSON/cJSON.c -o "$OUT/cjson.o"
cc -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -g -fsanitize=address,undefined \
    $INC tools/ajie_shelves_host_test.c "$OUT/cjson.o" -o "$OUT/test" -lm
"$OUT/test"
