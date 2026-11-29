#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 阅读增强（选词/划线/书摘/生词本/全书搜索）主机预览与自检；输出 PGM（有 Pillow 时再转 PNG）。
# AJie reader extras (selection, highlights, notes, vocabulary, search) host preview and self-check; writes PGMs
# (PNG too when Pillow is available).
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-notes}
mkdir -p "$OUT/shots" "$OUT/words" "$OUT/notes"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined \
    -DAJIE_HOST_PREVIEW "-DAJ_RX_SHOT_DIR=\"$OUT/shots\"" "-DAJW_DIR=\"$OUT/words\"" "-DAJ_HL_DIR=\"$OUT/notes\"" \
    -Itools/ajie_preview_reader -Itools/ajie_preview_reader/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    tools/ajie_preview_reader/notes_preview.c main/apps/ajie_reader_extras.c main/apps/ajie_reader_marks.c \
    main/book/ajie_bookmarks.c main/book/ajie_highlights.c main/book/ajie_book_search.c main/book/book_layout.c \
    main/ui/ajie_ui.c main/ajie_prefs.c tools/ajie_preview/poems_blob.c \
    -o "$OUT/notes_preview" -lm
"$OUT/notes_preview" main/assets/builtin.ttf "$OUT"
PY=${PYTHON:-python3}
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" - "$OUT" <<'PYEOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/*-n*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
fi
