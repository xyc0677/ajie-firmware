# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""阅读二期主机预览的测试素材：两页带白边的漫画 JPG、CBZ、图片目录、纯图片 PDF、文字型 PDF、词书。
Fixtures for the reading phase 2 host preview: two comic JPGs with white borders, a CBZ, an image folder, an
image-only PDF, a text PDF and word books."""
import sys, os, zipfile
from PIL import Image, ImageDraw
out = sys.argv[1]
os.makedirs(out + "/dir", exist_ok=True)
os.makedirs(out + "/words", exist_ok=True)
pages = []
for k in range(3):
    im = Image.new("L", (1200, 1800), 255)
    d = ImageDraw.Draw(im)
    # 内容框 (150,200)-(1050,1600)，四格分镜。/ Content box with four panels.
    for i in range(4):
        x0, y0 = 150 + (i % 2) * 460, 200 + (i // 2) * 710
        d.rectangle([x0, y0, x0 + 440, y0 + 690], outline=0, width=8)
        for g in range(10):
            d.rectangle([x0 + 20 + g * 40, y0 + 60, x0 + 50 + g * 40, y0 + 600], fill=g * 25)
        d.ellipse([x0 + 120, y0 + 200, x0 + 320, y0 + 400], fill=255, outline=0, width=6)
        d.text((x0 + 30, y0 + 20), f"P{k+1}-{i+1}", fill=0)
    pages.append(im)
    im.save(f"{out}/dir/page{k+1}.jpg", quality=85)
os.rename(f"{out}/dir/page3.jpg", f"{out}/dir/page10.jpg")  # 自然排序：2 在 10 前 / Natural order: 2 before 10
with zipfile.ZipFile(out + "/test.cbz", "w") as z:
    z.write(f"{out}/dir/page10.jpg", "ch1/page10.jpg")
    z.write(f"{out}/dir/page1.jpg", "ch1/page1.jpg")
    z.write(f"{out}/dir/page2.jpg", "ch1/page2.jpg")
    z.writestr("__MACOSX/._page1.jpg", b"x")
pages[0].save(out + "/scan.pdf", save_all=True, append_images=pages[1:], resolution=150)
# 文字型 PDF / Text PDF
objs = [b"<< /Type /Catalog /Pages 2 0 R >>", b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>",
        b"<< /Length 44 >>\nstream\nBT /F1 24 Tf 72 700 Td (Hello PDF) Tj ET\nendstream",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"]
pdf = bytearray(b"%PDF-1.4\n"); offs = []
for i, o in enumerate(objs):
    offs.append(len(pdf)); pdf += f"{i+1} 0 obj\n".encode() + o + b"\nendobj\n"
x = len(pdf)
pdf += f"xref\n0 {len(objs)+1}\n0000000000 65535 f \n".encode()
for o in offs: pdf += f"{o:010d} 00000 n \n".encode()
pdf += f"trailer\n<< /Size {len(objs)+1} /Root 1 0 R >>\nstartxref\n{x}\n%%EOF\n".encode()
open(out + "/text.pdf", "wb").write(pdf)
hdr = "# title: t\n# format: word<TAB>phonetic<TAB>meaning<TAB>example\n"
open(out + "/words/cet4.tsv", "w").write(hdr + "river\t\tn. 河\nwater\t\tn. 水\n")
open(out + "/words/cet6.tsv", "w").write(hdr + "meander\tmiˈændə\tv. 蜿蜒而流, 漫步\nriver\t\tn. 河流\nembankment\t\tn. 堤岸；路堤\n")
open(out + "/words/gre.tsv", "w").write(hdr + "ferry\t\tn. 渡船；渡口\\nv. 渡运\ndissipate\t\tv. 消散, 驱散\nheron\t\tn. 鹭\n")
print("fixtures ok")
