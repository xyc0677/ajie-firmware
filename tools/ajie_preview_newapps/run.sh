#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 应用分类宫格与新应用（画板、象棋、纸牌接龙、数织、摇骰子、节拍器）的主机预览，输出 PGM（有 Pillow 时转 PNG）。
# Host preview of the categorized apps grid and the new apps (sketch, xiangqi, solitaire, nonogram, dice,
# metronome); writes PGM (PNG too with Pillow).
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-newapps}
mkdir -p "$OUT/pictures"
D=tools/ajie_preview_newapps
G=tools/ajie_preview_games
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined -DAJ_SKETCH_PIC_DIR="\"$OUT/pictures\"" \
    -I$D/stubs -I$G/stubs -I$G -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    $D/preview.c $D/extra.c $G/host.c $G/poems_blob.c main/ui/ajie_ui.c main/ajie_prefs.c \
    $D/pv_*.c \
    -o "$OUT/preview" -lm
"$OUT/preview" main/assets/builtin.ttf "$OUT" ${2:-} 2> "$OUT/stderr.txt" || { cat "$OUT/stderr.txt"; exit 1; }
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
