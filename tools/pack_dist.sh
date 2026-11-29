#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
#
# 把构建产物按发版命名放进 dist/：AJie-x.y.z-{bootloader,partition-table,app,otadata,assets}.bin，并重写 SHA256SUMS。
# 只在本地复制文件，不上传、不发版。用法：tools/pack_dist.sh [构建目录，默认 build]
#
# Copy build outputs into dist/ under the release names AJie-x.y.z-{bootloader,partition-table,app,otadata,assets}.bin
# and rewrite SHA256SUMS. Local copy only; nothing is uploaded or published. Usage: tools/pack_dist.sh [build dir]
set -euo pipefail
cd "$(dirname "$0")/.."
B=${1:-build}
VER=$(python3 -c "import json,sys;print(json.load(open(sys.argv[1]))['project_version'])" "$B/project_description.json")
python3 tools/mk_assets.py --check "$B/ajie-assets.bin"
mkdir -p dist
cp "$B/bootloader/bootloader.bin" "dist/AJie-$VER-bootloader.bin"
cp "$B/partition_table/partition-table.bin" "dist/AJie-$VER-partition-table.bin"
cp "$B/AJie.bin" "dist/AJie-$VER-app.bin"
cp "$B/ota_data_initial.bin" "dist/AJie-$VER-otadata.bin"
cp "$B/ajie-assets.bin" "dist/AJie-$VER-assets.bin"
(cd dist && shasum -a 256 AJie-*.bin ReadPico-*.bin 2>/dev/null > SHA256SUMS)
echo "dist/AJie-$VER-*.bin ready (5 files + SHA256SUMS)"
