#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""AJie 资源镜像打包与校验 / AJie assets image packer and checker.

资源镜像写在 flash 的 assets 数据分区（0xD20000 起），固件开机用 esp_partition_mmap 只读映射，
不占 PSRAM / 内部 RAM。格式（全部小端）与 components/ajie_assets/include/ajie_assets.h 一致：
The assets image lives in the flash `assets` data partition (from 0xD20000); firmware maps it
read-only with esp_partition_mmap at boot, using no PSRAM / internal RAM. The format (all
little-endian) matches components/ajie_assets/include/ajie_assets.h:

  头 / header, 64 字节 / bytes
    0  magic[8]      "AJASSETS"
    8  u16 version   格式版本 / format version (1)
   10  u16 hdr_size  头 + 条目表字节数 / header + entry table bytes (64 + 48 * count)
   12  u16 count     条目数 / entry count (1..32)
   14  u16 flags     0
   16  u32 total     整个镜像字节数 / whole image bytes
   20  u32 hdr_crc   头与条目表的 CRC32（本字段按 0 计）/ CRC32 of header+table with this field as 0
   24  u32 data_crc  [hdr_size, total) 的 CRC32 / CRC32 of [hdr_size, total)
   28  char tag[16]  生成时的固件版本 / firmware version that built it
   44  reserved[20]  0
  条目 / entry, 48 字节 / bytes
    0  char name[32] NUL 结尾 / NUL-terminated
   32  u32 offset    相对镜像开头，4 KB 对齐 / from image start, 4 KB aligned
   36  u32 length
   40  u32 crc32     条目数据的 CRC32 / CRC32 of the entry data
   44  u32 flags     0

CRC32 是 zlib 的 CRC-32（多项式 0xEDB88320）。/ CRC32 is zlib's CRC-32 (polynomial 0xEDB88320).

用法 / Usage:
  mk_assets.py -o build/ajie-assets.bin --tag 0.8.0 builtin.ttf=main/assets/builtin.ttf
  mk_assets.py --check build/ajie-assets.bin [--max 0x290000]
"""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

MAGIC = b"AJASSETS"
VERSION = 1
HDR = struct.Struct("<8sHHHHIII16s20s")
ENTRY = struct.Struct("<32sIIII")
MAX_ENTRIES = 32
ALIGN = 4096
# assets 分区大小（partitions_16M.csv）。/ assets partition size (partitions_16M.csv).
PARTITION_SIZE = 0x290000
assert HDR.size == 64 and ENTRY.size == 48


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def build(entries: list[tuple[str, bytes]], tag: str) -> bytes:
    if not 1 <= len(entries) <= MAX_ENTRIES:
        raise ValueError(f"entry count {len(entries)} out of 1..{MAX_ENTRIES}")
    names = set()
    hdr_size = HDR.size + ENTRY.size * len(entries)
    pos = (hdr_size + ALIGN - 1) // ALIGN * ALIGN
    table = []
    body = bytearray(pos - hdr_size)
    for name, data in entries:
        raw = name.encode()
        if not raw or len(raw) >= 32 or name in names:
            raise ValueError(f"bad or duplicate entry name {name!r}")
        names.add(name)
        table.append(ENTRY.pack(raw, pos, len(data), crc32(data), 0))
        body += data
        pos += len(data)
        pad = (-pos) % ALIGN
        body += b"\x00" * pad
        pos += pad
    total = hdr_size + len(body)
    tag_raw = tag.encode()[:15]
    data_crc = crc32(bytes(body))
    head = HDR.pack(MAGIC, VERSION, hdr_size, len(entries), 0, total, 0, data_crc, tag_raw, b"")
    head_all = head + b"".join(table)
    hdr_crc = crc32(head_all)
    head = HDR.pack(MAGIC, VERSION, hdr_size, len(entries), 0, total, hdr_crc, data_crc, tag_raw, b"")
    return head + b"".join(table) + bytes(body)


def check(image: bytes, max_size: int = PARTITION_SIZE) -> dict:
    """解析并校验镜像；失败抛 ValueError。/ Parse and verify an image; raise ValueError on failure."""
    if len(image) < HDR.size:
        raise ValueError("too short")
    magic, ver, hdr_size, count, flags, total, hdr_crc, data_crc, tag, _ = HDR.unpack_from(image)
    if magic != MAGIC:
        raise ValueError("bad magic")
    if ver != VERSION:
        raise ValueError(f"unsupported version {ver}")
    if not 1 <= count <= MAX_ENTRIES or hdr_size != HDR.size + ENTRY.size * count:
        raise ValueError("bad entry table size")
    if total != len(image) or total > max_size or total < hdr_size:
        raise ValueError(f"total {total} vs file {len(image)} / max {max_size}")
    zeroed = bytearray(image[:hdr_size])
    zeroed[20:24] = b"\0\0\0\0"
    if crc32(bytes(zeroed)) != hdr_crc:
        raise ValueError("header CRC mismatch")
    if crc32(image[hdr_size:total]) != data_crc:
        raise ValueError("data CRC mismatch")
    out = {"tag": tag.rstrip(b"\0").decode(errors="replace"), "total": total, "entries": []}
    for i in range(count):
        raw, off, length, crc, _ = ENTRY.unpack_from(image, HDR.size + ENTRY.size * i)
        name = raw.split(b"\0", 1)[0].decode()
        if off < hdr_size or off % ALIGN or off + length > total:
            raise ValueError(f"entry {name} out of range")
        if crc32(image[off:off + length]) != crc:
            raise ValueError(f"entry {name} CRC mismatch")
        out["entries"].append({"name": name, "offset": off, "length": length, "crc": crc})
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("-o", "--output", type=Path)
    ap.add_argument("--tag", default="")
    ap.add_argument("--check", type=Path, help="只校验已有镜像 / verify an existing image")
    ap.add_argument("--max", type=lambda s: int(s, 0), default=PARTITION_SIZE)
    ap.add_argument("entries", nargs="*", help="name=path")
    args = ap.parse_args()
    if args.check:
        info = check(args.check.read_bytes(), args.max)
        print(f"{args.check}: OK, tag={info['tag']!r}, {info['total']} bytes")
        for e in info["entries"]:
            print(f"  {e['name']:<20} off=0x{e['offset']:06X} len={e['length']} crc=0x{e['crc']:08X}")
        return 0
    if not args.output or not args.entries:
        ap.error("need -o and at least one name=path")
    pairs = []
    for spec in args.entries:
        name, _, path = spec.partition("=")
        pairs.append((name, Path(path).read_bytes()))
    image = build(pairs, args.tag)
    if len(image) > args.max:
        print(f"assets image {len(image)} bytes exceeds partition {args.max}", file=sys.stderr)
        return 1
    check(image, args.max)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    tmp = args.output.with_suffix(args.output.suffix + ".tmp")
    tmp.write_bytes(image)
    tmp.replace(args.output)
    print(f"wrote {args.output} ({len(image)} bytes, {len(pairs)} entries)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
