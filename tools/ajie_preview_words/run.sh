#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 背单词主机预览：编译真实的引擎与页面，用临时目录当 TF 卡，输出各页 PGM（有 Pillow 时再转 PNG），
# 并列出内置字体缺的字。词书样本优先用 tools/gen_word_books.py 生成的 build/ajie-words/cet4.tsv 的前 60 词；
# 日语样本是 tools/gen_word_books_ja.py 生成的 build/ajie-words-ja/jlpt-n5.tsv 的前 60 词。
# AJie words host preview: compile the real engine and page with a temp dir as the TF card, write PGMs
# (PNG too with Pillow) and list glyphs missing from the built-in font. The sample book is the first 60
# words of build/ajie-words/cet4.tsv (from tools/gen_word_books.py) when present; the Japanese sample is the
# first 60 words of build/ajie-words-ja/jlpt-n5.tsv (tools/gen_word_books_ja.py).
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=$(cd "$(dirname "${1:-build/ajie-preview-words}")" 2>/dev/null && pwd)/$(basename "${1:-build/ajie-preview-words}") || OUT=${1:-build/ajie-preview-words}
mkdir -p "$OUT"
rm -rf "$OUT/sd" "$OUT"/*.pgm "$OUT"/*.png
SAMPLE="$OUT/sample.tsv"
if [ -f build/ajie-words/cet4.tsv ]; then
    { echo "# title: 四级词汇"; awk '!/^#/ && n++ < 60' build/ajie-words/cet4.tsv; } > "$SAMPLE"
else
    printf '# title: 示例词书\nabandon\t\xc9\x99\xcb\x88b\xc3\xa6nd\xc9\x99n\tvt. 放弃, 抛弃\\nn. 放任\tHe abandoned the car.\nability\t\xc9\x99\xcb\x88b\xc9\xaal\xc9\x99ti\tn. 能力, 才能\n' > "$SAMPLE"
fi
SAMPLE_JA="$OUT/sample-ja.tsv"
if [ -f build/ajie-words-ja/jlpt-n5.tsv ]; then
    { grep '^#' build/ajie-words-ja/jlpt-n5.tsv; awk '!/^#/ && n++ < 60' build/ajie-words-ja/jlpt-n5.tsv; } > "$SAMPLE_JA"
else
    printf '# title: JLPT N5\n# lang: ja\n\xe9\x9d\x92\xe3\x81\x84\t\xe3\x81\x82\xe3\x81\x8a\xe3\x81\x84 aoi\tadj. blue\n' > "$SAMPLE_JA"
fi
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined \
    -DAJW_DIR="\"$OUT/sd/words\"" -DAJW_UPLOAD_DIR="\"$OUT/sd/books\"" \
    -Itools/ajie_preview_words/stubs -Itools/ajie_preview_apps/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps \
    tools/ajie_preview_words/preview.c tools/ajie_preview_apps/poems_blob.c main/ui/ajie_ui.c main/ajie_prefs.c \
    main/ajie_lunar.c main/ajie_words.c main/apps/app_ajie_words.c \
    -o "$OUT/preview" -lm
"$OUT/preview" "${FONT:-main/assets/builtin.ttf}" "$OUT" "$SAMPLE" "$SAMPLE_JA" 2> "$OUT/stderr.txt" || { cat "$OUT/stderr.txt"; exit 1; }
if grep -q "missing glyph" "$OUT/stderr.txt"; then
    echo "missing glyphs:"; grep "missing glyph" "$OUT/stderr.txt" | sort | uniq -c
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
