#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 阅读二期主机预览：生成素材、编译真实代码、输出 PGM（有 Pillow 时转 PNG）并自检。
# AJie reading phase 2 host preview: make fixtures, compile the real code, write PGMs (PNG with Pillow) and self-check.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-reader2}
PY=${PYTHON:-python3}
mkdir -p "$OUT/fixtures"
"$PY" -I tools/ajie_preview_reader2/gen_fixtures.py "$OUT/fixtures"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare -O1 -g \
    -fsanitize=address,undefined -DAJIE_HOST_PREVIEW -DAJ_PREVIEW_ROTATION -DESP_ERR_INVALID_SIZE=0x104 -DESP_ERR_NOT_SUPPORTED=0x106 -DESP_ERR_INVALID_CRC=0x109 "-DAJ_GLOSS_DIR=\"$OUT/fixtures/words\"" \
    -Itools/ajie_preview_reader2/stubs -Itools/ajie_preview_reader/stubs -Itools/zip_host_stubs \
    -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book -Itools/ajie_preview \
    tools/ajie_preview_reader2/preview2.c main/book/book_layout.c main/book/ajie_zhconv.c main/book/ajie_gloss.c \
    main/book/book_comic.c main/book/book_image.c main/book/vendor/tjpgd.c main/book/zip_reader.c \
    main/apps/ajie_reader_comic.c main/apps/ajie_reader_more.c main/ui/ajie_ui.c main/ajie_prefs.c tools/ajie_preview/poems_blob.c \
    -o "$OUT/preview2" -lm -lz
FONT=${FONT:-sdcard/fonts/ChillDuanSansVF.ttf}
"$OUT/preview2" "$FONT" "$OUT/fixtures" "$OUT"
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" -I - "$OUT" <<'PYEOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
fi
