#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 透明图片屏保主机测试（见 ajie_overlay_host_test.c）。输出 PGM 在 build/ajie-overlay/。
# Transparent-picture saver host test (see ajie_overlay_host_test.c). PGMs go to build/ajie-overlay/.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/ajie-overlay}
mkdir -p "$OUT"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers \
    -DAJ_FB_DIRECT -DAJ_OVERLAY_DIR="\"$OUT\"" \
    -Itools/ajie_ui_fast_stubs -Itools/ajie_preview/stubs -Imain -Imain/ui -Imain/font -Imain/book \
    tools/ajie_overlay_host_test.c main/ajie_overlay.c main/ui/ajie_ui.c main/ajie_i18n.c tools/ajie_devname_stub.c tools/ajie_preview/poems_blob.c \
    -o "$OUT/overlay_test" -lm -lz
"$OUT/overlay_test" "$OUT"
