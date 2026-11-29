#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 把一个目录里的 cover-*.pgm 拼成一张 PNG（只用标准库，不需要 Pillow）。/ Tile cover-*.pgm into one PNG (standard library only).
import glob, struct, sys, zlib

def read_pgm(p):
    d = open(p, "rb").read()
    parts = d.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]

def write_png(path, w, h, rows):
    raw = b"".join(b"\x00" + r for r in rows)
    def chunk(t, c):
        return struct.pack(">I", len(c)) + t + c + struct.pack(">I", zlib.crc32(t + c) & 0xffffffff)
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) +
                           chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))

def main():
    d = sys.argv[1]
    pat = sys.argv[3] if len(sys.argv) > 3 else "cover-*.pgm"
    files = sorted(glob.glob(d + "/" + pat))
    if not files:
        return
    imgs = [read_pgm(p) for p in files]
    cols = 5
    w, h = imgs[0][0], imgs[0][1]
    rows_n = (len(imgs) + cols - 1) // cols
    W, H = cols * (w + 10) + 10, rows_n * (h + 10) + 10
    canvas = [bytearray([200]) * W for _ in range(H)]
    for i, (iw, ih, px) in enumerate(imgs):
        ox, oy = 10 + (i % cols) * (w + 10), 10 + (i // cols) * (h + 10)
        for y in range(ih):
            canvas[oy + y][ox:ox + iw] = px[y * iw:(y + 1) * iw]
    write_png(sys.argv[2] if len(sys.argv) > 2 else d + "/sheet.png", W, H, [bytes(r) for r in canvas])

main()
