#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 传书文件名整理（超长中文名、非法字符、.fb2.zip、重名、110 字节边界、坏 UTF-8）的主机测试。
# Host test of the transfer file-name tidy-up (long CJK names, illegal characters, .fb2.zip, duplicates, the 110-byte edge, bad UTF-8).
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/host-tests
cc -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -Icomponents/read_pico_transfer/include \
   tools/transfer_name_host_test.c components/read_pico_transfer/transfer_name.c -o build/host-tests/transfer_name
./build/host-tests/transfer_name
