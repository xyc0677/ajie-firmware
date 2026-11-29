#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 第二批小游戏主机预览（华容道、24 点、俄罗斯方块、成语接龙），用法同 run.sh；成语接龙要先生成 build/ajie-idioms/idioms.bin。
# Second-batch games host preview (Klotski, Make 24, Tetris, idiom chain), same usage as run.sh; the idiom
# chain needs build/ajie-idioms/idioms.bin from tools/gen_ajie_idioms.py first.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-games2}
mkdir -p "$OUT"
D=tools/ajie_preview_games
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined \
    -I$D/stubs -I$D -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps \
    $D/preview_more.c $D/host.c $D/poems_blob.c $D/pv_klotski.c $D/pv_24.c $D/pv_tetris.c $D/pv_idioms.c \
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
