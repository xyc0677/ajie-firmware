#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie “订阅”页主机预览：输出各画面 PGM（有 Pillow 时再转 PNG），列出内置字体缺的字。
# AJie "Subscriptions" page host preview: writes PGMs (PNG too with Pillow) and lists glyphs missing from the built-in font.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-subs}
mkdir -p "$OUT"
cc -std=gnu11 -O1 -g -w -c managed_components/espressif__cjson/cJSON/cJSON.c -o "$OUT/cJSON.o"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined \
    -Itools/ajie_preview_apps/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    -Icomponents/weread/include -Icomponents/read_pico_transfer/include -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_preview_subs/preview.c tools/ajie_preview_apps/poems_blob.c main/ui/ajie_ui.c main/ajie_prefs.c \
    main/apps/app_ajie_subs.c "$OUT/cJSON.o" -o "$OUT/preview" -lm
"$OUT/preview" main/assets/builtin.ttf "$OUT" 2> "$OUT/stderr.txt" || { cat "$OUT/stderr.txt"; exit 1; }
if grep -q "missing glyph" "$OUT/stderr.txt"; then
    echo "missing glyphs:"; grep "missing glyph" "$OUT/stderr.txt" | sort | uniq -c
fi
grep -v "missing glyph" "$OUT/stderr.txt" || true
PY=${PYTHON:-python3}
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" - "$OUT" <<'PYEOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/s*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
fi
