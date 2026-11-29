#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""第二批原创测试样本：带 NCX 目录与脚注链接的 MOBI、KF8（骨架/片段/NCX）、HUFF/CDIC 压缩的 MOBI、带表格图片脚注的 DOCX、文字型 PDF。
Second batch of original fixtures: MOBI with an NCX table of contents and footnote links, KF8 (skeleton / fragments / NCX), HUFF/CDIC-compressed MOBI,
DOCX with a table, an image and footnotes, and text PDFs. 用法 / Usage: python3 tools/gen_format_fixtures2.py [输出目录 / output dir]
编码器按 MobileRead Wiki 的公开说明自写；没有真实的 HUFF/CDIC 或 KF8 文件可对照，所以这些样本只能证明“解码器与本编码器一致”。
The encoders are written from the public MobileRead Wiki descriptions; no real HUFF/CDIC or KF8 file was available to compare, so these fixtures only
prove that the decoder agrees with this encoder."""
import base64
import heapq
import struct
import sys
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from gen_format_fixtures import EN, OUT, P1, P2, P3, palmdoc_compress, png  # noqa: E402

OUT.mkdir(parents=True, exist_ok=True)


# ============================================================ INDX / CNCX 构造 ============================================================
def vint(v: int) -> bytes:
    """前向变长整数：每字节 7 位，最后一个字节最高位置 1。"""
    parts = []
    while True:
        parts.append(v & 0x7F)
        v >>= 7
        if not v:
            break
    parts.reverse()
    parts[-1] |= 0x80
    return bytes(parts)


def build_cncx(labels):
    """labels: 字符串列表 → (记录字节, 各字符串的偏移)。"""
    data = bytearray()
    offs = []
    for t in labels:
        b = t.encode("utf-8")
        offs.append(len(data))
        data += vint(len(b)) + b
    return bytes(data), offs


def build_indx(entries, tagx):
    """entries: [(key, {tag: [值...]})]；tagx: [(tag, 每条值数, 掩码, eof)]，返回记录列表 [头记录, 数据记录]。
    对掩码为单一位的标签写“一份”；对掩码多位的标签写 值=掩码 的“字节数”形式与较小值的“个数”形式（各用一次，覆盖解析器的两条路径）。"""
    ctl_bytes = sum(1 for t in tagx if t[3] == 1)
    tag_blob = b"TAGX" + struct.pack(">II", 12 + 4 * len(tagx), ctl_bytes) + b"".join(bytes(t) for t in tagx)
    body = bytearray()
    offsets = []
    base = 192
    for key, tags in entries:
        offsets.append(base + len(body))
        kb = key.encode()
        ctl = bytearray(ctl_bytes)
        ci = 0
        vals_out = bytearray()
        counts = []
        for tag, vals_per, mask, eof in tagx:
            if eof == 1:
                ci += 1
                continue
            if tag not in tags:
                continue
            vs = tags[tag]
            n = len(vs) // vals_per
            single = bin(mask).count("1") == 1
            if single:
                ctl[ci] |= mask
                counts.append((tag, vs, None))
            else:
                shifted = mask
                shift = 0
                while not (shifted & 1):
                    shifted >>= 1
                    shift += 1
                if n < shifted:
                    ctl[ci] |= (n << shift)
                    counts.append((tag, vs, None))
                else:  # n >= 满值：用“字节数”形式 / use the byte-count form
                    ctl[ci] |= mask
                    counts.append((tag, vs, "bytes"))
        # 字节数形式的标签：控制字节之后紧跟一个“字节数”变长整数（按标签顺序）。
        prefix = bytearray()
        payload = bytearray()
        for tag, vs, form in counts:
            enc = b"".join(vint(v) for v in vs)
            if form == "bytes":
                prefix += vint(len(enc))
            payload += enc
        entry = bytes([len(kb)]) + kb + bytes(ctl) + bytes(prefix) + bytes(payload)
        body += entry
    idxt = b"IDXT" + b"".join(struct.pack(">H", o) for o in offsets)
    if len(idxt) % 4:
        idxt += b"\x00" * (4 - len(idxt) % 4)
    idxt_start = base + len(body)
    data_hdr = bytearray(192)
    data_hdr[0:4] = b"INDX"
    struct.pack_into(">I", data_hdr, 4, 192)
    struct.pack_into(">I", data_hdr, 20, idxt_start)
    struct.pack_into(">I", data_hdr, 24, len(entries))
    data_rec = bytes(data_hdr) + bytes(body) + idxt
    head = bytearray(192)
    head[0:4] = b"INDX"
    struct.pack_into(">I", head, 4, 192)
    struct.pack_into(">I", head, 24, 1)       # 一条数据记录 / one data record
    struct.pack_into(">I", head, 28, 65001)
    struct.pack_into(">I", head, 36, len(entries))
    head_rec = bytes(head) + tag_blob
    return head_rec, data_rec


# ============================================================ HUFF/CDIC 编码器 ============================================================
def huff_tables(sample: bytes, phrases):
    """符号 = 256 个字节字面量 + phrases（用字面量编码的短语，flag=0）。返回 (huff 记录, cdic 记录, 编码函数)。"""
    freq = [1] * (256 + len(phrases))
    for b in sample:
        freq[b] += 8
    for i, ph in enumerate(phrases):
        freq[256 + i] += 40
    heap = [(f, i, [i]) for i, f in enumerate(freq)]
    heapq.heapify(heap)
    length = [0] * len(freq)
    while len(heap) > 1:
        a = heapq.heappop(heap)
        b = heapq.heappop(heap)
        for s_ in a[2] + b[2]:
            length[s_] += 1
        heapq.heappush(heap, (a[0] + b[0], min(a[1], b[1]), a[2] + b[2]))
    assert 9 <= max(length) <= 31, max(length)
    # 反向规范码：从码空间顶部往下，短码在上。 / reverse canonical: from the top of the code space downwards, short codes on top
    by_len = {}
    for s_, L in enumerate(length):
        by_len.setdefault(L, []).append(s_)
    next_top = 1 << 32
    group = {}
    order = []      # 全局字典顺序：码长升序；同长度内 v 从大到小
    code_of = {}
    offset = 0
    for L in sorted(by_len):
        syms = sorted(by_len[L])
        size = len(syms) << (32 - L)
        lo = next_top - size
        vmin = lo >> (32 - L)
        vmax = vmin + len(syms) - 1
        # 同长度内：v 越大字典序越靠前（r = vmax - v + offset）。
        for k, s_ in enumerate(syms):
            v = vmax - k
            code_of[s_] = (v, L)
            order.append(s_)
        group[L] = (vmin, vmax, offset, lo)
        offset += len(syms)
        next_top = lo
    # dict1
    d1 = bytearray()
    min_long = min(L for L in group if L > 8)
    for p in range(256):
        left = p << 24
        found = None
        for L in sorted(group):
            vmin, vmax, off, lo = group[L]
            if left >= lo and left < lo + (((vmax - vmin) + 1) << (32 - L)):
                found = L
                break
        assert found is not None
        if found <= 8:
            vmin, vmax, off, lo = group[found]
            M = vmax + off
            d1 += struct.pack(">I", (M << 8) | 0x80 | found)
        else:
            d1 += struct.pack(">I", (0 << 8) | min_long)
    d2 = bytearray()
    for L in range(1, 33):
        if L in group:
            vmin, vmax, off, lo = group[L]
            d2 += struct.pack(">II", vmin, vmax + off)
        else:
            d2 += struct.pack(">II", 0xFFFFFFFF, 0)
    huff = b"HUFF" + struct.pack(">III", 24, 24, 24 + 1024) + b"\x00" * 8 + bytes(d1) + bytes(d2)

    def encode(data: bytes) -> bytes:
        bits = []
        for b in data:
            v, L = code_of[b]
            bits.append(format(v, "0%db" % L))
        s = "".join(bits)
        pad = (8 - len(s) % 8) % 8
        s += "0" * pad
        if pad == 0:
            s += "0" * 8  # 末尾至少再有一个“取不到完整码”的零字节 / at least one zero byte that cannot form a whole code
        return int(s, 2).to_bytes(len(s) // 8, "big")

    # CDIC：词典按 order 排列；短语用字面量编码（flag 0），字面量 flag 0x8000。
    entries = []
    for s_ in order:
        if s_ < 256:
            entries.append((bytes([s_]), True))
        else:
            entries.append((encode(phrases[s_ - 256]), False))
    n = len(entries)
    idx = bytearray()
    data = bytearray()
    for e, lit in entries:
        off = 2 * n + len(data)
        idx += struct.pack(">H", off)
        data += struct.pack(">H", len(e) | (0x8000 if lit else 0)) + e
    cdic = b"CDIC" + struct.pack(">III", 16, n, 10) + bytes(idx) + bytes(data)  # 头 16 字节：魔数、长度、短语数、位数
    return huff, cdic, encode, (order, code_of)


# ============================================================ MOBI 构造（带索引） ============================================================
def build_mobi2(path, text: bytes, title, *, version=6, huff=None, extra_records=None, ncx=None, frag=None, skel=None, cncx=None):
    """extra_records: 文本记录之后的记录列表 [(名字, 字节)]；ncx/frag/skel 是它们在 extra_records 里的名字（用来填头部的记录号）。"""
    rec_size = 4096
    chunks = [text[k:k + rec_size] for k in range(0, len(text), rec_size)] or [b""]
    if huff is not None:
        _, _, enc, _ = huff
        body_recs = [enc(c) for c in chunks]
    else:
        body_recs = [palmdoc_compress(c) for c in chunks]
    exth = b"EXTH" + struct.pack(">II", 12 + 8 + len(title.encode()), 1) + struct.pack(">II", 503, 8 + len(title.encode())) + title.encode()
    exth += b"\x00" * ((4 - len(exth) % 4) % 4)
    mobi_len = 264
    r0 = bytearray(16 + mobi_len)
    struct.pack_into(">HHIHHHH", r0, 0, 17480 if huff is not None else 2, 0, len(text), len(body_recs), rec_size, 0, 0)
    r0[16:20] = b"MOBI"
    struct.pack_into(">III", r0, 20, mobi_len, 2, 65001)
    struct.pack_into(">II", r0, 32, 4321, version)
    full = title.encode()
    struct.pack_into(">II", r0, 84, 16 + mobi_len + len(exth), len(full))
    struct.pack_into(">I", r0, 108, 0xFFFFFFFF)
    struct.pack_into(">I", r0, 128, 0x40)
    struct.pack_into(">II", r0, 168, 0xFFFFFFFF, 0)
    struct.pack_into(">H", r0, 242, 0)
    extra = list(extra_records or [])
    first_extra = 1 + len(body_recs)
    if huff is not None:
        struct.pack_into(">II", r0, 112, first_extra, 2)
        extra = [("HUFF", huff[0]), ("CDIC", huff[1])] + extra
    names = {n: first_extra + i for i, (n, _) in enumerate(extra)}
    for field, nm in ((244, ncx), (248, frag), (252, skel)):
        struct.pack_into(">I", r0, field, names.get(nm, 0) if nm else 0)
    rec0 = bytes(r0) + exth + full + b"\x00\x00"
    records = [rec0] + body_recs + [r for _, r in extra] + [b"\xe9\x8e\x0d\x0a"]
    nrec = len(records)
    header = bytearray(78)
    header[0:len(title.encode()[:31])] = title.encode()[:31]
    header[60:68] = b"BOOKMOBI"
    struct.pack_into(">H", header, 76, nrec)
    off = 78 + nrec * 8 + 2
    table = b""
    for i, r in enumerate(records):
        table += struct.pack(">I", off) + bytes([0]) + struct.pack(">I", 2 * i)[1:]
        off += len(r)
    Path(path).write_bytes(bytes(header) + table + b"\x00\x00" + b"".join(records))


TAGX_NCX = [(1, 1, 1, 0), (2, 1, 2, 0), (3, 1, 4, 0), (4, 1, 8, 0), (6, 2, 0x30, 0), (0, 0, 0, 1)]
TAGX_FRAG = [(2, 1, 1, 0), (3, 1, 2, 0), (4, 1, 4, 0), (6, 2, 0x30, 0), (0, 0, 0, 1)]
TAGX_SKEL = [(1, 1, 1, 0), (6, 2, 0x30, 0), (0, 0, 0, 1)]


def mobi6_ncx_samples():
    """MOBI6：NCX 目录（含二级条目）、filepos 脚注链接。"""
    chap = []
    html = "<html><head></head><body>"
    # 先放一段没有标题的前言 / a preface without heading first
    html += "<p>前言：这是一本样书。</p>"
    pos = {}
    note_pos = None
    for n, (t, ps) in enumerate((("第一章 河边清晨", [P1, P2]), ("第二章 雨后小路", [P2, P3]), ("第三章 山间书屋", [P1, P3, EN])), 1):
        pos[n] = len(html.encode())
        html += f"<h2>{t}</h2>"
        for k, p in enumerate(ps):
            html += f"<p>{p}" + (f'<a filepos=@@@@@@@@@@>[1]</a>' if n == 1 and k == 0 else "") + "</p>"
        if n == 1:
            html += "<p>注释的正文：这里是脚注。</p>"
            note_marker = len(html.encode()) - len("<p>注释的正文：这里是脚注。</p>".encode())
            note_pos = note_marker
    # 用真实位置替换占位 / patch the placeholder with the real offset
    html = html.replace("@@@@@@@@@@", "%010d" % note_pos)
    text = (html + "</body></html>").encode()
    assert text[note_pos:note_pos + 3] == b"<p>", text[note_pos:note_pos + 10]
    for n in pos:
        assert text[pos[n]:pos[n] + 4] == b"<h2>"
    labels = ["第一章 河边清晨", "1.1 小节", "第二章 雨后小路", "第三章 山间书屋"]
    cncx, offs = build_cncx(labels)
    entries = []
    # (位置, 级别, 标签序号)
    items = [(pos[1], 0, 0), (pos[1] + 30, 1, 1), (pos[2], 0, 2), (pos[3], 0, 3)]
    # 小节位置必须指向标签开头：放在第一章的第一个 <p> 上。 / the sub-section must point at a tag start: the first <p> of chapter one
    p1 = text.index(b"<p>", pos[1])
    items[1] = (p1, 1, 1)
    for i, (ps, lvl, lab) in enumerate(items):
        tags = {1: [ps], 2: [200], 3: [offs[lab]], 4: [lvl]}
        if i == 0:
            tags[6] = [1, 2, 3, 4, 5, 6]  # 三对值：走“字节数”形式 / three pairs: the byte-count form
        entries.append((f"{i:04d}", tags))
    h, d = build_indx(entries, TAGX_NCX)
    build_mobi2(OUT / "ncx6.mobi", text, "NCX 样书", extra_records=[("NCXH", h), ("NCXD", d), ("CNCX", cncx)], ncx="NCXH")
    (OUT / "ncx6.expect").write_text("前言|第一章 河边清晨|第二章 雨后小路|第三章 山间书屋", encoding="utf-8")
    return text


def b32(v, width):
    digits = "0123456789ABCDEFGHIJKLMNOPQRSTUV"
    s = ""
    for _ in range(width):
        s = digits[v % 32] + s
        v //= 32
    return s


def kf8_samples():
    """KF8：骨架 + 片段 + NCX（tag 6 的 fid/偏移）+ kindle:pos 脚注链接。"""
    files = []
    raw = bytearray()
    skel_rows = []
    frag_rows = []
    fid = 0
    ncx_items = []
    skel_tpl = '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title></head><body></body></html>'
    for n in (1, 2, 3):
        skel = skel_tpl.encode()
        skel_pos = len(raw)
        raw += skel
        frs = [f'<h2 id="c{n}">第{n}章 样章</h2><p>{P1}<a href="kindle:pos:fid:0002:off:0000000000">[1]</a></p>'.encode() if n == 1 else f'<h2 id="c{n}">第{n}章 样章</h2><p>{P2}</p>'.encode(),
               f"<p>{P3}</p>".encode()]
        if n == 1:
            frs.append("<p>脚注正文：KF8 的注释。</p>".encode())
        first_fid = fid
        base = len(raw)
        for k, f in enumerate(frs):
            frag_rows.append((len(files), k, base, f))
            base += len(f)
            fid += 1
        ncx_items.append((first_fid, 0))
        skel_rows.append((skel_pos, len(skel), len(frs)))
        raw += b"".join(frs)
        files.append(1)
    text = bytes(raw)
    # 脚注链接的目标 = 第 1 章第三个片段（fid 2）。 / the footnote target = chapter one's third fragment (fid 2)
    assert b"kindle:pos:fid:0002:off:0000000000" in text
    labels = ["第1章 样章", "第2章 样章", "第3章 样章"]
    cncx, offs = build_cncx(labels + ["f"])
    # FRAG 表：key=插入位置；tag 2=选择器（CNCX）、3=文件号、4=序号、6=(起点, 长度)
    frag_entries = []
    for i, (fno, seq, start, f) in enumerate(frag_rows):
        frag_entries.append((f"{start:010d}", {2: [offs[3]], 3: [fno], 4: [seq], 6: [start, len(f)]}))
    skel_entries = [(f"SKEL{i:07d}", {1: [cnt], 6: [pos, ln]}) for i, (pos, ln, cnt) in enumerate(skel_rows)]
    ncx_entries = [(f"{i:04d}", {2: [100], 3: [offs[i]], 4: [0], 6: [ncx_items[i][0], ncx_items[i][1]]}) for i in range(3)]
    fh, fd = build_indx(frag_entries, TAGX_FRAG)
    sh, sd = build_indx(skel_entries, TAGX_SKEL)
    nh, nd = build_indx(ncx_entries, TAGX_NCX)
    extra = [("NCXH", nh), ("NCXD", nd), ("CNCX", cncx), ("FRGH", fh), ("FRGD", fd), ("SKLH", sh), ("SKLD", sd)]
    build_mobi2(OUT / "kf8.azw3", text, "KF8 样书", version=8, extra_records=extra, ncx="NCXH", frag="FRGH", skel="SKLH")
    (OUT / "kf8.expect").write_text("第1章 样章|第2章 样章|第3章 样章", encoding="utf-8")


def huff_samples():
    html = "<html><body>" + "".join(f"<h2>第{n}章</h2><p>{P1}</p><p>{P2}{P3}</p>" for n in (1, 2, 3)) + "</body></html>"
    text = html.encode()
    phrases = [P1[:12].encode(), P2[:12].encode(), "<h2>".encode(), "</p><p>".encode(), "第".encode(), "章".encode()]
    hf = huff_tables(text, phrases)
    build_mobi2(OUT / "huff2.mobi", text, "HUFF 样书", huff=hf)
    (OUT / "huff2.expect").write_text(html, encoding="utf-8")


# ============================================================ DOCX（表格、图片、脚注） ============================================================
def docx2():
    doc = f"""<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing"><w:body>
<w:p><w:pPr><w:pStyle w:val="Heading1"/></w:pPr><w:r><w:t>第一章 表格与注释</w:t></w:r></w:p>
<w:p><w:r><w:t>{P1}</w:t></w:r><w:r><w:footnoteReference w:id="2"/></w:r></w:p>
<w:tbl><w:tblPr/><w:tblGrid/>
<w:tr><w:tc><w:p><w:r><w:t>姓名</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>地点</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>数量</w:t></w:r></w:p></w:tc></w:tr>
<w:tr><w:tc><w:p><w:r><w:t>小明</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>河边</w:t></w:r></w:p><w:p><w:r><w:t>石桥</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>3</w:t></w:r></w:p></w:tc></w:tr>
</w:tbl>
<w:p><w:r><w:drawing><wp:inline><a:graphic><a:graphicData><a:blip r:embed="rId5"/></a:graphicData></a:graphic></wp:inline></w:drawing></w:r></w:p>
<w:p><w:r><w:t>表格之后的文字。</w:t></w:r><w:r><w:footnoteReference w:id="3"/></w:r></w:p>
<w:p><w:pPr><w:pStyle w:val="Heading1"/></w:pPr><w:r><w:t>第二章 结尾</w:t></w:r></w:p>
<w:p><w:r><w:t>{P2}</w:t></w:r></w:p></w:body></w:document>"""
    rels = """<?xml version="1.0" encoding="UTF-8"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
<Relationship Id="rId5" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/image" Target="media/image1.png"/>
<Relationship Id="rId6" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/footnotes" Target="footnotes.xml"/></Relationships>"""
    foot = """<?xml version="1.0" encoding="UTF-8"?><w:footnotes xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
<w:footnote w:type="separator" w:id="0"><w:p><w:r><w:separator/></w:r></w:p></w:footnote>
<w:footnote w:type="continuationSeparator" w:id="1"><w:p><w:r><w:continuationSeparator/></w:r></w:p></w:footnote>
<w:footnote w:id="2"><w:p><w:r><w:footnoteRef/></w:r><w:r><w:t xml:space="preserve"> 第一条脚注的文字。</w:t></w:r></w:p></w:footnote>
<w:footnote w:id="3"><w:p><w:r><w:footnoteRef/></w:r><w:r><w:t xml:space="preserve"> 第二条脚注的文字。</w:t></w:r></w:p></w:footnote></w:footnotes>"""
    with zipfile.ZipFile(OUT / "sample2.docx", "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml", '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>')
        z.writestr("word/document.xml", doc)
        z.writestr("word/_rels/document.xml.rels", rels)
        z.writestr("word/footnotes.xml", foot)
        z.writestr("word/media/image1.png", png(16, 16))
        z.writestr("docProps/core.xml", '<cp:coreProperties xmlns:cp="x" xmlns:dc="y"><dc:title>表格样书</dc:title></cp:coreProperties>')


# ============================================================ PDF ============================================================
class Pdf:
    def __init__(self):
        self.objs = {}

    def add(self, num, body: bytes):
        self.objs[num] = body

    def save(self, path, root=1, trailer_extra=b"", compress_streams=False):
        out = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
        offs = {}
        for num in sorted(self.objs):
            offs[num] = len(out)
            out += b"%d 0 obj\n" % num + self.objs[num] + b"\nendobj\n"
        xref = len(out)
        size = max(self.objs) + 1
        out += b"xref\n0 %d\n" % size
        out += b"0000000000 65535 f \n"
        for n in range(1, size):
            out += (b"%010d 00000 n \n" % offs[n]) if n in offs else b"0000000000 65535 f \n"
        out += b"trailer\n<< /Size %d /Root %d 0 R %s >>\nstartxref\n%d\n%%%%EOF\n" % (size, root, trailer_extra, xref)
        Path(path).write_bytes(bytes(out))


def stream(d: bytes, extra=b"", flate=False):
    if flate:
        d = zlib.compress(d)
        extra += b" /Filter /FlateDecode"
    return b"<< /Length %d %s >>\nstream\n" % (len(d), extra) + d + b"\nendstream"


def pdf_samples():
    # --- WinAnsi Helvetica，xref 表，3 页：标题、两段、分行、TJ 间距 ---
    p = Pdf()
    p.add(1, b"<< /Type /Catalog /Pages 2 0 R >>")
    p.add(2, b"<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 /Resources << /Font << /F1 6 0 R >> >> >>")

    def page_content(lines):
        s = ["BT", "/F1 12 Tf", "14 TL", "72 720 Td"]
        for ln in lines:
            if ln == "":
                s.append("T*")  # 空行：多走一行 / a blank line: move down once more
                continue
            if isinstance(ln, tuple):
                s.append("[(%s) -300 (%s)] TJ" % ln)
            else:
                s.append("(%s) Tj" % ln)
            s.append("T*")
        s.append("ET")
        return "\n".join(s).encode("latin-1")

    pages = [
        ["Chapter One", "", "The river was quiet in the morning, and a small boat slid", "under the old stone bridge without a sound. We carried", "paper and pens along the bank.", "Caf\\351 and na\\357ve \\223quotes\\224 stay readable.", ("Kerned", "words here")],
        ["A long enough first line that ends with a hyphen-", "ated word continues here, and the page ends.", ""],
        ["Third page: the end."],
    ]
    for i, lines in enumerate(pages):
        p.add(3 + i, b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents %d 0 R >>" % (7 + i))
        p.add(7 + i, stream(page_content(lines)))
    p.add(6, b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>")
    p.save(OUT / "text-winansi.pdf")

    # --- MacRoman，单页 ---
    p = Pdf()
    p.add(1, b"<< /Type /Catalog /Pages 2 0 R >>")
    p.add(2, b"<< /Type /Pages /Kids [3 0 R] /Count 1 /Resources << /Font << /F1 5 0 R >> >> >>")
    p.add(3, b"<< /Type /Page /Parent 2 0 R /Contents 4 0 R >>")
    p.add(4, stream(b"BT /F1 12 Tf 72 700 Td (Caf\\216 mac) Tj ET"))
    p.add(5, b"<< /Type /Font /Subtype /Type1 /BaseFont /Times-Roman /Encoding /MacRomanEncoding >>")
    p.save(OUT / "text-mac.pdf")

    # --- Type0 + ToUnicode，Flate 内容，xref 流 + 对象流 ---
    cjk = ["河边的清晨很安静。", "小舟从石桥下面慢慢经过，", "我们沿着岸边记录今天的景色。"]
    chars = sorted(set("".join(cjk)))
    gid = {c: 1 + i for i, c in enumerate(chars)}
    bf = ["%d beginbfchar" % min(100, len(chars))]
    for c in chars:
        bf.append("<%04X> <%04X>" % (gid[c], ord(c)))
    bf.append("endbfchar")
    cmap = ("/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CMapName /Adobe-Identity-UCS def\n1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n" + "\n".join(bf) + "\nendcmap end end").encode()

    def hexs(t):
        return "<" + "".join("%04X" % gid[c] for c in t) + ">"

    content = ("BT /F1 12 Tf 14 TL 72 700 Td\n" + "\n".join("%s Tj T*" % hexs(t) for t in cjk) + "\nET").encode()
    # 对象：1 catalog 2 pages 3 page 4 contents(stream) 5 font 6 descendant 7 tounicode(stream) 8 objstm 9 xref stream
    inner = {1: b"<< /Type /Catalog /Pages 2 0 R >>", 2: b"<< /Type /Pages /Kids [3 0 R] /Count 1 /Resources << /Font << /F1 5 0 R >> >> >>",
             3: b"<< /Type /Page /Parent 2 0 R /Contents 4 0 R >>", 5: b"<< /Type /Font /Subtype /Type0 /BaseFont /Test /Encoding /Identity-H /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>",
             6: b"<< /Type /Font /Subtype /CIDFontType2 /BaseFont /Test /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> >>"}
    nums = sorted(inner)
    head = b" ".join(b"%d %d" % (n, 0) for n in nums)
    # 头部要“对象号 偏移”对 / the header holds "number offset" pairs
    body = b""
    pairs = []
    for n in nums:
        pairs.append(b"%d %d" % (n, len(body)))
        body += inner[n] + b"\n"
    hdr = b" ".join(pairs) + b"\n"
    objstm_data = hdr + body
    out = bytearray(b"%PDF-1.5\n%\xe2\xe3\xcf\xd3\n")
    offs = {}
    offs[4] = len(out)
    out += b"4 0 obj\n" + stream(content, flate=True) + b"\nendobj\n"
    offs[7] = len(out)
    out += b"7 0 obj\n" + stream(cmap, flate=True) + b"\nendobj\n"
    offs[8] = len(out)
    out += b"8 0 obj\n" + stream(objstm_data, extra=b"/Type /ObjStm /N %d /First %d" % (len(nums), len(hdr)), flate=True) + b"\nendobj\n"
    xref_off = len(out)
    # xref 流：W [1 2 1]；条目 0..9
    rows = []
    for n in range(0, 10):
        if n == 0:
            rows.append((0, 0, 255))
        elif n in inner:
            rows.append((2, 8, nums.index(n)))
        elif n in offs:
            rows.append((1, offs[n], 0))
        elif n == 9:
            rows.append((1, xref_off, 0))
        else:
            rows.append((0, 0, 0))
    raw = b"".join(struct.pack(">BHB", t, a, b) for t, a, b in rows)
    # PNG 预测器 Up：每行前加滤波字节 2 并存差值 / PNG Up predictor: a filter byte 2 per row, storing the differences
    prev = bytes(4)
    pred = bytearray()
    for i in range(0, len(raw), 4):
        row = raw[i:i + 4]
        pred += b"\x02" + bytes((row[k] - prev[k]) & 255 for k in range(4))
        prev = row
    xs = zlib.compress(bytes(pred))
    out += b"9 0 obj\n<< /Type /XRef /Size 10 /W [1 2 1] /Root 1 0 R /Filter /FlateDecode /DecodeParms << /Predictor 12 /Columns 4 >> /Length %d >>\nstream\n" % len(xs) + xs + b"\nendstream\nendobj\n"
    out += b"startxref\n%d\n%%%%EOF\n" % xref_off
    (OUT / "text-cid.pdf").write_bytes(bytes(out))
    (OUT / "text-cid.expect").write_text("".join(cjk), encoding="utf-8")

    # --- 扫描版：一页一张 JPEG ---
    jpg = base64.b64decode("/9j/4AAQSkZJRgABAQEASABIAAD/2wBDAP//////////////////////////////////////////////////////////////////////////////////////wgALCAABAAEBAREA/8QAFBABAAAAAAAAAAAAAAAAAAAAAP/aAAgBAQABPxA=")
    p = Pdf()
    p.add(1, b"<< /Type /Catalog /Pages 2 0 R >>")
    p.add(2, b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>")
    p.add(3, b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R >> >> /Contents 4 0 R >>")
    p.add(4, stream(b"q 612 0 0 792 0 0 cm /Im0 Do Q"))
    p.add(5, stream(jpg, extra=b"/Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /DCTDecode"))
    # stream() 已经把 /Filter 之外的放在 extra：DCT 不再压缩 / the stream helper does not compress here
    p.save(OUT / "scan.pdf")

    # --- 加密：有 /Encrypt ---
    p = Pdf()
    p.add(1, b"<< /Type /Catalog /Pages 2 0 R >>")
    p.add(2, b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>")
    p.add(3, b"<< /Type /Page /Parent 2 0 R /Contents 4 0 R >>")
    p.add(4, stream(b"BT (secret) Tj ET"))
    p.add(5, b"<< /Filter /Standard /V 1 /R 2 >>")
    p.save(OUT / "encrypted.pdf", trailer_extra=b"/Encrypt 5 0 R")


def epub3_fixed():
    opf = """<?xml version="1.0" encoding="UTF-8"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>固定版式样书</dc:title><dc:identifier id="id">x</dc:identifier><dc:language>zh</dc:language>
<meta property="rendition:layout">pre-paginated</meta></metadata>
<manifest><item id="c1" href="c1.xhtml" media-type="application/xhtml+xml" media-overlay="o1"/><item id="o1" href="o1.smil" media-type="application/smil+xml"/></manifest>
<spine><itemref idref="c1"/></spine></package>"""
    with zipfile.ZipFile(OUT / "fixed.epub", "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("mimetype", "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", '<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        z.writestr("OEBPS/content.opf", opf)
        z.writestr("OEBPS/c1.xhtml", "<html xmlns='http://www.w3.org/1999/xhtml'><body><p>固定版式的一页。</p></body></html>")


if __name__ == "__main__":
    mobi6_ncx_samples()
    kf8_samples()
    huff_samples()
    docx2()
    pdf_samples()
    epub3_fixed()
    print("fixtures2 ->", OUT)
