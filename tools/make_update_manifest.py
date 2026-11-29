#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""生成设备在线更新用的清单 dist/update.json。

读 dist/AJie-<ver>-app.bin 与 AJie-<ver>-assets.bin，算 sha256 / 大小；更新说明取 docs/CHANGELOG.md 里该版本那一节的
中文条目（英文行忽略），整理成“· 条目”列表，总长不超过设备端 NOTES_MAX（2048 字节，这里留余量 1900）。
下载地址指向官网 https://veradroid.wenjin.jp/static/ajie/firmware/（可用 --base 改）。设备默认读
https://veradroid.wenjin.jp/static/ajie/update.json。

Generate the on-device update manifest dist/update.json from dist/AJie-<ver>-{app,assets}.bin (sha256, size) and the
Chinese bullets of that version's section in docs/CHANGELOG.md (English lines are ignored), as a "· item" list no longer
than the device's NOTES_MAX (2048 bytes; 1900 here). Download URLs point at the official site (--base to change).

镜像：app / assets 各带 "mirrors": [url,...]（设备在主地址失败时按顺序换用，国内常因官网走 Cloudflare 不稳而需要）。默认镜像是
GitHub 仓库 xyc0677/ajie-firmware-dist 经 jsDelivr 的两个入口（cdn.jsdmirror.com、gcore.jsdelivr.net），路径里带版本标签
v<ver>；--mirror-base 可重复指定别的前缀（文件名自动追加），--no-mirrors 不写 mirrors。
Mirrors: app and assets each carry "mirrors": [url,...] that the device tries in order when the primary URL fails (needed
from mainland China, where the main site behind Cloudflare is unreliable). The defaults are two jsDelivr entry points of the
GitHub repo xyc0677/ajie-firmware-dist (cdn.jsdmirror.com, gcore.jsdelivr.net) with the version tag v<ver> in the path;
--mirror-base may repeat to give other prefixes (the file name is appended); --no-mirrors omits them.

用法 / Usage: tools/make_update_manifest.py [--ver 0.13.0] [--min-version 0.9.0] [--base URL] [--mirror-base URL ...]
                                            [--no-mirrors] [--date YYYY-MM-DD] [--bootloader-changed]
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NOTES_LIMIT = 1900


def project_version() -> str:
    text = open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8").read()
    m = re.search(r'set\(PROJECT_VER\s+"([^"]+)"\)', text)
    if not m:
        sys.exit("找不到 CMakeLists.txt 里的 PROJECT_VER")
    return m.group(1)


def sha256_of(path: str):
    h = hashlib.sha256()
    n = 0
    with open(path, "rb") as f:
        while True:
            b = f.read(1 << 20)
            if not b:
                break
            h.update(b)
            n += len(b)
    return h.hexdigest(), n


def changelog_section(ver: str):
    """返回 (日期, [中文条目])。English continuation lines (two leading spaces) are skipped."""
    lines = open(os.path.join(ROOT, "docs", "CHANGELOG.md"), encoding="utf-8").read().splitlines()
    head = re.compile(r"^##\s+(\d{4}-\d{2}-\d{2})\s*·\s*[^·]*·\s*AJie\s+(\S+)\s*$")
    date, items, inside = "", [], False
    for ln in lines:
        m = head.match(ln)
        if m:
            if inside:
                break
            if m.group(2) == ver:
                inside, date = True, m.group(1)
            continue
        if ln.startswith("## "):
            if inside:
                break
            continue
        if inside and ln.startswith("- "):
            items.append(ln[2:].strip())
    return date, items


def build_notes(items):
    out, used = [], 0
    for it in items:
        line = "· " + it
        size = len(line.encode("utf-8")) + 1
        if used + size > NOTES_LIMIT:
            print(f"警告：更新说明超过 {NOTES_LIMIT} 字节，省略了第 {len(out) + 1} 条及以后", file=sys.stderr)
            break
        out.append(line)
        used += size
    return "\n".join(out)


def default_mirror_bases(ver: str):
    tag = f"v{ver}"
    return [f"https://cdn.jsdmirror.com/gh/xyc0677/ajie-firmware-dist@{tag}",
            f"https://gcore.jsdelivr.net/gh/xyc0677/ajie-firmware-dist@{tag}"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ver", default=project_version())
    ap.add_argument("--min-version", default="0.9.0", help="低于它的版本不能在线升级（分区表不同），默认 0.9.0")
    ap.add_argument("--base", default="https://veradroid.wenjin.jp/static/ajie/firmware")
    ap.add_argument("--mirror-base", action="append", default=None, metavar="URL",
                    help="镜像前缀，可重复；默认两个 jsDelivr 入口 / mirror prefix, repeatable; default: two jsDelivr entry points")
    ap.add_argument("--no-mirrors", action="store_true", help="不写 mirrors 字段 / omit the mirrors field")
    ap.add_argument("--date", default="")
    ap.add_argument("--bootloader-changed", action="store_true",
                    help="引导程序有变化：在线更新带不上它，设备上会提示用户用网页安装重刷 / the bootloader changed; the device tells the user to use the web installer")
    ap.add_argument("--dist", default=os.path.join(ROOT, "dist"))
    ap.add_argument("-o", "--out", default="")
    a = ap.parse_args()

    app = os.path.join(a.dist, f"AJie-{a.ver}-app.bin")
    assets = os.path.join(a.dist, f"AJie-{a.ver}-assets.bin")
    for p in (app, assets):
        if not os.path.isfile(p):
            sys.exit(f"缺少 {p}（先 idf.py build 再 tools/pack_dist.sh）")
    log_date, items = changelog_section(a.ver)
    if not items:
        sys.exit(f"docs/CHANGELOG.md 里没有 AJie {a.ver} 这一节")
    app_sha, app_size = sha256_of(app)
    as_sha, as_size = sha256_of(assets)
    base = a.base.rstrip("/")
    mirror_bases = [] if a.no_mirrors else (a.mirror_base if a.mirror_base is not None else default_mirror_bases(a.ver))
    mirror_bases = [m.rstrip("/") for m in mirror_bases]
    manifest = {
        "version": a.ver,
        "min_version": a.min_version,
        "published": a.date or log_date or datetime.date.today().isoformat(),
        "notes": build_notes(items),
        "app": {"url": f"{base}/AJie-{a.ver}-app.bin", "sha256": app_sha, "size": app_size},
        "assets": {"url": f"{base}/AJie-{a.ver}-assets.bin", "sha256": as_sha, "size": as_size, "tag": a.ver},
    }
    if mirror_bases:
        manifest["app"]["mirrors"] = [f"{m}/AJie-{a.ver}-app.bin" for m in mirror_bases]
        manifest["assets"]["mirrors"] = [f"{m}/AJie-{a.ver}-assets.bin" for m in mirror_bases]
    if a.bootloader_changed:
        manifest["bootloader_changed"] = True
    out = a.out or os.path.join(a.dist, "update.json")
    with open(out, "w", encoding="utf-8") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=2)
        f.write("\n")
    print(f"{out}: version {a.ver}, notes {len(manifest['notes'].encode('utf-8'))} bytes, app {app_size} B, assets {as_size} B")


if __name__ == "__main__":
    main()
