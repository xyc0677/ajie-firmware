#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""
AJie 诗词：从 chinese-poetry（MIT，https://github.com/chinese-poetry/chinese-poetry）生成设备用的诗词选集 TSV。
繁体语料用 OpenCC（pip install opencc-python-reimplemented）转简体。选集：唐诗三百首、宋词三百首、千家诗，
以及 tools/ajie_study_data/poems_school.txt 列出的中小学必背篇目（按作者 + 首句片段在全唐诗、全宋诗、全宋词、
诗经、楚辞、曹操诗集、元曲、古文观止里查原文）。

AJie poems: build the device anthology TSVs from chinese-poetry (MIT). Traditional texts go through OpenCC (t2s).
Anthologies: 300 Tang poems, 300 Song ci, the Thousand Poets, plus the school must-recite lists in
tools/ajie_study_data/poems_school.txt (looked up by author and first-line fragment across the Tang, Song poem,
Song ci, Shijing, Chuci, Cao Cao, Yuan qu and Guwen Guanzhi corpora).

用法 / Usage（语料目录结构见 README 里的下载命令 / corpus layout as downloaded):
    python3 -I tools/gen_ajie_poems.py <corpus-dir> build/ajie-data-study/study/poems
    corpus-dir/ts300.json  qjs.json  sc300.json  tang/*.json  song/*.json  ci/*.json
               misc/shijing.json chuci.json caocao.json yuanqu.json guwen.json

TSV 格式 / TSV format（设备端解析见 main/apps/app_ajie_poems.c）:
    # title: 选集名 / anthology name
    标题\\t作者\\t朝代\\t体裁\\t第一句|第二句|…   / title, author, dynasty, form, lines joined by '|'
"""
from __future__ import annotations

import glob
import json
import re
import sys
from pathlib import Path

from opencc import OpenCC

CC = OpenCC("t2s")
HERE = Path(__file__).resolve().parent
PUNCT = re.compile(r"[\s，。！？；：、“”‘’「」『』（）()《》〈〉…—·,.!?;:'\"\[\]【】]")
NOTE = re.compile(r"（[^）]*）|\([^)]*\)|\[[^\]]*\]|［[^］]*］|【[^】]*】")


def s(t: str) -> str:
    return CC.convert(t or "")


def norm(t: str) -> str:
    return PUNCT.sub("", t)


def clean_author(a: str) -> str:
    a = s(a or "").strip()
    a = re.sub(r"^（[^）]*）", "", a)
    a = re.sub(r"^[^：:]*[：:]", "", a)
    a = re.sub(r"^(先秦|两汉|魏晋|西晋|东晋|南北朝|隋|唐|五代|宋|元|明|清)[·・]", "", a.strip())
    # 语料里的别名换成通行署名。/ Corpus aliases become the usual names.
    return {"后主煜": "李煜", "卢梅坡": "卢钺"}.get(a, a)


def clean_line(t: str) -> str:
    t = NOTE.sub("", s(t)).replace("|", "").replace("\t", " ").strip()
    # 语料异体字换成课本用字。/ Corpus variants become textbook forms.
    for a, b in (("邨", "村"), ("燎沈香", "燎沉香")):
        t = t.replace(a, b)
    return t.replace(" ", "")


def split_lines(paras: list[str]) -> list[str]:
    """长段落按句末标点再切；诗的一联保持一行。/ Split long paragraphs at sentence ends; a couplet stays one line."""
    out: list[str] = []
    for p in paras:
        p = clean_line(p)
        if not p:
            continue
        if len(p) <= 36:
            out.append(p)
            continue
        cur = ""
        for i, ch in enumerate(p):
            cur += ch
            nxt = p[i + 1] if i + 1 < len(p) else ""
            if ch in "。！？；" and nxt not in "”’」』":
                out.append(cur)
                cur = ""
            elif ch in "”’」』" and len(cur) > 1 and cur[-2] in "。！？":
                out.append(cur)
                cur = ""
        if cur:
            out.append(cur)
    return out


def form_of(lines: list[str]) -> str:
    """整齐的五言 / 七言绝句、律诗给体裁名。/ Name regular 5/7-character quatrains and regulated verse."""
    if not lines or any(not re.fullmatch(r"[^，。]+，[^，。]+[。？！]", l) for l in lines):
        return ""
    halves = {len(h) for l in lines for h in re.split(r"[，。？！]", l) if h}
    if len(halves) != 1 or halves.pop() not in (5, 7):
        return ""
    n = len(norm(lines[0])) // 2
    kind = "五言" if n == 5 else "七言"
    if len(lines) == 2:
        return kind + "绝句"
    if len(lines) == 4:
        return kind + "律诗"
    return ""


def expand(e: dict):
    """组诗（段落里套 subchapter）拆成“标题·其一”几首。/ Split nested poem cycles into "title·其一" entries."""
    base = e["chapter"] + ("·" + e["subchapter"] if e.get("subchapter") else "")
    if any(isinstance(p, dict) for p in e["paragraphs"]):
        for p in e["paragraphs"]:
            if isinstance(p, dict):
                yield base + "·" + (p.get("subchapter") or ""), p.get("paragraphs", [])
    else:
        yield base, e["paragraphs"]


class Poem:
    __slots__ = ("title", "author", "dynasty", "paras", "flat", "rank")

    def __init__(self, title, author, dynasty, paras, rank):
        self.title = s(title).strip()
        self.author = clean_author(author)
        self.dynasty = dynasty
        self.paras = [p for p in paras if p and p.strip()]
        self.flat = [norm(s(p)) for p in self.paras]
        self.rank = rank


def load_corpus(d: Path) -> list[Poem]:
    poems: list[Poem] = []

    def j(p):
        return json.load(open(p, encoding="utf-8"))

    # 选本在前（版本更接近课本），全集在后。/ Curated anthologies first (closer to textbook versions), full corpora after.
    for typ in j(d / "ts300.json")["content"]:
        for e in typ["content"]:
            for t, paras in expand(e):
                poems.append(Poem(t, e["author"], "唐", paras, 0))
    for typ in j(d / "qjs.json")["content"]:
        for e in typ["content"]:
            a = e.get("author", "")
            for t, paras in expand(e):
                poems.append(Poem(t, a, "宋" if "宋" in a else "唐", paras, 0))
    for e in j(d / "sc300.json"):
        poems.append(Poem(e["rhythmic"], e["author"], "宋", e["paragraphs"], 0))
    for e in j(d / "misc/shijing.json"):
        poems.append(Poem(e["title"], "诗经", "先秦", e["content"], 1))
    for e in j(d / "misc/chuci.json"):
        poems.append(Poem(e["title"], e.get("author", "屈原"), "先秦", e["content"], 1))
    for e in j(d / "misc/caocao.json"):
        poems.append(Poem(e["title"], "曹操", "汉", e["paragraphs"], 1))
    for vol in j(d / "misc/guwen.json")["content"]:
        for e in vol["content"]:
            a = e.get("author", "") or ""
            m = re.match(r"\s*([^：:]+)[：:]", a)
            dyn = s(m.group(1)).strip() if m else ""
            poems.append(Poem(e["chapter"], a, dyn, e["paragraphs"], 1))
    for p in sorted(glob.glob(str(d / "tang/*.json"))):
        for e in j(p):
            poems.append(Poem(e.get("title", ""), e.get("author", ""), "唐", e.get("paragraphs", []), 2))
    for p in sorted(glob.glob(str(d / "ci/*.json"))):
        for e in j(p):
            poems.append(Poem(e.get("rhythmic", ""), e.get("author", ""), "宋", e.get("paragraphs", []), 2))
    for p in sorted(glob.glob(str(d / "song/*.json"))):
        for e in j(p):
            poems.append(Poem(e.get("title", ""), e.get("author", ""), "宋", e.get("paragraphs", []), 3))
    for line in open(d / "misc/yuanqu.json", encoding="utf-8"):
        line = line.strip().rstrip(",")
        if not line.startswith("{"):
            continue
        try:
            e = json.loads(line)
        except ValueError:
            continue
        poems.append(Poem(e.get("title", ""), e.get("author", ""), "元", e.get("paragraphs", []), 2))
    return poems


def find(poems: list[Poem], by_author: dict, author: str, frag: str):
    f = norm(frag)
    cands = by_author.get(author, []) if author not in ("佚名",) else poems
    best = None
    for p in cands:
        for i, fl in enumerate(p.flat):
            if f in fl:
                key = (p.rank, len(p.paras))
                if best is None or key < best[0]:
                    best = (key, p, i)
                break
    return best


def row(title, author, dynasty, lines, form=None) -> str:
    form = form_of(lines) if form is None else form
    return "\t".join([title, author, dynasty, form, "|".join(lines)])


def write(out: Path, file: str, name: str, rows: list[str]) -> None:
    out.mkdir(parents=True, exist_ok=True)
    head = [f"# title: {name}", "# source: chinese-poetry (MIT, https://github.com/chinese-poetry/chinese-poetry) · OpenCC t2s",
            "# 标题\t作者\t朝代\t体裁\t诗句（| 分隔）"]
    (out / file).write_text("\n".join(head + rows) + "\n", encoding="utf-8")
    print(f"{file}: {len(rows)} poems, {(out / file).stat().st_size // 1024} KB")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    corpus, out = Path(sys.argv[1]), Path(sys.argv[2])
    poems = load_corpus(corpus)
    by_author: dict[str, list[Poem]] = {}
    for p in poems:
        by_author.setdefault(p.author, []).append(p)
    print(f"corpus: {len(poems)} poems")

    # 必背清单 / School lists
    sections: list[tuple[str, str, list[str]]] = []
    missing = []
    seen: set = set()
    for raw in open(HERE / "ajie_study_data/poems_school.txt", encoding="utf-8"):
        raw = raw.strip()
        if not raw or raw.startswith("#"):
            continue
        if raw.startswith("["):
            f, n = raw.strip("[]").split("|")
            sections.append((f, n, []))
            seen = set()
            continue
        parts = raw.split("|")
        author, title, frag = parts[0], parts[1], parts[2]
        count = int(parts[3]) if len(parts) > 3 else 0
        if (author, title) in seen:
            continue
        hit = find(poems, by_author, author, frag)
        if not hit:
            missing.append(f"{sections[-1][1]}: {author}《{title}》")
            continue
        _, p, i = hit
        paras = p.paras[i:i + count] if count else (p.paras[i:] if i else p.paras)
        lines = split_lines(paras)
        if not lines:
            missing.append(f"{sections[-1][1]}: {author}《{title}》(empty)")
            continue
        seen.add((author, title))
        show_author = "《诗经》" if author == "诗经" else (p.author or author)
        sections[-1][2].append(row(title, show_author, p.dynasty, lines))
    for f, n, rows in sections:
        write(out, f, n, rows)

    # 三本选集 / The three anthologies
    def j(name):
        return json.load(open(corpus / name, encoding="utf-8"))

    rows = []
    for typ in j("ts300.json")["content"]:
        for e in typ["content"]:
            for t, paras in expand(e):
                rows.append(row(s(t), clean_author(e["author"]), "唐", split_lines(paras), s(typ["type"])))
    write(out, "tang300.tsv", "唐诗三百首", rows)
    rows = []
    for e in j("sc300.json"):
        rows.append(row(s(e["rhythmic"]), clean_author(e["author"]), "宋", split_lines(e["paragraphs"]), "词"))
    write(out, "song300.tsv", "宋词三百首", rows)
    rows = []
    for typ in j("qjs.json")["content"]:
        for e in typ["content"]:
            a = e.get("author", "")
            for t, paras in expand(e):
                rows.append(row(s(t), clean_author(a), "宋" if "宋" in a else "唐", split_lines(paras), s(typ["type"])))
    write(out, "qianjia.tsv", "千家诗", rows)

    lic = (HERE.parent / "tools/ajie_study_data/LICENSE.chinese-poetry")
    if lic.exists():
        (out / "LICENSE.chinese-poetry.txt").write_text(lic.read_text(encoding="utf-8"), encoding="utf-8")
    if missing:
        print("not found in corpus (skipped):")
        for m in missing:
            print("  " + m)
    return 0


if __name__ == "__main__":
    sys.exit(main())
