#!/bin/sh
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
# 菜单（ui_menu）主机测试。app_loop.c 本身的主机测试（tools/app_loop_host_test.c）已经停用：app_loop.c 后来引入了
# 书库、偏好、显示、睡眠、统计等一长串头文件，要重做整套桩才能链接，等收益值得时再恢复。
# Menu (ui_menu) host test. The host test of app_loop.c itself (tools/app_loop_host_test.c) is retired: app_loop.c now pulls in
# the library, prefs, display, sleep and stats headers, so the whole stub set would need redoing; restore it when worth it.
set -eu
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -Itools/app_loop_stubs -Imain/app -Imain/ui -Itools/ui_gesture_stubs \
  tools/ui_menu_host_test.c main/ui/ui_menu.c -o "$out/menu"
"$out/menu"
