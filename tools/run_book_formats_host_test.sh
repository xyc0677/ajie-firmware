#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 多格式书源主机测试：生成样本（tools/gen_format_fixtures.py），编译并运行 tools/book_formats_host_test.c。在仓库根目录运行。
# Multi-format source host test: generate fixtures, build and run tools/book_formats_host_test.c. Run from the repository root.
set -euo pipefail
mkdir -p build/book-tests
rm -rf build/book-fixtures/.ajie
python3 tools/gen_format_fixtures.py build/book-fixtures/formats
flags=(-std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer -Imain -Imain/book)
gcc "${flags[@]}" -Itools/book_epub_stubs -Itools/zip_host_stubs -Itools/pdf_host_stubs tools/book_formats_host_test.c \
    main/book/book_source.c main/book/book_txt.c main/book/gbk.c main/book/book_enc.c main/book/book_formats.c main/book/book_fmt.c \
    main/book/book_fmt_common.c main/book/book_fmt_doc.c main/book/book_fmt_fb2.c main/book/book_fmt_mobi.c main/book/book_fmt_pdf.c main/book/book_comic.c main/book/book_epub.c \
    main/book/zip_reader.c main/book/html_text.c main/book/book_image.c main/book/vendor/tjpgd.c main/book/book_open_cache.c \
    '-DBOOK_OPEN_CACHE_ROOT="build/book-fixtures"' -lz -lm -o build/book-tests/formats
build/book-tests/formats build/book-fixtures/formats
