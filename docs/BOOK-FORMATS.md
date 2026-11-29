# 支持的电子书格式 / Supported book formats

| 格式 / Format | 扩展名 / Extensions | 章节 / Chapters | 封面与元数据 / Cover and metadata | 图片 / Images | 备注 / Notes |
| --- | --- | --- | --- | --- | --- |
| TXT | `.txt` | “第X章”等标题识别，否则按大小切 | — | — | 编码自动识别：UTF-8、GBK、UTF-16（有无 BOM）、Big5、Shift-JIS、EUC-JP |
| EPUB | `.epub` | spine + 目录 | OPF | 正文插图 | 原有 |
| MOBI / AZW / AZW3 / PRC | `.mobi .azw .azw3 .prc` | 书里的 NCX 目录（MOBI6 与 KF8，位置必须指到标签开头，否则作废）；没有目录就用 `<mbp:pagebreak>`、`<html>` 分片、标题与大小 | EXTH：书名、作者、封面 | JPEG / PNG / GIF | PalmDOC 与 HUFF/CDIC 压缩；带 DRM 的书打不开（提示“该书有 DRM，无法打开”）；没有 MOBI 头的纯 PalmDOC 当文本；正文里的脚注链接（MOBI6 的 `filepos`、KF8 的 `kindle:pos:fid`）在本章内能弹出注释；章节表和链接目标第一次打开后缓存到 TF 卡 |
| FB2 | `.fb2 .fb2.zip` | 正文 `<section>`，大章按大小再切；注释正文放最后一章 | 描述里的书名、作者、封面 | `<binary>` base64 图片 | 声明编码 UTF-8 / Windows-1251 等；注释链接可弹出 |
| HTML | `.html .htm .xhtml` | `<h1>`、`<h2>` 与大小 | `<title>` | 同目录相对路径的本地图片 | 按 meta/XML 声明的编码转 UTF-8 |
| Markdown | `.md .markdown` | `#`、`##` 与大小 | 第一个标题 | 同目录相对路径 | 标题、粗斜体、列表、引用、代码块、表格行、链接（只留文字） |
| RTF | `.rtf` | 按大小 | — | — | `\'hh` 代码页字节（GBK/Big5/Shift-JIS/Cp1251/Cp1252）、`\uN`；基础文字，忽略样式 |
| DOCX | `.docx` | 标题样式（Heading/标题）与大小 | `docProps/core.xml` 标题 | `word/media` 里的 JPEG/PNG（行内图） | 段落、标题、列表项、制表；表格按行转成“单元格 \| 单元格”；脚注放到所在章末并可弹出；页眉页脚忽略 |
| PDF（文字型） | `.pdf` | 每 8 页一章（“第 1-8 页”） | — | — | 可复制文字：段落按行距与行长合并；字体用 ToUnicode、WinAnsi、MacRoman；无 ToUnicode 的 CID 字体取不出字；加密 PDF 不支持 |
| CBZ / 图片文件夹 / PDF（扫描版） | `.cbz`、含图片的文件夹、`.pdf` | 页 | — | 页即图片 | 原有，由漫画阅读器打开；PDF 先试文字型，扫描版/漫画（有 JPEG 页）走这里 |

不做 / Not done：CBR/RAR（许可与体积）、DRM 书、PDF 的版面还原（多栏、表格、页眉页脚都丢弃）、PDF 的 LZW/ASCII85 等少见滤镜与带加密的文件、KF8 的 media overlay、EPUB 3 的固定版式（识别后只给提示，照常按文字读）。

## 文字型 PDF / Text PDF

实现放在 `main/book/book_comic.c`（和扫描版 PDF 共用 xref 表/流、对象流和页树解析）与 `main/book/book_fmt_pdf.c`（把页分成章、转 HTML）。
做法：页树 → 每页内容流（Flate）→ 文字操作符（`Tf Td TD Tm T* TL Tj TJ ' "`）取字符串 → 字体编码转 Unicode（ToUnicode 的 bfchar/bfrange、WinAnsi、MacRoman、连字拆开）→ 按纵坐标变化分行、同行里隔得远补空格 → 把行合并成段（连字符行尾接上，汉字之间直接接，其余补空格，明显短于最长行的行当作段末）。
打开顺序：`book_pdf_text_probe` 先试着当文字型打开（前 6 页里至少一页取得出字），成功就保持打开，`book_open` 复用；扫描版/漫画（有 JPEG 页）、加密、损坏返回 false，走原来的图片阅读。扫描版因此会多解析一遍文件。
编译开关 `BOOK_PDF_TEXT`（默认 1），关掉后只留桩函数，PDF 全部走图片阅读。
限制：位置、栏、表格、图片都丢弃（多栏排版会按内容流顺序读）；没有 ToUnicode 的 Type0/CID 字体取不出字（`book_pdf_text_undecoded()` 统计）；`/Differences` 编码表、Type3 字体、LZW/ASCII85 滤镜不支持；每页文字至多约 1 MB。进度用“章序号 × 8192”的合成偏移，因为 PDF 没有可用的字节偏移。

## 体积与内存 / Size and memory

- 第一批新增代码与数据约 84 KB（其中 Big5 与 JIS X 0208 查表约 46 KB 放在 flash 的只读区）。第二批（HUFF/CDIC、INDX/NCX/KF8、DOCX 表格图片脚注、文字型 PDF、EPUB 3 提示）合计不到 42 KB（含全部其他改动的整固件差值，是上限）。
- 解压与转码用 PSRAM；内部 RAM 不增（扫描窗口 4 KB 级，章节缓冲在 PSRAM）。
- MOBI 开书会把全书文本解压一遍找章节边界（流式，不保存），典型 1.5 MB 文本约 0.1–0.3 秒。

## 测试 / Tests

`bash tools/run_book_formats_host_test.sh`：先由 `tools/gen_format_fixtures.py` 生成自写的短文样本（各种 TXT 编码、MOBI 含尾部附加数据、KF8、DRM、HUFF、FB2、fb2.zip、Windows-1251 FB2、HTML、Markdown、RTF、DOCX、PNG 图片），再用 `tools/book_formats_host_test.c` 逐项核对章节、标题、正文、图片探测与解码、元数据与封面。已加入 `tools/run_host_tests.sh`。

`bash tools/run_book_formats2_host_test.sh`：第二批样本由 `tools/gen_format_fixtures2.py` 生成：带 NCX 的 MOBI6（含二级条目、filepos 脚注、三对值的“字节数”标签形式）、KF8（骨架/片段/NCX/`kindle:pos` 脚注）、HUFF/CDIC 压缩的 MOBI（自写编码器）、带表格/图片/脚注的 DOCX、文字型 PDF（WinAnsi、MacRoman、Type0+ToUnicode+xref 流+对象流）、扫描版与加密 PDF、固定版式 EPUB 3；再对这些样本各做 40 次截断/乱改模糊测试，并用另外 4 个种子重跑（ASAN/UBSAN）。已加入 `tools/run_host_tests.sh`。

**样本的局限 / Fixture limits**：编码器是按公开说明自写的，没有真实的 HUFF/CDIC 或 KF8 文件可对照，所以这些测试只能证明“解码器与本项目的编码器一致”，不能证明与所有真实文件兼容。KF8 的目录一旦位置对不上标签开头就整份作废，回退到按标题与大小切章，不会切错位置。模糊测试在已有的 PDF 解析代码里还发现并修复了三处越界（xref 头部读 4 字节、缺键时空指针、对象流偏移表乱了时的巨大分配）。
