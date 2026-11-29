#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 阅读统计与成就主机测试：有卡（临时目录）和无卡各跑一遍。
# AJie stats and achievements host test: once with a card (temp dir) and once without.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/ajie-stats-test}
mkdir -p "$OUT"
rm -rf "$OUT/card"
FLAGS="-std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -O1 -g -fsanitize=address,undefined -Itools/ajie_stats_host_test_stubs -Imain -Imain/ui -DAJ_STATS_TEST_HOOKS"
cc $FLAGS -DAJ_STATS_DIR="\"$PWD/$OUT/card/.ajie/stats\"" tools/ajie_stats_host_test.c -o "$OUT/stats_test"
cc $FLAGS -DAJ_TEST_NO_CARD -DAJ_STATS_DIR="\"/dev/null/ajie/stats\"" tools/ajie_stats_host_test.c -o "$OUT/stats_test_nocard"
echo "== with card =="
"$OUT/stats_test"
echo "== without card =="
"$OUT/stats_test_nocard"
