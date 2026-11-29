#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 统计页主机预览：编译真实绘制代码，输出各画面 PGM（有 Python Pillow 时再转 PNG）。
# AJie stats host preview: compile the real drawing code and write each screen as PGM (PNG too when Pillow is available).
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-stats}
mkdir -p "$OUT"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined \
    -Itools/ajie_preview_stats/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    -Icomponents/weread/include -Icomponents/read_pico_transfer/include -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_preview_stats/preview.c main/ui/ajie_ui.c main/apps/ajie_common.c \
    main/ui/ajie_widgets.c main/ajie_prefs.c main/ajie_focus.c main/ui/ajie_widgets_extra.c main/ajie_lunar.c main/ajie_countdown.c \
    managed_components/espressif__cjson/cJSON/cJSON.c main/ajie_weather.c \
    main/apps/app_ajie_stats.c main/apps/app_ajie_stats_ui.c main/apps/app_ajie_stats_book.c main/apps/app_ajie_year.c main/ajie_year.c main/apps/app_ajie_heatmap.c \
    main/apps/app_ajie_day.c main/apps/app_ajie_stats_more.c main/apps/app_ajie_profile.c main/apps/app_ajie_achievements.c \
    tools/ajie_preview_stats/poems_blob.c main/ajie_i18n.c \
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
