/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：MOBI / AZW / AZW3（KF8）/ PRC 书源。Palm 数据库容器 + PalmDOC（LZ77）压缩，开书时流式解压一遍找出章节边界
 *       （MOBI6 的 <mbp:pagebreak>、KF8 的 <html> 分片、标题与大小），读章时只解压那一段；EXTH 取书名、作者、封面；
 *       内嵌图片按需解码。HUFF/CDIC 压缩（很老的 Mobipocket）和带 DRM 的书不支持。
 *       格式知识来自公开的 MobileRead Wiki 文档，算法为自写。
 * English: MOBI / AZW / AZW3 (KF8) / PRC source. A Palm database with PalmDOC (LZ77) compression; opening streams through
 *          the text once to find chapter boundaries (MOBI6 <mbp:pagebreak>, KF8 <html> parts, headings and size), loading
 *          a chapter decompresses just that slice; EXTH gives title, author and cover; embedded images decode on demand.
 *          HUFF/CDIC compression (very old Mobipocket) and DRM books are not supported. The format knowledge comes from the
 *          public MobileRead Wiki documentation; the algorithms are written for this project.
 */
#include "book_fmt_internal.h"
#include "book_enc.h"
#include "book_image.h"
#include "book_open_cache.h"
#include "esp_heap_caps.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MOBI_CH_MAX 2048
#define MOBI_CH_MIN_HEADING (6u * 1024u)
#define MOBI_CH_FORCE (120u * 1024u)
#define MOBI_CHUNK_MAX (1536u * 1024u)
#define MOBI_IMG_MAX (4u * 1024u * 1024u)

typedef struct { uint32_t start, end; char title[44]; } mobi_ch_t;
typedef struct huff huff_t;

typedef struct {
    FILE* f;
    uint32_t file_size;
    uint32_t* rec_off;     ///< 记录偏移表 / record offset table
    uint16_t nrec;
    uint16_t compression;
    uint32_t text_len;
    uint16_t text_recs;
    uint16_t rec_size;
    uint16_t encryption;
    bool has_mobi;
    uint32_t mobi_len;
    uint32_t text_enc;     ///< 65001 或 1252 / 65001 or 1252
    uint32_t version;
    uint32_t first_image;  ///< 第一张图的记录号 / record index of the first image
    uint32_t extra_flags;
    uint32_t full_name_off, full_name_len;
    int32_t cover_off;     ///< EXTH 201：封面相对 first_image 的序号，-1 无 / EXTH 201 cover index, -1 none
    book_enc_t enc;
    bool plain;            ///< 没有 MOBI 头的纯 PalmDOC 文本 / plain PalmDOC text without a MOBI header
    uint32_t* cum;         ///< 每个文本记录解压后的累计字节，cum[i] = 前 i 条之和 / cumulative decompressed bytes
    mobi_ch_t* ch;
    size_t ch_count;
    char title[64];
    char author[48];
    // 单记录解压缓存 / one-record decompression cache
    int cache_rec;
    uint8_t* cache;
    size_t cache_len;
    uint8_t* raw;
    huff_t* hf;            ///< HUFF/CDIC 解码表（压缩类型 17480）/ HUFF/CDIC decoder (compression 17480)
    uint32_t huff_rec, huff_cnt;
    uint32_t ncx_idx, frag_idx, skel_idx;  ///< INDX 记录号，0xFFFFFFFF 表示没有 / INDX record numbers, 0xFFFFFFFF = none
    uint32_t* targets;     ///< 被正文链接指到的文本位置（升序、去重）/ text positions pointed at by links (ascending, unique)
    size_t ntargets;
    uint32_t* frag_start;  ///< KF8：每个片段在解压文本里的起点 / KF8: start of each fragment in the decompressed text
    size_t nfrag;
} mobi_t;

static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint16_t be16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }

/* ---- 记录读取 / Record reading ---- */

static size_t rec_span(const mobi_t* m, unsigned i, uint32_t* start) {
    if (i >= m->nrec) return 0;
    *start = m->rec_off[i];
    uint32_t end = i + 1 < m->nrec ? m->rec_off[i + 1] : m->file_size;
    return end > *start ? end - *start : 0;
}

static size_t rec_read(const mobi_t* m, unsigned i, void* buf, size_t cap) {
    uint32_t start;
    size_t n = rec_span(m, i, &start);
    if (n > cap) n = cap;
    if (!n) return 0;
    if (fseek(m->f, (long)start, SEEK_SET)) return 0;
    return fread(buf, 1, n, m->f);
}

/* ---- PalmDOC 解压 / PalmDOC decompression ----
 * 0x00、0x09..0x7F 原样；0x01..0x08 后跟 n 个原样字节；0xC0..0xFF 是 空格 + (c^0x80)；
 * 0x80..0xBF 与下一字节组成 14 位：高 11 位是回看距离，低 3 位加 3 是长度。 */
static size_t palmdoc_unpack(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    size_t i = 0, o = 0;
    while (i < n && o < cap) {
        uint8_t c = in[i++];
        if (c == 0 || (c >= 0x09 && c <= 0x7F)) out[o++] = c;
        else if (c <= 0x08) {
            while (c-- && i < n && o < cap) out[o++] = in[i++];
        } else if (c >= 0xC0) {
            if (o + 2 > cap) break;
            out[o++] = ' ';
            out[o++] = c ^ 0x80;
        } else {
            if (i >= n) break;
            unsigned v = ((unsigned)c << 8) | in[i++];
            unsigned dist = (v >> 3) & 0x7FF, len = (v & 7) + 3;
            if (!dist || dist > o) break;
            while (len-- && o < cap) { out[o] = out[o - dist]; o++; }
        }
    }
    return o;
}


/* ---- HUFF/CDIC 解压（很老的 Mobipocket，压缩类型 17480）/ HUFF/CDIC decompression (old Mobipocket, compression 17480) ----
 * HUFF 记录给出 256 项的 8 位快查表和按码长的 mincode/maxcode；CDIC 记录是短语表，短语自己也可能是 Huffman 编码。
 * 格式知识来自 MobileRead Wiki 的公开说明，代码为自写。
 * The HUFF record carries a 256-entry 8-bit lookup table and per-length mincode/maxcode; CDIC records hold the phrase
 * dictionary, whose phrases can be Huffman-coded themselves. The format knowledge is from the public MobileRead Wiki; the code is
 * written for this project. */
#define HUFF_MAX_CDIC 64
#define HUFF_DEPTH 6
struct huff {
    uint32_t d1_max[256];
    uint8_t d1_len[256], d1_term[256];
    uint32_t mincode[34], maxcode[34];
    uint8_t* cdic[HUFF_MAX_CDIC];
    size_t cdic_len[HUFF_MAX_CDIC];
    unsigned ncdic, bits;
};

static void huff_free(huff_t* h) {
    if (!h) return;
    for (unsigned i = 0; i < h->ncdic; i++) free(h->cdic[i]);
    free(h);
}

static esp_err_t huff_load(mobi_t* m) {
    huff_t* h = book_fmt_alloc(sizeof(*h));
    if (!h) return ESP_ERR_NO_MEM;
    memset(h, 0, sizeof(*h));
    esp_err_t err = ESP_ERR_NOT_SUPPORTED;
    uint32_t start, off1, off2;
    size_t span = rec_span(m, m->huff_rec, &start);
    uint8_t* b = NULL;
    if (span < 0x420 || span > 65536 || !(b = book_fmt_alloc(span)) || rec_read(m, m->huff_rec, b, span) != span || memcmp(b, "HUFF", 4)) goto bad;
    off1 = be32(b + 8);
    off2 = be32(b + 12);
    if (off1 + 1024 > span || off2 + 256 > span || off1 < 16) {  // 个别文件把两个偏移放在 16/20 / some files keep the offsets at 16/20
        off1 = be32(b + 16);
        off2 = be32(b + 20);
        if (off1 + 1024 > span || off2 + 256 > span || off1 < 16) goto bad;
    }
    for (unsigned i = 0; i < 256; i++) {
        uint32_t v = be32(b + off1 + 4 * i);
        unsigned cl = v & 0x1f;
        if (!cl || (cl <= 8 && !(v & 0x80))) goto bad;
        h->d1_len[i] = (uint8_t)cl;
        h->d1_term[i] = (v & 0x80) != 0;
        h->d1_max[i] = (uint32_t)((((uint64_t)(v >> 8) + 1) << (32 - cl)) - 1);
    }
    h->mincode[0] = 0;
    h->maxcode[0] = 0xFFFFFFFFu;
    for (unsigned cl = 1; cl <= 32; cl++) {
        uint32_t mn = be32(b + off2 + (cl - 1) * 8), mx = be32(b + off2 + (cl - 1) * 8 + 4);
        h->mincode[cl] = (uint32_t)((uint64_t)mn << (32 - cl));
        h->maxcode[cl] = (uint32_t)((((uint64_t)mx + 1) << (32 - cl)) - 1);
    }
    free(b);
    b = NULL;
    for (uint32_t r = m->huff_rec + 1; r < m->huff_rec + m->huff_cnt && h->ncdic < HUFF_MAX_CDIC; r++) {
        span = rec_span(m, r, &start);
        uint8_t* c = span >= 24 && span <= 70000 ? book_fmt_alloc(span) : NULL;
        if (!c || rec_read(m, r, c, span) != span || memcmp(c, "CDIC", 4)) { free(c); goto bad; }
        if (!h->ncdic) {
            h->bits = be32(c + 12);
            if (h->bits < 1 || h->bits > 15) { free(c); goto bad; }
        }
        h->cdic[h->ncdic] = c;
        h->cdic_len[h->ncdic++] = span;
    }
    if (!h->ncdic) goto bad;
    m->hf = h;
    return ESP_OK;
bad:
    free(b);
    huff_free(h);
    return err;
}

static uint32_t huff_peek32(const uint8_t* d, size_t n, size_t bitpos) {
    size_t byte = bitpos >> 3;
    unsigned sh = (unsigned)(bitpos & 7);
    uint64_t v = 0;
    for (unsigned k = 0; k < 5; k++) v = (v << 8) | (byte + k < n ? d[byte + k] : 0u);
    return (uint32_t)(v >> (8 - sh));
}

static bool huff_phrase(const huff_t* h, uint32_t r, const uint8_t** p, size_t* len, bool* lit) {
    unsigned c = r >> h->bits, i = r & ((1u << h->bits) - 1u);
    if (c >= h->ncdic) return false;
    const uint8_t* rec = h->cdic[c];
    size_t rn = h->cdic_len[c];
    if (16 + 2 * (size_t)i + 2 > rn) return false;
    unsigned off = be16(rec + 16 + 2 * i);
    if (16u + off + 2 > rn) return false;
    unsigned bl = be16(rec + 16 + off);
    size_t l = bl & 0x7FFFu;
    if (18u + off + l > rn) return false;
    *p = rec + 18 + off;
    *len = l;
    *lit = (bl & 0x8000u) != 0;
    return true;
}

static size_t huff_unpack(const huff_t* h, const uint8_t* d, size_t n, uint8_t* out, size_t cap, int depth) {
    if (depth > HUFF_DEPTH) return 0;
    size_t o = 0, bitpos = 0;
    int64_t left = (int64_t)n * 8;
    for (;;) {
        uint32_t code = huff_peek32(d, n, bitpos);
        unsigned cl = h->d1_len[code >> 24];
        uint32_t maxc = h->d1_max[code >> 24];
        if (!h->d1_term[code >> 24]) {
            while (cl < 32 && code < h->mincode[cl]) cl++;
            maxc = h->maxcode[cl];
        }
        if (!cl || cl > 32) break;
        bitpos += cl;
        left -= cl;
        if (left <= 0) break;
        const uint8_t* p;
        size_t l;
        bool lit;
        if (!huff_phrase(h, (maxc - code) >> (32 - cl), &p, &l, &lit)) break;
        if (lit) {
            if (o + l > cap) l = cap - o;
            memcpy(out + o, p, l);
            o += l;
        } else o += huff_unpack(h, p, l, out + o, cap - o, depth + 1);
        if (o >= cap) break;
    }
    return o;
}

// 文本记录尾部附加数据的总长（KindleUnpack 同款规则）。/ Total length of trailing entries on a text record.
static size_t trailing_size(const uint8_t* d, size_t size, uint32_t flags) {
    size_t num = 0;
    uint32_t test = flags >> 1;
    while (test) {
        if (test & 1) {
            // 倒着读变长整数：每字节低 7 位，最高位标志“这是最后一个字节”。
            size_t pos = size - num, bits = 0, result = 0;
            while (pos) {
                uint8_t v = d[pos - 1];
                result |= (size_t)(v & 0x7F) << bits;
                bits += 7;
                pos--;
                if ((v & 0x80) || bits >= 28) break;
            }
            num += result;
            if (num > size) return size;
        }
        test >>= 1;
    }
    if ((flags & 1) && size > num) num += (d[size - num - 1] & 3) + 1;
    return num > size ? size : num;
}

// 解压第 i 条文本记录（1 起），结果在缓存里。/ Decompress text record i (1-based); the result sits in the cache.
static esp_err_t text_rec(mobi_t* m, unsigned i) {
    if (m->cache_rec == (int)i) return ESP_OK;
    if (i < 1 || i > m->text_recs) return ESP_ERR_INVALID_ARG;
    size_t raw_n = rec_read(m, i, m->raw, 16384);
    if (!raw_n) return ESP_ERR_INVALID_RESPONSE;
    size_t body = raw_n - trailing_size(m->raw, raw_n, m->extra_flags);
    size_t cap = m->rec_size + 16u > 4096u ? m->rec_size + 16u : 4096u + 16u;
    if (m->compression == 2) m->cache_len = palmdoc_unpack(m->raw, body, m->cache, cap);
    else if (m->compression == 1) { m->cache_len = body < cap ? body : cap; memcpy(m->cache, m->raw, m->cache_len); }
    else if (m->compression == 17480 && m->hf) m->cache_len = huff_unpack(m->hf, m->raw, body, m->cache, cap, 0);
    else return ESP_ERR_NOT_SUPPORTED;
    m->cache_rec = (int)i;
    return ESP_OK;
}

/* ---- 头部 / Header ---- */

static esp_err_t mobi_parse_header(mobi_t* m, const char* path) {
    m->f = fopen(path, "rb");
    if (!m->f) return ESP_ERR_NOT_FOUND;
    fseek(m->f, 0, SEEK_END);
    long sz = ftell(m->f);
    if (sz < 100 || (unsigned long)sz > UINT32_MAX) return ESP_ERR_INVALID_RESPONSE;
    m->file_size = (uint32_t)sz;
    uint8_t h[80];
    fseek(m->f, 0, SEEK_SET);
    if (fread(h, 1, 80, m->f) != 80) return ESP_ERR_INVALID_RESPONSE;
    // 数据库类型 "BOOKMOBI" / "TEXtREAd"（60..67）。/ The database type at 60..67.
    if (memcmp(h + 60, "BOOKMOBI", 8) && memcmp(h + 60, "TEXtREAd", 8)) return ESP_ERR_INVALID_RESPONSE;
    m->nrec = be16(h + 76);
    if (m->nrec < 2) return ESP_ERR_INVALID_RESPONSE;
    uint8_t* tab = book_fmt_alloc((size_t)m->nrec * 8);
    m->rec_off = book_fmt_alloc((size_t)m->nrec * 4);
    if (!tab || !m->rec_off) { free(tab); return ESP_ERR_NO_MEM; }
    if (fseek(m->f, 78, SEEK_SET) || fread(tab, 8, m->nrec, m->f) != m->nrec) { free(tab); return ESP_ERR_INVALID_RESPONSE; }
    for (unsigned i = 0; i < m->nrec; i++) m->rec_off[i] = be32(tab + i * 8);
    free(tab);
    uint8_t r0[512];
    size_t n = rec_read(m, 0, r0, sizeof(r0));
    if (n < 16) return ESP_ERR_INVALID_RESPONSE;
    m->compression = be16(r0);
    m->text_len = be32(r0 + 4);
    m->text_recs = be16(r0 + 8);
    m->rec_size = be16(r0 + 10);
    m->encryption = be16(r0 + 12);
    if (!m->rec_size) m->rec_size = 4096;
    if (m->rec_size > 8192) return ESP_ERR_NOT_SUPPORTED;
    if (m->encryption) return BOOK_ERR_DRM;
    if (m->compression != 1 && m->compression != 2 && m->compression != 17480) return ESP_ERR_NOT_SUPPORTED;
    if (m->text_recs == 0 || m->text_recs >= m->nrec) return ESP_ERR_INVALID_RESPONSE;
    m->cover_off = -1;
    m->text_enc = 1252;
    m->first_image = 0xFFFFFFFFu;
    m->has_mobi = n >= 24 && !memcmp(r0 + 16, "MOBI", 4);
    m->ncx_idx = m->frag_idx = m->skel_idx = 0xFFFFFFFFu;
    if (!m->has_mobi) {
        if (m->compression == 17480) return ESP_ERR_NOT_SUPPORTED;
        m->plain = true;
        m->enc = BOOK_ENC_CP1252;
        return ESP_OK;
    }
    m->mobi_len = be32(r0 + 20);
    m->text_enc = be32(r0 + 28);
    m->version = be32(r0 + 36);
    if (m->compression == 17480) {
        m->huff_rec = n >= 120 ? be32(r0 + 112) : 0;
        m->huff_cnt = n >= 120 ? be32(r0 + 116) : 0;
        if (m->huff_cnt < 2 || m->huff_rec == 0 || m->huff_rec + m->huff_cnt > m->nrec) return ESP_ERR_NOT_SUPPORTED;
    }
    // NCX 目录与 KF8 的片段、骨架索引（0xF4 / 0xF8 / 0xFC，只在头部够长时才有）。
    // The NCX index and the KF8 fragment and skeleton indexes (0xF4 / 0xF8 / 0xFC, present only in a long enough header).
    if (m->mobi_len >= 232 && n >= 248) m->ncx_idx = be32(r0 + 244);
    if (m->version >= 8 && m->mobi_len >= 248 && n >= 256) {
        m->frag_idx = be32(r0 + 248);
        m->skel_idx = be32(r0 + 252);
    }
    if (m->ncx_idx == 0 || m->ncx_idx >= m->nrec) m->ncx_idx = 0xFFFFFFFFu;
    if (m->frag_idx == 0 || m->frag_idx >= m->nrec) m->frag_idx = 0xFFFFFFFFu;
    if (m->skel_idx == 0 || m->skel_idx >= m->nrec) m->skel_idx = 0xFFFFFFFFu;
    if (n >= 96) {
        m->full_name_off = be32(r0 + 84);
        m->full_name_len = be32(r0 + 88);
    }
    if (n >= 112) m->first_image = be32(r0 + 108);
    // DRM 偏移：0xFFFFFFFF 表示没有。/ DRM offset: 0xFFFFFFFF means none.
    if (n >= 176 && m->mobi_len >= 0xB4) {
        uint32_t drm_off = be32(r0 + 168), drm_cnt = be32(r0 + 172);
        if (drm_off != 0xFFFFFFFFu && drm_cnt) return BOOK_ERR_DRM;
    }
    if (m->mobi_len >= 0xE4 && n >= 244) m->extra_flags = be16(r0 + 242);
    m->enc = m->text_enc == 65001 ? BOOK_ENC_UTF8 : BOOK_ENC_CP1252;
    // EXTH：作者、书名、封面。/ EXTH: author, title, cover.
    uint32_t hflags = n >= 132 ? be32(r0 + 128) : 0;
    if (hflags & 0x40) {
        uint8_t big[4096];
        size_t rn = rec_read(m, 0, big, sizeof(big));
        size_t ex = 16 + m->mobi_len;
        if (rn > ex + 12 && !memcmp(big + ex, "EXTH", 4)) {
            uint32_t cnt = be32(big + ex + 8);
            size_t p = ex + 12;
            for (uint32_t k = 0; k < cnt && p + 8 <= rn; k++) {
                uint32_t type = be32(big + p), len = be32(big + p + 4);
                if (len < 8 || p + len > rn) break;
                const uint8_t* data = big + p + 8;
                size_t dl = len - 8;
                if (type == 100 && !m->author[0]) {
                    size_t ul = 0;
                    char* u = book_enc_to_utf8(m->enc, data, dl, &ul);
                    if (u) { book_fmt_first_text(u, ul, m->author, sizeof(m->author) - 4); free(u); }
                } else if (type == 503) {
                    size_t ul = 0;
                    char* u = book_enc_to_utf8(m->enc, data, dl, &ul);
                    if (u) { book_fmt_first_text(u, ul, m->title, sizeof(m->title) - 4); free(u); }
                } else if (type == 201 && dl >= 4) m->cover_off = (int32_t)be32(data);
                p += len;
            }
        }
        if (!m->title[0] && m->full_name_len && m->full_name_off + m->full_name_len <= rn) {
            size_t ul = 0;
            char* u = book_enc_to_utf8(m->enc, big + m->full_name_off, m->full_name_len, &ul);
            if (u) { book_fmt_first_text(u, ul, m->title, sizeof(m->title) - 4); free(u); }
        }
    } else if (m->full_name_len) {
        uint8_t big[1024];
        size_t rn = rec_read(m, 0, big, sizeof(big));
        if (m->full_name_off + m->full_name_len <= rn) {
            size_t ul = 0;
            char* u = book_enc_to_utf8(m->enc, big + m->full_name_off, m->full_name_len, &ul);
            if (u) { book_fmt_first_text(u, ul, m->title, sizeof(m->title) - 4); free(u); }
        }
    }
    return ESP_OK;
}

/* ---- INDX 索引：NCX 目录、KF8 骨架与片段表 / INDX indexes: NCX contents, KF8 skeleton and fragment tables ----
 * 索引记录 = 头 + TAGX（标签表）+ 若干数据记录（IDXT 偏移表 + 条目，每条有控制字节和变长整数）+ CNCX 字符串记录。
 * 解析不出来就当没有（章节回退到按标题与大小切）。 / An index record = header + TAGX (tag table) + data records (an IDXT offset table and
 * entries with control bytes and variable-width integers) + CNCX string records. Anything unparsable counts as absent (chapters fall back
 * to heading and size splitting). */
#define IX_BUF (96u * 1024u)
#define MOBI_NONE 0xFFFFFFFFu
#define MOBI_TARGET_MAX 8192u
typedef struct { uint8_t tag, vals, mask, eof; } tagx_t;
typedef struct { const uint8_t* key; size_t keylen; uint32_t v[32][2]; uint8_t cnt[32]; } ix_entry_t;
typedef bool (*ix_cb)(void* u, const ix_entry_t* e);

// 前向变长整数：每字节低 7 位，最高位置 1 的是最后一个字节；返回字节数，失败 0。
// Forward variable-width integer: 7 bits per byte, the byte with the top bit set is the last; returns the byte count, 0 on failure.
static size_t ix_vint(const uint8_t* d, size_t n, size_t pos, uint32_t* out) {
    uint32_t v = 0;
    size_t k = 0;
    while (pos + k < n && k < 5) {
        uint8_t b = d[pos + k++];
        v = (v << 7) | (b & 0x7Fu);
        if (b & 0x80) { *out = v; return k; }
    }
    return 0;
}

static esp_err_t ix_entry_decode(const uint8_t* d, size_t start, size_t end, const tagx_t* tg, unsigned ntg, unsigned ctl, ix_entry_t* e) {
    memset(e, 0, sizeof(*e));
    if (start >= end) return ESP_ERR_INVALID_RESPONSE;
    size_t kl = d[start], p = start + 1 + kl;
    if (p + ctl > end) return ESP_ERR_INVALID_RESPONSE;
    e->key = d + start + 1;
    e->keylen = kl;
    const uint8_t* cb = d + p;
    size_t dp = p + ctl;
    struct { uint8_t tag, vals; int count, bytes; } pend[32];
    unsigned np = 0, ci = 0;
    for (unsigned t = 0; t < ntg; t++) {
        if (tg[t].eof == 1) { ci++; continue; }
        if (ci >= ctl) break;
        unsigned mask = tg[t].mask, value = cb[ci] & mask;
        if (!value) continue;
        int count = -1, bytes = -1;
        if (value == mask) {
            if (mask & (mask - 1)) {  // 掩码多于一位：后面跟一个“这些值占多少字节”的变长数 / a mask with several bits: a byte-count follows
                uint32_t nb;
                size_t c = ix_vint(d, end, dp, &nb);
                if (!c) return ESP_ERR_INVALID_RESPONSE;
                dp += c;
                bytes = (int)nb;
            } else count = 1;
        } else {
            while (!(mask & 1)) { mask >>= 1; value >>= 1; }
            count = (int)value;
        }
        if (np < 32) { pend[np].tag = tg[t].tag; pend[np].vals = tg[t].vals; pend[np].count = count; pend[np].bytes = bytes; np++; }
    }
    for (unsigned k = 0; k < np; k++) {
        unsigned tag = pend[k].tag, got = 0;
        if (pend[k].count >= 0) {
            for (int c = 0; c < pend[k].count; c++) {
                for (unsigned v = 0; v < pend[k].vals; v++) {
                    uint32_t x;
                    size_t cn = ix_vint(d, end, dp, &x);
                    if (!cn) return ESP_ERR_INVALID_RESPONSE;
                    dp += cn;
                    if (tag < 32 && got < 2) e->v[tag][got] = x;
                    got++;
                }
            }
        } else {
            int used = 0;
            while (used < pend[k].bytes) {
                uint32_t x;
                size_t cn = ix_vint(d, end, dp, &x);
                if (!cn) return ESP_ERR_INVALID_RESPONSE;
                dp += cn;
                used += (int)cn;
                if (tag < 32 && got < 2) e->v[tag][got] = x;
                got++;
            }
        }
        if (tag < 32) e->cnt[tag] = (uint8_t)(got > 2 ? 2 : got);
    }
    return ESP_OK;
}

// 遍历 rec0 开头的索引；cb 返回 false 就提前结束。cncx_* 给出 CNCX 字符串记录的起点与个数。
// Walk the index starting at record rec0; stop early when cb returns false. cncx_* give the first CNCX record and how many there are.
static esp_err_t ix_walk(mobi_t* m, uint32_t rec0, ix_cb cb, void* u, uint32_t* cncx_first, uint32_t* cncx_n) {
    if (rec0 == MOBI_NONE || rec0 == 0 || rec0 >= m->nrec) return ESP_ERR_NOT_FOUND;
    uint8_t* buf = book_fmt_alloc(IX_BUF);
    ix_entry_t* e = book_fmt_alloc(sizeof(*e));
    esp_err_t err = ESP_ERR_INVALID_RESPONSE;
    size_t n = 0;
    uint32_t hl, count, nctoc, first, ctl;
    tagx_t tg[40];
    unsigned ntg = 0;
    if (!buf || !e) { err = ESP_ERR_NO_MEM; goto out; }
    n = rec_read(m, rec0, buf, IX_BUF);
    if (n < 64 || memcmp(buf, "INDX", 4)) goto out;
    hl = be32(buf + 4);
    count = be32(buf + 24);
    nctoc = be32(buf + 52);
    if (hl < 64 || (size_t)hl + 12 > n || memcmp(buf + hl, "TAGX", 4) || count > 512) goto out;
    first = be32(buf + hl + 4);
    ctl = be32(buf + hl + 8);
    if (first < 12 || (size_t)hl + first > n || ctl == 0 || ctl > 8) goto out;
    for (uint32_t o = 12; o + 4 <= first && ntg < 40; o += 4) {
        tg[ntg].tag = buf[hl + o];
        tg[ntg].vals = buf[hl + o + 1];
        tg[ntg].mask = buf[hl + o + 2];
        tg[ntg].eof = buf[hl + o + 3];
        ntg++;
    }
    if (cncx_first) *cncx_first = rec0 + 1 + count;
    if (cncx_n) *cncx_n = nctoc;
    err = ESP_OK;
    for (uint32_t rr = 1; rr <= count; rr++) {
        n = rec_read(m, rec0 + rr, buf, IX_BUF);
        if (n < 32 || memcmp(buf, "INDX", 4)) { err = ESP_ERR_INVALID_RESPONSE; break; }
        uint32_t idxt = be32(buf + 20), cnt = be32(buf + 24);
        if ((size_t)idxt + 4 + 2 * (size_t)cnt > n || memcmp(buf + idxt, "IDXT", 4)) { err = ESP_ERR_INVALID_RESPONSE; break; }
        for (uint32_t k = 0; k < cnt; k++) {
            size_t s0 = be16(buf + idxt + 4 + 2 * k), en = k + 1 < cnt ? be16(buf + idxt + 4 + 2 * (k + 1)) : idxt;
            if (s0 >= n || en > n || en <= s0) continue;
            if (ix_entry_decode(buf, s0, en, tg, ntg, ctl, e) != ESP_OK) continue;
            if (!cb(u, e)) goto out;
        }
    }
out:
    free(e);
    free(buf);
    return err;
}

typedef struct { mobi_t* m; uint32_t first, n; int rec; uint8_t* buf; size_t len; } cncx_t;

// CNCX 里偏移 off 处的字符串（偏移的高位选记录，每条记录至多 64 KB）。/ The CNCX string at off (the high bits pick the record, at most 64 KB each).
static bool cncx_label(cncx_t* c, uint32_t off, char* out, size_t cap) {
    uint32_t r = off >> 16, o = off & 0xFFFFu;
    if (r >= c->n || !c->buf) return false;
    if ((int)r != c->rec) {
        c->len = rec_read(c->m, c->first + r, c->buf, 65536 + 16);
        c->rec = (int)r;
    }
    uint32_t l;
    size_t vc = ix_vint(c->buf, c->len, o, &l);
    if (!vc || (size_t)o + vc + l > c->len) return false;
    size_t ul = 0;
    char* u = book_enc_to_utf8(c->m->enc, c->buf + o + vc, l, &ul);
    if (!u) return false;
    bool ok = book_fmt_copy_title(u, ul, out, cap) == ESP_OK;
    free(u);
    return ok;
}

typedef struct { uint32_t* len; size_t n; } frag_acc_t;
static bool frag_cb(void* u, const ix_entry_t* e) {
    frag_acc_t* a = u;
    if (a->n >= 65536) return false;
    a->len[a->n++] = e->cnt[6] >= 2 ? e->v[6][1] : 0;
    return true;
}
typedef struct { uint32_t pos, len, nfrag; } skel_t;
typedef struct { skel_t* a; size_t n; } skel_acc_t;
static bool skel_cb(void* u, const ix_entry_t* e) {
    skel_acc_t* a = u;
    if (a->n >= 8192 || e->cnt[6] < 2) return true;
    a->a[a->n].pos = e->v[6][0];
    a->a[a->n].len = e->v[6][1];
    a->a[a->n].nfrag = e->cnt[1] ? e->v[1][0] : 0;
    a->n++;
    return true;
}

// KF8：解压文本是“骨架 + 它的片段们”一份接一份；用骨架表与片段表算出每个片段（fid）的起点。
// KF8: the decompressed text is "skeleton + its fragments", file after file; the skeleton and fragment tables give each fragment's start.
static void kf8_tables_load(mobi_t* m) {
    if (m->version < 8 || m->frag_idx == MOBI_NONE || m->skel_idx == MOBI_NONE || m->frag_start) return;
    frag_acc_t fa = {book_fmt_alloc(65536 * 4), 0};
    skel_acc_t sa = {book_fmt_alloc(8192 * sizeof(skel_t)), 0};
    if (fa.len && sa.a && ix_walk(m, m->frag_idx, frag_cb, &fa, NULL, NULL) == ESP_OK &&
        ix_walk(m, m->skel_idx, skel_cb, &sa, NULL, NULL) == ESP_OK && fa.n && sa.n) {
        uint32_t* fs = book_fmt_alloc(fa.n * 4);
        size_t fid = 0;
        bool ok = fs != NULL;
        for (size_t s = 0; ok && s < sa.n; s++) {
            uint64_t base = (uint64_t)sa.a[s].pos + sa.a[s].len;
            for (uint32_t k = 0; k < sa.a[s].nfrag; k++) {
                if (fid >= fa.n || base > 0x7FFFFFFFu) { ok = false; break; }
                fs[fid++] = (uint32_t)base;
                base += fa.len[fid - 1];
            }
        }
        if (ok && fid) { m->frag_start = fs; m->nfrag = fid; }
        else free(fs);
    }
    free(fa.len);
    free(sa.a);
}

// 十六进制外的 base32（0-9A-V）。 / Base-32 digits 0-9A-V.
static bool b32_at(const char* s, size_t n, uint32_t* out) {
    uint32_t v = 0;
    if (!n) return false;
    for (size_t k = 0; k < n; k++) {
        char c = s[k];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'V' ? c - 'A' + 10 : c >= 'a' && c <= 'v' ? c - 'a' + 10 : -1;
        if (d < 0) return false;
        v = v * 32 + (uint32_t)d;
    }
    *out = v;
    return true;
}

// 一个 <a ...> 标签指向的文本位置：MOBI6 的 filepos=N，或 KF8 的 kindle:pos:fid:XXXX:off:YYYYYYYYYY。
// The text position an <a ...> tag points at: MOBI6 filepos=N, or KF8 kindle:pos:fid:XXXX:off:YYYYYYYYYY.
static bool tag_link_pos(const mobi_t* m, const char* t, size_t tn, uint32_t* pos) {
    for (size_t k = 0; k + 9 < tn; k++) {
        if (!strncasecmp(t + k, "filepos=", 8)) {
            size_t q = k + 8;
            if (q < tn && (t[q] == '"' || t[q] == '\'')) q++;
            uint64_t v = 0;
            size_t dg = 0;
            while (q < tn && isdigit((unsigned char)t[q]) && dg < 10) { v = v * 10 + (uint64_t)(t[q++] - '0'); dg++; }
            if (!dg || v > 0x7FFFFFFFu) return false;
            *pos = (uint32_t)v;
            return true;
        }
        if (k + 34 <= tn && !strncasecmp(t + k, "kindle:pos:fid:", 15)) {
            uint32_t fid, off;
            const char* o = t + k + 15;
            if (!b32_at(o, 4, &fid) || strncasecmp(o + 4, ":off:", 5) || !b32_at(o + 9, 10, &off)) return false;
            if (fid >= m->nfrag) return false;
            uint64_t p = (uint64_t)m->frag_start[fid] + off;
            if (p > 0x7FFFFFFFu) return false;
            *pos = (uint32_t)p;
            return true;
        }
    }
    return false;
}

static int u32_cmp(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static void target_add(mobi_t* m, uint32_t pos) {
    if (!m->targets) m->targets = book_fmt_alloc(MOBI_TARGET_MAX * 4);
    if (!m->targets || m->ntargets >= MOBI_TARGET_MAX) return;
    if (m->ntargets && m->targets[m->ntargets - 1] == pos) return;
    m->targets[m->ntargets++] = pos;
}

static void targets_finish(mobi_t* m) {
    if (!m->ntargets) return;
    qsort(m->targets, m->ntargets, 4, u32_cmp);
    size_t w = 1;
    for (size_t i = 1; i < m->ntargets; i++) if (m->targets[i] != m->targets[w - 1]) m->targets[w++] = m->targets[i];
    m->ntargets = w;
}

static bool is_target(const mobi_t* m, uint32_t pos) {
    size_t lo = 0, hi = m->ntargets;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (m->targets[mid] < pos) lo = mid + 1; else hi = mid;
    }
    return lo < m->ntargets && m->targets[lo] == pos;
}

/* ---- 扫描章节 / Chapter scan ---- */

static bool ci_prefix(const uint8_t* p, size_t n, const char* lit) {
    size_t l = strlen(lit);
    return n >= l && !strncasecmp((const char*)p, lit, l);
}

// 章节表缓存：第一次打开要把全书文本记录都解压一遍找章节边界，之后直接读缓存（书或章节规则变了就作废）。
// Chapter-table cache: the first open decompresses every text record to find chapter edges; later opens read this cache
// (it is dropped when the book or the splitting rules change). Layout: text_len, ch_count, ntargets, cum[text_recs+1], ch[ch_count], targets[].
#define MOBI_CACHE_TAG 0x4D4F4232u  /* "MOB2": bump when the splitting rules change */

static bool mobi_scan_cache_load(mobi_t* m, const char* path) {
    size_t len = 0;
    uint8_t* b = book_open_cache_load(path, MOBI_CACHE_TAG, &len);
    if (!b) return false;
    const size_t cum_bytes = ((size_t)m->text_recs + 1) * 4;
    bool ok = false;
    if (len >= 12 + cum_bytes) {
        uint32_t text_len, ch_count, nt;
        memcpy(&text_len, b, 4);
        memcpy(&ch_count, b + 4, 4);
        memcpy(&nt, b + 8, 4);
        if (ch_count >= 1 && ch_count <= MOBI_CH_MAX && nt <= MOBI_TARGET_MAX &&
            len == 12 + cum_bytes + (size_t)ch_count * sizeof(mobi_ch_t) + (size_t)nt * 4) {
            memcpy(m->cum, b + 12, cum_bytes);
            memcpy(m->ch, b + 12 + cum_bytes, (size_t)ch_count * sizeof(mobi_ch_t));
            ok = m->cum[0] == 0 && m->cum[m->text_recs] == text_len;
            for (uint32_t i = 0; ok && i < ch_count; i++)
                ok = m->ch[i].start < m->ch[i].end && m->ch[i].end <= text_len && (i == 0 || m->ch[i].start >= m->ch[i - 1].end);
            if (ok && nt) {
                m->targets = book_fmt_alloc(MOBI_TARGET_MAX * 4);
                if (!m->targets) ok = false;
                else {
                    memcpy(m->targets, b + 12 + cum_bytes + (size_t)ch_count * sizeof(mobi_ch_t), (size_t)nt * 4);
                    m->ntargets = nt;
                }
            }
            if (ok) { m->text_len = text_len; m->ch_count = ch_count; }
        }
    }
    free(b);
    return ok;
}

static void mobi_scan_cache_save(const mobi_t* m, const char* path) {
    const size_t cum_bytes = ((size_t)m->text_recs + 1) * 4;
    const size_t len = 12 + cum_bytes + m->ch_count * sizeof(mobi_ch_t) + m->ntargets * 4;
    uint8_t* b = book_fmt_alloc(len);
    if (!b) return;
    const uint32_t text_len = m->text_len, ch_count = (uint32_t)m->ch_count, nt = (uint32_t)m->ntargets;
    memcpy(b, &text_len, 4);
    memcpy(b + 4, &ch_count, 4);
    memcpy(b + 8, &nt, 4);
    memcpy(b + 12, m->cum, cum_bytes);
    memcpy(b + 12 + cum_bytes, m->ch, m->ch_count * sizeof(mobi_ch_t));
    if (nt) memcpy(b + 12 + cum_bytes + m->ch_count * sizeof(mobi_ch_t), m->targets, (size_t)nt * 4);
    (void)book_open_cache_save(path, MOBI_CACHE_TAG, b, len);
    free(b);
}

// 扫描窗口里的一个 <a ...>：登记它指到的位置。 / One <a ...> in the scan window: register the position it points at.
static void scan_link(mobi_t* m, const uint8_t* p, size_t left) {
    size_t e = 0;
    const size_t lim = left < 160 ? left : 160;
    while (e < lim && p[e] != '>') e++;
    if (e >= lim) return;
    uint32_t pos;
    if (tag_link_pos(m, (const char*)p, e, &pos)) target_add(m, pos);
}

static void ncx_apply(mobi_t* m);

static esp_err_t mobi_scan(mobi_t* m, const char* path) {
    m->cum = book_fmt_alloc(((size_t)m->text_recs + 1) * 4);
    m->ch = book_fmt_alloc(sizeof(mobi_ch_t) * MOBI_CH_MAX);
    if (!m->cum || !m->ch) return ESP_ERR_NO_MEM;
    kf8_tables_load(m);  // 链接转换要用，缓存命中也得有 / link conversion needs it, even on a cache hit
    if (m->compression == 17480 && !m->hf) {
        esp_err_t he = huff_load(m);
        if (he) return he;
    }
    if (mobi_scan_cache_load(m, path)) return ESP_OK;  // 命中：省掉整本解压 / hit: skips decompressing the whole book
    m->cum[0] = 0;
    const bool kf8 = m->version >= 8;
    uint8_t* win = book_fmt_alloc((size_t)(m->rec_size > 4096 ? m->rec_size : 4096) + 16 + 64 + 16);
    if (!win) return ESP_ERR_NO_MEM;
    size_t tail = 0;
    uint32_t chunk_start = 0;
    m->ch_count = 0;
    for (unsigned r = 1; r <= m->text_recs; r++) {
        esp_err_t err = text_rec(m, r);
        if (err) { free(win); return err; }
        const uint32_t base = m->cum[r - 1];
        m->cum[r] = base + (uint32_t)m->cache_len;
        // 窗口 = 上一条的尾巴 + 本条，边界标记可能跨记录。/ Window = previous tail + this record; a marker may span records.
        memcpy(win + tail, m->cache, m->cache_len);
        const size_t total = tail + m->cache_len;
        const uint32_t win_base = base - (uint32_t)tail;
        for (size_t i = 0; i < total; i++) {
            if (win[i] != '<') continue;
            const uint32_t pos = win_base + (uint32_t)i;
            const size_t left = total - i;
            if (left < 64 && r < m->text_recs) break;  // 等下一条再判断 / decide when the next record arrives
            if (left >= 8 && (win[i + 1] == 'a' || win[i + 1] == 'A') && win[i + 2] == ' ') scan_link(m, win + i, left);
            if (pos <= chunk_start) continue;  // 尾巴重扫会碰到已处理过的位置 / the re-scanned tail meets positions already handled
            bool cut = false;
            const uint32_t size = pos - chunk_start;
            if (kf8) cut = ci_prefix(win + i, left, "<html") && size > 0;
            else cut = ci_prefix(win + i, left, "<mbp:pagebreak") && size > 0;
            if (!cut && size >= MOBI_CH_MIN_HEADING && left >= 4 && win[i + 1] == 'h' && (win[i + 2] == '1' || win[i + 2] == '2') &&
                (win[i + 3] == ' ' || win[i + 3] == '>')) cut = true;
            if (!cut && size >= MOBI_CH_FORCE && left >= 3 && win[i + 1] == 'p' && (win[i + 2] == ' ' || win[i + 2] == '>')) cut = true;
            if (cut && m->ch_count + 1 < MOBI_CH_MAX && size >= 16) {
                m->ch[m->ch_count].start = chunk_start;
                m->ch[m->ch_count].end = pos;
                m->ch[m->ch_count].title[0] = 0;
                m->ch_count++;
                chunk_start = pos;
            }
        }
        // 保留尾 63 字节给下一轮。/ Keep the last 63 bytes for the next round.
        tail = total < 63 ? total : 63;
        memmove(win, win + total - tail, tail);
    }
    free(win);
    m->text_len = m->cum[m->text_recs];
    if (m->text_len > chunk_start || m->ch_count == 0) {
        m->ch[m->ch_count].start = chunk_start;
        m->ch[m->ch_count].end = m->text_len;
        m->ch[m->ch_count].title[0] = 0;
        m->ch_count++;
    }
    targets_finish(m);
    ncx_apply(m);
    mobi_scan_cache_save(m, path);
    return ESP_OK;
}

// 读解压后文本的 [off, off+len)。/ Read decompressed text [off, off+len).
static esp_err_t text_slice(mobi_t* m, uint32_t off, size_t len, uint8_t* out) {
    if (off + len > m->text_len) return ESP_ERR_INVALID_ARG;
    size_t done = 0;
    // 找起点所在记录：二分 cum。/ Binary search cum for the first record.
    unsigned lo = 1, hi = m->text_recs;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (m->cum[mid] <= off) lo = mid + 1; else hi = mid;
    }
    for (unsigned r = lo; r <= m->text_recs && done < len; r++) {
        esp_err_t err = text_rec(m, r);
        if (err) return err;
        uint32_t rs = m->cum[r - 1];
        size_t from = off + done > rs ? off + done - rs : 0;
        if (from >= m->cache_len) continue;
        size_t take = m->cache_len - from;
        if (take > len - done) take = len - done;
        memcpy(out + done, m->cache + from, take);
        done += take;
    }
    return done == len ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}


/* ---- NCX 目录 → 章节 / NCX contents → chapters ---- */
typedef struct { uint32_t pos, lab; uint8_t level; } ncx_ent_t;
typedef struct { mobi_t* m; ncx_ent_t* a; size_t n; } ncx_acc_t;

static bool ncx_cb(void* u, const ix_entry_t* e) {
    ncx_acc_t* a = u;
    if (a->n >= 4096) return false;
    uint32_t pos;
    if (a->m->version >= 8 && e->cnt[6] >= 2) {
        if (e->v[6][0] >= a->m->nfrag) return true;
        pos = a->m->frag_start[e->v[6][0]] + e->v[6][1];
    } else if (e->cnt[1]) pos = e->v[1][0];
    else return true;
    if (!e->cnt[3]) return true;
    a->a[a->n].pos = pos;
    a->a[a->n].lab = e->v[3][0];
    a->a[a->n].level = e->cnt[4] ? (uint8_t)e->v[4][0] : 0;
    a->n++;
    return true;
}

static int ncx_cmp(const void* x, const void* y) {
    const ncx_ent_t *a = x, *b = y;
    return a->pos < b->pos ? -1 : a->pos > b->pos ? 1 : 0;
}

// [0, end) 里有没有可见文字（看前 2 KB，跳过标签）。 / Is there visible text in [0, end) (the first 2 KB, tags skipped)?
static bool front_has_text(mobi_t* m, uint32_t end) {
    uint8_t buf[2048];
    size_t n = end < sizeof(buf) ? end : sizeof(buf);
    if (text_slice(m, 0, n, buf) != ESP_OK) return true;
    bool in_tag = false, in_head = false;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == '<') {
            in_tag = true;
            if (n - i > 6 && !strncasecmp((const char*)buf + i, "<head", 5)) in_head = true;
            else if (n - i > 7 && !strncasecmp((const char*)buf + i, "</head", 6)) in_head = false;
        } else if (buf[i] == '>') in_tag = false;
        else if (!in_tag && !in_head && buf[i] > ' ') return true;
    }
    return false;
}

// 用书里的 NCX 目录换掉按标题与大小切出的章节：位置必须落在文本里并且指向一个标签的开头，否则整份目录作废。
// Replace the heading/size chapters with the book's NCX contents: every position must lie in the text and point at a tag start, else the whole
// table is dropped.
static void ncx_apply(mobi_t* m) {
    if (m->ncx_idx == MOBI_NONE || m->plain) return;
    ncx_acc_t a = {m, book_fmt_alloc(4096 * sizeof(ncx_ent_t)), 0};
    cncx_t c = {m, 0, 0, -1, book_fmt_alloc(65536 + 16), 0};
    mobi_ch_t* nc = book_fmt_alloc(sizeof(mobi_ch_t) * MOBI_CH_MAX);
    uint32_t cf = 0, cn = 0;
    if (!a.a || !c.buf || !nc || ix_walk(m, m->ncx_idx, ncx_cb, &a, &cf, &cn) != ESP_OK || a.n < 2) goto out;
    c.first = cf;
    c.n = cn;
    unsigned minlvl = 255, ntop = 0;
    for (size_t i = 0; i < a.n; i++) if (a.a[i].level < minlvl) minlvl = a.a[i].level;
    for (size_t i = 0; i < a.n; i++) if (a.a[i].level == minlvl) ntop++;
    size_t w = 0;
    for (size_t i = 0; i < a.n; i++) if (ntop < 2 || a.a[i].level == minlvl) a.a[w++] = a.a[i];
    a.n = w;
    qsort(a.a, a.n, sizeof(ncx_ent_t), ncx_cmp);
    size_t k = 0;
    for (size_t i = 0; i < a.n; i++) {
        if (a.a[i].pos >= m->text_len || (k && a.a[i].pos <= a.a[k - 1].pos)) continue;
        uint8_t ch0 = 0;
        if (text_slice(m, a.a[i].pos, 1, &ch0) != ESP_OK || ch0 != '<') goto out;  // 指不到标签开头：不信这份目录 / not a tag start: do not trust it
        a.a[k++] = a.a[i];
    }
    if (k < 2) goto out;
    size_t cnt = 0;
    if (a.a[0].pos > 0 && front_has_text(m, a.a[0].pos)) {  // 目录前面的封面、版权页等并成一章 / front matter becomes a chapter of its own
        nc[cnt].start = 0;
        nc[cnt].end = a.a[0].pos;
        nc[cnt].title[0] = 0;
        cnt++;
    } else if (a.a[0].pos > 0) a.a[0].pos = 0;  // 只有标签（KF8 骨架的头）：并进第一章 / only markup (a KF8 skeleton head): folded into chapter one
    for (size_t i = 0; i < k && cnt < MOBI_CH_MAX; i++) {
        nc[cnt].start = a.a[i].pos;
        nc[cnt].end = i + 1 < k ? a.a[i + 1].pos : m->text_len;
        nc[cnt].title[0] = 0;
        (void)cncx_label(&c, a.a[i].lab, nc[cnt].title, sizeof(nc[cnt].title));
        cnt++;
    }
    nc[cnt - 1].end = m->text_len;
    for (size_t i = 0; i < cnt; i++) if (nc[i].end - nc[i].start > MOBI_CHUNK_MAX || nc[i].end <= nc[i].start) goto out;
    memcpy(m->ch, nc, cnt * sizeof(mobi_ch_t));
    m->ch_count = cnt;
out:
    free(a.a);
    free(c.buf);
    free(nc);
}

/* ---- 章节转 HTML / Chapter to HTML ---- */

// kindle:embed:0001?mime=... 的资源号是 base32（0-9A-V）。/ The kindle:embed resource number is base-32 (0-9A-V).
static int kindle_embed_index(const char* s, size_t n) {
    int v = 0;
    size_t k = 0;
    while (k < n && k < 4) {
        char c = s[k];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'V' ? c - 'A' + 10 : c >= 'a' && c <= 'v' ? c - 'a' + 10 : -1;
        if (d < 0) break;
        v = v * 32 + d;
        k++;
    }
    return k ? v : -1;
}

static esp_err_t mobi_to_html(const mobi_t* m, const uint8_t* raw, size_t n, uint32_t base, book_sb_t* sb) {
    if (m->plain) {
        // 纯文本：每行一段。/ Plain text: one paragraph per line.
        size_t i = 0;
        while (i < n && !sb->failed) {
            size_t e = i;
            while (e < n && raw[e] != '\n' && raw[e] != '\r') e++;
            if (e > i) {
                book_sb_str(sb, "<p>");
                for (size_t k = i; k < e;) {
                    uint32_t cp;
                    size_t q = book_enc_next(m->enc, raw + k, e - k, &cp);
                    if (!q) break;
                    book_sb_text_cp(sb, cp);
                    k += q;
                }
                book_sb_str(sb, "</p>\n");
            }
            i = e + 1;
        }
        return sb->failed ? ESP_ERR_INVALID_SIZE : ESP_OK;
    }
    for (size_t i = 0; i < n && !sb->failed;) {
        if (raw[i] == '<') {
            size_t e = i;
            while (e < n && raw[e] != '>') e++;
            const size_t end = e < n ? e + 1 : n;
            if (i + 4 < n && !strncasecmp((const char*)raw + i, "<img", 4)) {
                const char* t = (const char*)raw + i;
                size_t tn = e - i;
                int idx = -1;
                for (size_t k = 0; k + 10 < tn; k++) {
                    if (!strncasecmp(t + k, "recindex=", 9)) {
                        size_t q = k + 9;
                        if (q < tn && (t[q] == '"' || t[q] == '\'')) q++;
                        idx = 0;
                        while (q < tn && isdigit((unsigned char)t[q])) idx = idx * 10 + (t[q++] - '0');
                        break;
                    }
                    if (!strncasecmp(t + k, "kindle:embed:", 13)) { idx = kindle_embed_index(t + k + 13, tn - k - 13); break; }
                }
                if (idx > 0) { char b[40]; snprintf(b, sizeof(b), "<img src=\"mobi:%d\"/>", idx); book_sb_str(sb, b); }
            } else if (i + 3 < n && (raw[i + 1] == 'a' || raw[i + 1] == 'A') && raw[i + 2] == ' ') {
                // 链接：指到本章里的位置就改成 #fpN（正文注释弹窗用），否则丢掉目标只留文字。
                // Link: one pointing inside this chapter becomes #fpN (for the footnote popup), else only the text stays.
                uint32_t lp;
                if (tag_link_pos(m, (const char*)raw + i, e - i, &lp) && lp >= base && lp - base < n) {
                    char b[40];
                    snprintf(b, sizeof(b), "<a href=\"#fp%u\">", (unsigned)lp);
                    book_sb_str(sb, b);
                } else book_sb_str(sb, "<a>");
            } else book_sb_add(sb, (const char*)raw + i, end - i);
            // 被链接指到的标签：它后面放一个锚点，让注释落在目标块里。 / A tag that a link points at gets an anchor right after it.
            if (m->ntargets && is_target(m, base + (uint32_t)i)) {
                char b[48];
                snprintf(b, sizeof(b), "<span id=\"fp%u\"></span>", (unsigned)(base + i));
                book_sb_str(sb, b);
            }
            i = end;
            continue;
        }
        // 文字：按文本编码转 UTF-8（UTF-8 原样），& 实体保留。/ Text: convert per the text encoding (UTF-8 as is); & entities stay.
        size_t j = i;
        while (j < n && raw[j] != '<') j++;
        if (m->enc == BOOK_ENC_UTF8) book_sb_add(sb, (const char*)raw + i, j - i);
        else {
            for (size_t k = i; k < j;) {
                uint32_t cp;
                size_t q = book_enc_next(m->enc, raw + k, j - k, &cp);
                if (!q) break;
                if (cp == '&') book_sb_char(sb, '&');
                else if (cp == '>') book_sb_str(sb, "&gt;");
                else {
                    char u[4];
                    size_t w = book_enc_put_utf8(cp, u);
                    book_sb_add(sb, u, w);
                }
                k += q;
            }
        }
        i = j;
    }
    return sb->failed ? ESP_ERR_INVALID_SIZE : ESP_OK;
}

/* ---- 后端 / Backend ---- */

static void mobi_close(void* ctx) {
    mobi_t* m = ctx;
    if (!m) return;
    if (m->f) fclose(m->f);
    free(m->rec_off);
    free(m->cum);
    free(m->ch);
    free(m->cache);
    free(m->raw);
    huff_free(m->hf);
    free(m->targets);
    free(m->frag_start);
    free(m);
}

static mobi_t* mobi_new(void) {
    mobi_t* m = book_fmt_alloc(sizeof(*m));
    if (!m) return NULL;
    memset(m, 0, sizeof(*m));
    m->cache_rec = -1;
    m->cache = book_fmt_alloc(8192 + 64);
    m->raw = book_fmt_alloc(16384);
    if (!m->cache || !m->raw) { mobi_close(m); return NULL; }
    return m;
}

static esp_err_t mobi_open(const char* path, void** ctx) {
    mobi_t* m = mobi_new();
    if (!m) return ESP_ERR_NO_MEM;
    esp_err_t err = mobi_parse_header(m, path);
    if (err == ESP_OK) err = mobi_scan(m, path);
    if (err) { mobi_close(m); return err; }
    // 章标题：章首的文字。/ Chapter titles: the first words of each chunk.
    for (size_t i = 0; i < m->ch_count; i++) {
        uint8_t head[800];
        size_t len = m->ch[i].end - m->ch[i].start;
        if (len > sizeof(head)) len = sizeof(head);
        char buf[44] = "";
        if (m->ch[i].title[0]) continue;  // NCX 已给了标题 / the NCX already gave a title
        if (text_slice(m, m->ch[i].start, len, head) == ESP_OK) {
            book_sb_t sb;
            book_sb_init(&sb, 4096);
            if (mobi_to_html(m, head, len, m->ch[i].start, &sb) == ESP_OK && sb.p) book_fmt_chunk_title(sb.p, sb.len, buf, 40);
            free(sb.p);
        }
        if (!buf[0]) snprintf(buf, sizeof(buf), "Part %u", (unsigned)(i + 1));
        snprintf(m->ch[i].title, sizeof(m->ch[i].title), "%s", buf);
    }
    *ctx = m;
    return ESP_OK;
}

static size_t mobi_count(void* ctx) { return ((mobi_t*)ctx)->ch_count; }

static esp_err_t mobi_title_of(void* ctx, size_t i, char* buf, size_t cap) {
    mobi_t* m = ctx;
    if (!buf || !cap || i >= m->ch_count) return ESP_ERR_INVALID_ARG;
    size_t n = strlen(m->ch[i].title);
    if (n >= cap) { buf[0] = 0; return ESP_ERR_INVALID_SIZE; }
    memcpy(buf, m->ch[i].title, n + 1);
    return ESP_OK;
}

static esp_err_t mobi_load(void* ctx, size_t i, html_text_t* out) {
    mobi_t* m = ctx;
    if (i >= m->ch_count) return ESP_ERR_INVALID_ARG;
    size_t len = m->ch[i].end - m->ch[i].start;
    if (len > MOBI_CHUNK_MAX) return ESP_ERR_INVALID_SIZE;
    uint8_t* raw = book_fmt_alloc(len + 1);
    if (!raw) return ESP_ERR_NO_MEM;
    esp_err_t err = text_slice(m, m->ch[i].start, len, raw);
    if (err) { free(raw); return err; }
    book_sb_t sb;
    book_sb_init(&sb, 2u * 1024u * 1024u - 1024u);
    err = mobi_to_html(m, raw, len, m->ch[i].start, &sb);
    free(raw);
    if (err) { free(sb.p); return err; }
    err = html_to_blocks(sb.p ? sb.p : "", sb.len, out);
    free(sb.p);
    return err;
}

static const char* mobi_book_title(void* ctx) { return ((mobi_t*)ctx)->title; }
static uint32_t mobi_total(void* ctx) { return ((mobi_t*)ctx)->text_len; }
static uint32_t mobi_offset(void* ctx, size_t i) { mobi_t* m = ctx; return i < m->ch_count ? m->ch[i].start : 0; }

static esp_err_t image_record(mobi_t* m, int index, uint8_t** data, size_t* n, size_t limit) {
    if (m->first_image == 0xFFFFFFFFu || index < 1) return ESP_ERR_NOT_FOUND;
    unsigned rec = m->first_image + (unsigned)index - 1;
    uint32_t start;
    size_t span = rec_span(m, rec, &start);
    if (!span || span > limit) return ESP_ERR_NOT_FOUND;
    uint8_t* d = book_fmt_alloc(span);
    if (!d) return ESP_ERR_NO_MEM;
    size_t got = rec_read(m, rec, d, span);
    if (got != span) { free(d); return ESP_ERR_INVALID_RESPONSE; }
    *data = d;
    *n = got;
    return ESP_OK;
}

static int mobi_ref_index(const char* ref) {
    if (!ref || strncmp(ref, "mobi:", 5)) return -1;
    return atoi(ref + 5);
}

static esp_err_t mobi_image_fit(void* ctx, size_t i, const char* ref, unsigned max_w, unsigned max_h, uint8_t** px, uint16_t* w, uint16_t* h) {
    (void)i;
    uint8_t* data = NULL;
    size_t n = 0;
    esp_err_t err = image_record(ctx, mobi_ref_index(ref), &data, &n, MOBI_IMG_MAX);
    if (err) return err;
    bool ok = book_image_decode_fit(data, n, 648u * 1000u, max_w, max_h, px, w, h);
    free(data);
    return ok ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t mobi_probe(void* ctx, blk_t* block) {
    mobi_t* m = ctx;
    block->image_probed = true;
    int idx = mobi_ref_index(block->image_src);
    if (m->first_image == 0xFFFFFFFFu || idx < 1) return ESP_ERR_NOT_FOUND;
    uint8_t head[8192];
    size_t n = rec_read(m, m->first_image + (unsigned)idx - 1, head, sizeof(head));
    unsigned w = 0, h = 0;
    if (!n || !book_image_size(head, n, &w, &h) || !w || !h || w > 65535 || h > 65535) return ESP_ERR_NOT_FOUND;
    block->image_width = (uint16_t)w;
    block->image_height = (uint16_t)h;
    return ESP_OK;
}

static esp_err_t mobi_info(const char* path, char* title, size_t tcap, char* author, size_t acap, uint8_t** cover, size_t* clen, size_t climit) {
    mobi_t* m = mobi_new();
    if (!m) return ESP_ERR_NO_MEM;
    esp_err_t err = mobi_parse_header(m, path);
    if (err) { mobi_close(m); return err; }
    if (title && tcap) snprintf(title, tcap, "%s", m->title);
    if (author && acap) snprintf(author, acap, "%s", m->author);
    if (cover && clen) {
        *cover = NULL;
        *clen = 0;
        int idx = m->cover_off >= 0 ? m->cover_off + 1 : 1;  // 没有 EXTH 封面就取第一张图 / no EXTH cover: the first image
        uint8_t* d = NULL;
        size_t n = 0;
        if (image_record(m, idx, &d, &n, climit) == ESP_OK) { *cover = d; *clen = n; }
    }
    mobi_close(m);
    return ESP_OK;
}

static const book_fmt_ops_t k_mobi_ops = {mobi_open, mobi_close, mobi_count, mobi_title_of, mobi_load, mobi_image_fit, mobi_probe,
                                          mobi_book_title, mobi_total, mobi_offset, mobi_info};
const book_fmt_ops_t* book_fmt_mobi_ops(void) { return &k_mobi_ops; }
