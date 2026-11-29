/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-FileCopyrightText: 2026 CrossMux / CrossPoint Reader contributors (WeReadWebApi)
 * SPDX-License-Identifier: MIT
 *
 * 只存储 EPUB 写入器。CRC 与大小在写本地头之前算好，所以不需要数据描述符或回写；
 * 中央目录只在内存里记名字、CRC、大小和偏移。包结构参照 CrossMux packageBook（MIT）。
 *
 * Store-only EPUB writer. CRC and sizes are known before each local header is written, so no data
 * descriptors or seeking back; the central directory keeps only name, CRC, size and offset in
 * memory. Package layout follows CrossMux packageBook (MIT).
 */
#include "weread_epub.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "weread_proto.h"

#define WR_EPUB_MAX_CHAPTERS 32000U
#define WR_ENTRY_NAME 32

typedef struct {
    char name[WR_ENTRY_NAME];
    uint32_t crc, size, offset;
} zentry_t;

typedef struct {
    char* p;
    size_t n, cap;
    bool fail;
} sb_t;

struct wr_epub {
    FILE* f;
    char* path;
    char* iobuf;
    zentry_t* entries;
    size_t entry_count, entry_cap;
    uint32_t offset;
    bool fail;
    uint16_t dos_time, dos_date;
    char modified[24];
    char *book_id, *title, *author;
    sb_t titles;        ///< 章节标题池，NUL 分隔 / Chapter title pool, NUL separated
    size_t* title_off;  ///< 每章标题在池中的偏移 / Offset of each title in the pool
    size_t chapters, title_cap;
};

static void sb_put(sb_t* b, const void* d, size_t len) {
    if (b->fail) return;
    if (b->n + len + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 4096;
        while (nc < b->n + len + 1) nc *= 2;
        char* np = wr_realloc(b->p, nc);
        if (!np) {
            b->fail = true;
            return;
        }
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, d, len);
    b->n += len;
    b->p[b->n] = 0;
}
static void sb_s(sb_t* b, const char* s) { sb_put(b, s, strlen(s)); }

// XML 文本/属性转义；输入已是合法 UTF-8。/ XML text/attribute escape; input is already valid UTF-8.
static void sb_x(sb_t* b, const char* s) {
    for (const char* p = s ? s : ""; *p; ++p) {
        switch (*p) {
            case '&': sb_s(b, "&amp;"); break;
            case '<': sb_s(b, "&lt;"); break;
            case '>': sb_s(b, "&gt;"); break;
            case '"': sb_s(b, "&quot;"); break;
            default:
                if ((uint8_t)*p >= 0x20 || *p == '\t') sb_put(b, p, 1);
        }
    }
}

static char* dup_clean(const char* s, size_t cap) {
    char* d = wr_malloc(cap);
    if (d) wr_utf8_copy(d, cap, s ? s : "");
    return d;
}

static void put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t* p, uint32_t v) {
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

void wr_epub_set_time(wr_epub_t* e, int64_t t) {
    if (!e) return;
    struct tm tmv;
    time_t tt = (time_t)t;
    if (t < 315532800 || !gmtime_r(&tt, &tmv)) {  // 1980 之前 DOS 时间表示不了。/ DOS time cannot go before 1980.
        memset(&tmv, 0, sizeof(tmv));
        tmv.tm_year = 2026 - 1900;
        tmv.tm_mon = 0;
        tmv.tm_mday = 1;
    }
    e->dos_time = (uint16_t)((tmv.tm_hour << 11) | (tmv.tm_min << 5) | (tmv.tm_sec / 2));
    e->dos_date = (uint16_t)(((tmv.tm_year - 80) << 9) | ((tmv.tm_mon + 1) << 5) | tmv.tm_mday);
    if (!strftime(e->modified, sizeof(e->modified), "%Y-%m-%dT%H:%M:%SZ", &tmv))
        strcpy(e->modified, "2026-01-01T00:00:00Z");
}

static bool zip_add(wr_epub_t* e, const char* name, const void* data, size_t len) {
    if (e->fail) return false;
    const size_t nl = strlen(name);
    if (nl >= WR_ENTRY_NAME || len > 0xFFFFFFF0U || (uint64_t)e->offset + 30 + nl + len > 0xFFFFFF00ULL) {
        e->fail = true;
        return false;
    }
    if (e->entry_count == e->entry_cap) {
        size_t nc = e->entry_cap ? e->entry_cap * 2 : 64;
        zentry_t* ne = wr_realloc(e->entries, nc * sizeof(*ne));
        if (!ne) {
            e->fail = true;
            return false;
        }
        e->entries = ne;
        e->entry_cap = nc;
    }
    zentry_t* z = &e->entries[e->entry_count];
    memcpy(z->name, name, nl + 1);
    z->crc = wr_crc32(0, data, len);
    z->size = (uint32_t)len;
    z->offset = e->offset;
    uint8_t h[30];
    put32(h, 0x04034b50);
    put16(h + 4, 10);  // 存储只需 1.0 / Stored needs version 1.0
    put16(h + 6, 0);   // 无标志：无描述符、名字纯 ASCII / No flags: no descriptor, ASCII names
    put16(h + 8, 0);   // 方法 0 = 存储 / Method 0 = stored
    put16(h + 10, e->dos_time);
    put16(h + 12, e->dos_date);
    put32(h + 14, z->crc);
    put32(h + 18, z->size);
    put32(h + 22, z->size);
    put16(h + 26, (uint16_t)nl);
    put16(h + 28, 0);
    if (fwrite(h, 1, 30, e->f) != 30 || fwrite(name, 1, nl, e->f) != nl || (len && fwrite(data, 1, len, e->f) != len)) {
        e->fail = true;
        return false;
    }
    e->offset += (uint32_t)(30 + nl + len);
    ++e->entry_count;
    return true;
}

static void free_all(wr_epub_t* e) {
    if (!e) return;
    if (e->f) fclose(e->f);
    WR_FREE(e->iobuf);
    WR_FREE(e->entries);
    WR_FREE(e->path);
    WR_FREE(e->book_id);
    WR_FREE(e->title);
    WR_FREE(e->author);
    WR_FREE(e->titles.p);
    WR_FREE(e->title_off);
    WR_FREE(e);
}

void wr_epub_abort(wr_epub_t* e) {
    if (!e) return;
    if (e->f) {
        fclose(e->f);
        e->f = NULL;
    }
    if (e->path) remove(e->path);
    free_all(e);
}

wr_epub_t* wr_epub_begin(const char* path, const char* book_id, const char* title, const char* author) {
    if (!path) return NULL;
    wr_epub_t* e = wr_malloc(sizeof(*e));
    if (!e) return NULL;
    memset(e, 0, sizeof(*e));
    e->path = wr_malloc(strlen(path) + 1);  // 路径原样保存。/ Keep the path verbatim.
    if (e->path) memcpy(e->path, path, strlen(path) + 1);
    e->book_id = dup_clean(book_id, 64);
    e->title = dup_clean(title && title[0] ? title : book_id, 512);
    e->author = dup_clean(author, 256);
    if (!e->path || !e->book_id || !e->title || !e->author) {
        free_all(e);
        return NULL;
    }
    wr_epub_set_time(e, (int64_t)time(NULL));
    e->f = fopen(path, "wb");
    if (!e->f) {
        free_all(e);
        return NULL;
    }
    // 大缓冲减少 FAT 小写入。/ A large buffer avoids many small FAT writes.
    e->iobuf = wr_malloc(32768);
    if (e->iobuf) setvbuf(e->f, e->iobuf, _IOFBF, 32768);
    static const char mimetype[] = "application/epub+zip";
    static const char container[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
        "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>"
        "</rootfiles></container>\n";
    if (!zip_add(e, "mimetype", mimetype, sizeof(mimetype) - 1) ||
        !zip_add(e, "META-INF/container.xml", container, sizeof(container) - 1)) {
        wr_epub_abort(e);
        return NULL;
    }
    return e;
}

size_t wr_epub_chapter_count(const wr_epub_t* e) { return e ? e->chapters : 0; }

bool wr_epub_add_chapter(wr_epub_t* e, const char* chapter_title, const void* xhtml, size_t len) {
    if (!e || e->fail || !xhtml || e->chapters >= WR_EPUB_MAX_CHAPTERS) return false;
    if (e->chapters == e->title_cap) {
        size_t nc = e->title_cap ? e->title_cap * 2 : 128;
        size_t* no = wr_realloc(e->title_off, nc * sizeof(*no));
        if (!no) return e->fail = true, false;
        e->title_off = no;
        e->title_cap = nc;
    }
    char name[WR_ENTRY_NAME];
    snprintf(name, sizeof(name), "OEBPS/c%05u.xhtml", (unsigned)e->chapters);
    if (!zip_add(e, name, xhtml, len)) return false;
    char t[256];
    wr_utf8_copy(t, sizeof(t), chapter_title && chapter_title[0] ? chapter_title : "-");
    e->title_off[e->chapters] = e->titles.n;
    sb_put(&e->titles, t, strlen(t) + 1);
    if (e->titles.fail) return e->fail = true, false;
    ++e->chapters;
    return true;
}

static const char* chapter_title(const wr_epub_t* e, size_t i) { return e->titles.p + e->title_off[i]; }

bool wr_epub_finish(wr_epub_t* e) {
    if (!e) return false;
    if (e->fail || !e->chapters) {
        wr_epub_abort(e);
        return false;
    }
    char id[16];
    sb_t nav = {0}, ncx = {0}, opf = {0};

    sb_s(&nav,
         "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" "
         "xml:lang=\"zh-CN\" lang=\"zh-CN\">\n<head><title>");
    sb_x(&nav, e->title);
    sb_s(&nav, "</title></head>\n<body>\n<nav epub:type=\"toc\" id=\"toc\"><h1>");
    sb_x(&nav, e->title);
    sb_s(&nav, "</h1>\n<ol>\n");

    sb_s(&ncx,
         "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         "<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\">\n<head>"
         "<meta name=\"dtb:uid\" content=\"weread:");
    sb_x(&ncx, e->book_id);
    sb_s(&ncx, "\"/><meta name=\"dtb:depth\" content=\"1\"/></head>\n<docTitle><text>");
    sb_x(&ncx, e->title);
    sb_s(&ncx, "</text></docTitle>\n<navMap>\n");

    sb_s(&opf,
         "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"book-id\">\n"
         "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n<dc:identifier id=\"book-id\">weread:");
    sb_x(&opf, e->book_id);
    sb_s(&opf, "</dc:identifier>\n<dc:title>");
    sb_x(&opf, e->title);
    sb_s(&opf, "</dc:title>\n");
    if (e->author[0]) {
        sb_s(&opf, "<dc:creator>");
        sb_x(&opf, e->author);
        sb_s(&opf, "</dc:creator>\n");
    }
    sb_s(&opf, "<dc:language>zh-CN</dc:language>\n<meta property=\"dcterms:modified\">");
    sb_s(&opf, e->modified);
    sb_s(&opf,
         "</meta>\n</metadata>\n<manifest>\n"
         "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
         "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n");

    for (size_t i = 0; i < e->chapters; ++i) {
        snprintf(id, sizeof(id), "c%05u", (unsigned)i);
        sb_s(&nav, "<li><a href=\"");
        sb_s(&nav, id);
        sb_s(&nav, ".xhtml\">");
        sb_x(&nav, chapter_title(e, i));
        sb_s(&nav, "</a></li>\n");

        char num[16];
        snprintf(num, sizeof(num), "%u", (unsigned)(i + 1));
        sb_s(&ncx, "<navPoint id=\"n");
        sb_s(&ncx, id);
        sb_s(&ncx, "\" playOrder=\"");
        sb_s(&ncx, num);
        sb_s(&ncx, "\"><navLabel><text>");
        sb_x(&ncx, chapter_title(e, i));
        sb_s(&ncx, "</text></navLabel><content src=\"");
        sb_s(&ncx, id);
        sb_s(&ncx, ".xhtml\"/></navPoint>\n");

        sb_s(&opf, "<item id=\"");
        sb_s(&opf, id);
        sb_s(&opf, "\" href=\"");
        sb_s(&opf, id);
        sb_s(&opf, ".xhtml\" media-type=\"application/xhtml+xml\"/>\n");
    }
    sb_s(&nav, "</ol>\n</nav>\n</body>\n</html>\n");
    sb_s(&ncx, "</navMap>\n</ncx>\n");
    sb_s(&opf, "</manifest>\n<spine toc=\"ncx\">\n");
    for (size_t i = 0; i < e->chapters; ++i) {
        snprintf(id, sizeof(id), "c%05u", (unsigned)i);
        sb_s(&opf, "<itemref idref=\"");
        sb_s(&opf, id);
        sb_s(&opf, "\"/>\n");
    }
    sb_s(&opf, "</spine>\n</package>\n");

    bool ok = !nav.fail && !ncx.fail && !opf.fail && zip_add(e, "OEBPS/nav.xhtml", nav.p, nav.n) &&
              zip_add(e, "OEBPS/toc.ncx", ncx.p, ncx.n) && zip_add(e, "OEBPS/content.opf", opf.p, opf.n);
    WR_FREE(nav.p);
    WR_FREE(ncx.p);
    WR_FREE(opf.p);

    // 中央目录与结尾记录。/ Central directory and end record.
    const uint32_t cd_start = e->offset;
    for (size_t i = 0; ok && i < e->entry_count; ++i) {
        const zentry_t* z = &e->entries[i];
        const size_t nl = strlen(z->name);
        uint8_t h[46];
        put32(h, 0x02014b50);
        put16(h + 4, 20);
        put16(h + 6, 10);
        put16(h + 8, 0);
        put16(h + 10, 0);
        put16(h + 12, e->dos_time);
        put16(h + 14, e->dos_date);
        put32(h + 16, z->crc);
        put32(h + 20, z->size);
        put32(h + 24, z->size);
        put16(h + 28, (uint16_t)nl);
        put16(h + 30, 0);
        put16(h + 32, 0);
        put16(h + 34, 0);
        put16(h + 36, 0);
        put32(h + 38, 0);
        put32(h + 42, z->offset);
        ok = fwrite(h, 1, 46, e->f) == 46 && fwrite(z->name, 1, nl, e->f) == nl;
        e->offset += (uint32_t)(46 + nl);
    }
    if (ok) {
        uint8_t end[22];
        put32(end, 0x06054b50);
        put16(end + 4, 0);
        put16(end + 6, 0);
        put16(end + 8, (uint16_t)e->entry_count);
        put16(end + 10, (uint16_t)e->entry_count);
        put32(end + 12, e->offset - cd_start);
        put32(end + 16, cd_start);
        put16(end + 20, 0);
        ok = fwrite(end, 1, 22, e->f) == 22;
    }
    if (ok) ok = fflush(e->f) == 0;
    if (fclose(e->f) != 0) ok = false;
    e->f = NULL;
    if (!ok) {
        wr_epub_abort(e);
        return false;
    }
    free_all(e);
    return true;
}
