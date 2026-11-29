#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 书架整理主机预览：编译真实的书架页（多选、分组、分类管理），输出各画面 PGM（有 Python Pillow 时再转 PNG）。
# AJie stats host preview: compile the real drawing code and write each screen as PGM (PNG too when Pillow is available).
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-shelf}
mkdir -p "$OUT"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined -DAJ_SHELVES_PATH="\"$OUT/shelves.json\"" \
    -Itools/ajie_preview_shelf/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    -Icomponents/read_pico_search/include -Icomponents/weread/include -Icomponents/read_pico_transfer/include -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_preview_shelf/preview.c main/ui/ajie_ui.c main/apps/ajie_common.c \
    main/ui/ajie_widgets.c main/ajie_prefs.c main/ajie_focus.c main/ui/ajie_widgets_extra.c main/ajie_lunar.c main/ajie_countdown.c \
    managed_components/espressif__cjson/cJSON/cJSON.c main/ajie_weather.c \
    main/apps/app_ajie_shelf.c main/book/ajie_shelves.c main/ajie_i18n.c components/read_pico_search/read_pico_search.c \
    tools/ajie_preview_shelf/poems_blob.c \
    -o "$OUT/preview" -lm
"$OUT/preview" main/assets/builtin.ttf "$OUT" 2>&1 | sort | uniq -c | sort -rn | head -40
PY=${PYTHON:-python3}
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" - "$OUT" <<'PYEOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
fi
