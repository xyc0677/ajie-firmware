#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 系统功能主机预览（系统功能页、面板磁贴、通知、电源菜单、USB 传书、Calibre）：编译真实绘制代码，输出 PGM。
# AJie system-extras host preview (system page, panel tiles, notifications, power menu, USB, Calibre): writes PGMs.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-sysx}
mkdir -p "$OUT"
cc -std=gnu11 -O1 -g -w -c managed_components/espressif__cjson/cJSON/cJSON.c -o "$OUT/cJSON.o"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined \
    -Itools/ajie_preview_sysx/stubs -Itools/ajie_preview_apps/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_preview_sysx/preview.c tools/ajie_preview_apps/poems_blob.c main/ui/ajie_ui.c main/ajie_prefs.c \
    main/ajie_theme.c main/apps/app_ajie_sysx.c main/apps/app_ajie_panel.c "$OUT/cJSON.o" \
    -o "$OUT/preview" -lm
"$OUT/preview" main/assets/builtin.ttf "$OUT" 2> "$OUT/stderr.txt" || { cat "$OUT/stderr.txt"; exit 1; }
if grep -q "missing glyph" "$OUT/stderr.txt"; then
    echo "missing glyphs:"; grep "missing glyph" "$OUT/stderr.txt" | sort | uniq -c
fi
grep -v "missing glyph" "$OUT/stderr.txt" || true
