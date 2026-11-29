#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 传书 ZIP 批量导入（含路径穿越、重名、超长名、非图书文件、坏压缩包）与按书名改名的主机测试，带 ASan/UBSan。
# Host test of ZIP bulk import (path traversal, duplicates, long names, non-book files, a corrupt archive) and rename-by-title, with ASan/UBSan.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=build/book-import-test
rm -rf "$OUT"; mkdir -p "$OUT/dest"
python3 - "$OUT/in.zip" <<'PY'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED)
z.writestr("a.txt", "第一章\n你好\n" * 20)
z.writestr("sub/dir/b.epub", b"PK-not-really-an-epub" * 10)
z.writestr("../evil.txt", "escape attempt")
z.writestr("很长的书名" * 15 + " (z-library.sk, 1lib.sk).epub", b"long name book" * 10)
z.writestr("setup.exe", b"MZ" * 50)
z.writestr("other/a.txt", "duplicate base name\n" * 5)   # 与第一个 a.txt 重名
z.close()
PY
flags=(-std=gnu11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -Wno-unused-parameter -g -fsanitize=address,undefined -fno-omit-frame-pointer
       -Imain -Imain/book -Icomponents/read_pico_transfer/include -Itools/book_import_stubs -Itools/zip_host_stubs)
cc "${flags[@]}" tools/book_import_host_test.c main/ajie_book_import.c main/book/zip_reader.c \
   components/read_pico_transfer/transfer_name.c -lz -o "$OUT/test"
"$OUT/test" "$OUT/in.zip" "$OUT/dest"
