#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 信息屏主机预览：编译日程、行情、状态卡片、TRMNL 的真实绘制代码，输出各页 PGM（有 Pillow 时再转 PNG），
# 并列出内置字体缺的字。可选第二个参数：一个真实的节假日 ICS 文件。
# AJie info-screen host preview: compile the real drawing code of the agenda, market, status-card and
# TRMNL apps, write each page as PGM (PNG too with Pillow) and list glyphs missing from the built-in font.
# Optional second argument: a real holiday ICS file.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-info}
mkdir -p "$OUT"
cc -std=gnu11 -O1 -g -w -c managed_components/espressif__cjson/cJSON/cJSON.c -o "$OUT/cJSON.o"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined -DAJ_HOST_ZLIB -DAJ_INFO_DIR="\"$OUT/info\"" \
    -Itools/ajie_preview_info/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps \
    -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_preview_info/preview.c tools/ajie_preview_info/poems_blob.c main/ui/ajie_ui.c main/ajie_prefs.c \
    main/ui/ajie_info_ui.c main/ajie_agenda.c main/ajie_ics.c main/ajie_info_data.c main/ajie_market.c \
    main/ajie_jpath.c main/ajie_trmnl_img.c \
    main/apps/app_ajie_agenda.c main/apps/app_ajie_market.c main/apps/app_ajie_status.c main/apps/app_ajie_trmnl.c \
    "$OUT/cJSON.o" -o "$OUT/preview" -lm -lz
rm -rf "$OUT/info"; mkdir -p "$OUT/info"
"$OUT/preview" main/assets/builtin.ttf "$OUT" tools/ajie_info_fixtures ${2:-} 2> "$OUT/stderr.txt" || { cat "$OUT/stderr.txt"; exit 1; }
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
