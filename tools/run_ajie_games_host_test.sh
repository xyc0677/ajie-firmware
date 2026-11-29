#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 小游戏规则主机测试：每个游戏单独编译（直接包含页面源文件），带 ASan/UBSan 运行。
# AJie game rules host tests: compile each game on its own (page source included) and run with ASan/UBSan.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/ajie-games-host-test}
mkdir -p "$OUT"
D=tools/ajie_preview_games
fail=0
for g in MINES SOKOBAN WOODFISH CALC DEVNAME; do
    rm -f "$OUT/test_$g"
    cc -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
        -fsanitize=address,undefined -fno-sanitize-recover=undefined \
        -DGAME_$g -DGAME_NAME="\"$g\"" \
        -I$D/stubs -I$D -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
        tools/ajie_games_host_test.c $D/host.c $D/poems_blob.c main/ui/ajie_ui.c main/ajie_i18n.c main/ajie_prefs.c tools/ajie_games_extra_stubs.c \
        -o "$OUT/test_$g" -lm 2>&1 | grep -v "reducing alignment" || true
    "$OUT/test_$g" || fail=1
done
exit $fail
