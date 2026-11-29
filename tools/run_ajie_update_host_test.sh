#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 在线更新“来源选择 / 镜像回退”主机测试（见 ajie_update_src_host_test.c），并检查 make_update_manifest.py 的 mirrors 字段。
# Online-update source selection / mirror fallback host test (see ajie_update_src_host_test.c); also checks the mirrors
# field written by make_update_manifest.py.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/ajie-update-test}
mkdir -p "$OUT"
cc -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter \
    -Imain -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_update_src_host_test.c main/ajie_update_src.c managed_components/espressif__cjson/cJSON/cJSON.c \
    -o "$OUT/update_src_test" -lm
python3 tools/ajie_update_mock_server.py > "$OUT/port.txt" &
SRV=$!
trap 'kill $SRV 2>/dev/null || true' EXIT
for _ in $(seq 1 50); do [ -s "$OUT/port.txt" ] && break; sleep 0.1; done
"$OUT/update_src_test" "$(head -1 "$OUT/port.txt")"
# make_update_manifest.py：用假 dist 目录生成，核对 mirrors 字段。/ Generate from a fake dist dir and check the mirrors.
FAKE="$OUT/fake-dist"
rm -rf "$FAKE"; mkdir -p "$FAKE"
ver=$(sed -n 's/.*PROJECT_VER "\(.*\)").*/\1/p' CMakeLists.txt)
head -c 1000 /dev/urandom > "$FAKE/AJie-$ver-app.bin"
head -c 2000 /dev/urandom > "$FAKE/AJie-$ver-assets.bin"
python3 tools/make_update_manifest.py --dist "$FAKE" -o "$FAKE/update.json" >/dev/null
python3 - "$FAKE/update.json" "$ver" <<'PY'
import json, sys
j = json.load(open(sys.argv[1])); v = sys.argv[2]
for k, f in (("app", "app"), ("assets", "assets")):
    m = j[k]["mirrors"]
    assert len(m) == 2, m
    assert m[0] == f"https://cdn.jsdmirror.com/gh/xyc0677/ajie-firmware-dist@v{v}/AJie-{v}-{f}.bin", m
    assert m[1] == f"https://gcore.jsdelivr.net/gh/xyc0677/ajie-firmware-dist@v{v}/AJie-{v}-{f}.bin", m
    assert j[k]["url"].startswith("https://veradroid.wenjin.jp/static/ajie/firmware/")
print("manifest mirrors OK")
PY
python3 tools/make_update_manifest.py --dist "$FAKE" -o "$FAKE/nomirror.json" --no-mirrors >/dev/null
python3 -c "import json,sys; j=json.load(open('$FAKE/nomirror.json')); assert 'mirrors' not in j['app'] and 'mirrors' not in j['assets']; print('--no-mirrors OK')"
python3 tools/make_update_manifest.py --dist "$FAKE" -o "$FAKE/custom.json" --mirror-base https://x.example/fw/ >/dev/null
python3 -c "import json; j=json.load(open('$FAKE/custom.json')); assert j['app']['mirrors']==['https://x.example/fw/AJie-$ver-app.bin'], j; print('--mirror-base OK')"
# 清单签名：设备端拼出的被签名消息要与 Python 签名端一致，签名通过、篡改不过。
# Manifest signature: the device-built signed message must equal the Python signer's; a signature verifies, tampering does not.
cc -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter \
    -Imain -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_sigmsg_tool.c main/ajie_update_src.c managed_components/espressif__cjson/cJSON/cJSON.c \
    -o "$OUT/sigmsg_tool" -lm
python3 tools/test_update_signature.py "$OUT/sigmsg_tool" "$OUT/sig-work"
