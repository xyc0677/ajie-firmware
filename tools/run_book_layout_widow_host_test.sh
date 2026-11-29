#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 孤行寡行控制主机测试（用伪字体，见 book_layout_widow_host_test.c）。/ Widow-orphan host test with a fake font.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/book-tests
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -Imain -Imain/book -Itools/book_layout_stubs -Itools/book_source_host_stubs \
    tools/book_layout_widow_host_test.c main/book/book_layout.c -o build/book-tests/layout-widow
build/book-tests/layout-widow
