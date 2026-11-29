#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
#
# AJie 用 USB 刷机：只写引导、分区表、程序、otadata、资源镜像五段，不碰 NVS（Wi-Fi、微信读书登录、设置、进度）
# 和内置书库（storage 分区）。合并镜像会把 0x9000–0x10000 填成 0xFF，等于清空 NVS，所以不要用合并镜像，也不要整片擦除。
# otadata 重置（只决定从哪个程序槽启动），保证启动刚写进 ota_0 的程序。
# 资源镜像（内置字体等）写到 assets 分区 0xD20000；程序 0.8 起不再内置字体，少了这一段开机会显示“资源缺失”提示页。
# 用法：tools/flash_ajie.sh [串口] [构建目录，默认 build]
#
# AJie USB flashing: writes only five pieces, bootloader, partition table, app, otadata and the assets image, leaving
# NVS (Wi-Fi, WeRead login, settings, progress) and the internal library (storage partition) untouched. A merged
# image fills 0x9000-0x10000 with 0xFF and wipes NVS, so never flash one and never erase the whole chip. otadata is
# reset (it only picks the boot slot) so the app just written to ota_0 boots. The assets image (built-in font etc.)
# goes to the assets partition at 0xD20000; from 0.8 the app no longer embeds the font, so without this piece the
# device shows the "assets missing" page. Usage: tools/flash_ajie.sh [port] [build dir, default build]
set -euo pipefail
cd "$(dirname "$0")/.."
PORT=${1:-/dev/cu.usbmodem2101}
B=${2:-build}
for f in "$B/bootloader/bootloader.bin" "$B/partition_table/partition-table.bin" "$B/AJie.bin" \
         "$B/ota_data_initial.bin" "$B/ajie-assets.bin"; do
    [ -f "$f" ] || { echo "missing $f (run idf.py -B $B build first)" >&2; exit 1; }
done
python3 tools/mk_assets.py --check "$B/ajie-assets.bin"
ARGS=(0x0 "$B/bootloader/bootloader.bin" 0x8000 "$B/partition_table/partition-table.bin" 0x10000 "$B/AJie.bin"
      0xd10000 "$B/ota_data_initial.bin" 0xd20000 "$B/ajie-assets.bin")
python -m esptool --chip esp32s3 -p "$PORT" -b 921600 write-flash "${ARGS[@]}"
