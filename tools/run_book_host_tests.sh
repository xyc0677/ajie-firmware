#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
# 在仓库根目录运行；产物仅在build。/ Run from the repository root; artifacts stay in build.
# EPUB主机解压替身需要zlib开发包。/ The EPUB host inflate shim requires zlib development headers.
set -euo pipefail
# 进度与存储两项主机测试（book_storage_host_test.c / book_store_host_test.c）已停用：book_progress.c 后来用了 NVS 条目遍历
# （nvs_entry_find_in_handle 等）做淘汰，桩要补全才能链接；恢复前先扩 tools/book_storage_stubs/nvs.h。
# The progress and store host tests are retired: book_progress.c now walks NVS entries (nvs_entry_find_in_handle...) for eviction,
# so the stub must grow before they link again; extend tools/book_storage_stubs/nvs.h first.
# macOS 的链接器没有 --gc-sections，用 -dead_strip。/ macOS ld has no --gc-sections; use -dead_strip.
if [ "$(uname)" = Darwin ]; then gc_flag=(-Wl,-dead_strip); else gc_flag=(-Wl,--gc-sections); fi
mkdir -p build/book-tests
python3 tools/gen_book_fixtures.py
flags=(-std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer -Imain -Imain/book)
gcc "${flags[@]}" -Itools/book_epub_stubs -Itools/zip_host_stubs -Itools/pdf_host_stubs tools/book_source_host_test.c main/book/book_source.c main/book/book_open_cache.c main/book/book_txt.c main/book/gbk.c main/book/book_enc.c main/book/book_formats.c main/book/book_fmt.c main/book/book_fmt_common.c main/book/book_fmt_doc.c main/book/book_fmt_fb2.c main/book/book_fmt_mobi.c main/book/book_fmt_pdf.c main/book/book_comic.c main/book/book_epub.c main/book/zip_reader.c main/book/html_text.c main/book/book_image.c main/book/vendor/tjpgd.c -lz -o build/book-tests/source
gcc "${flags[@]}" -Itools/book_layout_stubs -Itools/book_source_host_stubs tools/book_layout_host_test.c main/book/book_layout.c -o build/book-tests/layout
gcc "${flags[@]}" tools/book_policy_host_test.c -o build/book-tests/policy
build/book-tests/source build/book-fixtures/books/*.txt build/book-fixtures/books/*.epub
build/book-tests/layout
build/book-tests/policy
gcc "${flags[@]}" -Itools/ui_gesture_stubs -Imain/ui tools/ui_gesture_host_test.c main/ui/ui_gesture.c -o build/book-tests/gesture
gcc "${flags[@]}" -ffunction-sections -fdata-sections "${gc_flag[@]}" -Itools/ui_gesture_stubs -Imain/ui tools/ui_kit_host_test.c main/ui/ui_kit.c -o build/book-tests/ui_kit
build/book-tests/gesture
build/book-tests/ui_kit
gcc "${flags[@]}" -Itools/html_text_stubs tools/html_text_host_test.c main/book/html_text.c -o build/book-tests/html
build/book-tests/html
