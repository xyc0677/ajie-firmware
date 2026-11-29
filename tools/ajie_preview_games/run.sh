#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 小游戏主机预览：编译真实绘制代码，输出各页 PGM（有 Pillow 时再转 PNG），并列出内置字体缺的字。
# AJie games host preview: compile the real drawing code, write each page as PGM (PNG too with Pillow)
# and list characters missing from the built-in font.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-games}
mkdir -p "$OUT"
D=tools/ajie_preview_games
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined \
    -I$D/stubs -I$D -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps \
    $D/preview.c $D/host.c $D/poems_blob.c $D/pv_minesweeper.c $D/pv_sokoban.c $D/pv_woodfish.c $D/pv_calculator.c \
    main/ui/ajie_ui.c main/ajie_prefs.c -o "$OUT/preview" -lm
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
