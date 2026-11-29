#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 共用输入页的主机预览：输出 PGM（有 Pillow 时再转 PNG）。/ Host preview of the shared input page: PGMs (and PNGs with Pillow).
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ime-preview}
mkdir -p "$OUT"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined \
    -Itools/ajie_preview/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    tools/ajie_ime_preview/preview.c main/ui/ajie_ui.c main/apps/app_ajie_textinput.c main/ajie_ime.c main/ajie_prefs.c main/ajie_i18n.c \
    tools/ajie_preview/poems_blob.c ${PREVIEW_EXTRA:-} -o "$OUT/preview" -lm
"$OUT/preview" main/assets/builtin.ttf "$OUT"
PY=${PYTHON:-python3}
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" - "$OUT" <<'PYEOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
fi
