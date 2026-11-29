/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 小型 EPUB 写入器。见 ajie_epubw.h。/ AJie small EPUB writer. See ajie_epubw.h.
 */
#include "ajie_epubw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ajie_extract.h"

typedef struct {
    char name[28];
    uint32_t crc, size, off;
} entry_t;

struct aj_epub {
    FILE* f;
    char* path;
    char* part;
    char title[160], author[64], modified[24];
    entry_t* ent;
    size_t n_ent, cap_ent;
    aj_sbuf_t titles;   ///< 章节标题，'\0' 分隔 / Chapter titles separated by NULs
    size_t chapters;
    size_t images;
    uint8_t* img_png;   ///< 每张图是否 PNG / Whether each image is PNG
    char href[24];
    uint32_t pos;
    bool bad;
};

/* ---- CRC32（4 位表，64 字节）/ CRC32 with a 16-entry table ---- */

static uint32_t crc32_update(uint32_t crc, const void* data, size_t n) {
    static const uint32_t t[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
    };
    const uint8_t* p = data;
    crc = ~crc;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        crc = (crc >> 4) ^ t[crc & 15];
        crc = (crc >> 4) ^ t[crc & 15];
    }
    return ~crc;
}

static void le16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void le32(uint8_t* p, uint32_t v) { le16(p, (uint16_t)v); le16(p + 2, (uint16_t)(v >> 16)); }

// 固定 DOS 时间 2026-01-01 00:00。/ Fixed DOS time 2026-01-01 00:00.
#define DOS_TIME 0
#define DOS_DATE (((2026 - 1980) << 9) | (1 << 5) | 1)

static void wr(aj_epub_t* e, const void* d, size_t n) {
    if (e->bad || !n) return;
    if (fwrite(d, 1, n, e->f) != n) e->bad = true;
    e->pos += (uint32_t)n;
}

// 写一个条目：parts 是 n 段数据，整体算 CRC。/ Write one entry made of n pieces, CRC over all.
static bool add_entry(aj_epub_t* e, const char* name, const void* const* parts, const size_t* lens, int n) {
    if (e->bad) return false;
    if (e->n_ent == e->cap_ent) {
        size_t cap = e->cap_ent ? e->cap_ent * 2 : 32;
        entry_t* ne = realloc(e->ent, cap * sizeof(entry_t));
        if (!ne) { e->bad = true; return false; }
        e->ent = ne;
        e->cap_ent = cap;
    }
    entry_t* en = &e->ent[e->n_ent++];
    memset(en, 0, sizeof(*en));
    snprintf(en->name, sizeof(en->name), "%s", name);
    uint32_t crc = 0, size = 0;
    for (int i = 0; i < n; i++) { crc = crc32_update(crc, parts[i], lens[i]); size += (uint32_t)lens[i]; }
    en->crc = crc;
    en->size = size;
    en->off = e->pos;
    uint8_t h[30];
    const uint16_t nl = (uint16_t)strlen(en->name);
    le32(h, 0x04034b50);
    le16(h + 4, 10);
    le16(h + 6, 0);
    le16(h + 8, 0);
    le16(h + 10, DOS_TIME);
    le16(h + 12, DOS_DATE);
    le32(h + 14, crc);
    le32(h + 18, size);
    le32(h + 22, size);
    le16(h + 26, nl);
    le16(h + 28, 0);
    wr(e, h, sizeof(h));
    wr(e, en->name, nl);
    for (int i = 0; i < n; i++) wr(e, parts[i], lens[i]);
    return !e->bad;
}

static bool add_text(aj_epub_t* e, const char* name, const aj_sbuf_t* b) {
    const void* parts[1] = { b->p ? b->p : "" };
    size_t lens[1] = { b->len };
    return !b->fail && add_entry(e, name, parts, lens, 1);
}

aj_epub_t* aj_epub_begin(const char* path, const char* title, const char* author, const char* modified) {
    aj_epub_t* e = calloc(1, sizeof(*e));
    if (!e) return NULL;
    size_t pl = strlen(path);
    e->path = malloc(pl + 1);
    e->part = malloc(pl + 6);
    if (!e->path || !e->part) { free(e->path); free(e->part); free(e); return NULL; }
    memcpy(e->path, path, pl + 1);
    snprintf(e->part, pl + 6, "%s.part", path);
    aj_utf8_copy(e->title, sizeof(e->title), title ? title : "", title ? strlen(title) : 0);
    aj_utf8_copy(e->author, sizeof(e->author), author ? author : "", author ? strlen(author) : 0);
    snprintf(e->modified, sizeof(e->modified), "%s", modified && modified[0] ? modified : "2026-01-01T00:00:00Z");
    e->f = fopen(e->part, "wb");
    if (!e->f) { free(e->path); free(e->part); free(e); return NULL; }
    static const char mt[] = "application/epub+zip";
    const void* p1[1] = { mt };
    size_t l1[1] = { sizeof(mt) - 1 };
    add_entry(e, "mimetype", p1, l1, 1);
    static const char ct[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
        "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>"
        "</rootfiles></container>\n";
    const void* p2[1] = { ct };
    size_t l2[1] = { sizeof(ct) - 1 };
    add_entry(e, "META-INF/container.xml", p2, l2, 1);
    return e;
}

size_t aj_epub_chapters(const aj_epub_t* e) { return e ? e->chapters : 0; }

bool aj_epub_chapter(aj_epub_t* e, const char* title, const char* body, size_t len) {
    if (!e || e->bad) return false;
    aj_sbuf_t head = {0};
    aj_sb_str(&head,
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n"
              "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" "
              "xml:lang=\"zh-CN\" lang=\"zh-CN\">\n<head><meta charset=\"utf-8\"/><title>");
    aj_sb_xml(&head, title ? title : "", title ? strlen(title) : 0);
    aj_sb_str(&head, "</title></head>\n<body>\n");
    static const char foot[] = "</body>\n</html>\n";
    char name[28];
    snprintf(name, sizeof(name), "OEBPS/c%04u.xhtml", (unsigned)e->chapters);
    const void* parts[3] = { head.p ? head.p : "", body ? body : "", foot };
    size_t lens[3] = { head.len, body ? len : 0, sizeof(foot) - 1 };
    bool ok = !head.fail && add_entry(e, name, parts, lens, 3);
    aj_sb_free(&head);
    if (ok) {
        const char* t = title && title[0] ? title : "（无标题）";
        aj_sb_put(&e->titles, t, strlen(t) + 1);
        if (e->titles.fail) { e->bad = true; return false; }
        e->chapters++;
    }
    return ok;
}

const char* aj_epub_image(aj_epub_t* e, const void* data, size_t len, bool png) {
    if (!e || e->bad || !data || !len) return NULL;
    uint8_t* np = realloc(e->img_png, e->images + 1);
    if (!np) return NULL;
    e->img_png = np;
    char name[28];
    snprintf(name, sizeof(name), "OEBPS/img/i%03u.%s", (unsigned)e->images, png ? "png" : "jpg");
    const void* parts[1] = { data };
    size_t lens[1] = { len };
    if (!add_entry(e, name, parts, lens, 1)) return NULL;
    e->img_png[e->images] = png;
    snprintf(e->href, sizeof(e->href), "img/i%03u.%s", (unsigned)e->images, png ? "png" : "jpg");
    e->images++;
    return e->href;
}

static const char* nth_title(const aj_epub_t* e, size_t i) {
    const char* p = e->titles.p;
    for (size_t k = 0; k < i && p; k++) p += strlen(p) + 1;
    return p ? p : "";
}

void aj_epub_abort(aj_epub_t* e) {
    if (!e) return;
    if (e->f) fclose(e->f);
    unlink(e->part);
    aj_sb_free(&e->titles);
    free(e->ent);
    free(e->img_png);
    free(e->path);
    free(e->part);
    free(e);
}

bool aj_epub_finish(aj_epub_t* e) {
    if (!e) return false;
    if (e->bad || !e->chapters) { aj_epub_abort(e); return false; }
    aj_sbuf_t nav = {0}, ncx = {0}, opf = {0};
    const size_t tl = strlen(e->title), al = strlen(e->author);
    aj_sb_str(&nav,
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n"
              "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\">\n<head><title>");
    aj_sb_xml(&nav, e->title, tl);
    aj_sb_str(&nav, "</title></head>\n<body>\n<nav epub:type=\"toc\" id=\"toc\"><h1>");
    aj_sb_xml(&nav, e->title, tl);
    aj_sb_str(&nav, "</h1>\n<ol>\n");
    aj_sb_str(&ncx,
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\">\n"
              "<head><meta name=\"dtb:uid\" content=\"ajie-");
    char uid[16];
    snprintf(uid, sizeof(uid), "%08lx", (unsigned long)aj_fnv1a(e->path));
    aj_sb_str(&ncx, uid);
    aj_sb_str(&ncx, "\"/><meta name=\"dtb:depth\" content=\"1\"/></head>\n<docTitle><text>");
    aj_sb_xml(&ncx, e->title, tl);
    aj_sb_str(&ncx, "</text></docTitle>\n<navMap>\n");
    aj_sb_str(&opf,
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"book-id\">\n"
              "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n<dc:identifier id=\"book-id\">ajie-");
    aj_sb_str(&opf, uid);
    aj_sb_str(&opf, "</dc:identifier>\n<dc:title>");
    aj_sb_xml(&opf, e->title, tl);
    aj_sb_str(&opf, "</dc:title>\n");
    if (al) { aj_sb_str(&opf, "<dc:creator>"); aj_sb_xml(&opf, e->author, al); aj_sb_str(&opf, "</dc:creator>\n"); }
    aj_sb_str(&opf, "<dc:language>zh-CN</dc:language>\n<meta property=\"dcterms:modified\">");
    aj_sb_str(&opf, e->modified);
    aj_sb_str(&opf, "</meta>\n</metadata>\n<manifest>\n"
                    "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
                    "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n");
    char id[16], num[16];
    for (size_t i = 0; i < e->chapters; i++) {
        const char* t = nth_title(e, i);
        snprintf(id, sizeof(id), "c%04u", (unsigned)i);
        snprintf(num, sizeof(num), "%u", (unsigned)(i + 1));
        aj_sb_str(&nav, "<li><a href=\""); aj_sb_str(&nav, id); aj_sb_str(&nav, ".xhtml\">");
        aj_sb_xml(&nav, t, strlen(t)); aj_sb_str(&nav, "</a></li>\n");
        aj_sb_str(&ncx, "<navPoint id=\"n"); aj_sb_str(&ncx, id); aj_sb_str(&ncx, "\" playOrder=\""); aj_sb_str(&ncx, num);
        aj_sb_str(&ncx, "\"><navLabel><text>"); aj_sb_xml(&ncx, t, strlen(t));
        aj_sb_str(&ncx, "</text></navLabel><content src=\""); aj_sb_str(&ncx, id); aj_sb_str(&ncx, ".xhtml\"/></navPoint>\n");
        aj_sb_str(&opf, "<item id=\""); aj_sb_str(&opf, id); aj_sb_str(&opf, "\" href=\""); aj_sb_str(&opf, id);
        aj_sb_str(&opf, ".xhtml\" media-type=\"application/xhtml+xml\"/>\n");
    }
    for (size_t i = 0; i < e->images; i++) {
        const char* ext = e->img_png[i] ? "png" : "jpg";
        char item[128];
        snprintf(item, sizeof(item), "<item id=\"i%03u\" href=\"img/i%03u.%s\" media-type=\"image/%s\"/>\n", (unsigned)i,
                 (unsigned)i, ext, e->img_png[i] ? "png" : "jpeg");
        aj_sb_str(&opf, item);
    }
    aj_sb_str(&nav, "</ol>\n</nav>\n</body>\n</html>\n");
    aj_sb_str(&ncx, "</navMap>\n</ncx>\n");
    aj_sb_str(&opf, "</manifest>\n<spine toc=\"ncx\">\n");
    for (size_t i = 0; i < e->chapters; i++) {
        snprintf(id, sizeof(id), "c%04u", (unsigned)i);
        aj_sb_str(&opf, "<itemref idref=\""); aj_sb_str(&opf, id); aj_sb_str(&opf, "\"/>\n");
    }
    aj_sb_str(&opf, "</spine>\n</package>\n");
    bool ok = add_text(e, "OEBPS/nav.xhtml", &nav) && add_text(e, "OEBPS/toc.ncx", &ncx) &&
              add_text(e, "OEBPS/content.opf", &opf);
    aj_sb_free(&nav);
    aj_sb_free(&ncx);
    aj_sb_free(&opf);
    if (ok) {
        // 中央目录与结尾。/ Central directory and end record.
        const uint32_t cd = e->pos;
        for (size_t i = 0; i < e->n_ent; i++) {
            const entry_t* en = &e->ent[i];
            uint8_t h[46];
            const uint16_t nl = (uint16_t)strlen(en->name);
            memset(h, 0, sizeof(h));
            le32(h, 0x02014b50);
            le16(h + 4, 20);
            le16(h + 6, 10);
            le16(h + 12, DOS_TIME);
            le16(h + 14, DOS_DATE);
            le32(h + 16, en->crc);
            le32(h + 20, en->size);
            le32(h + 24, en->size);
            le16(h + 28, nl);
            le32(h + 42, en->off);
            wr(e, h, sizeof(h));
            wr(e, en->name, nl);
        }
        uint8_t z[22];
        memset(z, 0, sizeof(z));
        le32(z, 0x06054b50);
        le16(z + 8, (uint16_t)e->n_ent);
        le16(z + 10, (uint16_t)e->n_ent);
        le32(z + 12, e->pos - cd);
        le32(z + 16, cd);
        wr(e, z, sizeof(z));
        ok = !e->bad;
    }
    if (fclose(e->f) != 0) ok = false;
    e->f = NULL;
    if (ok) {
        unlink(e->path);
        ok = rename(e->part, e->path) == 0;
    }
    if (!ok) unlink(e->part);
    aj_sb_free(&e->titles);
    free(e->ent);
    free(e->img_png);
    free(e->path);
    free(e->part);
    free(e);
    return ok;
}
