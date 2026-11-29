#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 出字清晰度主机预览：编译真实 ttf_font.c，输出各档对比 PNG 和指标表。
# Text-clarity host preview: compile the real ttf_font.c, write per-mode comparison PNGs and a metric table.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ttf-tone-preview}
mkdir -p "$OUT"
cc -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers \
    -Itools/ttf_tone_preview/stubs -Imain/font \
    tools/ttf_tone_preview/preview.c main/font/ttf_font.c -o "$OUT/preview" -lm
"$OUT/preview" main/assets/builtin.ttf "$OUT"
echo "PNG: $OUT/tone_gl16.png $OUT/tone_du.png $OUT/tone_zoom24.png $OUT/tone_gl16_bold.png"
