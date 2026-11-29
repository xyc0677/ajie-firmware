#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""
AJie 背单词：把 ECDICT（MIT，https://github.com/skywind3000/ECDICT）的 ecdict.csv 按考试标签
拆成设备用的 TSV 词书（单词\\t音标\\t释义\\t例句/备注），每本带 ECDICT 的 MIT 许可声明。

AJie words: split ECDICT's ecdict.csv (MIT) by exam tag into the device TSV word books
(word\\tphonetic\\tmeaning\\texample/note); each book carries ECDICT's MIT notice.

用法 / Usage:
    curl -L -o ecdict.csv https://raw.githubusercontent.com/skywind3000/ECDICT/master/ecdict.csv
    python3 tools/gen_word_books.py ecdict.csv build/ajie-words [--order freq|alpha] [--english]

TSV 格式 / TSV format（设备端解析规则同 main/ajie_words.c）:
    # 开头是注释；"# title: 名字" 给词书起名。/ '#' starts a comment; "# title: name" names the book.
    每行一个词，制表符分隔：单词、音标、释义、例句（后两列可省；只有两列时第二列是释义）。
    One word per line, tab separated: word, phonetic, meaning, example (optional; with two columns
    the second is the meaning). 释义里的换行写成两个字符 \\n。/ Line breaks inside a field are "\\n".
"""
from __future__ import annotations

import argparse
import csv
import re
import sys
from pathlib import Path

BOOKS = [
    # (标签 tag, 文件名 file, 书名 title)
    ("cet4", "cet4.tsv", "四级词汇"),
    ("cet6", "cet6.tsv", "六级词汇"),
    ("ky", "kaoyan.tsv", "考研词汇"),
    ("ielts", "ielts.tsv", "雅思词汇"),
    ("toefl", "toefl.tsv", "托福词汇"),
    ("gre", "gre.tsv", "GRE 词汇"),
    ("gk", "gaokao.tsv", "高考词汇"),
    ("zk", "zhongkao.tsv", "中考词汇"),
]

ECDICT_NOTICE = """ECDICT - https://github.com/skywind3000/ECDICT
MIT License

Copyright (c) 2025 Linwei

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE."""

MAX_LINES = 4      # 释义最多几行 / Meaning lines kept
MAX_MEAN = 220     # 释义最多字符 / Meaning characters kept
MAX_NOTE = 140


def clean_field(s: str) -> str:
    return s.replace("\t", " ").replace("\r", "").strip()


def clean_meaning(raw: str) -> str:
    # ECDICT 的换行是字面量 \n；去掉 [网络] 等网络释义行。/ ECDICT stores literal \n; drop [网络] web lines.
    # 再去掉 [计] [经] 这类专业领域行（全是领域行时保留第一行），同一行里重复的义项去重。
    # Also drop domain lines such as [计] [经] (keeping the first when all are), and dedupe items in a line.
    raw_lines = [clean_field(l) for l in raw.replace("\r", "").replace("\n", "\\n").split("\\n")]
    raw_lines = [l for l in raw_lines if l and not l.startswith("[网")]
    general = [l for l in raw_lines if not l.startswith("[")]
    lines = []
    for line in (general or raw_lines[:1]):
        m = re.match(r"^([a-z]+\.\s*)?(.*)$", line)
        pos, body = (m.group(1) or ""), m.group(2)
        items, seen = [], set()
        for it in re.split(r"\s*[,，;；]\s*", body):
            if it and it not in seen:
                seen.add(it)
                items.append(it)
        lines.append(pos + ", ".join(items))
        if len(lines) >= MAX_LINES:
            break
    out = "\\n".join(lines)[:MAX_MEAN]
    return out[:-1] if out.endswith("\\") else out  # 别截断半个 \n / Never cut a \n in half


def clean_note(raw: str) -> str:
    first = clean_field(raw.replace("\\n", "\n").split("\n")[0]) if raw else ""
    return first[:MAX_NOTE]


def clean_phonetic(raw: str) -> str:
    p = clean_field(raw)
    return p.strip("/[] ")


def rank(row: dict) -> tuple:
    def num(k):
        try:
            v = int(row.get(k) or 0)
        except ValueError:
            v = 0
        return v if v > 0 else 10**9
    return (num("frq"), num("bnc"), row["word"].lower())


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("csv", type=Path, help="ecdict.csv")
    ap.add_argument("out", type=Path, help="output directory")
    ap.add_argument("--order", choices=("freq", "alpha"), default="freq",
                    help="freq = 常用词在前（默认）/ common words first; alpha = 字母序 / alphabetical")
    ap.add_argument("--english", action="store_true", help="第四列放英文释义 / put the English definition in column 4")
    args = ap.parse_args()

    want = {tag for tag, _, _ in BOOKS}
    rows: dict[str, list[dict]] = {tag: [] for tag in want}
    with args.csv.open(newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            tags = set((row.get("tag") or "").split()) & want
            if not tags:
                continue
            word = clean_field(row["word"])
            mean = clean_meaning(row.get("translation") or "")
            if not word or not mean or len(word.encode()) > 60:
                continue
            for t in tags:
                rows[t].append(row)

    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "ECDICT-LICENSE.txt").write_text(ECDICT_NOTICE + "\n", encoding="utf-8")
    notice = "".join("# " + l + "\n" if l else "#\n" for l in ECDICT_NOTICE.splitlines())
    for tag, fname, title in BOOKS:
        lst = rows[tag]
        lst.sort(key=(rank if args.order == "freq" else (lambda r: r["word"].lower())))
        seen = set()
        lines = []
        for r in lst:
            w = clean_field(r["word"])
            if w.lower() in seen:
                continue
            seen.add(w.lower())
            note = clean_note(r.get("definition") or "") if args.english else ""
            cols = [w, clean_phonetic(r.get("phonetic") or ""), clean_meaning(r.get("translation") or "")]
            if note:
                cols.append(note)
            lines.append("\t".join(cols))
        head = (f"# title: {title}\n# source: ECDICT tag '{tag}', order {args.order}, {len(lines)} words\n"
                "# format: word<TAB>phonetic<TAB>meaning<TAB>example\n" + notice)
        path = args.out / fname
        path.write_text(head + "\n".join(lines) + "\n", encoding="utf-8")
        print(f"{path}: {len(lines)} words, {path.stat().st_size // 1024} KB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
