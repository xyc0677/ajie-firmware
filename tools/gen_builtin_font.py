#!/usr/bin/env python3
"""Scan UI strings and subset ChillDuanSans VF into main/assets/builtin.ttf.

AJie：输出不再编进程序；构建时 tools/mk_assets.py 把它打进资源镜像 build/ajie-assets.bin，写到 flash 的
assets 分区（0x290000 = 2.56 MB）。字体变大只受资源分区限制，不再挤占 4 MB 的程序槽。
AJie: the output is no longer compiled into the app; at build time tools/mk_assets.py packs it into the assets
image build/ajie-assets.bin for the flash assets partition (0x290000 = 2.56 MB). Font growth is bounded by that
partition, not by the 4 MB app slot.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CHARSET = ROOT / "main/font/charset.txt"
OUT = ROOT / "main/assets/builtin.ttf"
SCAN_DIRS = [
    ROOT / "main",  # AJie：整个 main（含根目录的农历、天气等）/ AJie: all of main, including root modules
    ROOT / "main/ui",
    ROOT / "main/app",
    ROOT / "main/apps",
    ROOT / "main/book",
    ROOT / "main/factory",
    ROOT / "main/assets",
    ROOT / "main/app_main.c",
    ROOT / "main/display.c",
    ROOT / "main/sleep.c",
    ROOT / "main/settings.c",
    ROOT / "components/sy7636a",
    ROOT / "components/sc7a20h",
    ROOT / "components/read_pico",
    ROOT / "components/read_pico_pmu",
]
TEXT_SUFFIXES = {".md", ".txt"}
# 阅读正文补齐后 VF 子集会超过旧的 400KB；标题还要 wght=700，不能实例化成 Regular。
MAX_BYTES = 700 * 1024
# AJie：补齐 GB2312 一级常用字后只能用固定字重，上限放宽。/ AJie: with GB2312 level-1 Hanzi only a static instance fits; raise the cap.
# AJie 0.8：字体移到 assets 分区（2.56 MB），放宽到 2400 KB。/ AJie 0.8: the font lives in the 2.56 MB assets partition; cap at 2400 KB.
STATIC_MAX_BYTES = 2400 * 1024
STATIC_WGHT = 600
STRING_RE = re.compile(r'"(?:\\.|[^"\\])*"')


def gb2312_level1() -> str:
    # AJie：书名、作者等任意文字也要能显示，补齐 3755 个一级常用汉字。
    # AJie: book titles and authors need arbitrary text; include the 3755 level-1 Hanzi.
    out = []
    for hi in range(0xB0, 0xD8):
        for lo in range(0xA1, 0xFF):
            if hi == 0xD7 and lo > 0xF9:
                continue
            out.append(bytes([hi, lo]).decode("gb2312"))
    return "".join(out)


def gb2312_level2_and_symbols() -> str:
    # AJie 0.8：字体移出程序区后放得下 GB2312 二级字（3008 字，生僻字、人名地名、诗词用字）和
    # 符号区（标点、希腊/俄文字母、数学符号、制表符、日文假名行）。
    # AJie 0.8: with the font out of the app partition, add GB2312 level 2 (3008 Hanzi for rarer
    # characters, names and poetry) and the symbol rows (punctuation, Greek/Cyrillic, math, box drawing).
    out = []
    rows = list(range(0xA1, 0xAA)) + list(range(0xD8, 0xF8))
    for hi in rows:
        for lo in range(0xA1, 0xFF):
            try:
                out.append(bytes([hi, lo]).decode("gb2312"))
            except UnicodeDecodeError:
                continue
    return "".join(out)


def extra_symbols() -> str:
    # 公式、货币、单位等常用符号。/ Common formula, currency and unit symbols.
    return ("¥÷±×·—…−′″℃Ω∠⊥∥∞≠≈≤≥⇌⇒⇔↑↓←→√∑∫∁⟨⟩αβγδεζηθικλμνξοπρστυφχψω"
            "ΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡΣΤΥΦΧΨΩ€£¢°‰№①②③④⑤⑥⑦⑧⑨⑩")


def jlpt_kanji() -> str:
    # 背单词 JLPT N5–N3 词书里用到的汉字（含日式写法），有生成好的词书就收进来。
    # Kanji used by the JLPT N5–N3 word books (including Japanese forms), when the generated books exist.
    out = []
    base = ROOT / "build/ajie-words-ja"
    for name in ("jlpt-n5.tsv", "jlpt-n4.tsv", "jlpt-n3.tsv"):
        path = base / name
        if not path.is_file():
            continue
        for line in path.read_text(encoding="utf-8").splitlines():
            if line.startswith("#"):
                continue
            word = line.split("\t", 1)[0]
            out.extend(ch for ch in word if "\u4e00" <= ch <= "\u9fff")
    return "".join(out)


def japanese_kana() -> str:
    # AJie：背单词日语词书要显示假名：平假名、片假名（含浊点组合符）、片假名音扩展、长音和常用日文符号。
    # 日文汉字里 GB2312 以外的字（込、働、峠 等）不进内置字库，靠 TF 卡上的阅读字体显示。
    # AJie: Japanese word books need kana: hiragana, katakana (with sound marks), katakana phonetic
    # extensions, the long-vowel mark and common Japanese punctuation. Kanji outside GB2312 (込, 働, 峠 ...)
    # stay out of the built-in font and come from the reading font on the TF card.
    ranges = [(0x3041, 0x3096), (0x3099, 0x309F), (0x30A0, 0x30FF), (0x31F0, 0x31FF)]
    out = [chr(c) for a, b in ranges for c in range(a, b + 1)]
    return "".join(out) + "々〆〇〜～・「」『』。、"


def ascii_printable() -> str:
    return "".join(chr(i) for i in range(0x20, 0x7F))


def load_preset(path: Path) -> str:
    chars: list[str] = []
    if not path.is_file():
        return ""
    for line in path.read_text(encoding="utf-8").splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        chars.append(s)
    return "".join(chars)


def unescape(literal: str) -> str:
    body = literal[1:-1]
    return (
        body.replace("\\\\", "\0")
        .replace("\\n", "\n")
        .replace("\\t", "\t")
        .replace("\\\"", '"')
        .replace("\0", "\\")
    )


def scan_sources() -> str:
    texts: list[str] = []
    files: list[Path] = []
    for item in SCAN_DIRS:
        if item.is_file():
            files.append(item)
        elif item.is_dir():
            files.extend(item.rglob("*.c"))
            files.extend(item.rglob("*.h"))
            files.extend(item.rglob("*.md"))
            files.extend(item.rglob("*.txt"))
    for path in files:
        data = path.read_text(encoding="utf-8", errors="ignore")
        if path.suffix in TEXT_SUFFIXES:
            texts.append(data)
            continue
        for match in STRING_RE.finditer(data):
            texts.append(unescape(match.group(0)))
    return "".join(texts)


def unique_text(*parts: str) -> str:
    seen: set[str] = set()
    out: list[str] = []
    for part in parts:
        for ch in part:
            if ch in seen or ch in "\n\r\t":
                continue
            seen.add(ch)
            out.append(ch)
    return "".join(sorted(out, key=lambda c: ord(c)))


def rename_subset(font) -> None:
    # 子集属于修改版，使用自有字体名并保留原版权和 OFL 元数据。
    # Subsets are modified versions: use our own family name and retain copyright and OFL metadata.
    names = {1: "Read Pico UI", 3: "Read Pico UI 1.0", 4: "Read Pico UI", 6: "ReadPicoUI",
             16: "Read Pico UI", 18: "Read Pico UI", 21: "Read Pico UI", 25: "ReadPicoUI"}
    for record in list(font["name"].names):
        if record.nameID in names:
            font["name"].setName(names[record.nameID], record.nameID, record.platformID, record.platEncID, record.langID)
    if "fvar" in font:
        for instance in font["fvar"].instances:
            name_id = instance.postscriptNameID
            if name_id == 0xffff:
                continue
            for record in list(font["name"].names):
                if record.nameID == name_id:
                    value = re.sub(r"[^A-Za-z0-9-]", "", record.toUnicode().replace("ChillDuanSans", "ReadPicoUI"))
                    font["name"].setName(value, name_id, record.platformID, record.platEncID, record.langID)


def _subset_into(font, options, text: str, extra: str) -> None:
    # extra（假名）只加 cmap 里的字形，不做 GSUB 闭包：竖排、半角、比例宽等替代字形设备用不上
    # （stb_truetype 不跑 OpenType 排版），闭包会让假名体积翻三倍。原有字符的字形集合与以前完全一样。
    # extra (kana) adds only the cmap glyphs without GSUB closure: vertical, half/proportional-width
    # alternates are unreachable on the device (stb_truetype does no OpenType layout) and would triple
    # the kana cost. The glyph set for the existing characters is exactly as before.
    import io
    from fontTools.subset import Subsetter
    from fontTools.ttLib import TTFont

    if not extra:
        subsetter = Subsetter(options=options)
        subsetter.populate(text=text)
        subsetter.subset(font)
        return
    buf = io.BytesIO()
    font.save(buf)
    buf.seek(0)
    probe = TTFont(buf)
    first = Subsetter(options=options)
    first.populate(text=text)
    first.subset(probe)
    keep = probe.getGlyphOrder()
    base_cps = set(probe.getBestCmap())
    probe.close()
    options.layout_closure = False
    subsetter = Subsetter(options=options)
    subsetter.populate(glyphs=keep, text=text + extra)
    subsetter.subset(font)
    # 按字形补回来的 cmap 码位（全角兼容字等）去掉，只留请求的字。/ Drop cmap code points pulled in via glyphs.
    want = base_cps | {ord(ch) for ch in extra}
    tables = []
    for table in font["cmap"].tables:
        if not hasattr(table, "cmap"):
            continue
        table.cmap = {cp: g for cp, g in table.cmap.items() if cp in want}
        # 全在 BMP 时 format 12 多余。/ Format 12 is redundant when everything is in the BMP.
        if table.format == 12 and all(cp < 0x10000 for cp in table.cmap):
            continue
        tables.append(table)
    font["cmap"].tables = tables


def subset_variable(src: Path, text: str, dest: Path, extra: str = "") -> int:
    from fontTools.subset import Options
    from fontTools.ttLib import TTFont

    font = TTFont(src)
    options = Options()
    options.layout_features = ["*"]
    options.notdef_outline = True
    options.recommended_glyphs = True
    options.name_IDs = ["*"]
    options.name_legacy = True
    options.glyph_names = False
    options.ignore_missing_glyphs = True
    _subset_into(font, options, text, extra)
    rename_subset(font)
    dest.parent.mkdir(parents=True, exist_ok=True)
    font.save(dest)
    font.close()
    return dest.stat().st_size


def subset_regular(src: Path, text: str, dest: Path, extra: str = "") -> int:
    from fontTools.subset import Options
    from fontTools.ttLib import TTFont
    from fontTools.varLib.instancer import instantiateVariableFont

    vf = TTFont(src)
    if "fvar" in vf:
        inst = instantiateVariableFont(vf, {"wght": STATIC_WGHT}, inplace=False)
        vf.close()
        vf = inst
    options = Options()
    options.layout_features = ["*"]
    options.notdef_outline = True
    options.recommended_glyphs = True
    options.ignore_missing_glyphs = True
    _subset_into(vf, options, text, extra)
    rename_subset(vf)
    dest.parent.mkdir(parents=True, exist_ok=True)
    vf.save(dest)
    vf.close()
    return dest.stat().st_size


def default_src() -> Path:
    for path in (
        ROOT / "sdcard/fonts/ChillDuanSansVF.ttf",
        ROOT / "ChillDuanSansVF.ttf",
        ROOT / "tools/fonts/ChillDuanSansVF.ttf",
    ):
        if path.is_file():
            return path
    return ROOT / "ChillDuanSansVF.ttf"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--src", type=Path, default=default_src())
    parser.add_argument("--out", type=Path, default=OUT)
    args = parser.parse_args()
    if not args.src.is_file():
        print(f"missing source font: {args.src}", file=sys.stderr)
        return 1

    text = unique_text(ascii_printable(), load_preset(CHARSET), scan_sources(), gb2312_level1(),
                       gb2312_level2_and_symbols(), extra_symbols(), jlpt_kanji())
    extra = "".join(ch for ch in unique_text(japanese_kana()) if ch not in text)
    cjk = sum(1 for ch in text if "\u4e00" <= ch <= "\u9fff")
    print(f"charset {len(text)} chars ({cjk} CJK) + {len(extra)} kana/Japanese marks")

    size = subset_variable(args.src, text, args.out, extra)
    mode = "VF"
    if size > MAX_BYTES:
        print(f"VF subset {size} bytes > {MAX_BYTES}, instantiate wght={STATIC_WGHT}")
        size = subset_regular(args.src, text, args.out, extra)
        mode = "Regular"
    print(f"wrote {args.out} ({size} bytes, {mode})")
    if size > (STATIC_MAX_BYTES if mode == "Regular" else MAX_BYTES):
        print("subset still too large", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
