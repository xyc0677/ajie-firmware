#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""一次性补丁脚本：给 main/book/book_comic.c 加文字型 PDF 抽取（复用它已有的 xref / 对象流 / 页树解析）。
One-off patch script: add text-PDF extraction to book_comic.c, reusing its xref / object-stream / page-tree parser."""
import sys

P = "main/book/book_comic.c"
s = open(P, encoding="utf-8").read()


def rep(old, new, count=1):
    global s
    if s.count(old) != count:
        sys.exit(f"anchor count {s.count(old)} != {count}: {old[:70]!r}")
    s = s.replace(old, new)


rep('#include "book_image.h"\n', '#include "book_enc.h"\n#include "book_image.h"\n')

# open_pdf：文字模式保留 xref 与页对象号 / text mode keeps the xref and page object numbers
rep("static size_t s_nonjpeg;\n", """static size_t s_nonjpeg;
static bool s_keep_xref;   // 文字模式：open_pdf 结束后保留 xref 与页对象号 / text mode: keep the xref and page objects after open_pdf
static bool s_text_ok;     // 这份 PDF 是文字型（没有 JPEG 页）/ this PDF is a text PDF (no JPEG page)
static int* s_pobj;        // 每页的页对象号 / per-page page object number
static int* s_pres;        // 每页资源字典所在对象（可能是祖先页树节点）/ per-page object holding the resources (maybe an ancestor)
""")
rep("""        add_page(&pick);
    }
    obj_free(&o);""", """        const size_t before = s_pages;
        add_page(&pick);
        if (s_pobj && s_pages > before) {
            s_pobj[before] = num;
            s_pres[before] = has_res ? num : res_holder;
        }
    }
    obj_free(&o);""")
rep("    s_nobj = 0; s_root_obj = 0; s_encrypted = false; s_nonjpeg = 0;\n    esp_err_t err = ESP_OK;\n    if (!s_xoff || !s_xidx || !s_xtype || !s_ppage) { s_error = \"内存不足\"; err = ESP_ERR_NO_MEM; goto done; }",
    """    s_nobj = 0; s_root_obj = 0; s_encrypted = false; s_nonjpeg = 0; s_text_ok = false;
    if (s_keep_xref) { s_pobj = ps_alloc(sizeof(int) * BOOK_COMIC_PAGES_MAX); s_pres = ps_alloc(sizeof(int) * BOOK_COMIC_PAGES_MAX); }
    esp_err_t err = ESP_OK;
    if (!s_xoff || !s_xidx || !s_xtype || !s_ppage || (s_keep_xref && (!s_pobj || !s_pres))) { s_error = "内存不足"; err = ESP_ERR_NO_MEM; goto done; }""")
rep("""    s_size_key = (uint32_t)size;
done:
    free(s_xoff); free(s_xidx); free(s_xtype);
    s_xoff = NULL; s_xidx = NULL; s_xtype = NULL;
    free(s_stm_buf); s_stm_buf = NULL; s_stm_num = -1;
    return err;""", """    s_size_key = (uint32_t)size;
    s_text_ok = !jpeg && !s_nonjpeg && s_pages > 0;
done:
    if (s_keep_xref && s_text_ok) return err;  // 文字型 PDF：留着 xref 给抽取用 / text PDF: keep the xref for extraction
    free(s_xoff); free(s_xidx); free(s_xtype);
    s_xoff = NULL; s_xidx = NULL; s_xtype = NULL;
    free(s_stm_buf); s_stm_buf = NULL; s_stm_num = -1;
    free(s_pobj); free(s_pres); s_pobj = NULL; s_pres = NULL;
    return err;""")

TEXT = r'''
/* ---- 文字型 PDF：抽取可复制文字 / Text PDF: extract the copyable text ----
 * 思路：页树给出每页的内容流；内容流里按 Tf/Td/Tm/T*/Tj/TJ 等文字操作符取字符串，字体编码用 ToUnicode（CMap 的 bfchar/bfrange）、
 * WinAnsi 或 MacRoman 转 Unicode；按纵坐标变化分行，再把行合并成段。位置、栏、表格、图片都丢弃。没有 ToUnicode 的 Type0/CID 字体取不出字。
 * Idea: the page tree gives each page's content streams; the text operators yield strings, which a font's ToUnicode CMap (bfchar/bfrange), WinAnsi or
 * MacRoman turns into Unicode; lines split on vertical movement and merge into paragraphs. Layout, columns, tables and images are dropped.
 * Type0/CID fonts without a ToUnicode map yield no text. The PDF structure follows section 7 and 9 of the PDF 1.7 specification. */
#ifndef BOOK_PDF_TEXT
#define BOOK_PDF_TEXT 1
#endif
#if BOOK_PDF_TEXT
static const uint16_t k_mac[128] = {
    0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9, 0x00E8,
    0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC,
    0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8,
    0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8,
    0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, 0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4,
    0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7,
};
static const uint16_t k_cp1252[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

#define PDFT_PAGE_TEXT_MAX (1024u * 1024u)
#define PF_CACHE 24
#define PF_RANGES_MAX 20000
typedef struct { uint32_t lo, hi, dst; } cmap_rng_t;
typedef struct {
    int obj;
    uint8_t kind;      ///< 0 WinAnsi/Latin-1，1 MacRoman，2 没有 ToUnicode 的 CID 字体（取不出字）/ 0 WinAnsi, 1 MacRoman, 2 CID without ToUnicode
    uint8_t clen;      ///< 字符码字节数：1 或 2 / bytes per character code: 1 or 2
    cmap_rng_t* rng;
    size_t nrng;
} pfont_t;
static pfont_t s_pf[PF_CACHE];
static unsigned s_npf;
static bool s_tmode;
static char s_tpath[256];
static size_t s_undecoded;  // 取不出字的字符码个数（统计用）/ count of character codes that could not be decoded

typedef struct { char* p; size_t len, cap; bool failed; } tbuf_t;
static void tb_add(tbuf_t* b, const char* s, size_t n) {
    if (b->failed || !n) return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap < b->len + n + 1) cap *= 2;
        if (cap > PDFT_PAGE_TEXT_MAX * 2) { b->failed = true; return; }
        char* np = heap_caps_realloc(b->p, cap, PSRAM);
        if (!np) { b->failed = true; return; }
        b->p = np;
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}
static void tb_cp(tbuf_t* b, uint32_t cp) {
    if (cp == 0 || cp == 0xFEFF || (cp < 0x20 && cp != '\t')) return;
    if (cp == 0xA0 || cp == '\t') cp = ' ';
    if (cp >= 0xFB00 && cp <= 0xFB06) {  // 连字拆开 / expand ligatures
        static const char* const lig[] = {"ff", "fi", "fl", "ffi", "ffl", "st", "st"};
        tb_add(b, lig[cp - 0xFB00], strlen(lig[cp - 0xFB00]));
        return;
    }
    char u[4];
    size_t n = book_enc_put_utf8(cp, u);
    tb_add(b, u, n);
}

static void pf_free_all(void) {
    for (unsigned i = 0; i < s_npf; i++) free(s_pf[i].rng);
    memset(s_pf, 0, sizeof(s_pf));
    s_npf = 0;
}

static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
// "<....>" 十六进制串，返回数值（至多 8 位）与位数。 / A "<....>" hex string: its value (at most 8 digits) and the digit count.
static const char* cmap_hex(const char* p, const char* e, uint32_t* v, int* digits) {
    p = ws(p, e);
    if (p >= e || *p != '<') return NULL;
    ++p;
    uint32_t x = 0;
    int dg = 0;
    while (p < e && *p != '>') {
        int h = hex_digit(*p);
        if (h >= 0) { if (dg < 8) x = x << 4 | (uint32_t)h; dg++; }
        ++p;
    }
    if (p >= e) return NULL;
    *v = x;
    *digits = dg;
    return p + 1;
}
// UTF-16BE 的十六进制目标（一个或两个码元）取第一个码点。 / A UTF-16BE hex destination (one or two units): the first code point.
static uint32_t cmap_dst(uint32_t v, int digits) {
    if (digits > 4) {
        uint32_t hi = v >> 16, lo = v & 0xFFFF;
        if (hi >= 0xD800 && hi < 0xDC00 && lo >= 0xDC00 && lo < 0xE000) return 0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00);
        return hi;
    }
    return v;
}
static int rng_cmp(const void* a, const void* b) {
    const cmap_rng_t *x = a, *y = b;
    return x->lo < y->lo ? -1 : x->lo > y->lo ? 1 : 0;
}

// 解析 ToUnicode CMap：bfchar、bfrange（含数组形式）和 codespacerange（决定字符码是 1 还是 2 字节）。
// Parse a ToUnicode CMap: bfchar, bfrange (array form too) and codespacerange (it decides whether codes are 1 or 2 bytes).
static void cmap_parse(pfont_t* f, const char* d, size_t n) {
    const char* e = d + n;
    f->rng = ps_alloc(sizeof(cmap_rng_t) * PF_RANGES_MAX);
    if (!f->rng) return;
    const char* p = d;
    while (p < e) {
        const char* q = NULL;
        if ((q = memchr(p, 'b', (size_t)(e - p))) == NULL) break;
        p = q;
        if (e - p > 11 && !memcmp(p, "beginbfchar", 11)) {
            p += 11;
            for (;;) {
                uint32_t a, b;
                int da, db;
                const char* r = cmap_hex(p, e, &a, &da);
                if (!r) break;
                r = cmap_hex(r, e, &b, &db);
                if (!r) break;
                if (f->nrng < PF_RANGES_MAX) { f->rng[f->nrng++] = (cmap_rng_t){a, a, cmap_dst(b, db)}; }
                p = r;
            }
        } else if (e - p > 12 && !memcmp(p, "beginbfrange", 12)) {
            p += 12;
            for (;;) {
                uint32_t lo, hi, dst;
                int dl, dh, dd;
                const char* r = cmap_hex(p, e, &lo, &dl);
                if (!r) break;
                r = cmap_hex(r, e, &hi, &dh);
                if (!r) break;
                r = ws(r, e);
                if (r < e && *r == '[') {
                    ++r;
                    for (uint32_t c = lo; c <= hi && c - lo < 65536; c++) {
                        const char* r2 = cmap_hex(r, e, &dst, &dd);
                        if (!r2) break;
                        if (f->nrng < PF_RANGES_MAX) f->rng[f->nrng++] = (cmap_rng_t){c, c, cmap_dst(dst, dd)};
                        r = r2;
                    }
                    while (r < e && *r != ']') ++r;
                    p = r < e ? r + 1 : e;
                } else {
                    r = cmap_hex(r, e, &dst, &dd);
                    if (!r) break;
                    if (f->nrng < PF_RANGES_MAX && hi >= lo) f->rng[f->nrng++] = (cmap_rng_t){lo, hi, cmap_dst(dst, dd)};
                    p = r;
                }
            }
        } else if (e - p > 19 && !memcmp(p, "begincodespacerange", 19)) {
            p += 19;
            uint32_t a, b;
            int da, db;
            const char* r = cmap_hex(p, e, &a, &da);
            if (r && cmap_hex(r, e, &b, &db)) f->clen = da <= 2 ? 1 : 2;
        } else p++;
    }
    qsort(f->rng, f->nrng, sizeof(cmap_rng_t), rng_cmp);
}

static uint32_t cmap_lookup(const pfont_t* f, uint32_t code) {
    size_t lo = 0, hi = f->nrng;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (f->rng[mid].hi < code) lo = mid + 1; else hi = mid;
    }
    // 范围可能重叠（后来的覆盖）：向后找第一个包含 code 的 / ranges may overlap: take the first that contains the code
    for (; lo < f->nrng && f->rng[lo].lo <= code; lo++) if (code >= f->rng[lo].lo && code <= f->rng[lo].hi) return f->rng[lo].dst + (code - f->rng[lo].lo);
    return 0;
}

// 取字体对象的编码信息（缓存）。 / Fetch a font object's encoding information (cached).
static pfont_t* pdf_font(int obj) {
    for (unsigned i = 0; i < s_npf; i++) if (s_pf[i].obj == obj) return &s_pf[i];
    if (s_npf >= PF_CACHE) pf_free_all();
    pfont_t* f = &s_pf[s_npf];
    memset(f, 0, sizeof(*f));
    f->obj = obj;
    f->clen = 1;
    pdf_obj_t o;
    if (!obj_get(obj, &o)) { s_npf++; return f; }
    const bool type0 = name_is(dict_get(o.body, o.end, "/Subtype"), o.end, "/Type0");
    const char* enc = dict_get(o.body, o.end, "/Encoding");
    if (enc && name_is(enc, o.end, "/MacRomanEncoding")) f->kind = 1;
    if (type0) { f->clen = 2; f->kind = 2; }
    int tu = ref_at(dict_get(o.body, o.end, "/ToUnicode"), o.end);
    obj_free(&o);
    if (tu > 0) {
        pdf_obj_t to;
        if (obj_get(tu, &to)) {
            size_t n = 0;
            uint8_t* d = stream_bytes(&to, 4u * 1024u * 1024u, &n);
            obj_free(&to);
            if (d) {
                if (type0) f->clen = 2;
                cmap_parse(f, (const char*)d, n);
                free(d);
                if (f->nrng) f->kind = 3;  // 以 ToUnicode 为准 / ToUnicode rules
            }
        }
    }
    s_npf++;
    return f;
}

// 字符串里的一个字符码 → Unicode。 / One character code of a string → Unicode.
static void show_code(tbuf_t* out, const pfont_t* f, uint32_t code) {
    uint32_t cp = 0;
    if (f && f->kind == 3) {
        cp = cmap_lookup(f, code);
        if (!cp && code < 0x100 && f->clen == 1) cp = code >= 0x20 ? code : 0;
    } else if (f && f->kind == 2) { s_undecoded++; return; }
    else if (f && f->kind == 1) cp = code >= 0x80 ? k_mac[code - 0x80] : code;
    else cp = code >= 0x80 && code < 0xA0 ? k_cp1252[code - 0x80] : code;
    if (!cp) { s_undecoded++; return; }
    tb_cp(out, cp);
}

// 字面串 (...) 或十六进制串 <...> 的原始字节。 / The raw bytes of a literal (...) or hex <...> string.
static size_t pdf_str_bytes(const uint8_t* s, size_t n, bool hex, uint8_t* out, size_t cap) {
    size_t o = 0;
    if (hex) {
        int hi = -1;
        for (size_t i = 0; i < n && o < cap; i++) {
            int h = hex_digit((char)s[i]);
            if (h < 0) continue;
            if (hi < 0) hi = h; else { out[o++] = (uint8_t)(hi << 4 | h); hi = -1; }
        }
        if (hi >= 0 && o < cap) out[o++] = (uint8_t)(hi << 4);
        return o;
    }
    for (size_t i = 0; i < n && o < cap; i++) {
        uint8_t c = s[i];
        if (c != '\\') { out[o++] = c; continue; }
        if (++i >= n) break;
        c = s[i];
        switch (c) {
        case 'n': out[o++] = '\n'; break;
        case 'r': out[o++] = '\r'; break;
        case 't': out[o++] = '\t'; break;
        case 'b': out[o++] = '\b'; break;
        case 'f': out[o++] = '\f'; break;
        case '\r': if (i + 1 < n && s[i + 1] == '\n') ++i; break;
        case '\n': break;
        default:
            if (c >= '0' && c <= '7') {
                unsigned v = (unsigned)(c - '0');
                for (int k = 0; k < 2 && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '7'; k++) v = v * 8 + (unsigned)(s[++i] - '0');
                out[o++] = (uint8_t)v;
            } else out[o++] = c;
        }
    }
    return o;
}

typedef struct { char k; double d; const uint8_t* p; size_t n; } ptok_t;
#define PT_STACK 600
typedef struct {
    tbuf_t out;
    pfont_t* font;
    double fsize, scale, x, y, lead, last_y, last_gap, prev_x, prev_est;
    bool have_y, new_run;
    size_t run_chars;
    // 页面资源里的字体字典（可能在祖先节点里）。 / The font dictionary of the page resources (maybe on an ancestor node).
    pdf_obj_t res_obj, fonts_obj;
    const char* fonts_body;
    const char* fonts_end;
} pctx_t;

static bool is_cjk_cp(uint32_t cp) { return (cp >= 0x2E80 && cp <= 0xA4CF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF00 && cp <= 0xFFEF); }

static double eff_size(const pctx_t* c) { double s = c->fsize * (c->scale > 0 ? c->scale : 1.0); return s > 0 ? s : 10.0; }

// 开始新一段文字前：按纵坐标变化决定换行/换段，同一行里隔得远就补空格。
// Before a run of text: vertical movement decides a line or paragraph break; a big horizontal gap on one line adds a space.
static void before_show(pctx_t* c) {
    if (!c->new_run) return;
    c->new_run = false;
    const double eff = eff_size(c);
    if (!c->have_y) { c->have_y = true; c->last_y = c->y; c->prev_x = c->x; c->run_chars = 0; return; }
    double dy = c->y - c->last_y;
    if (dy < 0) dy = -dy;
    if (dy > 0.4 * eff) {
        bool para = c->last_gap > 0 && dy > 1.7 * c->last_gap && dy > 1.3 * eff;
        tb_add(&c->out, para ? "\x02" : "\x01", 1);
        c->last_gap = dy;
    } else if (c->out.len && c->out.p[c->out.len - 1] != ' ' && c->out.p[c->out.len - 1] != '\x01' && c->out.p[c->out.len - 1] != '\x02') {
        double gap = c->x - c->prev_x;
        if (gap > c->prev_est * 1.3 + 0.15 * eff) tb_add(&c->out, " ", 1);
    }
    c->last_y = c->y;
    c->prev_x = c->x;
    c->run_chars = 0;
}

static void show_string(pctx_t* c, const ptok_t* t) {
    uint8_t buf[2048];
    size_t n = pdf_str_bytes(t->p, t->n, t->k == 'h', buf, sizeof(buf));
    before_show(c);
    const size_t clen = c->font ? c->font->clen : 1;
    const size_t before = c->out.len;
    for (size_t i = 0; i + clen <= n; i += clen) {
        uint32_t code = clen == 2 ? (uint32_t)buf[i] << 8 | buf[i + 1] : buf[i];
        show_code(&c->out, c->font, code);
    }
    // 估计这一段的宽度（拉丁字约 0.5 em，汉字 1 em）。 / Estimate the run width (Latin about 0.5 em, CJK 1 em).
    double w = 0;
    for (size_t k = before; k < c->out.len;) {
        uint32_t cp;
        size_t q = book_enc_next(BOOK_ENC_UTF8, (const uint8_t*)c->out.p + k, c->out.len - k, &cp);
        if (!q) break;
        w += is_cjk_cp(cp) ? 1.0 : 0.5;
        k += q;
    }
    c->prev_est = w * eff_size(c);
}

static bool pdf_font_by_name(pctx_t* c, const uint8_t* name, size_t n) {
    char key[40];
    if (!c->fonts_body || n + 2 >= sizeof(key)) return false;
    key[0] = '/';
    memcpy(key + 1, name, n);
    key[n + 1] = 0;
    const char* v = dict_get(c->fonts_body, c->fonts_end, key);
    int ref = v ? ref_at(v, c->fonts_end) : -1;
    if (ref <= 0) return false;
    c->font = pdf_font(ref);
    return true;
}

static void pdf_run(pctx_t* c, const uint8_t* d, size_t n) {
    ptok_t* st = ps_alloc(sizeof(ptok_t) * PT_STACK);
    if (!st) return;
    size_t sp = 0, i = 0;
    while (i < n && !c->out.failed) {
        uint8_t ch = d[i];
        if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t' || ch == '\f' || ch == 0) { i++; continue; }
        if (ch == '%') { while (i < n && d[i] != '\n' && d[i] != '\r') i++; continue; }
        if (ch == '(') {
            size_t j = i + 1;
            int depth = 1;
            while (j < n && depth) {
                if (d[j] == '\\') { j += 2; continue; }
                if (d[j] == '(') depth++;
                else if (d[j] == ')') depth--;
                j++;
            }
            if (sp < PT_STACK) st[sp++] = (ptok_t){'s', 0, d + i + 1, j > i + 2 ? j - i - 2 : 0};
            i = j;
            continue;
        }
        if (ch == '<' && i + 1 < n && d[i + 1] == '<') {  // 字典：整个跳过 / a dictionary: skipped whole
            int depth = 0;
            while (i + 1 < n) {
                if (d[i] == '<' && d[i + 1] == '<') { depth++; i += 2; }
                else if (d[i] == '>' && d[i + 1] == '>') { depth--; i += 2; if (!depth) break; }
                else i++;
            }
            sp = 0;
            continue;
        }
        if (ch == '<') {
            size_t j = i + 1;
            while (j < n && d[j] != '>') j++;
            if (sp < PT_STACK) st[sp++] = (ptok_t){'h', 0, d + i + 1, j - i - 1};
            i = j + 1;
            continue;
        }
        if (ch == '[' || ch == ']') { if (sp < PT_STACK) st[sp++] = (ptok_t){(char)ch, 0, NULL, 0}; i++; continue; }
        if (ch == '/') {
            size_t j = i + 1;
            while (j < n && !is_delim((char)d[j])) j++;
            if (sp < PT_STACK) st[sp++] = (ptok_t){'/', 0, d + i + 1, j - i - 1};
            i = j;
            continue;
        }
        if (ch == '{' || ch == '}' || ch == ')' || ch == '>') { i++; continue; }
        size_t j = i;
        while (j < n && !is_delim((char)d[j])) j++;
        if (j == i) { i++; continue; }
        const char* w = (const char*)d + i;
        const size_t wl = j - i;
        if (isdigit((unsigned char)w[0]) || w[0] == '-' || w[0] == '+' || w[0] == '.') {
            char nb[32];
            size_t l = wl < sizeof(nb) - 1 ? wl : sizeof(nb) - 1;
            memcpy(nb, w, l);
            nb[l] = 0;
            if (sp < PT_STACK) st[sp++] = (ptok_t){'n', strtod(nb, NULL), NULL, 0};
            i = j;
            continue;
        }
        i = j;
        // 运算符 / an operator
        #define OP(s2) (wl == sizeof(s2) - 1 && !memcmp(w, s2, wl))
        if (OP("BT")) { c->new_run = true; }
        else if (OP("Tf") && sp >= 2 && st[sp - 2].k == '/') {
            pdf_font_by_name(c, st[sp - 2].p, st[sp - 2].n);
            c->fsize = st[sp - 1].d < 0 ? -st[sp - 1].d : st[sp - 1].d;
        } else if ((OP("Td") || OP("TD")) && sp >= 2) {
            c->x += st[sp - 2].d;
            c->y += st[sp - 1].d;
            if (OP("TD")) c->lead = -st[sp - 1].d;
            c->new_run = true;
        } else if (OP("Tm") && sp >= 6) {
            c->x = st[sp - 2].d;
            c->y = st[sp - 1].d;
            double d4 = st[sp - 3].d;
            c->scale = d4 < 0 ? -d4 : d4;
            c->new_run = true;
        } else if (OP("T*")) { c->y -= c->lead; c->new_run = true; }
        else if (OP("TL") && sp >= 1) c->lead = st[sp - 1].d;
        else if (OP("Tj") && sp >= 1 && (st[sp - 1].k == 's' || st[sp - 1].k == 'h')) show_string(c, &st[sp - 1]);
        else if ((OP("'") || OP("\"")) && sp >= 1 && (st[sp - 1].k == 's' || st[sp - 1].k == 'h')) {
            c->y -= c->lead;
            c->new_run = true;
            show_string(c, &st[sp - 1]);
        } else if (OP("TJ")) {
            size_t a = sp;
            while (a > 0 && st[a - 1].k != '[') a--;
            for (size_t k = a; k < sp; k++) {
                if (st[k].k == 's' || st[k].k == 'h') show_string(c, &st[k]);
                else if (st[k].k == 'n' && st[k].d < -250 && c->out.len && c->out.p[c->out.len - 1] != ' ') tb_add(&c->out, " ", 1);
            }
        } else if (OP("BI")) {  // 内嵌图片：跳到 EI / an inline image: skip to EI
            while (i + 2 < n && !(isspace(d[i]) && d[i + 1] == 'E' && d[i + 2] == 'I')) i++;
        }
        #undef OP
        sp = 0;
    }
    free(st);
}

// 解出页 idx 的全部内容流（拼起来，调用方 free）。 / The decompressed content streams of page idx, concatenated (caller frees).
static uint8_t* pdf_page_content(int pageobj, size_t* out_len) {
    *out_len = 0;
    pdf_obj_t o;
    if (!obj_get(pageobj, &o)) return NULL;
    const char* cv = dict_get(o.body, o.end, "/Contents");
    int refs[64];
    int nrefs = 0;
    if (cv) {
        int r = ref_at(cv, o.end);
        if (r > 0) {
            pdf_obj_t co;
            if (obj_get(r, &co)) {
                const char* p = ws(co.body, co.end);
                if (p < co.end && *p == '[') {  // /Contents 是引用到数组的间接对象 / an indirect object holding the array
                    ++p;
                    for (;;) { p = ws(p, co.end); if (p >= co.end || *p == ']' || nrefs >= 64) break; int rr = ref_at(p, co.end); p = skip_obj(p, co.end); if (rr > 0) refs[nrefs++] = rr; }
                } else refs[nrefs++] = r;
                obj_free(&co);
            }
        } else {
            const char* p = ws(cv, o.end);
            if (p < o.end && *p == '[') {
                ++p;
                for (;;) { p = ws(p, o.end); if (p >= o.end || *p == ']' || nrefs >= 64) break; int rr = ref_at(p, o.end); p = skip_obj(p, o.end); if (rr > 0) refs[nrefs++] = rr; }
            }
        }
    }
    obj_free(&o);
    uint8_t* all = NULL;
    size_t len = 0, cap = 0;
    for (int k = 0; k < nrefs; k++) {
        pdf_obj_t so;
        if (!obj_get(refs[k], &so)) continue;
        size_t n = 0;
        uint8_t* d = stream_bytes(&so, 4u * 1024u * 1024u, &n);
        obj_free(&so);
        if (!d) continue;
        if (len + n + 2 > cap) {
            size_t nc = (len + n + 2) * 2;
            uint8_t* na = heap_caps_realloc(all, nc, PSRAM);
            if (!na) { free(d); break; }
            all = na;
            cap = nc;
        }
        memcpy(all + len, d, n);
        len += n;
        all[len++] = '\n';
        free(d);
    }
    *out_len = len;
    return all;
}

// 把带 \x01（换行）和 \x02（换段）标记的原始文字整理成“段落以 \n 分隔”的 UTF-8。
// Turn the raw text with \x01 (line break) and \x02 (paragraph break) markers into UTF-8 with one paragraph per \n.
static void pdf_paragraphs(const char* raw, size_t n, tbuf_t* out) {
    // 先量行长：行内字符数的最大值，用来判断“短行 = 段末”。 / First the longest line, to treat short lines as paragraph ends.
    size_t maxc = 0, cur = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c == 1 || c == 2) { if (cur > maxc) maxc = cur; cur = 0; }
        else if ((c & 0xC0) != 0x80) cur++;
    }
    if (cur > maxc) maxc = cur;
    size_t line_start = 0, line_chars = 0;
    for (size_t i = 0; i <= n; i++) {
        unsigned char c = i < n ? (unsigned char)raw[i] : 1;
        if (c != 1 && c != 2 && i < n) { if ((c & 0xC0) != 0x80) line_chars++; continue; }
        // 一行结束：[line_start, i)。 / A line ends: [line_start, i).
        size_t ls = line_start, le = i;
        while (ls < le && raw[ls] == ' ') ls++;
        while (le > ls && raw[le - 1] == ' ') le--;
        if (le > ls) {
            // 与上一行的连接：连字符行尾去掉连字符直接接，汉字与汉字直接接，其余补一个空格。
            // Join to the previous line: drop a trailing hyphen, join CJK directly, otherwise add a space.
            if (out->len && out->p[out->len - 1] != '\n') {
                char last = out->p[out->len - 1];
                uint32_t nxt;
                size_t q = book_enc_next(BOOK_ENC_UTF8, (const uint8_t*)raw + ls, le - ls, &nxt);
                bool cjk_join = (unsigned char)last >= 0x80 && q && is_cjk_cp(nxt);
                if (last == '-' && out->len >= 2 && isalpha((unsigned char)out->p[out->len - 2]) && q && nxt < 128 && islower((int)nxt)) out->len--;
                else if (!cjk_join && last != ' ') tb_add(out, " ", 1);
            }
            tb_add(out, raw + ls, le - ls);
            // 本行之后是否分段：显式换段标记，或本行明显比最长行短。 / Break after this line: an explicit marker, or it is clearly shorter than the longest line.
            bool brk = c == 2 || (maxc >= 12 && line_chars * 10 < maxc * 6);
            if (i >= n) brk = true;
            if (brk) tb_add(out, "\n", 1);
        }
        line_start = i + 1;
        line_chars = 0;
    }
}

esp_err_t book_pdf_text_page(size_t i, char** utf8, size_t* len) {
    *utf8 = NULL;
    *len = 0;
    if (!s_tmode || i >= s_pages) return ESP_ERR_INVALID_ARG;
    size_t cn = 0;
    uint8_t* content = pdf_page_content(s_pobj[i], &cn);
    pctx_t c;
    memset(&c, 0, sizeof(c));
    c.lead = 12;
    c.scale = 1;
    c.new_run = true;
    // 页面资源 -> /Font 字典 / page resources -> the /Font dictionary
    pdf_obj_t holder;
    if (obj_get(s_pres[i], &holder)) {
        const char* rv = dict_get(holder.body, holder.end, "/Resources");
        const char* rb = rv;
        const char* re = holder.end;
        int rr = rv ? ref_at(rv, holder.end) : -1;
        if (rr > 0 && obj_get(rr, &c.res_obj)) { rb = c.res_obj.body; re = c.res_obj.end; }
        const char* fv = rb ? dict_get(rb, re, "/Font") : NULL;
        if (fv) {
            int fr = ref_at(fv, re);
            if (fr > 0 && obj_get(fr, &c.fonts_obj)) { c.fonts_body = c.fonts_obj.body; c.fonts_end = c.fonts_obj.end; }
            else { c.fonts_body = fv; c.fonts_end = re; }
        }
        // 字体字典的指针借自 holder/res_obj/fonts_obj 的缓冲，整页处理完再放。 / The font dict pointers borrow those buffers; freed after the page.
        if (content && cn) pdf_run(&c, content, cn);
        obj_free(&c.fonts_obj);
        obj_free(&c.res_obj);
        obj_free(&holder);
    }
    free(content);
    tbuf_t res = {0};
    if (c.out.p) pdf_paragraphs(c.out.p, c.out.len, &res);
    free(c.out.p);
    if (c.out.failed || res.failed) { free(res.p); return ESP_ERR_NO_MEM; }
    if (!res.p) { res.p = ps_alloc(1); if (res.p) res.p[0] = 0; }
    *utf8 = res.p;
    *len = res.len;
    return res.p ? ESP_OK : ESP_ERR_NO_MEM;
}

void book_pdf_text_close(void) {
    if (!s_tmode) return;
    s_tmode = false;
    pf_free_all();
    free(s_xoff); free(s_xidx); free(s_xtype);
    s_xoff = NULL; s_xidx = NULL; s_xtype = NULL;
    free(s_stm_buf); s_stm_buf = NULL; s_stm_num = -1;
    free(s_pobj); free(s_pres); s_pobj = NULL; s_pres = NULL;
    s_tpath[0] = 0;
    book_comic_close();
}

esp_err_t book_pdf_text_open(const char* path) {
    if (!path) return ESP_ERR_INVALID_ARG;
    if (s_tmode && !strcmp(s_tpath, path)) return ESP_OK;  // probe 已经打开了 / the probe already opened it
    book_pdf_text_close();
    book_comic_close();
    s_error = "";
    snprintf(s_root, sizeof(s_root), "%s", path);
    s_keep_xref = true;
    esp_err_t err = open_pdf(path);
    s_keep_xref = false;
    if (!s_text_ok) {
        const char* e = s_error;
        s_tmode = true;  // 让 close 释放 open_pdf 留下的东西 / let close release what open_pdf left behind
        book_pdf_text_close();
        s_error = e;
        return err == ESP_OK ? ESP_ERR_NOT_SUPPORTED : err;
    }
    s_tmode = true;
    snprintf(s_tpath, sizeof(s_tpath), "%s", path);
    s_undecoded = 0;
    return ESP_OK;
}

size_t book_pdf_text_pages(void) { return s_tmode ? s_pages : 0; }
size_t book_pdf_text_undecoded(void) { return s_undecoded; }

bool book_pdf_text_probe(const char* path) {
    const char* ext = path ? strrchr(path, '.') : NULL;
    if (!ext || strcasecmp(ext, ".pdf")) return false;
    if (book_pdf_text_open(path) != ESP_OK) return false;
    // 前几页里至少有一页取得出字，否则按图片书处理。 / At least one of the first pages must yield text, else treat it as a picture book.
    for (size_t i = 0; i < s_pages && i < 6; i++) {
        char* t = NULL;
        size_t n = 0;
        if (book_pdf_text_page(i, &t, &n) == ESP_OK) {
            bool has = n > 2;
            free(t);
            if (has) return true;
        }
    }
    book_pdf_text_close();
    return false;
}
#else
void book_pdf_text_close(void) {}
esp_err_t book_pdf_text_open(const char* path) { (void)path; return ESP_ERR_NOT_SUPPORTED; }
size_t book_pdf_text_pages(void) { return 0; }
size_t book_pdf_text_undecoded(void) { return 0; }
esp_err_t book_pdf_text_page(size_t i, char** utf8, size_t* len) { (void)i; *utf8 = NULL; *len = 0; return ESP_ERR_NOT_SUPPORTED; }
bool book_pdf_text_probe(const char* path) { (void)path; return false; }
#endif
'''
s = s.rstrip("\n") + "\n" + TEXT
open(P, "w", encoding="utf-8").write(s)

H = "main/book/book_comic.h"
h = open(H, encoding="utf-8").read()
h = h.rstrip("\n") + '''

/* ---- 文字型 PDF / Text PDF ----
 * 页数 book_pdf_text_pages()，每页的文字 book_pdf_text_page()（UTF-8，PSRAM，调用方 free，段落以 '\\n' 分隔，可能为空）。
 * book_pdf_text_probe 先试着当文字型打开并保持（后面的 book_pdf_text_open 同一路径直接复用）；扫描版/漫画/加密/损坏返回 false 且不保持。
 * Pages via book_pdf_text_pages(), each page's text via book_pdf_text_page() (UTF-8, PSRAM, caller frees, paragraphs separated by '\\n', may be empty).
 * book_pdf_text_probe tries to open the file as a text PDF and keeps it open (a later book_pdf_text_open of the same path reuses it); a scanned,
 * comic, encrypted or broken PDF returns false and nothing is kept. */
bool book_pdf_text_probe(const char* path);
esp_err_t book_pdf_text_open(const char* path);
void book_pdf_text_close(void);
size_t book_pdf_text_pages(void);
esp_err_t book_pdf_text_page(size_t i, char** utf8, size_t* len);
/// 取不出字的字符码个数（没有 ToUnicode 的 CID 字体）。/ How many character codes could not be decoded (CID fonts without ToUnicode).
size_t book_pdf_text_undecoded(void);
'''
open(H, "w", encoding="utf-8").write(h)
print("patched book_comic.c/.h")
