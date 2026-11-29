#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""一次性补丁脚本：给 main/book/book_fmt_doc.c 的 DOCX 加表格、图片、脚注。
One-off patch script: add tables, images and footnotes to the DOCX part of book_fmt_doc.c."""
import sys

P = "main/book/book_fmt_doc.c"
s = open(P, encoding="utf-8").read()


def rep(old, new, count=1):
    global s
    if s.count(old) != count:
        sys.exit(f"anchor count {s.count(old)} != {count}: {old[:70]!r}")
    s = s.replace(old, new)


rep("""    char dir[200];
    book_format_t fmt;
} doc_t;""", """    char dir[200];
    book_format_t fmt;
    zip_reader_t* zip;  ///< DOCX：开书后保持打开，读 word/media 里的图片 / DOCX: kept open to read the images in word/media
} doc_t;""")

start = s.index("/* ---- DOCX → HTML ---- */")
end = s.index("/* ---- 切章 / Chapter splitting ---- */")
DOCX = r'''/* ---- DOCX → HTML ----
 * 段落、标题样式、列表、制表与换行；表格按行转成“单元格 | 单元格”文本行；图片（word/media）按 rId 找到文件后作行内图；
 * 脚注（footnotes.xml）在正文里写成上标 [N] 链接，注释正文放到所在章的末尾（标题之前和全文最后），这样注释弹窗在本章内就能用。
 * 页眉页脚在别的部件里，不读。 / Paragraphs, heading styles, lists, tabs and breaks; a table becomes "cell | cell" text rows; images in word/media
 * are found through their rId and shown inline; footnotes (footnotes.xml) become superscript [N] links in the text with the note bodies placed at the end of the
 * chapter (before the next heading and at the very end), so the footnote popup works inside the chapter. Headers and footers live in other parts and are not read. */
#define DOCX_FN_MAX 256
typedef struct {
    const char* rels;
    size_t rels_len;
    const char* foot;
    size_t foot_len;
    int ids[DOCX_FN_MAX];
    int nfn, flushed;
    size_t flat_until;  ///< 嵌套表格：外层表格当普通段落处理到这里 / nested tables: the outer table is read as plain paragraphs up to here
} docx_ctx_t;

// 从 from 起找下一个 "<w:xx" 开标签（后面必须是空格、'>' 或 '/'，免得 <w:pPr 被当成 <w:p）。
// Find the next "<w:xx" open tag at or after from (followed by a space, '>' or '/', so <w:pPr is not taken for <w:p).
static size_t docx_find_open(const char* x, size_t n, size_t from, const char* tag) {
    size_t tl = strlen(tag);
    for (size_t k = from; k + tl + 1 < n; k++) {
        if (x[k] == '<' && !memcmp(x + k, tag, tl) && (x[k + tl] == ' ' || x[k + tl] == '>' || x[k + tl] == '/')) return k;
    }
    return SIZE_MAX;
}

static size_t docx_find_close(const char* x, size_t n, size_t from, const char* tag) {
    size_t tl = strlen(tag);
    for (size_t k = from; k + tl <= n; k++) if (x[k] == '<' && !memcmp(x + k, tag, tl)) return k;
    return SIZE_MAX;
}

// 标签里属性 name="…" 的值起点；没有返回 NULL。 / The start of the value of attribute name="..." inside a tag; NULL if absent.
static const char* docx_attr(const char* tag, size_t tn, const char* name) {
    size_t nl = strlen(name);
    for (size_t k = 0; k + nl + 2 < tn; k++) if (!memcmp(tag + k, name, nl) && tag[k + nl] == '=' && tag[k + nl + 1] == '"') return tag + k + nl + 2;
    return NULL;
}

// word/_rels/document.xml.rels 里 Id 对应的 Target（只取图片关系）。 / The Target for an Id in the rels part (image relationships only).
static bool docx_rel_image(const docx_ctx_t* dc, const char* id, size_t idl, char* out, size_t cap) {
    if (!dc->rels) return false;
    for (size_t k = 0; k < dc->rels_len;) {
        size_t a = docx_find_open(dc->rels, dc->rels_len, k, "<Relationship");
        if (a == SIZE_MAX) break;
        size_t b = a;
        while (b < dc->rels_len && dc->rels[b] != '>') b++;
        const char* tag = dc->rels + a;
        size_t tn = b - a;
        const char* iv = docx_attr(tag, tn, "Id");
        const char* tv = docx_attr(tag, tn, "Target");
        const char* ty = docx_attr(tag, tn, "Type");
        if (iv && tv && ty && !strncmp(iv, id, idl) && iv[idl] == '"') {
            const char* te = tv;
            while (te < tag + tn && *te != '"') te++;
            const char* ye = ty;
            while (ye < tag + tn && *ye != '"') ye++;
            if ((size_t)(ye - ty) >= 6 && !strncmp(ye - 6, "/image", 6)) {
                size_t l = (size_t)(te - tv);
                if (tv[0] == '/' || strstr(tv, "..") || l + 6 >= cap) return false;
                snprintf(out, cap, "word/%.*s", (int)l, tv);
                return true;
            }
        }
        k = b + 1;
    }
    return false;
}

// 收 [start, end) 里的文字、制表、换行、脚注引用与图片，追加到 seg；join_paras：段落之间补一个空格（表格单元格用）。
// Collect the text, tabs, breaks, footnote references and images of [start, end) into seg; join_paras adds a space between paragraphs (table cells).
static bool docx_collect(const char* xml, size_t start, size_t end, size_t xlen, book_sb_t* seg, docx_ctx_t* dc, bool join_paras) {
    bool any = false;
    for (size_t k = start; k < end;) {
        if (xml[k] != '<') { k++; continue; }
        if (!memcmp(xml + k, "<w:t>", 5) || !memcmp(xml + k, "<w:t ", 5)) {
            size_t b = k;
            while (b < end && xml[b] != '>') b++;
            if (b > 0 && xml[b - 1] == '/') { k = b + 1; continue; }
            b++;
            size_t c = b;
            while (c < end && !(xml[c] == '<' && c + 5 < xlen && !memcmp(xml + c, "</w:t>", 6))) c++;
            book_sb_add(seg, xml + b, c - b);
            if (c > b) any = true;
            k = c + 6;
            continue;
        }
        if (!memcmp(xml + k, "<w:tab/>", 8) || !memcmp(xml + k, "<w:tab ", 7)) book_sb_char(seg, ' ');
        else if (!memcmp(xml + k, "<w:br", 5) || !memcmp(xml + k, "<w:cr", 5)) book_sb_str(seg, join_paras ? " " : "<br/>");
        else if (join_paras && !memcmp(xml + k, "</w:p>", 6)) { if (seg->len && seg->p[seg->len - 1] != ' ') book_sb_char(seg, ' '); }
        else if (!memcmp(xml + k, "<w:footnoteReference", 20) && dc && dc->nfn < DOCX_FN_MAX) {
            size_t b = k;
            while (b < end && xml[b] != '>') b++;
            const char* v = docx_attr(xml + k, b - k, "w:id");
            if (v) {
                dc->ids[dc->nfn++] = atoi(v);
                char buf[64];
                snprintf(buf, sizeof(buf), "<sup><a href=\"#fn%d\">[%d]</a></sup>", dc->nfn, dc->nfn);
                book_sb_str(seg, buf);
                any = true;
            }
        } else if (!memcmp(xml + k, "<a:blip", 7) && dc) {
            size_t b = k;
            while (b < end && xml[b] != '>') b++;
            const char* v = docx_attr(xml + k, b - k, "r:embed");
            if (v) {
                const char* e = v;
                while (e < xml + b && *e != '"') e++;
                char path[160], tag[200];
                if (docx_rel_image(dc, v, (size_t)(e - v), path, sizeof(path))) {
                    snprintf(tag, sizeof(tag), "<img src=\"docx:%s\"/>", path);
                    book_sb_str(seg, tag);
                    any = true;
                }
            }
        }
        k++;
    }
    return any;
}

// 把还没输出的脚注正文写成 <p id="fnN">[N] 文字</p>。 / Emit the not-yet-emitted note bodies as <p id="fnN">[N] text</p>.
static void docx_flush_notes(book_sb_t* out, docx_ctx_t* dc) {
    while (dc->flushed < dc->nfn && !out->failed) {
        int seq = ++dc->flushed, id = dc->ids[seq - 1];
        if (!dc->foot) continue;
        for (size_t k = 0; k < dc->foot_len;) {
            size_t a = docx_find_open(dc->foot, dc->foot_len, k, "<w:footnote");
            if (a == SIZE_MAX) break;
            size_t b = a;
            while (b < dc->foot_len && dc->foot[b] != '>') b++;
            const char* v = docx_attr(dc->foot + a, b - a, "w:id");
            size_t e = docx_find_close(dc->foot, dc->foot_len, b, "</w:footnote>");
            if (e == SIZE_MAX) e = dc->foot_len;
            if (v && atoi(v) == id) {
                book_sb_t seg;
                book_sb_init(&seg, 64 * 1024);
                if (docx_collect(dc->foot, b, e, dc->foot_len, &seg, NULL, true) && seg.len) {
                    char head[48];
                    snprintf(head, sizeof(head), "<p id=\"fn%d\">[%d] ", seq, seq);
                    book_sb_str(out, head);
                    book_sb_add(out, seg.p, seg.len);
                    book_sb_str(out, "</p>\n");
                }
                if (seg.failed) out->failed = true;
                free(seg.p);
                break;
            }
            k = e + 1;
        }
    }
}

// 一个表格（[start, end) 在 <w:tbl> 里面）→ 每行一个 <p>单元格 | 单元格</p>。 / One table → a <p>cell | cell</p> per row.
static void docx_table(const char* xml, size_t start, size_t end, size_t xlen, book_sb_t* out, docx_ctx_t* dc) {
    for (size_t r = start; r < end && !out->failed;) {
        size_t ra = docx_find_open(xml, xlen, r, "<w:tr");
        if (ra == SIZE_MAX || ra >= end) break;
        size_t re = docx_find_close(xml, xlen, ra, "</w:tr>");
        if (re == SIZE_MAX || re > end) re = end;
        book_sb_t row;
        book_sb_init(&row, 128 * 1024);
        bool any = false;
        size_t ncell = 0;
        for (size_t c = ra; c < re;) {
            size_t ca = docx_find_open(xml, xlen, c, "<w:tc");
            if (ca == SIZE_MAX || ca >= re) break;
            size_t ce = docx_find_close(xml, xlen, ca, "</w:tc>");
            if (ce == SIZE_MAX || ce > re) ce = re;
            book_sb_t cell;
            book_sb_init(&cell, 32 * 1024);
            if (docx_collect(xml, ca, ce, xlen, &cell, dc, true)) any = true;
            while (cell.len && cell.p[cell.len - 1] == ' ') cell.len--;
            if (ncell++) book_sb_str(&row, " | ");
            book_sb_add(&row, cell.p, cell.len);
            if (cell.failed) out->failed = true;
            free(cell.p);
            c = ce + 7;
        }
        if (any && row.len) {
            book_sb_str(out, "<p>");
            book_sb_add(out, row.p, row.len);
            book_sb_str(out, "</p>\n");
        }
        if (row.failed) out->failed = true;
        free(row.p);
        r = re + 7;
    }
}

static esp_err_t docx_to_html(const char* xml, size_t xlen, docx_ctx_t* dc, book_sb_t* out) {
    size_t i = 0;
    while (i < xlen && !out->failed) {
        size_t pp = docx_find_open(xml, xlen, i, "<w:p");
        size_t tp = docx_find_open(xml, xlen, i, "<w:tbl");
        if (tp != SIZE_MAX && tp >= dc->flat_until && (pp == SIZE_MAX || tp < pp)) {
            // 表格：到匹配的 </w:tbl>（数嵌套）。 / A table: up to the matching </w:tbl> (counting nesting).
            size_t depth = 1, k = tp + 6, te = SIZE_MAX;
            while (k < xlen && depth) {
                size_t o = docx_find_open(xml, xlen, k, "<w:tbl");
                size_t c = docx_find_close(xml, xlen, k, "</w:tbl>");
                if (c == SIZE_MAX) break;
                if (o != SIZE_MAX && o < c) { depth++; k = o + 6; }
                else { depth--; k = c + 8; if (!depth) te = c; }
            }
            if (te == SIZE_MAX) te = xlen;
            if (docx_find_open(xml, xlen, tp + 6, "<w:tbl") < te) dc->flat_until = te;  // 有嵌套：整体当普通段落 / nested: read as plain paragraphs
            else { docx_table(xml, tp, te, xlen, out, dc); i = te + 8; continue; }
            i = tp + 6;
            continue;
        }
        if (pp == SIZE_MAX) break;
        size_t start = pp;
        size_t end = docx_find_close(xml, xlen, start, "</w:p>");
        if (end == SIZE_MAX) end = xlen;
        // 本段是否标题/列表 / is this a heading or list paragraph
        int level = 0;
        bool list = false;
        for (size_t k = start; k + 12 < end; k++) {
            if (xml[k] != '<') continue;
            if (!memcmp(xml + k, "<w:pStyle", 9)) {
                const char* v = NULL;
                for (size_t q = k; q + 7 < end && xml[q] != '>'; q++) if (!memcmp(xml + q, "w:val=\"", 7)) { v = xml + q + 7; break; }
                if (v) {
                    if (!strncasecmp(v, "Heading", 7)) { const char* d = v + 7; while (*d && !isdigit((unsigned char)*d) && *d != '"') d++; level = isdigit((unsigned char)*d) ? *d - '0' : 1; }
                    else if (!strncasecmp(v, "Title", 5)) level = 1;
                    else if (!strncmp(v, "\xe6\xa0\x87\xe9\xa2\x98", 6)) { const char* d = v + 6; while (*d && !isdigit((unsigned char)*d) && *d != '"') d++; level = isdigit((unsigned char)*d) ? *d - '0' : 1; }
                }
            } else if (!memcmp(xml + k, "<w:numPr", 8)) list = true;
        }
        // 收这一段的文字 / collect the paragraph's text
        book_sb_t seg;
        book_sb_init(&seg, 256 * 1024);
        const size_t nfn_before = (size_t)dc->nfn;
        bool any = docx_collect(xml, start, end, xlen, &seg, dc, false);
        if (any && seg.len) {
            if (level >= 1 && level <= 3) {
                // 新标题之前把上一章的脚注正文放完（包括这一段自己刚引用的除外）。 / Before a new heading, emit the previous chapter's notes (not those this heading itself references).
                const int keep = dc->nfn;
                dc->nfn = (int)nfn_before;
                docx_flush_notes(out, dc);
                dc->nfn = keep;
                char tag[3] = {'h', (char)('0' + level), 0};
                book_sb_char(out, '<'); book_sb_str(out, tag); book_sb_char(out, '>');
                book_sb_add(out, seg.p, seg.len);
                book_sb_str(out, "</"); book_sb_str(out, tag); book_sb_str(out, ">\n");
            } else {
                book_sb_str(out, list ? "<li>\xe2\x80\xa2 " : "<p>");
                book_sb_add(out, seg.p, seg.len);
                book_sb_str(out, list ? "</li>\n" : "</p>\n");
            }
        }
        if (seg.failed) out->failed = true;
        free(seg.p);
        i = end + 6;
    }
    docx_flush_notes(out, dc);
    return out->failed ? ESP_ERR_INVALID_SIZE : ESP_OK;
}

'''
s = s[:start] + DOCX + s[end:]

# ---- doc_close / build ----
rep("""    free(d->html);
    free(d->ch);
    free(d);
}""", """    free(d->html);
    free(d->ch);
    zip_close(d->zip);
    free(d);
}""")

old_build = s[s.index("    if (d->fmt == BOOK_FMT_DOCX) {\n        zip_reader_t* z = NULL;"):s.index("    return ESP_ERR_NOT_SUPPORTED;\n}\n\nstatic esp_err_t doc_open_fmt")]
new_build = r'''    if (d->fmt == BOOK_FMT_DOCX) {
        zip_reader_t* z = NULL;
        err = zip_open(path, &z);
        if (err) return err;
        d->zip = z;
        int idx = zip_find(z, "word/document.xml");
        if (idx < 0) return ESP_ERR_INVALID_RESPONSE;
        size_t xs = zip_entry_size(z, idx);
        char* xml = book_fmt_alloc(xs + 1);
        if (!xml) return ESP_ERR_NO_MEM;
        err = zip_extract(z, idx, xml, xs);
        if (err) { free(xml); return err; }
        xml[xs] = 0;
        int ci = zip_find(z, "docProps/core.xml");
        if (ci >= 0 && zip_entry_size(z, ci) < 16384) {
            size_t cs = zip_entry_size(z, ci);
            char* core = book_fmt_alloc(cs + 1);
            if (core && zip_extract(z, ci, core, cs) == ESP_OK) {
                core[cs] = 0;
                const char* t = strstr(core, "<dc:title>");
                if (t) {
                    t += 10;
                    const char* e = strstr(t, "</dc:title>");
                    if (e) book_fmt_first_text(t, (size_t)(e - t), d->title, sizeof(d->title) - 4);
                }
            }
            free(core);
        }
        // 图片关系与脚注（有就读，没有不影响正文）。 / Image relationships and footnotes (read when present; the body works without them).
        docx_ctx_t dctx;
        memset(&dctx, 0, sizeof(dctx));
        char* rels = NULL;
        char* foot = NULL;
        int ri = zip_find(z, "word/_rels/document.xml.rels"), fi = zip_find(z, "word/footnotes.xml");
        if (ri >= 0 && zip_entry_size(z, ri) < 128 * 1024) {
            size_t n = zip_entry_size(z, ri);
            rels = book_fmt_alloc(n + 1);
            if (rels && zip_extract(z, ri, rels, n) == ESP_OK) { rels[n] = 0; dctx.rels = rels; dctx.rels_len = n; }
        }
        if (fi >= 0 && zip_entry_size(z, fi) < 512 * 1024) {
            size_t n = zip_entry_size(z, fi);
            foot = book_fmt_alloc(n + 1);
            if (foot && zip_extract(z, fi, foot, n) == ESP_OK) { foot[n] = 0; dctx.foot = foot; dctx.foot_len = n; }
        }
        book_sb_t sb;
        book_sb_init(&sb, 3u * 1024u * 1024u);
        err = docx_to_html(xml, xs, &dctx, &sb);
        free(xml);
        free(rels);
        free(foot);
        if (err) { free(sb.p); return err; }
        d->html = sb.p;
        d->len = sb.len;
        return ESP_OK;
    }
'''
s = s.replace(old_build, new_build)

# ---- DOCX 图片 / DOCX images ----
rep("""static esp_err_t doc_probe(void* ctx, blk_t* block) {""", """// DOCX：图片引用是 docx:<zip 内路径>。 / DOCX: image references are docx:<path inside the zip>.
static esp_err_t docx_image_fit(void* ctx, size_t i, const char* ref, unsigned max_w, unsigned max_h, uint8_t** px, uint16_t* w, uint16_t* h) {
    (void)i;
    doc_t* d = ctx;
    if (!d->zip || !ref || strncmp(ref, "docx:", 5)) return ESP_ERR_NOT_FOUND;
    int idx = zip_find(d->zip, ref + 5);
    if (idx < 0) return ESP_ERR_NOT_FOUND;
    size_t n = zip_entry_size(d->zip, idx);
    if (!n || n > DOC_IMG_MAX) return ESP_ERR_INVALID_SIZE;
    uint8_t* data = book_fmt_alloc(n);
    if (!data) return ESP_ERR_NO_MEM;
    bool ok = zip_extract(d->zip, idx, data, n) == ESP_OK && book_image_decode_fit(data, n, 648u * 1000u, max_w, max_h, px, w, h);
    free(data);
    return ok ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t docx_probe(void* ctx, blk_t* block) {
    doc_t* d = ctx;
    block->image_probed = true;
    if (!d->zip || !block->image_src || strncmp(block->image_src, "docx:", 5)) return ESP_ERR_NOT_FOUND;
    int idx = zip_find(d->zip, block->image_src + 5);
    if (idx < 0) return ESP_ERR_NOT_FOUND;
    uint8_t head[4096];
    size_t got = 0;
    unsigned w = 0, h = 0;
    if (zip_extract_prefix(d->zip, idx, head, sizeof(head), &got) != ESP_OK || !book_image_size(head, got, &w, &h) || !w || !h || w > 65535 || h > 65535) return ESP_ERR_NOT_FOUND;
    block->image_width = (uint16_t)w;
    block->image_height = (uint16_t)h;
    return ESP_OK;
}

static esp_err_t doc_probe(void* ctx, blk_t* block) {""")
rep("    {doc_open_docx, doc_close, doc_count, doc_title_of, doc_load, NULL, NULL, doc_book_title, doc_total, doc_offset, NULL},",
    "    {doc_open_docx, doc_close, doc_count, doc_title_of, doc_load, docx_image_fit, docx_probe, doc_book_title, doc_total, doc_offset, NULL},")
open(P, "w", encoding="utf-8").write(s)
print("patched", P)
