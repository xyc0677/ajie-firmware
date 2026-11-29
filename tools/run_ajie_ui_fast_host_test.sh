#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 快速绘制原语逐字节回归 + 耗时对比。参考实现 = 同一份 ajie_ui.c 不定义 AJ_FB_DIRECT（逐像素 epd_draw_pixel）；
# 也可用第一个参数给一份改动前的 ajie_ui.c 作参考。
# Byte-exact regression and timing for the fast drawing primitives. The reference is the same ajie_ui.c without
# AJ_FB_DIRECT (per-pixel epd_draw_pixel); pass an older ajie_ui.c as the first argument to use it instead.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=build/ajie-ui-fast
mkdir -p "$OUT"
REF=${1:-main/ui/ajie_ui.c}
common=(-std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers
        -Itools/ajie_ui_fast_stubs -Itools/ajie_preview/stubs -Imain -Imain/ui -Imain/font)
cc "${common[@]}" tools/ajie_ui_fast_host_test.c "$REF" main/ajie_i18n.c tools/ajie_devname_stub.c tools/ajie_preview/poems_blob.c -o "$OUT/ref"
cc "${common[@]}" -DAJ_FB_DIRECT tools/ajie_ui_fast_host_test.c main/ui/ajie_ui.c main/ajie_i18n.c tools/ajie_devname_stub.c tools/ajie_preview/poems_blob.c -o "$OUT/fast"
echo "== reference ($REF, per-pixel) =="
"$OUT/ref" "$OUT/ref.bin"
echo "== fast (AJ_FB_DIRECT) =="
"$OUT/fast" "$OUT/fast.bin"
if cmp -s "$OUT/ref.bin" "$OUT/fast.bin"; then
    echo "PASS: framebuffers identical ($(wc -c < "$OUT/fast.bin") bytes, 4 rotations)"
else
    echo "FAIL: framebuffers differ"; cmp -l "$OUT/ref.bin" "$OUT/fast.bin" | head -20; exit 1
fi
