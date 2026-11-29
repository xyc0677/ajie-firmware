#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 重新生成资源缺失提示页的 ASCII 点阵字体 main/font/rescue_font.h（编进程序，几 KB）。
# Regenerate the assets-missing page ASCII bitmap font main/font/rescue_font.h (compiled into the app, a few KB).
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=build/gen-rescue-font
mkdir -p "$OUT"
cc -std=gnu11 -O1 -Imain/font tools/gen_rescue_font.c -o "$OUT/gen" -lm
"$OUT/gen" main/assets/builtin.ttf main/font/rescue_font.h
echo "wrote main/font/rescue_font.h"
