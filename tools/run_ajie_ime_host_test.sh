#!/bin/sh
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 拼音输入法引擎主机测试。/ Host test for the pinyin input-method engine.
set -eu
cd "$(dirname "$0")/.."
OUT=build/ime-test
mkdir -p "$OUT"
cc -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -DAJIE_IME_HOST_TEST -Imain \
    tools/ajie_ime_host_test.c main/ajie_ime.c -o "$OUT/ime"
"$OUT/ime"
