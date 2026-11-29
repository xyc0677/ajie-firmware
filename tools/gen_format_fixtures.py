#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""生成多格式书源的原创测试样本（MOBI/AZW3/FB2/HTML/Markdown/RTF/DOCX 与各种 TXT 编码），不含任何有版权的书。
Generate original fixtures for the multi-format sources (MOBI/AZW3/FB2/HTML/Markdown/RTF/DOCX and TXT encodings);
no copyrighted books. 用法 / Usage: python3 tools/gen_format_fixtures.py [输出目录 / output dir]
"""
import base64
import struct
import sys
import zipfile
import zlib
from pathlib import Path

OUT = Path(sys.argv[1] if len(sys.argv) > 1 else "build/book-fixtures/formats")
OUT.mkdir(parents=True, exist_ok=True)

P1 = "清晨的河水映着天光，小舟从石桥下面慢慢经过。我们带上纸笔，沿着岸边的小路记录今天看到的景色。"
P2 = "树叶上的水珠落在石阶上，远处的屋顶升起一缕白烟。走到书屋门前，大家停下来读了一页书。"
P3 = "每一次出发都有新的发现，每一次归来都有值得保存的记忆。"
EN = "Morning light lay on the river and a small boat slid under the stone bridge without a sound."


def png(w=8, h=8, v=128):
    raw = b"".join(b"\x00" + bytes([(v + x * 8 + y * 4) & 255 for x in range(w)]) for y in range(h))

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


# ---------------------------------------------------------------- TXT encodings
def txt_samples():
    text = "第一章 河边清晨\n" + P1 + "\n第二章 雨后小路\n" + P2 + "\n"
    (OUT / "enc-utf16le.txt").write_bytes(b"\xff\xfe" + text.encode("utf-16-le"))
    (OUT / "enc-utf16be.txt").write_bytes(b"\xfe\xff" + text.encode("utf-16-be"))
    (OUT / "enc-gbk.txt").write_bytes(text.encode("gbk"))
    trad = "第一章 河邊清晨\n" + "清晨的河水映著天光，小舟從石橋下面慢慢經過。我們帶上紙筆，沿著岸邊的小路記錄今天看到的景色。" * 6 + "\n第二章 雨後小路\n" + "樹葉上的水珠落在石階上，遠處的屋頂升起一縷白煙。" * 6 + "\n"
    (OUT / "enc-big5.txt").write_bytes(trad.encode("big5"))
    ja = "第一章 川のほとりの朝\n" + "朝の川面に空の光が映り、小さな舟がゆっくり石橋の下を通っていきました。私たちは紙と筆を持って、岸辺の小道を歩きました。" * 4 + "\n第二章 雨あがりの小道\n" + "木の葉の水玉が石段に落ち、遠くの屋根から白い煙が一筋のぼっています。" * 4 + "\n"
    (OUT / "enc-sjis.txt").write_bytes(ja.encode("shift_jis"))
    (OUT / "enc-eucjp.txt").write_bytes(ja.encode("euc_jp"))
    (OUT / "enc-utf16le.expect").write_text(text, encoding="utf-8")
    (OUT / "enc-big5.expect").write_text(trad, encoding="utf-8")
    (OUT / "enc-sjis.expect").write_text(ja, encoding="utf-8")


# ---------------------------------------------------------------- MOBI
def palmdoc_compress(data: bytes) -> bytes:
    """简单的 PalmDOC 压缩：有回看匹配就用，高位字节走字面量转义，空格+字符合并。"""
    out = bytearray()
    i = 0
    n = len(data)
    lit = bytearray()

    def flush():
        nonlocal lit
        while lit:
            chunk = lit[:8]
            out.append(len(chunk))
            out.extend(chunk)
            lit = lit[8:]

    while i < n:
        # 回看匹配 / back reference
        best_len, best_dist = 0, 0
        lo = max(0, i - 2047)
        for j in range(i - 1, lo - 1, -1):
            k = 0
            while k < 10 and i + k < n and data[j + k] == data[i + k] and j + k < i:
                k += 1
            if k > best_len:
                best_len, best_dist = k, i - j
                if k == 10:
                    break
        if best_len >= 3:
            flush()
            v = 0x8000 | (best_dist << 3) | (best_len - 3)
            out.extend(struct.pack(">H", v))
            i += best_len
            continue
        c = data[i]
        if c == 0x20 and i + 1 < n and 0x40 <= data[i + 1] <= 0x7F:
            flush()
            out.append(data[i + 1] ^ 0x80)
            i += 2
            continue
        if c == 0 or 0x09 <= c <= 0x7F:
            flush()
            out.append(c)
        else:
            lit.append(c)
            if len(lit) == 8:
                flush()
        i += 1
    flush()
    return bytes(out)


def build_mobi(path, html: bytes, title, author, *, version=6, encoding=65001, encryption=0, compression=2,
               images=(), cover_idx=None, trailing=False):
    rec_size = 4096
    chunks = [html[k:k + rec_size] for k in range(0, len(html), rec_size)] or [b""]
    text_recs = []
    for c in chunks:
        body = palmdoc_compress(c) if compression == 2 else c
        if trailing:
            # 尾部从后往前：先是 bit1 的条目（数据 + 变长大小，最高位标记起点），再是 bit0 的多字节重叠（1 字节，低 2 位 = 0）。
            # Trailing data read from the end: first the bit1 entry (data + varint size, top bit marks its start), then the bit0 overlap (1 byte, low 2 bits = 0).
            body += b"\x00"
            body += b"AB" + bytes([0x80 | 3])
        text_recs.append(body)
    exth = []

    def add(t, d):
        exth.append(struct.pack(">II", t, len(d) + 8) + d)

    add(100, author.encode("utf-8"))
    add(503, title.encode("utf-8"))
    if cover_idx is not None:
        add(201, struct.pack(">I", cover_idx))
    exth_blob = b"EXTH" + struct.pack(">II", 12 + sum(map(len, exth)), len(exth)) + b"".join(exth)
    exth_blob += b"\x00" * ((4 - len(exth_blob) % 4) % 4)
    mobi_len = 232
    full_name = title.encode("utf-8")
    first_image = 1 + len(text_recs) + 1  # 文本记录后空一条（模拟 FLIS 之类）/ one filler record after the text
    r0 = bytearray(16 + mobi_len)
    struct.pack_into(">HHIHHHH", r0, 0, compression, 0, len(html), len(text_recs), rec_size, encryption, 0)
    r0[16:20] = b"MOBI"
    struct.pack_into(">III", r0, 20, mobi_len, 2, encoding)
    struct.pack_into(">II", r0, 32, 12345, version)
    full_off = 16 + mobi_len + len(exth_blob)
    struct.pack_into(">II", r0, 84, full_off, len(full_name))
    struct.pack_into(">I", r0, 108, first_image if images else 0xFFFFFFFF)
    struct.pack_into(">I", r0, 128, 0x40)
    struct.pack_into(">II", r0, 168, 0xFFFFFFFF, 0)
    flags = 0
    if trailing:
        flags = 0b11
    struct.pack_into(">H", r0, 242, flags)
    rec0 = bytes(r0) + exth_blob + full_name + b"\x00\x00"
    records = [rec0] + text_recs + [b"\x00\x00FLIS"] + list(images) + [b"\xe9\x8e\x0d\x0a"]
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


def mobi_samples():
    img = png()
    ch = lambda t, ps: f"<h2>{t}</h2>" + "".join(f"<p>{p}</p>" for p in ps)
    html = ("<html><head><title>河边</title></head><body>" + ch("第一章 河边清晨", [P1, P2]) + '<p><img recindex="00001"/></p>' +
            "<mbp:pagebreak/>" + ch("第二章 雨后小路", [P2, P3]) + "<mbp:pagebreak/>" + ch("第三章 山间书屋", [P1, P3, EN]) + "</body></html>")
    build_mobi(OUT / "sample.mobi", html.encode("utf-8"), "河边清晨", "测试作者", images=[img], cover_idx=0)
    build_mobi(OUT / "sample-trailing.mobi", html.encode("utf-8"), "河边清晨", "测试作者", images=[img], trailing=True)
    # KF8（version 8）：按 <html> 分片。/ KF8 (version 8): parts split at <html>.
    parts = "".join(f'<html xmlns="http://www.w3.org/1999/xhtml"><head></head><body><h2>第{n}章</h2><p>{P1}</p><p><img src="kindle:embed:0001?mime=image/png"/></p></body></html>' for n in (1, 2, 3))
    build_mobi(OUT / "sample.azw3", parts.encode("utf-8"), "KF8 样本", "测试作者", version=8, images=[img], cover_idx=0)
    build_mobi(OUT / "drm.mobi", html.encode("utf-8"), "DRM", "x", encryption=2)
    build_mobi(OUT / "huff.mobi", html.encode("utf-8"), "HUFF", "x", compression=17480)
    # Windows-1252 文本 / Windows-1252 text
    build_mobi(OUT / "sample-1252.mobi", "<html><body><h2>Café</h2><p>naïve “quotes” €5</p></body></html>".encode("cp1252"), "Cafe", "A", encoding=1252)
    # 一个大一点的、没有 pagebreak 的，验证按标题/大小切章 / a larger one without pagebreaks: split by headings and size
    big = "<html><body>" + "".join(f"<h2>章节{n}</h2>" + "".join(f"<p>{P1}{n}</p>" for _ in range(80)) for n in range(1, 6)) + "</body></html>"
    build_mobi(OUT / "big.mobi", big.encode("utf-8"), "大书", "x")


# ---------------------------------------------------------------- FB2
def fb2_samples():
    b64 = base64.b64encode(png()).decode()
    body = f"""<?xml version="1.0" encoding="utf-8"?>
<FictionBook xmlns="http://www.gribuser.ru/xml/fictionbook/2.0" xmlns:l="http://www.w3.org/1999/xlink">
<description><title-info><genre>prose</genre><author><first-name>三</first-name><last-name>测试</last-name></author>
<book-title>河边清晨</book-title><coverpage><image l:href="#cover.png"/></coverpage><lang>zh</lang></title-info></description>
<body><title><p>河边清晨</p></title>
<section><title><p>第一章</p></title><p>{P1}<a l:href="#n1" type="note">[1]</a></p><empty-line/><p><emphasis>{P2}</emphasis></p><image l:href="#cover.png"/></section>
<section><title><p>第二章</p></title><p>{P3}</p><poem><stanza><v>{P1}</v></stanza></poem></section>
</body>
<body name="notes"><section id="n1"><title><p>1</p></title><p>注释的正文。</p></section></body>
<binary id="cover.png" content-type="image/png">{b64}</binary>
</FictionBook>
"""
    (OUT / "sample.fb2").write_text(body, encoding="utf-8")
    with zipfile.ZipFile(OUT / "sample.fb2.zip", "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("sample.fb2", body)
    ru = "<?xml version=\"1.0\" encoding=\"windows-1251\"?>\n<FictionBook><description><title-info><book-title>Тест</book-title></title-info></description><body><section><title><p>Глава</p></title><p>Привет, мир.</p></section></body></FictionBook>"
    (OUT / "sample-1251.fb2").write_bytes(ru.encode("cp1251"))


# ---------------------------------------------------------------- HTML / MD / RTF / DOCX
def doc_samples():
    html = f"""<!DOCTYPE html><html><head><meta charset="gb2312"><title>河边清晨</title></head><body>
<h1>第一章 河边清晨</h1><p>{P1}</p><p><img src="pic.png"></p>
<h1>第二章 雨后小路</h1><p>{P2}</p><script>var x=1;</script></body></html>"""
    (OUT / "sample.html").write_bytes(html.encode("gb18030"))
    (OUT / "pic.png").write_bytes(png())
    md = f"""# 河边清晨

{P1}
{P2}

## 第一节

* 第一项
* 第二项 **加粗** 和 *斜体*

1. 编号一
2. 编号二

> 引用的一句话。

```
代码 <b> 行
```

![图](pic.png)

## 第二节

[链接文字](http://example.com) 之后的文字。{P3}
"""
    (OUT / "sample.md").write_text(md, encoding="utf-8")
    rtf = ("{\\rtf1\\ansi\\ansicpg936{\\fonttbl{\\f0 Arial;}}{\\colortbl;\\red0\\green0\\blue0;}\\pard "
           "\\'d6\\'d0\\'ce\\'c4 GBK \\'b1\\'e0\\'c2\\'eb\\par \\u20013?\\u25991? Unicode\\par {\\*\\generator Test;}Plain \\b bold\\b0  text\\line next\\par}")
    (OUT / "sample.rtf").write_bytes(rtf.encode("ascii"))
    doc = f"""<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body>
<w:p><w:pPr><w:pStyle w:val="Heading1"/></w:pPr><w:r><w:t>第一章 河边清晨</w:t></w:r></w:p>
<w:p><w:r><w:t>{P1}</w:t></w:r><w:r><w:t xml:space="preserve"> 第二个片段 &amp; 符号</w:t></w:r></w:p>
<w:p><w:pPr><w:numPr><w:ilvl w:val="0"/><w:numId w:val="1"/></w:numPr></w:pPr><w:r><w:t>列表项</w:t></w:r></w:p>
<w:p><w:pPr><w:pStyle w:val="Heading1"/></w:pPr><w:r><w:t>第二章 雨后小路</w:t></w:r></w:p>
<w:p><w:r><w:t>{P2}</w:t></w:r></w:p></w:body></w:document>"""
    with zipfile.ZipFile(OUT / "sample.docx", "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml", '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>')
        z.writestr("word/document.xml", doc)
        z.writestr("docProps/core.xml", '<cp:coreProperties xmlns:cp="x" xmlns:dc="y"><dc:title>文档标题</dc:title></cp:coreProperties>')


if __name__ == "__main__":
    txt_samples()
    mobi_samples()
    fb2_samples()
    doc_samples()
    print("fixtures ->", OUT)
