#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 阅读三期主机预览：先用阅读器预览排出两页真实正文，再编译真实的 ajie_reader_curl.c 合成逐帧序列图，最后自检书目索引缓存。
# AJie page-curl host preview: lay out two real pages with the reader preview, then compile the real
# ajie_reader_curl.c and compose the frame-by-frame sequence sheets, then self-check the book index cache.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-reader3}
PY=${PYTHON:-python3}
FONT=${FONT:-sdcard/fonts/ChillDuanSansVF.ttf}
mkdir -p "$OUT/pages"
PYTHON="$PY" bash tools/ajie_preview_reader/run.sh "$OUT/reader" >/dev/null 2>&1 || true  # 只要它编出的 preview / only its preview binary is needed
"$OUT/reader/preview" "$FONT" "$OUT/pages" >/dev/null || true
cc -std=gnu11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined -DAJIE_HOST_PREVIEW -Imain/apps \
    tools/ajie_preview_reader3/curl_preview.c main/apps/ajie_reader_curl.c -o "$OUT/curl_preview" -lm
"$OUT/curl_preview" "$OUT/pages/11-real-p1.pgm" "$OUT/pages/11-real-p2.pgm" "$OUT"
if "$PY" -c "import PIL" 2>/dev/null; then
    "$PY" -I - "$OUT" <<'PYEOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
fi
# 书目索引缓存自检：把一本测试 EPUB 放进临时“卡根”，开两次比对。/ Book index cache self-check: put a fixture EPUB
# under a temporary "card root" and open it twice.
if [ ! -f build/book-fixtures/books/河边记事_ncx.epub ]; then "$PY" -I tools/gen_book_fixtures.py >/dev/null; fi
ROOT="$OUT/idxroot"; rm -rf "$ROOT"; mkdir -p "$ROOT"
cp "build/book-fixtures/books/河边记事_ncx.epub" "$ROOT/book.epub"
cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -g -fsanitize=address,undefined "-DEPUB_IDX_ROOT=\"$ROOT\"" \
    -Itools/book_epub_stubs -Itools/zip_host_stubs -Imain/book tools/ajie_preview_reader3/epub_index_host_test.c \
    main/book/book_epub.c main/book/zip_reader.c main/book/html_text.c main/book/book_image.c main/book/vendor/tjpgd.c \
    -lz -o "$OUT/epub_index_test"
"$OUT/epub_index_test" "$ROOT/book.epub"
