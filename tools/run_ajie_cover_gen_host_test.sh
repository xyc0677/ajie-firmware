#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 生成封面主机测试，并把封面画成 PGM（有 Pillow 时再拼成一张 PNG）。用法：tools/run_ajie_cover_gen_host_test.sh [输出目录]
# Generated-cover host test; the covers are also written as PGM (and as one PNG sheet with Pillow). Usage: ... [out dir]
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/ajie-cover-gen}
mkdir -p "$OUT"
cc -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function \
    -DAJ_FB_DIRECT -Itools/ajie_ui_fast_stubs -Itools/ajie_preview/stubs -Imain -Imain/ui -Imain/font -Imain/book \
    tools/ajie_cover_gen_host_test.c main/book/ajie_cover_gen.c main/ui/ajie_ui.c main/ajie_i18n.c tools/ajie_preview/poems_blob.c \
    -o "$OUT/test" -lm
"$OUT/test" main/assets/builtin.ttf "$OUT"
PY=${PYTHON:-python3}
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" - "$OUT" <<'PYEOF'
import sys, glob
from PIL import Image
files = sorted(glob.glob(sys.argv[1] + "/cover-*.pgm"))
if files:
    ims = [Image.open(p) for p in files]
    cols = 5
    rows = (len(ims) + cols - 1) // cols
    w, h = ims[0].size
    sheet = Image.new("L", (cols * (w + 10) + 10, rows * (h + 10) + 10), 200)
    for i, im in enumerate(ims):
        sheet.paste(im, (10 + (i % cols) * (w + 10), 10 + (i // cols) * (h + 10)))
    sheet.save(sys.argv[1] + "/covers.png")
PYEOF
fi
