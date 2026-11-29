#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 内容订阅主机测试：订阅解析、正文提取、EPUB 写入（再用 Python zipfile 校验 CRC 与结构）、笔记转 Markdown。
# AJie content-subscription host test: feed parsing, extraction, EPUB writing (checked with Python zipfile), notes.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/ajie-subs-test}
PY=${PYTHON:-python3}
mkdir -p "$OUT"
CJ=managed_components/espressif__cjson/cJSON
SAN="-O1 -g -fsanitize=address,undefined"
cc -std=gnu11 $SAN -w -c "$CJ/cJSON.c" -o "$OUT/cJSON.o"
cc -std=gnu11 -Wall -Wextra -Werror $SAN -Imain -I"$CJ" \
   tools/ajie_subs_host_test.c main/ajie_extract.c main/ajie_epubw.c main/ajie_wrnotes_fmt.c "$OUT/cJSON.o" \
   -o "$OUT/subs_test"
"$OUT/subs_test" "$OUT"
"$PY" -I - "$OUT/test.epub" <<'EOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
names = z.namelist()
assert names[0] == "mimetype" and z.read("mimetype") == b"application/epub+zip", names
assert z.testzip() is None
for i in z.infolist():
    assert i.compress_type == zipfile.ZIP_STORED and not (i.flag_bits & 8), i.filename
opf = z.read("OEBPS/content.opf").decode()
assert 'href="img/i000.jpg" media-type="image/jpeg"' in opf and "c0001" in opf
assert "第二篇 &lt;&amp;&gt;" in z.read("OEBPS/nav.xhtml").decode()
import xml.dom.minidom as m
for n in names:
    if n.endswith((".xhtml", ".opf", ".ncx", ".xml")): m.parseString(z.read(n))
print("epub ok:", len(names), "entries")
EOF
