#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 排版扩展主机预览：编译真实的 book_layout，输出 PGM（有 Pillow 时转 PNG）并自检。
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-typo}
mkdir -p "$OUT"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined -DAJIE_HOST_PREVIEW -DAJ_PREVIEW_ROTATION -DESP_ERR_INVALID_SIZE=0x104 -DESP_ERR_NOT_SUPPORTED=0x106 -DESP_ERR_INVALID_CRC=0x109 \
    -Itools/ajie_preview_reader2/stubs -Itools/ajie_preview_reader/stubs -Itools/zip_host_stubs \
    -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book -Itools/ajie_preview \
    tools/ajie_preview_typo/typo.c main/book/book_layout.c \
    -o "$OUT/typo" -lm -lz
"$OUT/typo" "${FONT:-sdcard/fonts/ChillDuanSansVF.ttf}" "$OUT"
python3 - "$OUT" <<'PYEOF' || true
import sys, glob
try:
    from PIL import Image
except Exception:
    sys.exit(0)
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
