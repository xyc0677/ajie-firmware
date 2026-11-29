#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""内存报告：从串口日志汇总内部 RAM / PSRAM 余量与各任务栈余量。
RAM report: summarize internal RAM / PSRAM headroom and per-task stack headroom from serial logs.

用法 / Usage:  python3 tools/ram_report.py LOG [LOG ...]
读这些行（固件里 main/ajie_heapdiag.c 在开机 30 s / 150 s / 300 s 打，其余是已有的）:
  heapdiag: sample N uptime=.. s: internal free=.. largest=.. min=.. | psram free=.. largest=..
  heapdiag: task <name> stack free <bytes> bytes
  book: reader heap <where>: internal free=.. largest=.. psram free=.. largest=..
  app_loop: page -> <title> (internal free .., largest ..)
"""
import re
import sys

SAMPLE = re.compile(r"heapdiag: sample (\d+) uptime=(\d+) s: internal free=(\d+) largest=(\d+) min=(\d+) \| psram free=(\d+) largest=(\d+)")
TASK = re.compile(r"heapdiag: task (\S+)\s+stack free (\d+) bytes")
READER = re.compile(r"reader heap ([\w ]+?): internal free=(\d+) largest=(\d+) psram free=(\d+) largest=(\d+)")
PAGE = re.compile(r"page -> (.+?) \(internal free (\d+), largest (\d+)\)")


def kb(n):
    return f"{int(n) / 1024:.1f} KB"


def report(path):
    samples, tasks, reader, pages = [], {}, [], []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = SAMPLE.search(line)
            if m:
                samples.append(tuple(int(x) for x in m.groups()))
                continue
            m = TASK.search(line)
            if m:
                tasks.setdefault(m.group(1), []).append(int(m.group(2)))
                continue
            m = READER.search(line)
            if m:
                reader.append((m.group(1), int(m.group(2)), int(m.group(3))))
                continue
            m = PAGE.search(line)
            if m:
                pages.append((m.group(1), int(m.group(2)), int(m.group(3))))
    print(f"== {path}")
    if samples:
        print("采样 sample  开机秒  内部free  最大块   历史最低  PSRAM free")
        for n, up, free, big, mn, pf, pb in samples:
            print(f"  #{n:<8} {up:>6}  {kb(free):>9} {kb(big):>9} {kb(mn):>9}  {kb(pf):>9}")
    if tasks:
        print("任务栈余量（取各次最小值，越小越紧）/ task stack headroom (min over samples):")
        for name, v in sorted(tasks.items(), key=lambda kv: min(kv[1])):
            print(f"  {name:<14} {min(v):>6} B  ({len(v)} 次)")
    if reader:
        lo = min(reader, key=lambda r: r[1])
        print(f"阅读器堆日志 {len(reader)} 条；内部 free 最低 {kb(lo[1])}（{lo[0]}），最大块最低 {kb(min(r[2] for r in reader))}")
    if pages:
        lo = min(pages, key=lambda r: r[1])
        print(f"切页日志 {len(pages)} 条；内部 free 最低 {kb(lo[1])}（进入 {lo[0]}），最大块最低 {kb(min(r[2] for r in pages))}")
    if not (samples or tasks or reader or pages):
        print("  没有找到相关日志行。固件需要带 heapdiag（开机后等 30 s / 150 s / 300 s）。")


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    for p in sys.argv[1:]:
        report(p)
    return 0


if __name__ == "__main__":
    sys.exit(main())
