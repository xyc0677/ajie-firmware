#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 联动与系统主机预览（家居、书架分类、备份）：编译真实绘制代码，输出各页 PGM（有 Pillow 时再转 PNG），
# 并列出内置字体缺的字。
# AJie links-and-system host preview (Home, shelf categories, backup): compile the real drawing code, write each
# page as PGM (PNG too with Pillow) and list characters missing from the built-in font.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-links}
mkdir -p "$OUT"
rm -f "$OUT/shelves.json"
cc -std=gnu11 -O1 -g -w -c managed_components/espressif__cjson/cJSON/cJSON.c -o "$OUT/cJSON.o"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined -DAJ_SHELVES_PATH="\"$OUT/shelves.json\"" \
    -Itools/ajie_preview_links/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_preview_links/preview.c tools/ajie_preview_links/poems_blob.c tools/ajie_preview_links/pv_ha.c \
    tools/ajie_preview_links/pv_backup.c main/apps/app_ajie_shelf.c main/ajie_ha.c main/book/ajie_shelves.c \
    main/ui/ajie_ui.c main/ajie_prefs.c main/ajie_lunar.c \
    "$OUT/cJSON.o" -o "$OUT/preview" -lm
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
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
fi
