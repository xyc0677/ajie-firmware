/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：FB2（FictionBook 2）书源，含 .fb2.zip。开书时流式扫描一遍，记下正文各章的字节范围和 <binary> 图片的位置；
 *       读章时只读那一段并转成 HTML，图片按需 base64 解码。自写解析，没有第三方库。
 * English: FB2 (FictionBook 2) source, including .fb2.zip. Opening streams through the file once, recording each
 *          chapter's byte range and the <binary> image positions; loading a chapter reads just that slice and turns it
 *          into HTML; images are base64-decoded on demand. Hand-written parser, no third-party library.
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

#define FB2_WIN (64u * 1024u)
#define FB2_CH_MAX 2048
#define FB2_BIN_MAX 256
#define FB2_CH_MIN_NESTED (12u * 1024u)
#define FB2_CH_FORCE (120u * 1024u)
#define FB2_CHUNK_MAX (400u * 1024u)
#define FB2_IMG_MAX (2u * 1024u * 1024u)

typedef struct {
    FILE* f;
    uint8_t* mem;
    size_t size;
} fsrc_t;

typedef struct { uint32_t start, end; char title[44]; } fb2_ch_t;
typedef struct { char id[40]; uint32_t off, len; } fb2_bin_t;

typedef struct {
    fsrc_t src;
    fb2_ch_t* ch;
    size_t ch_count;
    fb2_bin_t* bin;
    size_t bin_count;
    book_enc_t enc;
    char title[64];
    char author[48];
    char cover[40];
} fb2_t;

/* ---- 数据源 / Source ---- */

static size_t src_read(const fsrc_t* s, size_t off, void* buf, size_t n) {
    if (off >= s->size) return 0;
    if (n > s->size - off) n = s->size - off;
    if (s->mem) { memcpy(buf, s->mem + off, n); return n; }
    if (fseek(s->f, (long)off, SEEK_SET)) return 0;
    return fread(buf, 1, n, s->f);
}

static void src_close(fsrc_t* s) {
    if (s->f) fclose(s->f);
    free(s->mem);
    memset(s, 0, sizeof(*s));
}

static bool is_zip(const char* path) {
    size_t n = strlen(path);
    return n > 4 && !strcasecmp(path + n - 4, ".zip");
}

static esp_err_t src_open(fsrc_t* s, const char* path) {
    memset(s, 0, sizeof(*s));
    if (is_zip(path)) {
        zip_reader_t* z = NULL;
        esp_err_t err = zip_open(path, &z);
        if (err) return err;
        int pick = -1;
        for (size_t i = 0; i < zip_entry_count(z); i++) {
            const char* nm = zip_entry_name(z, (int)i);
            size_t l = nm ? strlen(nm) : 0;
            if (l > 4 && !strcasecmp(nm + l - 4, ".fb2")) { pick = (int)i; break; }
        }
        if (pick < 0) { zip_close(z); return ESP_ERR_INVALID_RESPONSE; }
        size_t sz = zip_entry_size(z, pick);
        s->mem = book_fmt_alloc(sz + 1);
        if (!s->mem) { zip_close(z); return ESP_ERR_NO_MEM; }
        err = zip_extract(z, pick, s->mem, sz);
        zip_close(z);
        if (err) { free(s->mem); s->mem = NULL; return err; }
        s->size = sz;
        return ESP_OK;
    }
    s->f = fopen(path, "rb");
    if (!s->f) return ESP_ERR_NOT_FOUND;
    fseek(s->f, 0, SEEK_END);
    long sz = ftell(s->f);
    if (sz <= 0 || (unsigned long)sz > UINT32_MAX) { fclose(s->f); s->f = NULL; return ESP_ERR_INVALID_SIZE; }
    s->size = (size_t)sz;
    return ESP_OK;
}

/* ---- 小工具 / Helpers ---- */

static bool attr_get(const char* tag, size_t n, const char* name, char* out, size_t cap) {
    size_t ln = strlen(name);
    for (size_t i = 0; i + ln + 2 < n; i++) {
        if (i && tag[i - 1] != ' ' && tag[i - 1] != ':' && tag[i - 1] != '\n' && tag[i - 1] != '\t') continue;
        if (strncmp(tag + i, name, ln)) continue;
        size_t j = i + ln;
        while (j < n && tag[j] == ' ') j++;
        if (j >= n || tag[j] != '=') continue;
        j++;
        while (j < n && tag[j] == ' ') j++;
        if (j >= n || (tag[j] != '"' && tag[j] != '\'')) continue;
        char q = tag[j++];
        size_t k = 0;
        while (j < n && tag[j] != q && k + 1 < cap) out[k++] = tag[j++];
        out[k] = 0;
        return true;
    }
    return false;
}

static int b64v(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

// 读 [off, off+len) 的 base64，解码成字节；cap 是输出上限。/ Read base64 from [off, off+len) and decode; cap bounds the output.
static uint8_t* b64_read(const fsrc_t* s, size_t off, size_t len, size_t cap, size_t* out_len) {
    uint8_t* out = book_fmt_alloc(cap + 4);
    if (!out) return NULL;
    uint8_t blk[3072];
    size_t used = 0;
    uint32_t acc = 0;
    int bits = 0;
    size_t done = 0;
    while (done < len) {
        size_t n = len - done < sizeof(blk) ? len - done : sizeof(blk);
        size_t got = src_read(s, off + done, blk, n);
        if (!got) break;
        done += got;
        for (size_t i = 0; i < got; i++) {
            int v = b64v(blk[i]);
            if (v < 0) continue;
            acc = (acc << 6) | (uint32_t)v;
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                if (used >= cap) { free(out); return NULL; }
                out[used++] = (uint8_t)(acc >> bits);
            }
        }
    }
    *out_len = used;
    return out;
}

static const fb2_bin_t* find_bin(const fb2_t* b, const char* ref) {
    if (!ref) return NULL;
    if (ref[0] == '#') ref++;
    for (size_t i = 0; i < b->bin_count; i++) if (!strcmp(b->bin[i].id, ref)) return &b->bin[i];
    return NULL;
}

/* ---- 扫描 / Scan ---- */

typedef struct {
    uint8_t* buf;
    size_t base, fill;
    bool eof;
} win_t;

// 让窗口至少覆盖 [pos, pos+need)（到文件尾为止）。/ Make the window cover [pos, pos+need) up to the end of the file.
static void win_ensure(win_t* w, const fsrc_t* s, size_t pos, size_t need) {
    if (pos < w->base) return;
    size_t rel = pos - w->base;
    if (rel + need <= w->fill || w->eof) return;
    size_t keep = w->fill > rel ? w->fill - rel : 0;
    if (keep) memmove(w->buf, w->buf + rel, keep);
    w->base = pos;
    size_t got = src_read(s, w->base + keep, w->buf + keep, FB2_WIN - keep);
    w->fill = keep + got;
    if (w->base + w->fill >= s->size) w->eof = true;
}

// 读 XML 声明里的 encoding（前 200 字节）。/ Read the encoding from the XML declaration (first 200 bytes).
static void fb2_probe_enc(fb2_t* b) {
    char head[200];
    size_t n = src_read(&b->src, 0, head, sizeof(head) - 1);
    head[n] = 0;
    const char* e = strstr(head, "encoding");
    if (!e) return;
    char nm[24];
    if (attr_get(e, strlen(e) + 1, "encoding", nm, sizeof(nm))) {
        book_enc_t enc;
        if (book_enc_by_name(nm, &enc)) b->enc = enc;
    }
}

static esp_err_t fb2_index(fb2_t* b) {
    const fsrc_t* s = &b->src;
    win_t w = {.buf = book_fmt_alloc(FB2_WIN + 16)};
    if (!w.buf) return ESP_ERR_NO_MEM;
    b->ch = book_fmt_alloc(sizeof(fb2_ch_t) * FB2_CH_MAX);
    b->bin = book_fmt_alloc(sizeof(fb2_bin_t) * FB2_BIN_MAX);
    if (!b->ch || !b->bin) { free(w.buf); return ESP_ERR_NO_MEM; }
    fb2_probe_enc(b);
    size_t pos = 0, body_start = 0, chunk_start = 0;
    bool in_body = false, notes = false;
    int depth = 0;
    size_t bin_open_data = 0;
    char bin_id[40] = "";
    bool in_bin = false;
    win_ensure(&w, s, 0, FB2_WIN);
    while (pos < s->size) {
        win_ensure(&w, s, pos, 320);
        if (pos < w.base || pos >= w.base + w.fill) break;
        const uint8_t* at = memchr(w.buf + (pos - w.base), '<', w.fill - (pos - w.base));
        if (!at) { pos = w.base + w.fill; if (w.eof) break; continue; }
        pos = w.base + (size_t)(at - w.buf);
        win_ensure(&w, s, pos, 320);
        const char* t = (const char*)w.buf + (pos - w.base) + 1;
        size_t avail = w.fill - (pos - w.base) - 1;
        bool closing = avail && t[0] == '/';
        const char* name = closing ? t + 1 : t;
        size_t nl = 0;
        while (nl < avail && name[nl] != ' ' && name[nl] != '>' && name[nl] != '/' && name[nl] != '\n' && name[nl] != '\t' && nl < 24) nl++;
        // 标签结束位置（窗口内）。/ The end of the tag (inside the window).
        size_t te = 0;
        while (te < avail && t[te] != '>') te++;
        const size_t tag_abs_end = pos + 1 + te + 1;
        char nm[26];
        memcpy(nm, name, nl);
        nm[nl] = 0;
        const char* colon = strchr(nm, ':');
        const char* local = colon ? colon + 1 : nm;
        if (in_bin) {
            if (closing && !strcmp(local, "binary")) {
                in_bin = false;
                if (b->bin_count < FB2_BIN_MAX && bin_open_data) {
                    fb2_bin_t* bn = &b->bin[b->bin_count++];
                    snprintf(bn->id, sizeof(bn->id), "%s", bin_id);
                    bn->off = (uint32_t)bin_open_data;
                    bn->len = (uint32_t)(pos - bin_open_data);
                }
            }
            pos = tag_abs_end;
            continue;
        }
        if (!strcmp(local, "binary") && !closing) {
            in_bin = true;
            bin_id[0] = 0;
            attr_get(t, te, "id", bin_id, sizeof(bin_id));
            bin_open_data = tag_abs_end;
            pos = tag_abs_end;
            continue;
        }
        if (!strcmp(local, "body")) {
            if (!closing) {
                in_body = true;
                depth = 0;
                char v[16] = "";
                notes = attr_get(t, te, "name", v, sizeof(v)) && !strcmp(v, "notes");
                body_start = pos;
                chunk_start = tag_abs_end;
                if (notes && b->ch_count < FB2_CH_MAX) {
                    // 注释正文整段作为一章，放在最后。/ The notes body is one chapter at the end.
                    fb2_ch_t* c = &b->ch[b->ch_count];
                    c->start = (uint32_t)body_start;
                    c->end = 0;
                    snprintf(c->title, sizeof(c->title), "%s", "\xe6\xb3\xa8\xe9\x87\x8a");  // 注释
                }
            } else if (in_body) {
                if (notes) {
                    if (b->ch_count < FB2_CH_MAX) { b->ch[b->ch_count].end = (uint32_t)tag_abs_end; b->ch_count++; }
                } else if (pos > chunk_start && b->ch_count < FB2_CH_MAX) {
                    fb2_ch_t* c = &b->ch[b->ch_count++];
                    c->start = (uint32_t)chunk_start;
                    c->end = (uint32_t)pos;
                    c->title[0] = 0;
                }
                in_body = false;
            }
            pos = tag_abs_end;
            continue;
        }
        if (in_body && !notes && !strcmp(local, "section")) {
            if (!closing) {
                bool top = depth == 0;
                if (pos > chunk_start && (top || pos - chunk_start >= FB2_CH_MIN_NESTED) && b->ch_count < FB2_CH_MAX) {
                    fb2_ch_t* c = &b->ch[b->ch_count++];
                    c->start = (uint32_t)chunk_start;
                    c->end = (uint32_t)pos;
                    c->title[0] = 0;
                    chunk_start = pos;
                }
                depth++;
            } else if (depth > 0) depth--;
        } else if (in_body && !notes && closing && !strcmp(local, "p") && pos - chunk_start >= FB2_CH_FORCE && b->ch_count + 1 < FB2_CH_MAX) {
            // 超长章在段尾强制切开。/ Force a split at a paragraph end inside an oversized chapter.
            fb2_ch_t* c = &b->ch[b->ch_count++];
            c->start = (uint32_t)chunk_start;
            c->end = (uint32_t)tag_abs_end;
            c->title[0] = 0;
            chunk_start = tag_abs_end;
        }
        pos = tag_abs_end;
    }
    free(w.buf);
    if (b->ch_count == 0) return ESP_ERR_INVALID_RESPONSE;
    // 注释章在 ch 里按出现顺序排在正文后面（FB2 习惯），不需要重排。/ The notes chapter already follows the body in file order.
    return ESP_OK;
}

/* ---- 元数据 / Metadata ---- */

static void fb2_meta(fb2_t* b) {
    size_t n = b->src.size < 96u * 1024u ? b->src.size : 96u * 1024u;
    char* d = book_fmt_alloc(n + 1);
    if (!d) return;
    n = src_read(&b->src, 0, d, n);
    d[n] = 0;
    const char* e = strstr(d, "</description>");
    size_t dl = e ? (size_t)(e - d) : n;
    const char* t = strstr(d, "<book-title>");
    if (t && (size_t)(t - d) < dl) {
        t += 12;
        const char* te = strstr(t, "</book-title>");
        if (te) {
            size_t tn = (size_t)(te - t);
            if (b->enc == BOOK_ENC_UTF8) book_fmt_first_text(t, tn, b->title, sizeof(b->title) - 4);
            else {
                size_t ul = 0;
                char* u = book_enc_to_utf8(b->enc, (const uint8_t*)t, tn, &ul);
                if (u) { book_fmt_first_text(u, ul, b->title, sizeof(b->title) - 4); free(u); }
            }
        }
    }
    const char* a = strstr(d, "<author>");
    if (a && (size_t)(a - d) < dl) {
        const char* ae = strstr(a, "</author>");
        size_t al = ae ? (size_t)(ae - a) : 0;
        char first[24] = "", last[24] = "";
        const char* f = strstr(a, "<first-name>");
        const char* l = strstr(a, "<last-name>");
        if (f && (size_t)(f - a) < al) { f += 12; const char* fe = strstr(f, "</first-name>"); if (fe) book_fmt_first_text(f, (size_t)(fe - f), first, sizeof(first)); }
        if (l && (size_t)(l - a) < al) { l += 11; const char* le = strstr(l, "</last-name>"); if (le) book_fmt_first_text(l, (size_t)(le - l), last, sizeof(last)); }
        snprintf(b->author, sizeof(b->author), "%s%s%s", first, first[0] && last[0] ? " " : "", last);
    }
    const char* c = strstr(d, "<coverpage>");
    if (c && (size_t)(c - d) < dl) {
        const char* ce = strstr(c, "</coverpage>");
        if (ce) attr_get(c, (size_t)(ce - c), "href", b->cover, sizeof(b->cover));
    }
    free(d);
}

/* ---- 章节转 HTML / Chapter to HTML ---- */

static esp_err_t fb2_to_html(const fb2_t* b, const uint8_t* raw, size_t n, book_sb_t* sb) {
    for (size_t i = 0; i < n && !sb->failed;) {
        if (raw[i] != '<') {
            // 文字：按声明编码转成 UTF-8，& 实体原样保留。/ Text: decode per the declared encoding; & entities stay.
            size_t j = i;
            while (j < n && raw[j] != '<') j++;
            if (b->enc == BOOK_ENC_UTF8) book_sb_add(sb, (const char*)raw + i, j - i);
            else {
                for (size_t k = i; k < j;) {
                    uint32_t cp;
                    size_t m = book_enc_next(b->enc, raw + k, j - k, &cp);
                    if (!m) break;
                    if (cp == '&') book_sb_char(sb, '&'); else if (cp == '<') book_sb_str(sb, "&lt;"); else if (cp == '>') book_sb_str(sb, "&gt;"); else {
                        char u[4];
                        size_t q = book_enc_put_utf8(cp, u);
                        book_sb_add(sb, u, q);
                    }
                    k += m;
                }
            }
            i = j;
            continue;
        }
        size_t e = i + 1;
        while (e < n && raw[e] != '>') e++;
        if (e >= n) break;
        const char* t = (const char*)raw + i + 1;
        size_t tn = e - i - 1;
        bool closing = tn && t[0] == '/';
        const char* name = closing ? t + 1 : t;
        size_t nl = 0;
        while (nl < tn - (closing ? 1 : 0) && name[nl] != ' ' && name[nl] != '/' && name[nl] != '\n' && name[nl] != '\t' && nl < 24) nl++;
        char nm[26];
        memcpy(nm, name, nl);
        nm[nl] = 0;
        const char* colon = strchr(nm, ':');
        const char* local = colon ? colon + 1 : nm;
        char id[40] = "";
        attr_get(t, tn, "id", id, sizeof(id));
        if (!strcmp(local, "title")) book_sb_str(sb, closing ? "</h2>\n" : "<h2>");
        else if (!strcmp(local, "subtitle")) book_sb_str(sb, closing ? "</h3>\n" : "<h3>");
        else if (!strcmp(local, "p") || !strcmp(local, "v") || !strcmp(local, "text-author")) {
            if (closing) book_sb_str(sb, "</p>\n");
            else { book_sb_str(sb, "<p"); if (id[0]) { book_sb_str(sb, " id=\""); book_sb_str(sb, id); book_sb_char(sb, '"'); } book_sb_char(sb, '>'); }
        } else if (!strcmp(local, "empty-line")) book_sb_str(sb, "<br/>");
        else if (!strcmp(local, "emphasis")) book_sb_str(sb, closing ? "</i>" : "<i>");
        else if (!strcmp(local, "strong")) book_sb_str(sb, closing ? "</b>" : "<b>");
        else if (!strcmp(local, "section") || !strcmp(local, "poem") || !strcmp(local, "stanza") || !strcmp(local, "cite") ||
                 !strcmp(local, "epigraph") || !strcmp(local, "annotation") || !strcmp(local, "body")) {
            if (closing) book_sb_str(sb, "</div>\n");
            else { book_sb_str(sb, "<div"); if (id[0]) { book_sb_str(sb, " id=\""); book_sb_str(sb, id); book_sb_char(sb, '"'); } book_sb_char(sb, '>'); }
        } else if (!strcmp(local, "image")) {
            char href[48] = "";
            if (attr_get(t, tn, "href", href, sizeof(href)) && href[0]) {
                book_sb_str(sb, "<img src=\"");
                book_sb_str(sb, href[0] == '#' ? href + 1 : href);
                book_sb_str(sb, "\"/>");
            }
        } else if (!strcmp(local, "a")) {
            if (closing) book_sb_str(sb, "</a>");
            else {
                char href[48] = "";
                if (attr_get(t, tn, "href", href, sizeof(href)) && href[0] == '#') { book_sb_str(sb, "<a href=\""); book_sb_str(sb, href); book_sb_str(sb, "\">"); }
                else book_sb_str(sb, "<a>");
            }
        }
        i = e + 1;
    }
    return sb->failed ? ESP_ERR_INVALID_SIZE : ESP_OK;
}

/* ---- 后端 / Backend ---- */

static void fb2_close(void* ctx) {
    fb2_t* b = ctx;
    if (!b) return;
    src_close(&b->src);
    free(b->ch);
    free(b->bin);
    free(b);
}

static esp_err_t fb2_open(const char* path, void** ctx) {
    fb2_t* b = book_fmt_alloc(sizeof(*b));
    if (!b) return ESP_ERR_NO_MEM;
    memset(b, 0, sizeof(*b));
    esp_err_t err = src_open(&b->src, path);
    if (err == ESP_OK) err = fb2_index(b);
    if (err) { fb2_close(b); return err; }
    fb2_meta(b);
    // 章标题：章首 <title> 的文字，没有就取开头文字。/ Chapter titles: the opening <title>, else the first words.
    for (size_t i = 0; i < b->ch_count; i++) {
        if (b->ch[i].title[0]) continue;
        char head[700];
        size_t n = src_read(&b->src, b->ch[i].start, head, sizeof(head) - 1);
        head[n] = 0;
        char buf[44] = "";
        const char* ts = strstr(head, "<title");
        const char* te = ts ? strstr(ts, "</title>") : NULL;
        if (ts && te) {
            const char* gt = strchr(ts, '>');
            if (gt && gt < te) {
                if (b->enc == BOOK_ENC_UTF8) book_fmt_first_text(gt + 1, (size_t)(te - gt - 1), buf, 40);
                else {
                    size_t ul = 0;
                    char* u = book_enc_to_utf8(b->enc, (const uint8_t*)gt + 1, (size_t)(te - gt - 1), &ul);
                    if (u) { book_fmt_first_text(u, ul, buf, 40); free(u); }
                }
            }
        }
        if (!buf[0]) snprintf(buf, sizeof(buf), "Part %u", (unsigned)(i + 1));
        snprintf(b->ch[i].title, sizeof(b->ch[i].title), "%s", buf);
    }
    *ctx = b;
    return ESP_OK;
}

static size_t fb2_count(void* ctx) { return ((fb2_t*)ctx)->ch_count; }

static esp_err_t fb2_title_of(void* ctx, size_t i, char* buf, size_t cap) {
    fb2_t* b = ctx;
    if (!buf || !cap || i >= b->ch_count) return ESP_ERR_INVALID_ARG;
    size_t n = strlen(b->ch[i].title);
    if (n >= cap) { buf[0] = 0; return ESP_ERR_INVALID_SIZE; }
    memcpy(buf, b->ch[i].title, n + 1);
    return ESP_OK;
}

static esp_err_t fb2_load(void* ctx, size_t i, html_text_t* out) {
    fb2_t* b = ctx;
    if (i >= b->ch_count) return ESP_ERR_INVALID_ARG;
    size_t len = b->ch[i].end - b->ch[i].start;
    if (len > FB2_CHUNK_MAX * 4) return ESP_ERR_INVALID_SIZE;
    uint8_t* raw = book_fmt_alloc(len + 1);
    if (!raw) return ESP_ERR_NO_MEM;
    size_t got = src_read(&b->src, b->ch[i].start, raw, len);
    if (got != len) { free(raw); return ESP_ERR_INVALID_RESPONSE; }
    book_sb_t sb;
    book_sb_init(&sb, 2u * 1024u * 1024u - 1024u);
    esp_err_t err = fb2_to_html(b, raw, len, &sb);
    free(raw);
    if (err) { free(sb.p); return err; }
    err = html_to_blocks(sb.p ? sb.p : "", sb.len, out);
    free(sb.p);
    return err;
}

static const char* fb2_book_title(void* ctx) { return ((fb2_t*)ctx)->title; }
// 进度只算正文：从第一章起点到最后一章终点，不把头部描述和末尾的 base64 图片算进去。
// Progress counts the text only: from the first chapter's start to the last chapter's end, leaving out the description and the trailing base64 images.
static uint32_t fb2_total(void* ctx) { fb2_t* b = ctx; return b->ch_count ? b->ch[b->ch_count - 1].end - b->ch[0].start : 0; }
static uint32_t fb2_offset(void* ctx, size_t i) { fb2_t* b = ctx; return i < b->ch_count ? b->ch[i].start - b->ch[0].start : 0; }

static esp_err_t fb2_image_fit(void* ctx, size_t i, const char* ref, unsigned max_w, unsigned max_h, uint8_t** px, uint16_t* w, uint16_t* h) {
    (void)i;
    fb2_t* b = ctx;
    const fb2_bin_t* bn = find_bin(b, ref);
    if (!bn) return ESP_ERR_NOT_FOUND;
    size_t n = 0;
    uint8_t* data = b64_read(&b->src, bn->off, bn->len, FB2_IMG_MAX, &n);
    if (!data) return ESP_ERR_NO_MEM;
    bool ok = book_image_decode_fit(data, n, 648u * 1000u, max_w, max_h, px, w, h);
    free(data);
    return ok ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t fb2_probe(void* ctx, blk_t* block) {
    fb2_t* b = ctx;
    block->image_probed = true;
    const fb2_bin_t* bn = find_bin(b, block->image_src);
    if (!bn) return ESP_ERR_NOT_FOUND;
    size_t n = 0;
    size_t take = bn->len < 8192 ? bn->len : 8192;
    uint8_t* data = b64_read(&b->src, bn->off, take, 8192, &n);
    if (!data) return ESP_ERR_NO_MEM;
    unsigned w = 0, h = 0;
    bool ok = book_image_size(data, n, &w, &h) && w && h && w < 65536 && h < 65536;
    free(data);
    if (!ok) return ESP_ERR_NOT_FOUND;
    block->image_width = (uint16_t)w;
    block->image_height = (uint16_t)h;
    return ESP_OK;
}

static esp_err_t fb2_info(const char* path, char* title, size_t tcap, char* author, size_t acap, uint8_t** cover, size_t* clen, size_t climit) {
    fb2_t* b = book_fmt_alloc(sizeof(*b));
    if (!b) return ESP_ERR_NO_MEM;
    memset(b, 0, sizeof(*b));
    esp_err_t err = src_open(&b->src, path);
    if (err) { free(b); return err; }
    // 只读头部元数据；封面需要 <binary> 位置，仅在要封面时才扫一遍。/ Header metadata only; the cover needs the <binary> table, so scan just when it is wanted.
    fb2_probe_enc(b);
    fb2_meta(b);
    if (title && tcap) snprintf(title, tcap, "%s", b->title);
    if (author && acap) snprintf(author, acap, "%s", b->author);
    if (cover && clen) {
        *cover = NULL;
        *clen = 0;
        if (b->cover[0]) {
            err = fb2_index(b);
            const fb2_bin_t* bn = err == ESP_OK ? find_bin(b, b->cover) : NULL;
            if (bn && bn->len / 4 * 3 <= climit + 3) {
                size_t n = 0;
                uint8_t* d = b64_read(&b->src, bn->off, bn->len, climit, &n);
                if (d) { *cover = d; *clen = n; }
            }
        }
    }
    fb2_close(b);
    return ESP_OK;
}

static const book_fmt_ops_t k_fb2_ops = {fb2_open, fb2_close, fb2_count, fb2_title_of, fb2_load, fb2_image_fit, fb2_probe,
                                         fb2_book_title, fb2_total, fb2_offset, fb2_info};
const book_fmt_ops_t* book_fmt_fb2_ops(void) { return &k_fb2_ops; }
