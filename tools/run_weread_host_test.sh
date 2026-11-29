#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: MIT
# 微信读书组件主机测试（不联网）。需要 cc、zlib 开发头、unzip、python3；有 CrossMux 源码时
# （CROSSMUX_SRC 指向 lib/WeReadWebApi/src）再编 C++ 参考程序重新生成并比对向量。
# WeRead component host tests (offline). Needs cc, zlib headers, unzip and python3; when CrossMux
# sources are available (CROSSMUX_SRC = lib/WeReadWebApi/src) a C++ reference build regenerates
# and cross-checks the vectors.
# 冻结：只验证纯函数与 EPUB 输出，不替代真机登录与下载验收。
# Frozen: Covers pure functions and EPUB output only; never a substitute for on-device login/download.
set -euo pipefail
export UBSAN_OPTIONS=halt_on_error=1
cd "$(dirname "$0")/.."
out=build/weread-host
rm -rf "$out"
mkdir -p "$out/shards" "$out/epub"

flags=(-std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer)
book_includes=(-Itools/book_epub_stubs -Itools/zip_host_stubs -Imain/book)
cc "${flags[@]}" -DWR_TEST_BOOK_EPUB -Icomponents/weread -Itools "${book_includes[@]}" \
    tools/weread_host_test.c components/weread/weread_proto.c components/weread/weread_epub.c \
    main/book/book_epub.c main/book/zip_reader.c main/book/html_text.c main/book/book_image.c main/book/vendor/tjpgd.c \
    -lz -o "$out/weread_host_test"

# 1. 单元测试 + AJie book_epub 打开生成的 EPUB。/ Unit tests plus AJie book_epub opening the EPUBs.
"$out/weread_host_test" selftest "$out/epub"

# 2. unzip -t 与 XML 良构检查。/ unzip -t and XML well-formedness.
for f in "$out"/epub/small.epub "$out"/epub/large.epub; do
    unzip -tq "$f"
    first=$(unzip -Z1 "$f" | awk 'NR == 1')
    [ "$first" = "mimetype" ] || { echo "mimetype is not first in $f"; exit 1; }
done
python3 -I - "$out/epub/small.epub" "$out/epub/large.epub" <<'PY'
import sys, zipfile, xml.dom.minidom
for path in sys.argv[1:]:
    with zipfile.ZipFile(path) as z:
        assert z.infolist()[0].filename == "mimetype" and z.infolist()[0].compress_type == 0
        n = 0
        for info in z.infolist():
            if info.filename.endswith((".xhtml", ".opf", ".ncx", ".xml")):
                xml.dom.minidom.parseString(z.read(info))
                n += 1
        print(f"well-formed XML entries: {n} in {path}")
xml.dom.minidom.parse(sys.argv[1].rsplit("/", 1)[0] + "/sanitized.xhtml")
print("sanitised hostile chapter is well-formed XML")
PY

# 3. 向量与 CrossMux 参考输出逐行比对。/ Diff vectors against the CrossMux reference output.
"$out/weread_host_test" vectors > "$out/vectors.txt"
diff -u tools/weread_ref_vectors.txt "$out/vectors.txt"
echo "vectors match tools/weread_ref_vectors.txt ($(wc -l < "$out/vectors.txt") lines)"

# 4. 有 CrossMux 源码时：重编参考程序，重新生成向量并比对分片解码。
# 4. With CrossMux sources: rebuild the reference, regenerate vectors and cross-check shard decoding.
if [ -n "${CROSSMUX_SRC:-}" ] && [ -f "${CROSSMUX_SRC}/WeReadProtocol.cpp" ]; then
    c++ -std=c++17 -O1 -w -Itools/weread_ref_stubs -Itools -I"$CROSSMUX_SRC" \
        tools/weread_ref_harness.cpp "$CROSSMUX_SRC/WeReadProtocol.cpp" -o "$out/weread_ref"
    "$out/weread_ref" vectors > "$out/ref_vectors.txt"
    diff -u "$out/ref_vectors.txt" "$out/vectors.txt"
    echo "vectors match freshly built CrossMux reference"
    "$out/weread_host_test" shards "$out/shards" > "$out/shards_expected.txt"
    "$out/weread_ref" decode "$out/shards" > "$out/shards_crossmux.txt"
    diff -u "$out/shards_expected.txt" "$out/shards_crossmux.txt"
    echo "CrossMux decoder reproduces $(wc -l < "$out/shards_expected.txt") encoded samples"
else
    echo "CROSSMUX_SRC not set: skipped live CrossMux rebuild (golden vectors still checked)"
fi
echo "weread host tests passed"
