#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 学习工具主机预览：编译诗词、描红、卡片盒、公式速查的真实代码，用临时目录当 TF 卡（学习数据取自
# build/ajie-data-study，先跑 tools/gen_ajie_poems.py、tools/gen_ajie_hanzi.py，公式文本从 tools/ajie_study_data 复制），
# 输出各页 PGM（有 Pillow 时再转 PNG），并列出所用字体缺的字。FONT 可换成更全的字体看效果。
# AJie study tools host preview: compile the real poems, tracing, cards and formula pages with a temp dir as the TF
# card (study data from build/ajie-data-study), write PGMs (PNG with Pillow) and list glyphs missing from the font.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-study}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
rm -rf "$OUT/sd" "$OUT"/*.pgm "$OUT"/*.png
mkdir -p "$OUT/sd/study/formula" "$OUT/sd/words" "$OUT/sd/books"
[ -d build/ajie-data-study/study/poems ] && cp -R build/ajie-data-study/study/poems "$OUT/sd/study/"
[ -d build/ajie-data-study/study/hanzi ] && cp -R build/ajie-data-study/study/hanzi "$OUT/sd/study/"
cp tools/ajie_study_data/formula/*.txt "$OUT/sd/study/formula/"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined -DAJS_HOST \
    -DAJS_DIR="\"$OUT/sd/study\"" -DAJW_DIR="\"$OUT/sd/words\"" -DAJW_UPLOAD_DIR="\"$OUT/sd/books\"" \
    -Itools/ajie_preview_study/stubs -Itools/ajie_preview_words/stubs -Itools/ajie_preview_apps/stubs \
    -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Icomponents/read_pico_search/include \
    tools/ajie_preview_study/preview.c tools/ajie_preview_apps/poems_blob.c main/ui/ajie_ui.c main/ajie_prefs.c \
    main/ajie_lunar.c main/ajie_words.c main/apps/ajie_study.c main/apps/app_ajie_poems.c main/apps/app_ajie_hanzi.c \
    main/apps/app_ajie_flashcards.c main/apps/app_ajie_formula.c components/read_pico_search/read_pico_search.c \
    -o "$OUT/preview" -lm
"$OUT/preview" "${FONT:-main/assets/builtin.ttf}" "$OUT" 2> "$OUT/stderr.txt" || { cat "$OUT/stderr.txt"; exit 1; }
if grep -q "missing glyph" "$OUT/stderr.txt"; then
    echo "missing glyphs: $(grep "missing glyph" "$OUT/stderr.txt" | sort -u | wc -l | tr -d ' ') distinct"
fi
grep -v "missing glyph" "$OUT/stderr.txt" || true
PY=${PYTHON:-python3}
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" - "$OUT" <<'PYEOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
fi
