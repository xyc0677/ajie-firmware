#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""开书耗时报告：从串口日志汇总各格式的开书分段耗时。
Open-time report: summarize the per-phase open time of each format from serial logs.

读固件里的这一行 / Reads:
  book: reader time open summary kind=K chapters=N pages=P source=A gloss=B layout=C meta=D total=E ms
  book: reader time open to first paint X ms (first push Y ms, mode=..)
kind 对应 book_kind()：0 TXT 1 EPUB 2 其它格式（MOBI / FB2 / HTML / MD / RTF / DOCX）等，以固件头文件为准。
用法 / Usage: python3 tools/open_time_report.py LOG [LOG ...]
"""
import re
import statistics
import sys

SUMMARY = re.compile(r"reader time open summary kind=(-?\d+) chapters=(\d+) pages=(\d+) source=(\d+) gloss=(\d+) layout=(\d+) meta=(\d+) total=(\d+) ms")
PAINT = re.compile(r"reader time open to first paint (\d+) ms")


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    rows, paints = [], []
    for p in sys.argv[1:]:
        with open(p, encoding="utf-8", errors="replace") as f:
            for line in f:
                m = SUMMARY.search(line)
                if m:
                    rows.append(tuple(int(x) for x in m.groups()))
                    continue
                m = PAINT.search(line)
                if m:
                    paints.append(int(m.group(1)))
    if not rows:
        print("没有找到 'reader time open summary' 行。固件需要是带这行日志的版本。")
        return 1
    print("kind  次数  解析/索引 source   词书 gloss   首章排版 layout   元数据 meta   合计 total   （ms，中位数）")
    for kind in sorted({r[0] for r in rows}):
        sel = [r for r in rows if r[0] == kind]
        med = lambda i: int(statistics.median(r[i] for r in sel))
        print(f"{kind:>4} {len(sel):>5} {med(3):>14} {med(4):>11} {med(5):>15} {med(6):>12} {med(7):>12}")
    if paints:
        print(f"点书到首页出现（open to first paint）：中位数 {int(statistics.median(paints))} ms，最大 {max(paints)} ms，共 {len(paints)} 次")
    return 0


if __name__ == "__main__":
    sys.exit(main())
