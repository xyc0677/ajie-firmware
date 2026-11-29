#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 资源镜像主机测试：生成镜像、用 Python 校验，再用固件里的 C 解析代码校验并做损坏测试。
# Assets image host test: build an image, verify it in Python, then with the firmware's C parser plus corruption cases.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=build/ajie-assets-test
mkdir -p "$OUT"
python3 tools/mk_assets.py -o "$OUT/ajie-assets.bin" --tag host-test builtin.ttf=main/assets/builtin.ttf
python3 tools/mk_assets.py --check "$OUT/ajie-assets.bin"
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -DAJIE_ASSETS_HOST_TEST -Icomponents/ajie_assets/include \
    tools/ajie_assets_host_test.c components/ajie_assets/ajie_assets_format.c -o "$OUT/test"
"$OUT/test" "$OUT/ajie-assets.bin" main/assets/builtin.ttf
# build_assets/ 里的旧镜像会随字体重生成而过时，不再拿它比对；上面刚生成的镜像已经覆盖同一流程。
# A stale image in build_assets/ goes out of date whenever the font is regenerated, so it is no longer compared; the image built above covers the same path.
