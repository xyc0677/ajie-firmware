#!/bin/sh
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 阅读笔记 Markdown 输出主机测试。/ Reading-notes Markdown host test.
set -eu
cd "$(dirname "$0")/.."
D=build/ajie-notes-md-test
mkdir -p "$D"
cc -std=gnu11 -Wall -Wextra -Werror -Itools/book_open_cache_stubs -Imain/book \
    tools/ajie_notes_md_host_test.c main/book/ajie_notes_md.c -o "$D/test"
"$D/test"
