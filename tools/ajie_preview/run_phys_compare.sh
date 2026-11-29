#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 整页像素回归：在设备同款 4bpp 物理画布（倒置竖屏）上把预览的全部页面画两遍——参考（逐像素 epd_draw_pixel，
# 可用第一个参数指定改动前的 ajie_ui.c）与快速直写（AJ_FB_DIRECT）——逐字节比较原始帧缓冲与 PGM。
# Whole-page pixel regression: render every preview page twice on the device's 4bpp physical canvas (inverted
# portrait) — reference (per-pixel epd_draw_pixel; pass a pre-change ajie_ui.c as $1) and fast (AJ_FB_DIRECT) —
# then compare the raw framebuffers and the PGMs byte for byte.
set -euo pipefail
cd "$(dirname "$0")/../.."
REF=${1:-main/ui/ajie_ui.c}
BASE=build/ajie-preview-phys
rm -rf "$BASE"
PYTHON=/nonexistent PREVIEW_CFLAGS="-DAJ_PREVIEW_PHYS -Itools/ajie_ui_fast_stubs" AJIE_UI_SRC="$REF" \
    tools/ajie_preview/run.sh "$BASE/ref" > /dev/null 2>&1
PYTHON=/nonexistent PREVIEW_CFLAGS="-DAJ_PREVIEW_PHYS -DAJ_FB_DIRECT -Itools/ajie_ui_fast_stubs" \
    tools/ajie_preview/run.sh "$BASE/fast" > /dev/null 2>&1
n=0; bad=0
for f in "$BASE"/ref/*.fb "$BASE"/ref/*.pgm; do
    n=$((n + 1))
    g="$BASE/fast/$(basename "$f")"
    if ! cmp -s "$f" "$g"; then bad=$((bad + 1)); echo "DIFF $(basename "$f")"; fi
done
echo "compared $n files, $bad differ"
[ "$bad" -eq 0 ]
