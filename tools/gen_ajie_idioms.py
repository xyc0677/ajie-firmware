#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""
成语接龙词库生成：读 pwxcoo/chinese-xinhua（MIT 许可）的 data/idiom.json，只留四字、四个音节、
四个字都在 GB2312 一级字（内置字库能显示）里的成语，写成紧凑二进制 idioms.bin，放 TF 卡
/sdcard/games/idioms.bin（设备上“下载成语库”从 xyc0677/ajie-words 仓库的 idioms/ 下取）。

Idiom chain data generator: reads data/idiom.json from pwxcoo/chinese-xinhua (MIT License) and keeps
four-character idioms with four syllables whose characters are all GB2312 level-1 (the built-in font
covers them), writing the compact binary idioms.bin for /sdcard/games/idioms.bin (the device's
"download idioms" fetches it from idioms/ in the xyc0677/ajie-words repo).

格式（小端）/ Format (little-endian):
  头 16 字节 / header: "AJID", u16 版本 1, u16 音节数 S, u32 成语数 N, u32 文本区偏移 T
  音节表 / syllables: S × 8 字节无声调拼音（ü 写 v，0 填充）/ toneless pinyin, ü as v, NUL padded
  记录 / records: N × 20 字节，按首字码位排序 / sorted by first code point:
      word[12]（四个三字节 UTF-8 汉字）, u16 首音节, u16 尾音节, u32 文本偏移（相对 T）
  首音节索引 / by-first-syllable index: N × u16 记录号，按首音节排序 / record ids sorted by first syllable
  文本区 / text: 每条 "带调拼音\t释义\0" / "toned pinyin\texplanation\0" per record

用法 / usage: gen_ajie_idioms.py idiom.json out_dir
"""
import json
import os
import re
import struct
import sys
import unicodedata

MAX_EXPL = 60  # 释义最多字数，墨水屏一屏三行足够 / Explanation cap in characters


def level1(ch):
    try:
        b = ch.encode("gb2312")
    except UnicodeEncodeError:
        return False
    return len(b) == 2 and 0xB0 <= b[0] <= 0xD7


def toneless(syl):
    syl = syl.replace("ü", "v").replace("Ü", "v").replace("ɡ", "g")
    out = "".join(c for c in unicodedata.normalize("NFD", syl) if not unicodedata.combining(c))
    out = out.replace("ü", "v").lower()
    return out if re.fullmatch(r"[a-z]{1,6}", out) else None


def clean_expl(s):
    s = s.replace("\n", " ").replace("\t", " ").strip()
    s = re.sub(r"\s+", " ", s)
    # 原数据里成对引号常丢一半，去掉落单的右引号。/ The source often loses opening quotes; drop stray closers.
    if s.count("“") == 0:
        s = s.replace("”", "")
    if len(s) > MAX_EXPL:
        s = s[: MAX_EXPL - 1] + "…"
    return s


def main():
    src, out_dir = sys.argv[1], sys.argv[2]
    data = json.load(open(src, encoding="utf-8"))
    rows = {}
    for x in data:
        w = x.get("word", "")
        if len(w) != 4 or not all(level1(c) for c in w) or w in rows:
            continue
        py = x.get("pinyin", "").split()
        if len(py) != 4:
            continue
        tl = [toneless(p) for p in py]
        if None in tl:
            continue
        ex = clean_expl(x.get("explanation", ""))
        if not ex:
            continue
        rows[w] = (" ".join(py), tl, ex)
    words = sorted(rows, key=lambda w: [ord(c) for c in w])
    syls = sorted({s for w in words for s in (rows[w][1][0], rows[w][1][3])})
    sid = {s: i for i, s in enumerate(syls)}
    text = bytearray()
    recs = bytearray()
    for w in words:
        py, tl, ex = rows[w]
        off = len(text)
        text += (py + "\t" + ex).encode("utf-8") + b"\0"
        wb = w.encode("utf-8")
        assert len(wb) == 12
        recs += wb + struct.pack("<HHI", sid[tl[0]], sid[tl[3]], off)
    by_syl = sorted(range(len(words)), key=lambda i: (sid[rows[words[i]][1][0]], i))
    syl_tab = b"".join(s.encode("ascii").ljust(8, b"\0") for s in syls)
    idx = b"".join(struct.pack("<H", i) for i in by_syl)
    assert len(words) < 65536 and len(syls) < 65536
    t_off = 16 + len(syl_tab) + len(recs) + len(idx)
    head = b"AJID" + struct.pack("<HHII", 1, len(syls), len(words), t_off)
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, "idioms.bin")
    with open(path, "wb") as f:
        f.write(head + syl_tab + recs + idx + bytes(text))
    print("%s: %d idioms, %d syllables, %d bytes" % (path, len(words), len(syls), os.path.getsize(path)))


if __name__ == "__main__":
    main()
