#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 二值字锯齿对比：几种“覆盖率 → 黑白”方法，32/40/48 px，3 倍放大 PNG + 感知误差表。
# Binary glyph jaggies comparison: several coverage-to-binary methods at 32/40/48 px, 3x PNGs plus an error table.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ttf-bw-preview}
shift || true
mkdir -p "$OUT"
cc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -Imain/font tools/ttf_bw_preview/preview.c -o "$OUT/preview" -lm
"$OUT/preview" "$OUT" "${@:-sdcard/fonts/ChillDuanSansVF.ttf}"
