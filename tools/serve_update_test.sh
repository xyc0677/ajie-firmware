#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
#
# 本地验证在线更新：把 dist/ 里的当前版本固件用一个本机 HTTP 服务提供出去，并生成指向本机的清单。
# 设备和电脑要在同一个 Wi-Fi。然后在设备的传书网页“设备 → 设置 → 固件更新”里把“更新清单地址”填成脚本打印的地址，
# 再在设备“设置 → 固件更新”里点“检查更新”。用旧版本设备测（版本号要比清单低）。Ctrl-C 结束。
# 用法：tools/serve_update_test.sh [端口，默认 8800] [版本，默认读 CMakeLists.txt]
#
# Test online updates locally: serve dist/ over HTTP from this machine and generate a manifest that points here. The
# device and the computer must be on the same Wi-Fi. Put the printed URL into the device's transfer web page
# (Device -> Settings -> Firmware update, "update manifest URL"), then tap "Check for updates" in the device settings.
# Test with a device running an older version than the manifest. Ctrl-C stops it.
set -euo pipefail
cd "$(dirname "$0")/.."
PORT=${1:-8800}
IP=$(ipconfig getifaddr en0 2>/dev/null || hostname -I 2>/dev/null | awk '{print $1}')
[ -n "$IP" ] || { echo "拿不到本机局域网 IP" >&2; exit 1; }
T=$(mktemp -d)
mkdir -p "$T/firmware"
VER=${2:-$(python3 -c "import re;print(re.search(r'PROJECT_VER \"([^\"]+)\"',open('CMakeLists.txt').read()).group(1))")}
for k in app assets; do ln -s "$PWD/dist/AJie-$VER-$k.bin" "$T/firmware/AJie-$VER-$k.bin"; done
python3 tools/make_update_manifest.py --ver "$VER" --base "http://$IP:$PORT/firmware" --no-mirrors -o "$T/update.json"
echo
echo "更新清单地址：http://$IP:$PORT/update.json"
echo "（Ctrl-C 结束）"
cd "$T" && exec python3 -m http.server "$PORT" --bind 0.0.0.0
