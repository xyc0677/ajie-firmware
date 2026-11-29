#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 书库扫描缓存（A6）主机测试。/ Library scan cache (A6) host test.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=build/ajie-library-host
rm -rf "$OUT"; mkdir -p "$OUT"
flags=(-std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -g -fsanitize=address,undefined
       -Itools/ajie_preview/stubs -Imain -Imain/book -Imain/ui)
cc "${flags[@]}" -include tools/ajie_library_stubs/counting.h -c main/book/ajie_library.c -o "$OUT/lib.o"
cc "${flags[@]}" tools/ajie_library_host_test.c tools/ajie_library_stubs/prefs_stub.c main/book/book_formats.c "$OUT/lib.o" -o "$OUT/test"
"$OUT/test"
