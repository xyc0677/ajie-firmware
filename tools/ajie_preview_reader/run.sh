#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 阅读器增强主机预览：编译真实的阅读器增强与书签代码，输出各画面 PGM（有 Pillow 时再转 PNG），并自检书签与截图。
# AJie reader extras host preview: compile the real reader-extras and bookmark code, write each screen as PGM
# (PNG too when Pillow is available), and self-check bookmarks and screenshots.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-reader}
mkdir -p "$OUT/shots"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -O1 -g \
    -fsanitize=address,undefined \
    -DAJIE_HOST_PREVIEW "-DAJ_RX_SHOT_DIR=\"$OUT/shots\"" \
    -Itools/ajie_preview_reader/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    tools/ajie_preview_reader/preview.c main/apps/ajie_reader_extras.c main/book/ajie_bookmarks.c main/book/book_layout.c \
    main/ui/ajie_ui.c main/ajie_prefs.c main/apps/ajie_reader_more.c main/book/ajie_zhconv.c tools/ajie_preview/poems_blob.c \
    -o "$OUT/preview" -lm
"$OUT/preview" main/assets/builtin.ttf "$OUT"
PY=${PYTHON:-python3}
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" - "$OUT" <<'EOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
for p in sorted(glob.glob(sys.argv[1] + "/shots/*.bmp")):
    im = Image.open(p)
    print(p, im.size, im.mode)
EOF
fi
