#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 农历与倒数日主机测试；macOS 上有 swiftc 时再逐日对照系统 ICU 农历。
# AJie lunar and countdown host tests; on macOS with swiftc it also compares against the system ICU calendar.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/ajie-lunar-test}
mkdir -p "$OUT"
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -Imain \
    tools/ajie_lunar_host_test.c main/ajie_lunar.c -o "$OUT/lunar_test" -lm
ORACLE=""
if command -v swiftc >/dev/null 2>&1; then
    if [ ! -s "$OUT/oracle.txt" ]; then
        swiftc -O tools/ajie_lunar_oracle.swift -o "$OUT/oracle" && "$OUT/oracle" "$OUT/oracle.txt" || true
    fi
    [ -s "$OUT/oracle.txt" ] && ORACLE="$OUT/oracle.txt"
fi
"$OUT/lunar_test" $ORACLE
# cJSON 是第三方代码，单独编译、不开 -Werror。/ cJSON is third-party: built separately without -Werror.
cc -std=gnu11 -O1 -g -fsanitize=address,undefined -w -c managed_components/espressif__cjson/cJSON/cJSON.c -o "$OUT/cJSON.o"
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
    -Itools/ajie_countdown_stubs -Imain -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_countdown_host_test.c main/ajie_countdown.c main/ajie_lunar.c \
    "$OUT/cJSON.o" -o "$OUT/countdown_test" -lm
"$OUT/countdown_test"
