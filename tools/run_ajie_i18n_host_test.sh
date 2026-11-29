#!/bin/sh
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie i18n 主机测试：查表与回退，并检查英文映射表里没有重复键、printf 占位符与中文一致。
# AJie i18n host test: lookup and fallback, plus a table check: no duplicate keys and the same printf placeholders as the Chinese.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/host-tests
python3 - <<'PY'
import re, collections, sys
s = open("main/ajie_i18n_tab.inc", encoding="utf-8").read()
pairs = re.findall(r'AJ_TR\("((?:[^"\\]|\\.)*)",\s*"((?:[^"\\]|\\.)*)"\)', s)
seen = collections.Counter(z for z, _ in pairs)
bad = [z for z, n in seen.items() if n > 1]
ph = lambda x: re.findall(r'%[-+ #0]*\d*(?:\.\d+)?[a-zA-Z%]', x)
bad += [z for z, e in pairs if ph(z) != ph(e)]
if bad:
    print("i18n table problems:", bad)
    sys.exit(1)
print("i18n table:", len(pairs), "entries, no duplicates, placeholders match")
PY
cc -Wall -Wextra -Itools/ajie_i18n_stubs -Imain tools/ajie_i18n_host_test.c main/ajie_i18n.c -o build/host-tests/ajie_i18n
build/host-tests/ajie_i18n
