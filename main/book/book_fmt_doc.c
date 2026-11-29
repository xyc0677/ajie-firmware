/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：HTML / Markdown / RTF / DOCX 书源后端。开书时把整份文档转成一份 HTML（PSRAM，至多 2 MiB），按标题和大小切章，
 *       章节交给 html_to_blocks。全部是自写代码，没有第三方解析库。
 * English: HTML / Markdown / RTF / DOCX backends. Opening converts the document into one HTML buffer (PSRAM, at most
 *          2 MiB) that is split into chapters by headings and size; chapters go through html_to_blocks. All code is
 *          written for this project, with no third-party parser.
 */
#include "book_fmt_internal.h"
#include "book_enc.h"
#include "book_image.h"
#include "zip_reader.h"
#include "esp_heap_caps.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define DOC_SRC_MAX (2u * 1024u * 1024u)
#define DOC_CH_MAX 2048
#define DOC_CH_MIN 4096
#define DOC_CH_CAP (60u * 1024u)
#define DOC_IMG_MAX (2u * 1024u * 1024u)

typedef struct {
    uint32_t off, end;
    char title[48];
} doc_ch_t;

typedef struct {
    char* html;
    size_t len;
    doc_ch_t* ch;
    size_t count;
    char title[64];
    char dir[200];
    book_format_t fmt;
    zip_reader_t* zip;  ///< DOCX：开书后保持打开，读 word/media 里的图片 / DOCX: kept open to read the images in word/media
} doc_t;

/* ---- 读文件并转成 UTF-8 / Read a file as UTF-8 ---- */

static esp_err_t read_all(const char* path, uint8_t** out, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;
    if (fseek(f, 0, SEEK_END)) { fclose(f); return ESP_FAIL; }
    long size = ftell(f);
    if (size < 0) { fclose(f); return ESP_FAIL; }
    if ((unsigned long)size > DOC_SRC_MAX) { fclose(f); return ESP_ERR_INVALID_SIZE; }
    rewind(f);
    uint8_t* buf = book_fmt_alloc((size_t)size + 1);
    if (!buf) { fclose(f); return ESP_ERR_NO_MEM; }
    size_t got = fread(buf, 1, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) { free(buf); return ESP_ERR_INVALID_RESPONSE; }
    buf[got] = 0;
    *out = buf;
    *len = got;
    return ESP_OK;
}

// 在前 2 KB 里找 charset= / encoding= 声明。/ Look for a charset= / encoding= declaration in the first 2 KB.
static bool declared_charset(const uint8_t* s, size_t n, book_enc_t* enc) {
    if (n > 2048) n = 2048;
    for (size_t i = 0; i + 8 < n; i++) {
        if (strncasecmp((const char*)s + i, "charset", 7) && strncasecmp((const char*)s + i, "encoding", 8)) continue;
        size_t j = i + (s[i] == 'c' || s[i] == 'C' ? 7 : 8);
        while (j < n && (s[j] == ' ' || s[j] == '=' || s[j] == '"' || s[j] == '\'')) j++;
        char name[24];
        size_t k = 0;
        while (j < n && k + 1 < sizeof(name) && (isalnum(s[j]) || s[j] == '-' || s[j] == '_')) name[k++] = (char)s[j++];
        name[k] = 0;
        if (k && book_enc_by_name(name, enc)) return true;
    }
    return false;
}

// 读入并转成 UTF-8（BOM、声明、统计识别）。/ Read and convert to UTF-8 (BOM, declaration, statistical detection).
static esp_err_t read_utf8(const char* path, char** out, size_t* len) {
    uint8_t* raw = NULL;
    size_t n = 0;
    esp_err_t err = read_all(path, &raw, &n);
    if (err != ESP_OK) return err;
    size_t bom = 0;
    book_enc_t enc = book_enc_detect(raw, n, false, &bom);
    if (enc == BOOK_ENC_UTF8 || enc == BOOK_ENC_GBK) {
        book_enc_t decl;
        if (declared_charset(raw, n, &decl)) enc = decl;
    }
    if (enc == BOOK_ENC_UTF8) {
        // 就地去 BOM。/ Drop the BOM in place.
        if (bom) memmove(raw, raw + bom, n - bom + 1);
        *out = (char*)raw;
        *len = n - bom;
        return ESP_OK;
    }
    size_t outn = 0;
    char* u = book_enc_to_utf8(enc, raw + bom, n - bom, &outn);
    free(raw);
    if (!u) return ESP_ERR_NO_MEM;
    if (outn > DOC_SRC_MAX) { free(u); return ESP_ERR_INVALID_SIZE; }
    *out = u;
    *len = outn;
    return ESP_OK;
}

/* ---- Markdown → HTML ---- */

static bool cjk_end(const char* s, size_t n) { return n && (unsigned char)s[n - 1] >= 0x80; }

// 行内：**粗** *斜* `码` [文](链接) ![图](路径)，其余转义。/ Inline: **bold** *italic* `code` [text](link) ![alt](path); escape the rest.
static void md_inline(book_sb_t* sb, const char* s, size_t n) {
    for (size_t i = 0; i < n;) {
        char c = s[i];
        if (c == '\\' && i + 1 < n && strchr("\\`*_{}[]()#+-.!|>", s[i + 1])) { book_sb_text_cp(sb, (unsigned char)s[i + 1]); i += 2; continue; }
        if (c == '!' && i + 1 < n && s[i + 1] == '[') {
            size_t j = i + 2;
            while (j < n && s[j] != ']') j++;
            if (j + 1 < n && s[j + 1] == '(') {
                size_t k = j + 2;
                while (k < n && s[k] != ')' && s[k] != ' ') k++;
                if (k < n) {
                    book_sb_str(sb, "<img src=\"");
                    for (size_t q = j + 2; q < k; q++) { if (s[q] == '"' || s[q] == '<' || s[q] == '>') book_sb_char(sb, '_'); else book_sb_char(sb, s[q]); }
                    book_sb_str(sb, "\"/>");
                    while (k < n && s[k] != ')') k++;
                    i = k + 1;
                    continue;
                }
            }
        }
        if (c == '[') {
            size_t j = i + 1;
            while (j < n && s[j] != ']') j++;
            if (j + 1 < n && s[j + 1] == '(') {
                size_t k = j + 2;
                while (k < n && s[k] != ')') k++;
                if (k < n) { md_inline(sb, s + i + 1, j - i - 1); i = k + 1; continue; }
            }
        }
        if ((c == '*' || c == '_') && i + 1 < n && s[i + 1] == c) {  // 粗体 / bold
            size_t j = i + 2;
            while (j + 1 < n && !(s[j] == c && s[j + 1] == c)) j++;
            if (j + 1 < n) { book_sb_str(sb, "<b>"); md_inline(sb, s + i + 2, j - i - 2); book_sb_str(sb, "</b>"); i = j + 2; continue; }
        }
        if (c == '*' && i + 1 < n && s[i + 1] != ' ') {  // 斜体 / italic
            size_t j = i + 1;
            while (j < n && s[j] != '*') j++;
            if (j < n && j > i + 1) { book_sb_str(sb, "<i>"); md_inline(sb, s + i + 1, j - i - 1); book_sb_str(sb, "</i>"); i = j + 1; continue; }
        }
        if (c == '`') {
            size_t j = i + 1;
            while (j < n && s[j] != '`') j++;
            if (j < n) {
                for (size_t q = i + 1; q < j;) {
                    uint32_t cp;
                    size_t k = book_enc_next(BOOK_ENC_UTF8, (const uint8_t*)s + q, j - q, &cp);
                    book_sb_text_cp(sb, cp);
                    q += k ? k : 1;
                }
                i = j + 1;
                continue;
            }
        }
        uint32_t cp;
        size_t k = book_enc_next(BOOK_ENC_UTF8, (const uint8_t*)s + i, n - i, &cp);
        if (!k) break;
        book_sb_text_cp(sb, cp);
        i += k;
    }
}

static bool md_is_rule(const char* s, size_t n) {
    size_t cnt = 0;
    char ch = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == ' ') continue;
        if (!ch) ch = s[i];
        if (s[i] != ch || (ch != '-' && ch != '*' && ch != '_')) return false;
        cnt++;
    }
    return cnt >= 3;
}

static bool md_is_underline(const char* s, size_t n, char ch) {
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) { if (s[i] == ch) cnt++; else if (s[i] != ' ') return false; }
    return cnt >= 2;
}

static esp_err_t md_to_html(const char* md, size_t len, book_sb_t* sb, char* title, size_t title_cap) {
    bool code = false, para_open = false;
    size_t para_last_len = 0;
    const char* para_last = NULL;
    size_t pos = 0;
    while (pos < len) {
        size_t e = pos;
        while (e < len && md[e] != '\n') e++;
        size_t ln = e - pos;
        const char* l = md + pos;
        if (ln && l[ln - 1] == '\r') ln--;
        size_t next = e < len ? e + 1 : e;
        // 去行首空格（保留给缩进代码）。/ Trim leading spaces.
        size_t ind = 0;
        while (ind < ln && (l[ind] == ' ' || l[ind] == '\t')) ind++;
        const char* t = l + ind;
        size_t tn = ln - ind;
        if (tn >= 3 && (!strncmp(t, "```", 3) || !strncmp(t, "~~~", 3))) {
            if (para_open) { book_sb_str(sb, "</p>\n"); para_open = false; }
            code = !code;
            pos = next;
            continue;
        }
        if (code) {
            book_sb_str(sb, "<p>");
            md_inline(sb, "", 0);
            for (size_t i = 0; i < ln;) {
                uint32_t cp;
                size_t k = book_enc_next(BOOK_ENC_UTF8, (const uint8_t*)l + i, ln - i, &cp);
                book_sb_text_cp(sb, cp);
                i += k ? k : 1;
            }
            book_sb_str(sb, "</p>\n");
            pos = next;
            continue;
        }
        if (!tn) {
            if (para_open) { book_sb_str(sb, "</p>\n"); para_open = false; }
            pos = next;
            continue;
        }
        // 标题 / headings
        size_t hl = 0;
        while (hl < tn && t[hl] == '#') hl++;
        if (hl && hl <= 6 && hl < tn && t[hl] == ' ') {
            if (para_open) { book_sb_str(sb, "</p>\n"); para_open = false; }
            size_t b = hl + 1, en = tn;
            while (en > b && (t[en - 1] == '#' || t[en - 1] == ' ')) en--;
            if (!title[0]) book_fmt_copy_title(t + b, en - b, title, title_cap);
            const char* tag = hl == 1 ? "h1" : hl == 2 ? "h2" : "h3";
            book_sb_char(sb, '<'); book_sb_str(sb, tag); book_sb_char(sb, '>');
            md_inline(sb, t + b, en - b);
            book_sb_str(sb, "</"); book_sb_str(sb, tag); book_sb_str(sb, ">\n");
            pos = next;
            continue;
        }
        // setext 标题：下一行是 === 或 ---。/ Setext heading: the next line is === or ---.
        if (!para_open && next < len) {
            size_t e2 = next;
            while (e2 < len && md[e2] != '\n') e2++;
            size_t l2 = e2 - next;
            if (l2 && md[next + l2 - 1] == '\r') l2--;
            if (md_is_underline(md + next, l2, '=') || (md_is_underline(md + next, l2, '-') && !md_is_rule(t, tn))) {
                bool one = md_is_underline(md + next, l2, '=');
                if (!title[0] && one) book_fmt_copy_title(t, tn, title, title_cap);
                book_sb_str(sb, one ? "<h1>" : "<h2>");
                md_inline(sb, t, tn);
                book_sb_str(sb, one ? "</h1>\n" : "</h2>\n");
                pos = e2 < len ? e2 + 1 : e2;
                continue;
            }
        }
        if (md_is_rule(t, tn)) {
            if (para_open) { book_sb_str(sb, "</p>\n"); para_open = false; }
            book_sb_str(sb, "<hr/>\n");
            pos = next;
            continue;
        }
        // 引用 / blockquote
        if (t[0] == '>') {
            if (para_open) { book_sb_str(sb, "</p>\n"); para_open = false; }
            size_t b = 1;
            while (b < tn && t[b] == ' ') b++;
            book_sb_str(sb, "<blockquote>");
            md_inline(sb, t + b, tn - b);
            book_sb_str(sb, "</blockquote>\n");
            pos = next;
            continue;
        }
        // 列表 / lists
        size_t marker = 0;
        bool ordered = false;
        if (tn > 2 && (t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ') marker = 2;
        else {
            size_t d = 0;
            while (d < tn && isdigit((unsigned char)t[d])) d++;
            if (d && d + 1 < tn && (t[d] == '.' || t[d] == ')') && t[d + 1] == ' ') { marker = d + 2; ordered = true; }
        }
        if (marker) {
            if (para_open) { book_sb_str(sb, "</p>\n"); para_open = false; }
            book_sb_str(sb, "<li>");
            if (ordered) book_sb_add(sb, t, marker);
            else book_sb_str(sb, "\xe2\x80\xa2 ");
            md_inline(sb, t + marker, tn - marker);
            book_sb_str(sb, "</li>\n");
            pos = next;
            continue;
        }
        // 表格行：竖线换成分隔，跳过 ---|--- 行。/ Table rows: pipes become separators; the ---|--- row is skipped.
        if (t[0] == '|' || (strchr(t, '|') && tn > 2 && memchr(t, '|', tn))) {
            bool sep = true;
            for (size_t i = 0; i < tn; i++) if (!strchr("|-: ", t[i])) { sep = false; break; }
            if (para_open) { book_sb_str(sb, "</p>\n"); para_open = false; }
            if (!sep) {
                book_sb_str(sb, "<p>");
                size_t b = t[0] == '|' ? 1 : 0, en = tn;
                if (en > b && t[en - 1] == '|') en--;
                md_inline(sb, t + b, en - b);
                book_sb_str(sb, "</p>\n");
            }
            pos = next;
            continue;
        }
        // 段落：相邻行合并，中文之间不加空格。/ Paragraph: adjacent lines join, with no space between CJK characters.
        if (!para_open) { book_sb_str(sb, "<p>"); para_open = true; }
        else if (!(cjk_end(para_last, para_last_len) && (unsigned char)t[0] >= 0x80)) book_sb_char(sb, ' ');
        md_inline(sb, t, tn);
        para_last = t;
        para_last_len = tn;
        pos = next;
    }
    if (para_open) book_sb_str(sb, "</p>\n");
    return sb->failed ? ESP_ERR_INVALID_SIZE : ESP_OK;
}

/* ---- RTF → HTML ---- */

typedef struct { bool skip; int uc; } rtf_state_t;

typedef struct {
    book_sb_t* sb;
    book_enc_t enc;
    uint8_t pend[8];
    size_t pend_n;
    bool para_open;
} rtf_out_t;

static void rtf_flush(rtf_out_t* o) {
    size_t at = 0;
    while (at < o->pend_n) {
        uint32_t cp;
        size_t k = book_enc_next(o->enc, o->pend + at, o->pend_n - at, &cp);
        if (!k) break;
        // 双字节首字节后还没来第二个字节：留着等下一个。/ A lead byte whose trail has not arrived yet waits.
        if (k == 1 && o->pend[at] >= 0x80 && o->pend_n - at == 1 && (o->enc == BOOK_ENC_GBK || o->enc == BOOK_ENC_BIG5 || o->enc == BOOK_ENC_SJIS)) break;
        if (!o->para_open) { book_sb_str(o->sb, "<p>"); o->para_open = true; }
        book_sb_text_cp(o->sb, cp);
        at += k;
    }
    if (at < o->pend_n) memmove(o->pend, o->pend + at, o->pend_n - at);
    o->pend_n -= at;
}

static void rtf_cp(rtf_out_t* o, uint32_t cp) {
    rtf_flush(o);
    o->pend_n = 0;
    if (!o->para_open) { book_sb_str(o->sb, "<p>"); o->para_open = true; }
    book_sb_text_cp(o->sb, cp);
}

static void rtf_par(rtf_out_t* o) {
    rtf_flush(o);
    o->pend_n = 0;
    if (o->para_open) { book_sb_str(o->sb, "</p>\n"); o->para_open = false; }
}

static bool rtf_dest_skipped(const char* w) {
    static const char* const k[] = {"fonttbl", "colortbl", "stylesheet", "info", "header", "footer", "headerl", "headerr", "footerl",
                                    "footerr", "pict", "object", "fldinst", "generator", "filetbl", "listtable", "listoverridetable",
                                    "revtbl", "themedata", "colorschememapping", "datastore", "latentstyles", "rsidtbl", "xmlnstbl",
                                    "pgdsctbl", "private", "shpinst", "shprslt", "bkmkstart", "bkmkend", "footnote", "annotation"};
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (!strcmp(w, k[i])) return true;
    return false;
}

static esp_err_t rtf_to_html(const char* rtf, size_t len, book_sb_t* sb) {
    rtf_out_t o = {.sb = sb, .enc = BOOK_ENC_CP1252};
    rtf_state_t st[64];
    int depth = 0;
    st[0] = (rtf_state_t){false, 1};
    size_t i = 0;
    int skip_after_u = 0;
    while (i < len && !sb->failed) {
        char c = rtf[i];
        if (c == '{') {
            if (depth + 1 < 64) { st[depth + 1] = st[depth]; depth++; }
            // 紧跟 \* 的是可忽略目的地。/ A destination marked with \* is ignorable.
            if (i + 2 < len && rtf[i + 1] == '\\' && rtf[i + 2] == '*') st[depth].skip = true;
            i++;
            continue;
        }
        if (c == '}') { rtf_flush(&o); if (depth > 0) depth--; i++; continue; }
        if (c == '\r' || c == '\n') { i++; continue; }
        if (c != '\\') {
            if (skip_after_u > 0) { skip_after_u--; i++; continue; }
            if (!st[depth].skip) {
                if ((unsigned char)c == '\t') { o.pend[0] = ' '; o.pend_n = 1; rtf_flush(&o); }
                else if (o.pend_n < sizeof(o.pend)) { o.pend[o.pend_n++] = (uint8_t)c; rtf_flush(&o); }
            }
            i++;
            continue;
        }
        // 控制符 / control
        i++;
        if (i >= len) break;
        char d = rtf[i];
        if (d == '\\' || d == '{' || d == '}') {
            if (!st[depth].skip && skip_after_u == 0) rtf_cp(&o, (unsigned char)d);
            if (skip_after_u > 0) skip_after_u--;
            i++;
            continue;
        }
        if (d == '\'') {
            unsigned v = 0;
            int hex = 0;
            size_t j = i + 1;
            while (j < len && hex < 2 && isxdigit((unsigned char)rtf[j])) { v = v * 16 + (isdigit((unsigned char)rtf[j]) ? rtf[j] - '0' : (tolower(rtf[j]) - 'a' + 10)); j++; hex++; }
            i = j;
            if (skip_after_u > 0) { skip_after_u--; continue; }
            if (!st[depth].skip && o.pend_n < sizeof(o.pend)) { o.pend[o.pend_n++] = (uint8_t)v; rtf_flush(&o); }
            continue;
        }
        if (d == '~') { if (!st[depth].skip) rtf_cp(&o, 0xA0); i++; continue; }
        if (d == '_') { if (!st[depth].skip) rtf_cp(&o, 0x2011); i++; continue; }
        if (d == '-') { i++; continue; }
        if (d == '*') { st[depth].skip = true; i++; continue; }
        if (!isalpha((unsigned char)d)) { i++; continue; }
        char w[24];
        size_t wn = 0;
        while (i < len && isalpha((unsigned char)rtf[i])) { if (wn + 1 < sizeof(w)) w[wn++] = rtf[i]; i++; }
        w[wn] = 0;
        long arg = 0;
        bool has_arg = false;
        int sign = 1;
        if (i < len && rtf[i] == '-') { sign = -1; i++; }
        while (i < len && isdigit((unsigned char)rtf[i])) { arg = arg * 10 + (rtf[i] - '0'); has_arg = true; i++; }
        arg *= sign;
        if (i < len && rtf[i] == ' ') i++;  // 控制字后的一个空格是分隔符 / the single space after a control word is a delimiter
        if (rtf_dest_skipped(w)) { st[depth].skip = true; continue; }
        if (!strcmp(w, "ansicpg") && has_arg) {
            o.enc = arg == 936 ? BOOK_ENC_GBK : arg == 950 ? BOOK_ENC_BIG5 : arg == 932 ? BOOK_ENC_SJIS : arg == 1251 ? BOOK_ENC_CP1251 : BOOK_ENC_CP1252;
        } else if (!strcmp(w, "uc") && has_arg) st[depth].uc = (int)arg;
        else if (!strcmp(w, "u") && has_arg) {
            uint32_t cp = (uint32_t)(arg < 0 ? arg + 65536 : arg);
            if (!st[depth].skip) rtf_cp(&o, cp);
            skip_after_u = st[depth].uc;
        } else if (st[depth].skip) {
            continue;
        } else if (!strcmp(w, "par") || !strcmp(w, "sect") || !strcmp(w, "page")) rtf_par(&o);
        else if (!strcmp(w, "line")) { rtf_flush(&o); if (o.para_open) book_sb_str(sb, "<br/>"); }
        else if (!strcmp(w, "tab")) rtf_cp(&o, ' ');
        else if (!strcmp(w, "emdash")) rtf_cp(&o, 0x2014);
        else if (!strcmp(w, "endash")) rtf_cp(&o, 0x2013);
        else if (!strcmp(w, "lquote")) rtf_cp(&o, 0x2018);
        else if (!strcmp(w, "rquote")) rtf_cp(&o, 0x2019);
        else if (!strcmp(w, "ldblquote")) rtf_cp(&o, 0x201C);
        else if (!strcmp(w, "rdblquote")) rtf_cp(&o, 0x201D);
        else if (!strcmp(w, "bullet")) rtf_cp(&o, 0x2022);
    }
    rtf_par(&o);
    return sb->failed ? ESP_ERR_INVALID_SIZE : ESP_OK;
}

/* ---- DOCX → HTML ----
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

/* ---- 切章 / Chapter splitting ---- */

static bool heading_at(const char* h, size_t len, size_t i, int* level) {
    if (i + 3 >= len || h[i] != '<' || (h[i + 1] != 'h' && h[i + 1] != 'H') || h[i + 2] < '1' || h[i + 2] > '3') return false;
    char c = h[i + 3];
    if (c != '>' && c != ' ' && c != '/' && c != '\n') return false;
    *level = h[i + 2] - '0';
    return true;
}

static bool block_start_at(const char* h, size_t len, size_t i) {
    if (i + 2 >= len || h[i] != '<') return false;
    char a = (char)tolower((unsigned char)h[i + 1]);
    char b = (char)tolower((unsigned char)h[i + 2]);
    if (a == 'p' && (b == '>' || b == ' ')) return true;
    if (a == 'd' && b == 'i') return true;
    if (a == 'l' && b == 'i') return true;
    if (a == 'h' && b >= '1' && b <= '6') return true;
    return false;
}

static esp_err_t doc_add_chapter(doc_t* d, size_t off) {
    if (d->count >= DOC_CH_MAX) return ESP_OK;  // 超出上限的并入最后一章 / chapters beyond the cap fold into the last one
    doc_ch_t* n = heap_caps_realloc(d->ch, (d->count + 1) * sizeof(doc_ch_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!n) return ESP_ERR_NO_MEM;
    d->ch = n;
    d->ch[d->count].off = (uint32_t)off;
    d->ch[d->count].end = 0;
    d->ch[d->count].title[0] = 0;
    d->count++;
    return ESP_OK;
}

static esp_err_t doc_split(doc_t* d) {
    esp_err_t err = doc_add_chapter(d, 0);
    if (err) return err;
    // HTML 的 <head> 里没有可读文字：章节的“起点”从 <body> 之后算，免得第一个标题前切出一章空章。
    // An HTML <head> holds no readable text: count chunks from after <body>, so no empty chapter precedes the first heading.
    size_t start = 0;
    for (size_t i = 0; i + 5 < d->len && i < 65536; i++) {
        if (d->html[i] == '<' && !strncasecmp(d->html + i, "<body", 5)) {
            size_t e = i;
            while (e < d->len && d->html[e] != '>') e++;
            start = e < d->len ? e + 1 : 0;
            break;
        }
    }
    bool vis = false, in_tag = false;  // 当前章里是否已有可见文字 / does the current chunk have visible text yet
    for (size_t i = start; i < d->len; i++) {
        char c = d->html[i];
        if (in_tag) { if (c == '>') in_tag = false; continue; }
        if (c != '<') { if ((unsigned char)c > ' ') vis = true; continue; }
        int level;
        const bool heading = heading_at(d->html, d->len, i, &level);
        const size_t chunk = i - start;
        if (vis && ((heading && (level == 1 || chunk >= DOC_CH_MIN)) || (chunk >= DOC_CH_CAP && block_start_at(d->html, d->len, i)))) {
            if (d->count < DOC_CH_MAX) {
                err = doc_add_chapter(d, i);
                if (err) return err;
                start = i;
                vis = false;
            }
        }
        in_tag = true;
    }
    for (size_t k = 0; k < d->count; k++) {
        d->ch[k].end = k + 1 < d->count ? d->ch[k + 1].off : (uint32_t)d->len;
        size_t span = d->ch[k].end - d->ch[k].off;
        size_t look = span < 600 ? span : 600;
        char t[48];
        // 章首若是标题就取标题文字，否则取开头一小段。/ A leading heading gives the title, else the first words.
        if (book_fmt_chunk_title(d->html + d->ch[k].off, look, t, 40) == 0) snprintf(t, sizeof(t), "Part %u", (unsigned)(k + 1));
        snprintf(d->ch[k].title, sizeof(d->ch[k].title), "%s", t);
    }
    return ESP_OK;
}

/* ---- 后端 / Backend ---- */

static void doc_close(void* ctx) {
    doc_t* d = ctx;
    if (!d) return;
    free(d->html);
    free(d->ch);
    zip_close(d->zip);
    free(d);
}

static void dir_of(const char* path, char* out, size_t cap) {
    snprintf(out, cap, "%s", path);
    char* s = strrchr(out, '/');
    if (s) *s = 0; else out[0] = 0;
}

static esp_err_t doc_build(doc_t* d, const char* path) {
    esp_err_t err;
    dir_of(path, d->dir, sizeof(d->dir));
    if (d->fmt == BOOK_FMT_HTML) {
        char* u = NULL;
        size_t n = 0;
        err = read_utf8(path, &u, &n);
        if (err) return err;
        d->html = u;
        d->len = n;
        // <title> 作书名 / <title> is the book title
        for (size_t i = 0; i + 7 < n; i++) {
            if (u[i] == '<' && !strncasecmp(u + i, "<title", 6) && (u[i + 6] == '>' || u[i + 6] == ' ')) {
                size_t b = i;
                while (b < n && u[b] != '>') b++;
                size_t c = ++b;
                while (c + 7 < n && strncasecmp(u + c, "</title", 7)) c++;
                char t[64];
                if (book_fmt_first_text(u + b, c - b, t, sizeof(t) - 4)) snprintf(d->title, sizeof(d->title), "%s", t);
                break;
            }
        }
        return ESP_OK;
    }
    if (d->fmt == BOOK_FMT_MD || d->fmt == BOOK_FMT_RTF) {
        char* u = NULL;
        size_t n = 0;
        if (d->fmt == BOOK_FMT_MD) err = read_utf8(path, &u, &n);
        else {
            uint8_t* raw = NULL;
            err = read_all(path, &raw, &n);
            u = (char*)raw;
        }
        if (err) return err;
        book_sb_t sb;
        book_sb_init(&sb, 3u * 1024u * 1024u);
        if (d->fmt == BOOK_FMT_MD) err = md_to_html(u, n, &sb, d->title, sizeof(d->title));
        else {
            if (n < 5 || memcmp(u, "{\\rtf", 5)) err = ESP_ERR_INVALID_RESPONSE;
            else err = rtf_to_html(u, n, &sb);
        }
        free(u);
        if (err) { free(sb.p); return err; }
        d->html = sb.p;
        d->len = sb.len;
        return ESP_OK;
    }
    if (d->fmt == BOOK_FMT_DOCX) {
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
    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t doc_open_fmt(book_format_t fmt, const char* path, void** ctx) {
    doc_t* d = book_fmt_alloc(sizeof(*d));
    if (!d) return ESP_ERR_NO_MEM;
    memset(d, 0, sizeof(*d));
    d->fmt = fmt;
    esp_err_t err = doc_build(d, path);
    if (err == ESP_OK && (!d->html || d->len == 0)) err = ESP_ERR_INVALID_RESPONSE;
    if (err == ESP_OK) err = doc_split(d);
    if (err) { doc_close(d); return err; }
    *ctx = d;
    return ESP_OK;
}

static esp_err_t doc_open_html(const char* p, void** c) { return doc_open_fmt(BOOK_FMT_HTML, p, c); }
static esp_err_t doc_open_md(const char* p, void** c) { return doc_open_fmt(BOOK_FMT_MD, p, c); }
static esp_err_t doc_open_rtf(const char* p, void** c) { return doc_open_fmt(BOOK_FMT_RTF, p, c); }
static esp_err_t doc_open_docx(const char* p, void** c) { return doc_open_fmt(BOOK_FMT_DOCX, p, c); }

static size_t doc_count(void* ctx) { return ((doc_t*)ctx)->count; }

static esp_err_t doc_title_of(void* ctx, size_t i, char* buf, size_t cap) {
    doc_t* d = ctx;
    if (!buf || !cap || i >= d->count) return ESP_ERR_INVALID_ARG;
    size_t n = strlen(d->ch[i].title);
    if (n >= cap) { buf[0] = 0; return ESP_ERR_INVALID_SIZE; }
    memcpy(buf, d->ch[i].title, n + 1);
    return ESP_OK;
}

static esp_err_t doc_load(void* ctx, size_t i, html_text_t* out) {
    doc_t* d = ctx;
    if (i >= d->count) return ESP_ERR_INVALID_ARG;
    return html_to_blocks(d->html + d->ch[i].off, d->ch[i].end - d->ch[i].off, out);
}

static const char* doc_book_title(void* ctx) { return ((doc_t*)ctx)->title; }
static uint32_t doc_total(void* ctx) { return (uint32_t)((doc_t*)ctx)->len; }
static uint32_t doc_offset(void* ctx, size_t i) { doc_t* d = ctx; return i < d->count ? d->ch[i].off : 0; }

/* 本地图片：HTML / Markdown 里的相对路径，禁止 .. 、绝对路径和网址。 */
static bool resolve_local(const doc_t* d, const char* ref, char* out, size_t cap) {
    if (!ref || !*ref || strstr(ref, "://") || !strncmp(ref, "data:", 5) || ref[0] == '/' || strstr(ref, "..")) return false;
    char clean[256];
    size_t n = 0;
    for (size_t i = 0; ref[i] && n + 1 < sizeof(clean) && ref[i] != '?' && ref[i] != '#'; i++) {
        if (ref[i] == '%' && isxdigit((unsigned char)ref[i + 1]) && isxdigit((unsigned char)ref[i + 2])) {
            char h[3] = {ref[i + 1], ref[i + 2], 0};
            clean[n++] = (char)strtol(h, NULL, 16);
            i += 2;
        } else clean[n++] = ref[i];
    }
    clean[n] = 0;
    if (!n) return false;
    int w = snprintf(out, cap, "%s/%s", d->dir, clean);
    return w > 0 && (size_t)w < cap;
}

static esp_err_t doc_image_fit(void* ctx, size_t i, const char* ref, unsigned max_w, unsigned max_h, uint8_t** px, uint16_t* w, uint16_t* h) {
    (void)i;
    doc_t* d = ctx;
    char path[300];
    if (!resolve_local(d, ref, path, sizeof(path))) return ESP_ERR_NOT_FOUND;
    uint8_t* data = NULL;
    size_t n = 0;
    FILE* f = fopen(path, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    if (size <= 0 || (unsigned long)size > DOC_IMG_MAX) { fclose(f); return ESP_ERR_INVALID_SIZE; }
    data = book_fmt_alloc((size_t)size);
    if (!data) { fclose(f); return ESP_ERR_NO_MEM; }
    n = fread(data, 1, (size_t)size, f);
    fclose(f);
    bool ok = n == (size_t)size && book_image_decode_fit(data, n, 648u * 1000u, max_w, max_h, px, w, h);
    free(data);
    return ok ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

// DOCX：图片引用是 docx:<zip 内路径>。 / DOCX: image references are docx:<path inside the zip>.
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

static esp_err_t doc_probe(void* ctx, blk_t* block) {
    doc_t* d = ctx;
    block->image_probed = true;
    char path[300];
    if (!block->image_src || !resolve_local(d, block->image_src, path, sizeof(path))) return ESP_ERR_NOT_FOUND;
    FILE* f = fopen(path, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;
    uint8_t head[4096];
    size_t n = fread(head, 1, sizeof(head), f);
    fclose(f);
    unsigned w = 0, h = 0;
    if (!book_image_size(head, n, &w, &h) || !w || !h || w > 65535 || h > 65535) return ESP_ERR_NOT_FOUND;
    block->image_width = (uint16_t)w;
    block->image_height = (uint16_t)h;
    return ESP_OK;
}

static const book_fmt_ops_t k_doc_ops[4] = {
    {doc_open_html, doc_close, doc_count, doc_title_of, doc_load, doc_image_fit, doc_probe, doc_book_title, doc_total, doc_offset, NULL},
    {doc_open_md, doc_close, doc_count, doc_title_of, doc_load, doc_image_fit, doc_probe, doc_book_title, doc_total, doc_offset, NULL},
    {doc_open_rtf, doc_close, doc_count, doc_title_of, doc_load, NULL, NULL, doc_book_title, doc_total, doc_offset, NULL},
    {doc_open_docx, doc_close, doc_count, doc_title_of, doc_load, docx_image_fit, docx_probe, doc_book_title, doc_total, doc_offset, NULL},
};

const book_fmt_ops_t* book_fmt_doc_ops(book_format_t f) {
    switch (f) {
    case BOOK_FMT_HTML: return &k_doc_ops[0];
    case BOOK_FMT_MD: return &k_doc_ops[1];
    case BOOK_FMT_RTF: return &k_doc_ops[2];
    case BOOK_FMT_DOCX: return &k_doc_ops[3];
    default: return NULL;
    }
}
