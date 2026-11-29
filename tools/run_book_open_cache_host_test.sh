#!/bin/sh
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 开书索引缓存主机测试。/ Open-cache host test.
set -eu
cd "$(dirname "$0")/.."
D=build/book-open-cache-test
mkdir -p "$D"
T="$PWD/$D/root"
cc -std=gnu11 -Wall -Wextra -Werror -DBOOK_OPEN_CACHE_ROOT="\"$T\"" -Itools/book_open_cache_stubs -Imain/book \
    tools/book_open_cache_host_test.c main/book/book_open_cache.c -o "$D/test"
"$D/test"
