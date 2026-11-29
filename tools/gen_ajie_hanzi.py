#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""
AJie 汉字描红：把 hanzi-writer-data（Make Me a Hanzi 的笔画数据，Arphic Public License，
https://github.com/chanind/hanzi-writer-data）转成设备用的紧凑笔顺文件 strokes.bin，并生成选字表 lists.tsv。
收录 GB2312 全部汉字与诗词选集用到的字。转换只改了存储格式（坐标量化到 256 格），按 APL 第 2 条随附许可与改动说明。

AJie hanzi tracing: convert hanzi-writer-data (Make Me a Hanzi stroke data, Arphic Public License) into the device's
compact stroke file strokes.bin, and build the character lists lists.tsv. Covers all GB2312 Hanzi plus the
characters used by the poem anthologies. The conversion only changes the storage format (coordinates quantized to a
256 grid); per APL section 2 the license and a change note ship alongside.

用法 / Usage:
    npm pack hanzi-writer-data  # 或 / or curl https://registry.npmjs.org/hanzi-writer-data/-/hanzi-writer-data-2.0.1.tgz
    tar xzf hanzi-writer-data-2.0.1.tgz
    python3 -I tools/gen_ajie_hanzi.py package build/ajie-data-study/study/hanzi [build/ajie-data-study/study/poems]

strokes.bin（小端 / little endian）:
    "AJHZ" u16 版本=1 / version  u16 保留 / reserved  u32 字数 n / count
    n × { u32 码位 / code point, u32 数据偏移 / data offset }   按码位升序 / sorted by code point
    每字 / per char: u8 笔画数 / strokes, 每笔 / per stroke:
        u8 起笔 x, u8 起笔 y（中线起点，标笔顺号用 / median start for the stroke number）
        u8 点数 k / points, ceil(k/8) 字节标志 / flag bytes（位 1 = 二次曲线控制点 / bit set = quadratic control point）,
        k × { u8 x, u8 y }     闭合轮廓，M 开头，Z 结束 / closed outline from M to Z
    坐标：x = X/4，y = (900 − Y)/4（原数据 1024 格、y 朝上）。/ x = X/4, y = (900 − Y)/4 (source is 1024 units, y up).

lists.tsv: 表名\\t字串 / list name\\tcharacters
"""
from __future__ import annotations

import json
import re
import struct
import sys
from pathlib import Path

TOK = re.compile(r"[MLQCZ]|-?\d+(?:\.\d+)?")


def q(v: float) -> int:
    return max(0, min(255, int(round(v / 4.0))))


def parse_path(d: str):
    """SVG 路径 → [(x, y, is_ctrl)]。只有 M/L/Q/Z（C 退化成直线到终点）。/ SVG path to points; M/L/Q/Z only."""
    toks = TOK.findall(d)
    pts = []
    i = 0
    cmd = None
    while i < len(toks):
        t = toks[i]
        if t.isalpha():
            cmd = t
            i += 1
            if cmd == "Z":
                continue
        if cmd in ("M", "L"):
            x, y = float(toks[i]), float(toks[i + 1]); i += 2
            pts.append((q(x), q(900 - y), False))
        elif cmd == "Q":
            cx, cy, x, y = (float(toks[i + k]) for k in range(4)); i += 4
            pts.append((q(cx), q(900 - cy), True))
            pts.append((q(x), q(900 - y), False))
        elif cmd == "C":
            vals = [float(toks[i + k]) for k in range(6)]; i += 6
            pts.append((q(vals[4]), q(900 - vals[5]), False))
        else:
            i += 1
    # 去掉相邻重复点（量化后常见）。/ Drop consecutive duplicates (common after quantizing).
    out = []
    for p in pts:
        if out and out[-1][:2] == p[:2] and not p[2] and not out[-1][2]:
            continue
        out.append(p)
    return out


def encode(data: dict) -> bytes:
    strokes = data["strokes"]
    medians = data.get("medians", [])
    b = bytearray([len(strokes)])
    for si, d in enumerate(strokes):
        pts = parse_path(d)[:255]
        m = medians[si][0] if si < len(medians) and medians[si] else (0, 900)
        b += bytes([q(m[0]), q(900 - m[1]), len(pts)])
        flags = bytearray((len(pts) + 7) // 8)
        for k, p in enumerate(pts):
            if p[2]:
                flags[k >> 3] |= 1 << (k & 7)
        b += flags
        for p in pts:
            b += bytes([p[0], p[1]])
    return bytes(b)


def gb2312(level: int) -> str:
    rows = range(0xB0, 0xD8) if level == 1 else range(0xD8, 0xF8)
    out = []
    for a in rows:
        for c in range(0xA1, 0xFF):
            try:
                out.append(bytes([a, c]).decode("gb2312"))
            except UnicodeDecodeError:
                pass
    return "".join(out)


def poem_chars(path: Path) -> str:
    """按出现频次排序的汉字（去重）。/ Hanzi by frequency (deduplicated)."""
    freq: dict[str, int] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("#"):
            continue
        cols = line.split("\t")
        if len(cols) < 5:
            continue
        for ch in cols[4]:
            if "一" <= ch <= "鿿":
                freq[ch] = freq.get(ch, 0) + 1
    return "".join(sorted(freq, key=lambda c: (-freq[c], c)))


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    src, out = Path(sys.argv[1]), Path(sys.argv[2])
    poems = Path(sys.argv[3]) if len(sys.argv) > 3 else None
    out.mkdir(parents=True, exist_ok=True)
    want = set(gb2312(1)) | set(gb2312(2))
    lists: list[tuple[str, str]] = []
    if poems:
        for f, name in (("xiaoxue.tsv", "小学诗词用字"), ("chuzhong.tsv", "初中诗词用字"), ("gaozhong.tsv", "高中诗词用字")):
            if (poems / f).exists():
                cs = poem_chars(poems / f)
                want |= set(cs)
                lists.append((name, cs))
    lists.append(("常用字一级", gb2312(1)))
    lists.append(("常用字二级", gb2312(2)))

    blobs: dict[int, bytes] = {}
    for ch in sorted(want):
        p = src / f"{ch}.json"
        if not p.exists():
            continue
        blobs[ord(ch)] = encode(json.loads(p.read_text(encoding="utf-8")))
    cps = sorted(blobs)
    head = b"AJHZ" + struct.pack("<HHI", 1, 0, len(cps))
    base = len(head) + 8 * len(cps)
    index = bytearray()
    data = bytearray()
    for cp in cps:
        index += struct.pack("<II", cp, base + len(data))
        data += blobs[cp]
    (out / "strokes.bin").write_bytes(head + index + data)
    have = set(chr(c) for c in cps)
    with open(out / "lists.tsv", "w", encoding="utf-8") as f:
        f.write("# title: 描红选字表 / tracing lists\n")
        for name, cs in lists:
            cs = "".join(c for c in cs if c in have)
            f.write(f"{name}\t{cs}\n")
            print(f"{name}: {len(cs)}")
    lic = src / "ARPHICPL.TXT"
    if lic.exists():
        (out / "ARPHICPL.TXT").write_bytes(lic.read_bytes())
    (out / "README.txt").write_text(
        "strokes.bin 由 hanzi-writer-data 2.0.1（Make Me a Hanzi，源自文鼎科技 AR PL 字体）转换而来，"
        "按 Arphic Public License 发布（见 ARPHICPL.TXT）。改动：只改存储格式，坐标量化到 256 格，"
        "去掉中线数据（只留每笔起点）。格式说明见 AJie 固件 tools/gen_ajie_hanzi.py。\n"
        "strokes.bin is converted from hanzi-writer-data 2.0.1 (Make Me a Hanzi, derived from Arphic AR PL fonts) and is "
        "distributed under the Arphic Public License (see ARPHICPL.TXT). Changes: storage format only, coordinates "
        "quantized to a 256 grid, medians dropped except each stroke's start point. Format: tools/gen_ajie_hanzi.py "
        "in the AJie firmware.\n", encoding="utf-8")
    print(f"strokes.bin: {len(cps)} chars, {(out / 'strokes.bin').stat().st_size // 1024} KB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
