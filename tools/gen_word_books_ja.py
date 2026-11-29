#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""
AJie 背单词：生成 JLPT N5–N1 五本日语词书（单词\\t读音\\t释义\\t例句），设备格式同 tools/gen_word_books.py。

AJie words: build the five JLPT N5-N1 Japanese word books (word\\treading\\tmeaning\\texample) in the
same device TSV format as tools/gen_word_books.py.

数据来源 / Sources（许可见生成目录里的 ATTRIBUTION-ja.txt / licences in ATTRIBUTION-ja.txt）:
  * 词表、读音、英文释义：jamsinclair/open-anki-jlpt-decks（MIT），其数据源自 Jonathan Waller 的
    JLPT 词表 tanos.co.uk（CC BY）。/ Word list, readings and English glosses: open-anki-jlpt-decks (MIT),
    derived from Jonathan Waller's tanos.co.uk JLPT lists (CC BY).
  * 词性与例句：JMdict（EDRDG，CC BY-SA 4.0），经 scriptin/jmdict-simplified 的 examples 版 JSON；
    例句本身来自 Tatoeba / 田中コーパス（CC BY 2.0 FR）。/ Part of speech and examples: JMdict (EDRDG,
    CC BY-SA 4.0) via jmdict-simplified's examples JSON; the sentences are Tatoeba / Tanaka (CC BY 2.0 FR).
  词书文件整体按 CC BY-SA 4.0 发布（同许可只约束词书文件，不影响固件代码的 Apache-2.0）。
  The word book files as a whole are CC BY-SA 4.0 (ShareAlike binds the book files only, not the firmware).

  没有开源的日中释义可用，释义是英文，书名注明“英释”；不做机器翻译。
  No openly licensed Japanese-Chinese glosses were found, so meanings are English and titles say 英释.

用法 / Usage（版本钉死，可复现 / pinned versions, reproducible）:
    REF=1ad66734417aca9dbcca6b2d5ee440cb13ab3ba0
    for n in 1 2 3 4 5; do curl -L -o n$n.csv \\
      https://raw.githubusercontent.com/jamsinclair/open-anki-jlpt-decks/$REF/src/n$n.csv; done
    curl -L -o jm.tgz 'https://github.com/scriptin/jmdict-simplified/releases/download/3.6.2%2B20261123231529/jmdict-examples-eng-3.6.2%2B20261123231529.json.tgz'
    tar xzf jm.tgz
    python3 tools/gen_word_books_ja.py --decks . --jmdict jmdict-examples-eng-3.6.2.json build/ajie-words-ja

读音列 / Reading column: "かな romaji"（假名在前，空格后是平文式罗马字）；设备取空格前的假名做读音测验。
"kana romaji" (kana first, Hepburn romaji after a space); the device uses the kana before the space for quizzes.
"""
from __future__ import annotations

import argparse
import csv
import json
import re
import sys
from pathlib import Path

DECKS_REF = "1ad66734417aca9dbcca6b2d5ee440cb13ab3ba0"
LEVELS = [5, 4, 3, 2, 1]
MAX_MEAN = 220
MAX_NOTE = 300     # 字节，设备 note[360] / bytes; the device note is 360
MAX_EX_CHARS = 42  # 日文例句最多几个字 / longest Japanese example kept

ATTRIBUTION = """AJie 日语词书 / AJie Japanese word books (jlpt-n5.tsv ... jlpt-n1.tsv)
=========================================================================

许可 / Licence: Creative Commons Attribution-ShareAlike 4.0 International (CC BY-SA 4.0)
https://creativecommons.org/licenses/by-sa/4.0/
这些词书是下列数据的改编作品；转载或修改后再发布，须署名并以 CC BY-SA 4.0 发布。
These books are adaptations of the data below; redistribution of the books or derivatives must give
credit and stay under CC BY-SA 4.0. This applies to the word book files only, not to the AJie firmware.

1. JMdict（词性、例句关联）/ JMdict (part of speech, example links)
   Copyright (C) Electronic Dictionary Research and Development Group (EDRDG).
   https://www.edrdg.org/edrdg/licence.html  —  CC BY-SA 4.0
   取自 scriptin/jmdict-simplified（数据同为 CC BY-SA 4.0）{jm_version}
   https://github.com/scriptin/jmdict-simplified

2. 例句 / Example sentences: Tatoeba Project (Tanaka Corpus), https://tatoeba.org
   CC BY 2.0 FR — https://creativecommons.org/licenses/by/2.0/fr/

3. JLPT 词表、读音、英文释义 / JLPT word lists, readings, English glosses:
   Jonathan Waller, JLPT Resources, http://www.tanos.co.uk/jlpt/  —  CC BY
   （原站声明 / site notice: everything on the site not for sale is licensed Creative Commons "BY"）
   经 open-anki-jlpt-decks 整理（commit {decks_ref}）:
   https://github.com/jamsinclair/open-anki-jlpt-decks

   MIT License

   Copyright (c) 2020 Jamie Sinclair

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
   SOFTWARE.

改动 / Changes: 合并成每级一本 TSV，加罗马字、JMdict 词性缩写和一条例句，常用词（JMdict common）排前，
释义截短。/ Merged into one TSV per level, added romaji, JMdict part-of-speech abbreviations and one
example, common (JMdict) words first, glosses shortened. Generated by tools/gen_word_books_ja.py.
"""

HEAD_NOTICE = [
    "Licence: CC BY-SA 4.0 (https://creativecommons.org/licenses/by-sa/4.0/)",
    "Sources: JLPT lists (c) Jonathan Waller, tanos.co.uk, CC BY; open-anki-jlpt-decks (MIT);",
    "JMdict (c) EDRDG, CC BY-SA 4.0; examples from Tatoeba, CC BY 2.0 FR.",
    "See ATTRIBUTION-ja.txt for full notices.",
]

# ---- 罗马字（平文式）/ Romaji (Hepburn) ----

_KANA = {
    "あ": "a", "い": "i", "う": "u", "え": "e", "お": "o",
    "か": "ka", "き": "ki", "く": "ku", "け": "ke", "こ": "ko", "が": "ga", "ぎ": "gi", "ぐ": "gu", "げ": "ge", "ご": "go",
    "さ": "sa", "し": "shi", "す": "su", "せ": "se", "そ": "so", "ざ": "za", "じ": "ji", "ず": "zu", "ぜ": "ze", "ぞ": "zo",
    "た": "ta", "ち": "chi", "つ": "tsu", "て": "te", "と": "to", "だ": "da", "ぢ": "ji", "づ": "zu", "で": "de", "ど": "do",
    "な": "na", "に": "ni", "ぬ": "nu", "ね": "ne", "の": "no",
    "は": "ha", "ひ": "hi", "ふ": "fu", "へ": "he", "ほ": "ho", "ば": "ba", "び": "bi", "ぶ": "bu", "べ": "be", "ぼ": "bo",
    "ぱ": "pa", "ぴ": "pi", "ぷ": "pu", "ぺ": "pe", "ぽ": "po",
    "ま": "ma", "み": "mi", "む": "mu", "め": "me", "も": "mo", "や": "ya", "ゆ": "yu", "よ": "yo",
    "ら": "ra", "り": "ri", "る": "ru", "れ": "re", "ろ": "ro", "わ": "wa", "ゐ": "i", "ゑ": "e", "を": "o", "ん": "n",
    "ぁ": "a", "ぃ": "i", "ぅ": "u", "ぇ": "e", "ぉ": "o", "ゃ": "ya", "ゅ": "yu", "ょ": "yo", "ゎ": "wa", "ゔ": "vu",
}
_SMALL_Y = {"ゃ": "a", "ゅ": "u", "ょ": "o"}
_SMALL_V = {"ぁ": "a", "ぃ": "i", "ぅ": "u", "ぇ": "e", "ぉ": "o"}


def kata_to_hira(s: str) -> str:
    return "".join(chr(ord(c) - 0x60) if "ァ" <= c <= "ヶ" else c for c in s)


def romaji(kana: str) -> str:
    s = kata_to_hira(kana)
    out: list[str] = []
    i = 0
    gem = False
    while i < len(s):
        c = s[i]
        nxt = s[i + 1] if i + 1 < len(s) else ""
        if c == "っ":
            gem = True
            i += 1
            continue
        if c == "ー":
            m = re.search(r"[aeiou](?!.*[aeiou])", "".join(out))
            out.append(m.group(0) if m else "-")
            i += 1
            continue
        r = None
        if c in _KANA:
            r = _KANA[c]
            if nxt in _SMALL_Y and c not in "ゃゅょ" and r.endswith("i") and len(r) >= 2:
                base = r[:-1]
                r = (base if base in ("sh", "ch", "j") else base + "y") + _SMALL_Y[nxt]
                i += 1
            elif nxt in _SMALL_V and c not in _SMALL_V:
                # ファ、ティ、ウェ 这类外来音。/ Loanword sounds such as fa, ti, we.
                base = {"う": "w", "ゔ": "v", "て": "t", "で": "d", "と": "t", "ど": "d", "し": "sh", "じ": "j", "ち": "ch",
                        "つ": "ts"}.get(c, r[:-1] if len(r) > 1 else r)
                r = base + _SMALL_V[nxt]
                i += 1
        elif c.isascii():
            r = c.lower()
        else:
            r = ""  # 不认识的符号丢掉 / Unknown symbols are dropped
        if gem and r:
            out.append("t" if r.startswith("ch") else r[0])
        gem = False
        if c == "ん" and nxt and (kata_to_hira(nxt)[:1] in "あいうえおやゆよ"):
            r = "n'"
        out.append(r)
        i += 1
    return "".join(out)


# ---- JMdict ----

_POS = [
    ("n", "n."), ("pn", "pron."), ("v1", "v."), ("v5", "v."), ("vk", "v."), ("vs-i", "v."), ("vs-s", "v."), ("vz", "v."),
    ("vs", "vs."), ("adj-i", "adj."), ("adj-ix", "adj."), ("adj-na", "adj-na."), ("adj-no", ""), ("adj-pn", "adj."),
    ("adv", "adv."), ("int", "int."), ("conj", "conj."), ("prt", "prt."), ("ctr", "ctr."), ("suf", "suf."), ("pref", "pref."),
    ("exp", "exp."), ("aux-v", "aux."), ("aux", "aux."), ("num", "num."), ("cop", "cop."),
]


def pos_abbr(tags: list[str]) -> str:
    out: list[str] = []
    for t in tags:
        for key, ab in _POS:
            if t == key or (key in ("v5", "v1") and t.startswith(key)):
                if ab and ab not in out:
                    out.append(ab)
                break
    return " ".join(out[:2])


def load_jmdict(path: Path) -> dict:
    data = json.loads(path.read_text(encoding="utf-8"))
    idx: dict[tuple[str, str], dict] = {}
    for w in data["words"]:
        kanji = [k["text"] for k in w["kanji"]]
        for k in w["kana"]:
            applies = k.get("appliesToKanji") or ["*"]
            forms = kanji if "*" in applies else [x for x in kanji if x in applies]
            keys = [(f, kata_to_hira(k["text"])) for f in forms] + [(k["text"], kata_to_hira(k["text"]))]
            for f, r in keys:
                idx.setdefault((f, r), w)
                idx.setdefault((halfwidth(f), r), w)
    return {"idx": idx, "version": data.get("version", ""), "date": data.get("dictDate", "")}


def entry_common(w: dict) -> bool:
    return any(x.get("common") for x in w["kanji"] + w["kana"])


def pick_example(w: dict) -> str:
    for s in w["sense"]:
        for ex in s.get("examples") or []:
            jp = next((x["text"] for x in ex["sentences"] if x["lang"] == "jpn"), "")
            en = next((x["text"] for x in ex["sentences"] if x["lang"] == "eng"), "")
            if not jp or len(jp) > MAX_EX_CHARS:
                continue
            note = clean(jp) + ("\\n" + clean(en) if en else "")
            if len(note.encode()) > MAX_NOTE:
                note = clean(jp)
            return note
    return ""


# ---- 词表 / Decks ----


def halfwidth(s: str) -> str:
    # 全角英数和标点转半角（内置字库没有全角英数），～ 保留。/ Full-width ASCII to half-width, keeping ～.
    return "".join(chr(ord(c) - 0xFEE0) if "！" <= c <= "｝" else c for c in s).replace("\u3000", " ")


def clean(s: str) -> str:
    s = halfwidth(s)
    return re.sub(r"\s+", " ", s.replace("\t", " ").replace("\r", "").replace("\n", " ")).strip()


def clean_meaning(raw: str) -> str:
    items, seen = [], set()
    for it in re.split(r"\s*[,;]\s*", clean(raw)):
        if it and it.lower() not in seen:
            seen.add(it.lower())
            items.append(it)
    out = ", ".join(items)
    if len(out) > MAX_MEAN:
        out = out[:MAX_MEAN].rsplit(",", 1)[0]
    return out


def first_form(s: str) -> str:
    # “会う; 逢う”这类多写法只取第一个。/ Keep the first of several spellings.
    return clean(re.split(r"[;；、]", s)[0])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--decks", type=Path, required=True, help="含 n1.csv…n5.csv 的目录 / directory with n1..n5.csv")
    ap.add_argument("--jmdict", type=Path, required=True, help="jmdict-examples-eng-*.json")
    ap.add_argument("out", type=Path)
    args = ap.parse_args()

    jm = load_jmdict(args.jmdict)
    idx = jm["idx"]
    args.out.mkdir(parents=True, exist_ok=True)
    jm_version = f"(jmdict-simplified {jm['version']}, JMdict {jm['date']})"
    (args.out / "ATTRIBUTION-ja.txt").write_text(
        ATTRIBUTION.format(jm_version=jm_version, decks_ref=DECKS_REF), encoding="utf-8")
    for n in LEVELS:
        with (args.decks / f"n{n}.csv").open(newline="", encoding="utf-8") as f:
            rows = list(csv.DictReader(f))
        items = []
        seen = set()
        stats = {"jm": 0, "ex": 0}
        for order, r in enumerate(rows):
            reading = first_form(r["reading"]).replace(" ", "")
            word = first_form(r["expression"]) or reading
            mean = clean_meaning(r["meaning"])
            if not word or not reading or not mean or len(word.encode()) > 60:
                continue
            key = (word, kata_to_hira(reading))
            if key in seen:
                continue
            seen.add(key)
            w = idx.get(key)
            pos, note, common = "", "", False
            if w:
                stats["jm"] += 1
                pos = pos_abbr(w["sense"][0]["partOfSpeech"]) if w["sense"] else ""
                note = pick_example(w)
                common = entry_common(w)
                stats["ex"] += bool(note)
            phon = reading + " " + romaji(reading)
            cols = [word, phon, (pos + " " + mean).strip() if pos else mean]
            if note:
                cols.append(note)
            items.append((not common, order, "\t".join(cols)))
        items.sort()
        title = f"JLPT N{n}（英释）"
        head = (f"# title: {title}\n# lang: ja\n"
                f"# source: open-anki-jlpt-decks n{n}.csv @ {DECKS_REF[:12]}, JMdict {jm['date']}, {len(items)} words\n"
                "# format: word<TAB>kana romaji<TAB>meaning (English)<TAB>example\n"
                + "".join(f"# {l}\n" for l in HEAD_NOTICE))
        path = args.out / f"jlpt-n{n}.tsv"
        path.write_text(head + "\n".join(x[2] for x in items) + "\n", encoding="utf-8")
        print(f"{path}: {len(items)} words ({stats['jm']} in JMdict, {stats['ex']} with examples), "
              f"{path.stat().st_size} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
