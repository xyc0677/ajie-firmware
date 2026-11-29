#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 待机页主机预览：编译待机页、老黄历和屏保的真实绘制代码，输出 PGM（有 Python Pillow 时再转 PNG）。
# AJie standby host preview: compile the real standby, almanac and screensaver drawing code and write PGMs (PNG too with Pillow).
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-standby}
mkdir -p "$OUT"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined \
    -Itools/ajie_preview_standby/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    -Icomponents/weread/include -Icomponents/read_pico_transfer/include -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_preview_standby/preview.c main/ui/ajie_ui.c main/ui/ajie_splash.c \
    main/apps/ajie_common.c main/apps/app_ajie_home.c main/apps/app_ajie_shelf.c \
    main/apps/app_ajie_settings.c main/apps/app_ajie_panel.c main/ajie_screensaver.c main/ajie_overlay.c \
    main/apps/app_ajie_fonts.c main/apps/app_ajie_about.c main/apps/app_ajie_perf.c main/ajie_perf.c main/apps/app_ajie_stats.c main/apps/app_ajie_widgets.c \
    main/ui/ajie_widgets.c main/ajie_prefs.c main/ui/ajie_widgets_extra.c main/ajie_lunar.c main/ajie_countdown.c \
    managed_components/espressif__cjson/cJSON/cJSON.c main/apps/app_ajie_weather.c main/ajie_weather.c \
    tools/ajie_preview_standby/poems_blob.c main/ui/ajie_sloppy.c main/ui/ajie_almanac_face.c \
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
