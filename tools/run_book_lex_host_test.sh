#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 中日文取词主机测试（见 book_lex_host_test.c）：用合成的 idioms.bin 和日语词书。
# Host test for CJK word picking (see book_lex_host_test.c) with a synthetic idiom file and Japanese book.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/book-lex}
mkdir -p "$OUT/words"
python3 - "$OUT" <<'PY'
import struct, sys
out = sys.argv[1]
idioms = [("一日千秋", "yī rì qiān qiū", "一天不见，好像过了很久。一天不见好像三年那样长"), ("画蛇添足", "huà shé tiān zú", "比喻做了多余的事。")]
idioms.sort(key=lambda x: x[0].encode())
text = b""
recs = b""
for w, py, ex in idioms:
    off = len(text)
    text += (py + "\t" + ex).encode() + b"\0"
    recs += w.encode().ljust(12, b"\0") + struct.pack("<HHI", 0, 0, off)
syl = b""
n = len(idioms)
head = b"AJID" + struct.pack("<HHII", 1, 0, n, 16 + 0 + n * 20 + n * 2)
index = b"".join(struct.pack("<H", i) for i in range(n))
open(out + "/idioms.bin", "wb").write(head + syl + recs + index + text)
open(out + "/words/ja.tsv", "w", encoding="utf-8").write(
    "# title: 日语测试\n# lang: ja\n学校\tがっこう gakkou\t学校\n学生\tがくせい gakusei\t学生\n")
open(out + "/words/en.tsv", "w", encoding="utf-8").write("# title: en\nhello\tx\thello\n")
PY
cc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter \
    -DBOOK_LEX_IDIOMS="\"$OUT/idioms.bin\"" -DBOOK_LEX_WORDS_DIR="\"$OUT/words\"" -Imain -Imain/book \
    tools/book_lex_host_test.c main/book/book_lex.c -o "$OUT/lex_test"
"$OUT/lex_test"
