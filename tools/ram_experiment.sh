#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
#
# 内存实验：在真机上对比“基线”和“精简”（sdkconfig.ram-lean）两组内部 RAM 数字，需要板子醒着（USB 能看到串口）。
#   tools/ram_experiment.sh baseline   用当前 build/ 刷机，录 330 s 日志，汇总
#   tools/ram_experiment.sh lean       用叠加配置另编译到 build_ram/，刷机，录 330 s 日志，汇总
#   tools/ram_experiment.sh report     只汇总已有的两份日志
# 录日志期间请：开传书网页（或连 Wi-Fi）、打开一本书翻页约 30 次、进微信读书页看一眼；固件 30 s / 150 s / 300 s 各打一次内存与栈。
# 日志存在 build/ram-baseline.log 和 build_ram/ram-lean.log。刷机只用 tools/flash_ajie.sh（五分段，不动 NVS）。
#
# RAM experiment: compare baseline and lean (sdkconfig.ram-lean) internal-RAM numbers on the device; the board must be awake.
set -euo pipefail
cd "$(dirname "$0")/.."
PORT=${PORT:-/dev/cu.usbmodem2101}
MODE=${1:-}
LOGSECS=${LOGSECS:-330}
IDF_EXPORT=${IDF_EXPORT:-$HOME/esp/esp-idf-v6.1/export.sh}

capture() {  # 参数：日志文件 / arg: log file
  python3 - "$PORT" "$LOGSECS" "$1" <<'PY'
import sys, time
try:
    import serial
except ImportError:
    sys.exit("需要 pyserial（ESP-IDF 的 Python 环境里有）/ pyserial is required (it is in the ESP-IDF Python env)")
port, secs, out = sys.argv[1], int(sys.argv[2]), sys.argv[3]
s = serial.Serial(port, 115200, timeout=0.2)
s.dtr = False; s.rts = True; time.sleep(0.1); s.rts = False  # 复位 / reset
end = time.time() + secs
with open(out, "wb") as f:
    while time.time() < end:
        b = s.read(4096)
        if b: f.write(b); f.flush()
PY
}

case "$MODE" in
  baseline)
    . "$IDF_EXPORT" >/dev/null 2>&1
    [ -f build/AJie.bin ] || { echo "先 idf.py build" >&2; exit 1; }
    sh tools/flash_ajie.sh "$PORT" build
    echo ">>> 现在录 ${LOGSECS}s 日志：开传书网页、翻书 30 页、进微信读书页"
    capture build/ram-baseline.log
    python3 tools/ram_report.py build/ram-baseline.log
    ;;
  lean)
    . "$IDF_EXPORT" >/dev/null 2>&1
    idf.py -B build_ram -DSDKCONFIG=build_ram/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ram-lean" build
    sh tools/flash_ajie.sh "$PORT" build_ram
    echo ">>> 现在录 ${LOGSECS}s 日志：开传书网页、翻书 30 页、进微信读书页"
    capture build_ram/ram-lean.log
    python3 tools/ram_report.py build_ram/ram-lean.log
    ;;
  report)
    for f in build/ram-baseline.log build_ram/ram-lean.log; do [ -f "$f" ] && python3 tools/ram_report.py "$f"; done
    ;;
  *) echo "用法: tools/ram_experiment.sh baseline|lean|report" >&2; exit 2 ;;
esac
