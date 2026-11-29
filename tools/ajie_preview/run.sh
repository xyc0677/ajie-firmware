#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 主机预览：编译真实绘制代码，输出各画面 PGM（有 Python Pillow 时再转 PNG）。
# AJie host preview: compile the real drawing code and write each screen as PGM (PNG too when Pillow is available).
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview}
mkdir -p "$OUT"
# PREVIEW_CFLAGS / AJIE_UI_SRC 供 run_phys_compare.sh 使用（物理画布、替换绘制原语源文件）。
# PREVIEW_CFLAGS / AJIE_UI_SRC are for run_phys_compare.sh (physical canvas, alternate primitives source).
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined ${PREVIEW_CFLAGS:-} \
    -Itools/ajie_preview/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    -Icomponents/weread/include -Icomponents/read_pico_search/include -Icomponents/read_pico_transfer/include -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_preview/preview.c "${AJIE_UI_SRC:-main/ui/ajie_ui.c}" main/ui/ajie_splash.c \
    main/apps/ajie_common.c main/apps/app_ajie_home.c main/apps/app_ajie_shelf.c main/book/ajie_shelves.c \
    main/apps/app_ajie_settings.c main/apps/app_ajie_panel.c main/ajie_screensaver.c main/ajie_overlay.c \
    main/apps/app_ajie_fonts.c main/apps/app_ajie_about.c main/apps/app_ajie_perf.c main/ajie_perf.c main/apps/app_ajie_stats.c main/apps/app_ajie_widgets.c \
    main/ui/ajie_widgets.c main/ajie_prefs.c main/ui/ajie_widgets_extra.c main/ajie_lunar.c main/ajie_countdown.c \
    main/ui/ajie_almanac_face.c main/ui/ajie_sloppy.c -DAJ_SAVER_PHOTO_DIR="\"$OUT/screensaver\"" \
    managed_components/espressif__cjson/cJSON/cJSON.c main/apps/app_ajie_weather.c main/ajie_weather.c \
    tools/ajie_preview/poems_blob.c main/ajie_i18n.c ${PREVIEW_EXTRA:-} \
    -o "$OUT/preview" -lm -lz
"$OUT/preview" main/assets/builtin.ttf "$OUT"
PY=${PYTHON:-python3}
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" - "$OUT" <<'EOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
EOF
fi
