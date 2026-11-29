/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：有界 EPUB 元数据解析；ZIP 和正文解析由独立后端负责。
 * English: Bounded EPUB metadata parsing; separate backends own ZIP and body conversion.
 *
 * 冻结：只读；不解析外部实体；长篇书籍最多 32768 项，按实需分配；累计原始 HTML 字节用于进度。
 * 用户修订按需插图：章节只保留引用，明确请求后才解码单幅本地 JPEG/PNG；重复位置仅来自本次打开后已读章节，不扫描全书。
 * 标题前的章首图片及同资源单独提示为标题图，其他图片保留已读最早位置。
 * Frozen: Read-only; no external entity resolution; at most 32768 items, allocated to actual counts; progress uses cumulative source HTML bytes.
 * User-requested on-demand illustrations: chapters retain references; decode one local JPEG/PNG only on request; repeat locations cover chapters visited during this opening, without scanning the book.
 * Images before opening headings and references to the same resources use a title-image label; other images retain their earliest visited location.
 * AJie 修订：插图原图宽高改为排版排到该图时才探测（book_epub_probe_image），从 4 KB 起渐进读图头、最多 32 KB；
 * 载入章节只解析 ZIP 序号，不读图片内容。开书时顺带记下 OPF 书名，免得再开一次 ZIP。
 * AJie revision: illustration sizes are probed only when layout reaches the image (book_epub_probe_image), reading the
 * header progressively from 4 KB up to 32 KB; chapter loading only resolves ZIP indices without reading image data.
 * The OPF title is captured while opening so the ZIP need not be opened again.
 */
#include "book_epub.h"
#include "zip_reader.h"
#include "book_image.h"
#include "esp_heap_caps.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <sys/stat.h>
#if __has_include("esp_timer.h")
#include "esp_timer.h"
#define EPUB_NOW_MS() ((int)(esp_timer_get_time() / 1000))
#else
#define EPUB_NOW_MS() 0
#endif

#define EPUB_ITEMS_MAX ZIP_ENTRY_MAX
#define EPUB_XML_DEPTH 64
#define EPUB_PATH_CAP 512
#define EPUB_ID_CAP 128
#define EPUB_TITLE_CAP 160
#define EPUB_ENTRY_MAX (2u * 1024u * 1024u)

typedef struct {
    int zip_index; ///< ZIP 条目 / ZIP entry
    uint32_t offset; ///< spine 累计原始字节 / Cumulative source bytes in spine
    char *title; ///< 按实际长度保存标题，NULL 使用默认名称 / Actual-length title, NULL uses a default name
    int next; ///< 相同 ZIP 路径的下一章节 / Next chapter sharing the ZIP path
} chapter_t;
struct book_epub {
    zip_reader_t *zip; ///< ZIP 所有权 / ZIP ownership
    chapter_t *chapters; ///< 按实际章节数分配的 PSRAM 表 / PSRAM table sized to actual chapter count
    int *heads; ///< ZIP 索引到章节链 / ZIP index to chapter chain
    size_t title_bytes; ///< 标题内存预算 / Title memory budget
    uint16_t *image_first; ///< 按 ZIP 索引记录本次已读的最早图片章节 / Earliest visited image chapter by ZIP index during this opening
    uint8_t *title_images; ///< 标题图 ZIP 索引位图，避免重新读取图片比较 / Bitmap of title-image ZIP indices without rereading pixels for comparison
    size_t count; ///< 章节数 / Chapter count
    uint32_t total; ///< 原始 HTML 字节总量 / Total source HTML bytes
    char *title; ///< AJie：OPF 书名，NULL 表示没有 / AJie: OPF title, NULL when absent
};
typedef struct {
    char *id; ///< manifest 标识 / Manifest identifier
    int zip_index; ///< 借用 ZIP 目录索引，避免重复保存路径 / Borrow ZIP entry index instead of storing duplicate paths
    bool nav, ncx, html; ///< 媒体用途 / Media roles
} item_t;
typedef struct { const char *p; size_t n; } span_t;
typedef enum { XML_OPEN, XML_CLOSE, XML_TEXT } xml_kind_t;
typedef struct {
    xml_kind_t kind; ///< token 类型 / Token kind
    span_t name, attrs, text; ///< 输入借用片段 / Borrowed input spans
    size_t depth; ///< 当前元素深度 / Current element depth
    bool empty, cdata; ///< 自闭合及原文段 / Self-closing and literal text
} token_t;
typedef struct {
    const char *p, *end; ///< 输入范围 / Input bounds
    span_t stack[EPUB_XML_DEPTH]; ///< 嵌套名称 / Nested names
    size_t depth; ///< 当前嵌套 / Current nesting
    size_t roots; ///< 根节点数 / Root element count
    bool failed; ///< 解析错误 / Parse error
} xml_t;

/* ---- XML 边界与实体 / XML bounds and entities ---- */

static void *psram(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static bool equal(span_t s, const char *text) { return s.n == strlen(text) && !memcmp(s.p, text, s.n); }
static bool local_name(span_t s, const char *name) {
    for (size_t i = 0; i < s.n; ++i) if (s.p[i] == ':') { s.n -= i + 1; s.p += i + 1; break; }
    return equal(s, name);
}
static bool begins(const char *p, const char *end, const char *s) {
    size_t n = strlen(s); return (size_t)(end - p) >= n && !memcmp(p, s, n);
}
static const char *find_end(const char *p, const char *end, const char *marker) {
    size_t n = strlen(marker);
    while ((size_t)(end - p) >= n) { if (!memcmp(p, marker, n)) return p; ++p; }
    return NULL;
}
static bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static bool name_char(char c) { return !space(c) && c != '/' && c != '>' && c != '=' && c != '<' && c != '\'' && c != '"'; }
static size_t utf8_encode(uint32_t cp, char out[4]) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = 0xc0 | (cp >> 6); out[1] = 0x80 | (cp & 63); return 2; }
    if (cp < 0x10000) { out[0] = 0xe0 | (cp >> 12); out[1] = 0x80 | ((cp >> 6) & 63); out[2] = 0x80 | (cp & 63); return 3; }
    out[0] = 0xf0 | (cp >> 18); out[1] = 0x80 | ((cp >> 12) & 63); out[2] = 0x80 | ((cp >> 6) & 63); out[3] = 0x80 | (cp & 63); return 4;
}
static size_t utf8_read(const char *p, size_t n, uint32_t *cp) {
    unsigned char a = (unsigned char)p[0];
    if (a < 0x80) { *cp = a; return 1; }
    size_t count = a >= 0xc2 && a <= 0xdf ? 2 : a >= 0xe0 && a <= 0xef ? 3 : a >= 0xf0 && a <= 0xf4 ? 4 : 0;
    if (!count || count > n) return 0;
    uint32_t value = a & (0x7f >> count);
    for (size_t i = 1; i < count; ++i) {
        unsigned char b = (unsigned char)p[i]; if ((b & 0xc0) != 0x80) return 0;
        value = (value << 6) | (b & 63);
    }
    if ((count == 2 && value < 0x80) || (count == 3 && value < 0x800) || (count == 4 && value < 0x10000) || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return 0;
    *cp = value; return count;
}
static int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static bool entity(span_t s, uint32_t *cp) {
    if (equal(s, "amp")) *cp = '&';
    else if (equal(s, "lt")) *cp = '<';
    else if (equal(s, "gt")) *cp = '>';
    else if (equal(s, "quot")) *cp = '"';
    else if (equal(s, "apos")) *cp = '\'';
    else if (equal(s, "nbsp")) *cp = 160;
    else if (s.n > 1 && s.p[0] == '#') {
        size_t i = 1; unsigned base = 10;
        if (s.p[i] == 'x' || s.p[i] == 'X') { base = 16; ++i; }
        if (i == s.n) return false;
        uint32_t value = 0;
        for (; i < s.n; ++i) {
            int digit = hex(s.p[i]); if (digit < 0 || (unsigned)digit >= base || value > (0x10ffffu - (unsigned)digit) / base) return false;
            value = value * base + (unsigned)digit;
        }
        if (!value || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
        *cp = value;
    } else return false;
    return true;
}
// 属性必须完整容纳；目录标题可在标量边界截断。/ Attributes must fit fully; navigation labels may truncate at scalar boundaries.
static bool decode(span_t s, char *out, size_t cap, bool label, bool literal) {
    size_t used = strlen(out); bool full = false;
    for (size_t i = 0; i < s.n;) {
        uint32_t cp; size_t n;
        if (!literal && s.p[i] == '&') {
            size_t end = i + 1; while (end < s.n && s.p[end] != ';' && end - i < 20) ++end;
            if (end == s.n || s.p[end] != ';' || !entity((span_t){s.p + i + 1, end - i - 1}, &cp)) return false;
            n = end - i + 1;
        } else { n = utf8_read(s.p + i, s.n - i, &cp); if (!n) return false; }
        i += n;
        if (!cp || (cp < 32 && cp != '\n' && cp != '\r' && cp != '\t')) return false;
        if (label && (cp == 160 || cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r')) {
            if (!used || out[used - 1] == ' ') continue;
            cp = ' ';
        }
        char bytes[4]; size_t bytes_n = utf8_encode(cp, bytes);
        if (full || used + bytes_n >= cap) { if (!label) return false; full = true; continue; }
        memcpy(out + used, bytes, bytes_n); used += bytes_n; out[used] = 0;
    }
    return true;
}
static bool attr_next(span_t attrs, size_t *offset, span_t *name, span_t *value) {
    size_t i = *offset; while (i < attrs.n && space(attrs.p[i])) ++i;
    if (i == attrs.n) { *offset = i; return false; }
    size_t start = i; while (i < attrs.n && name_char(attrs.p[i])) ++i;
    if (i == start) { *offset = SIZE_MAX; return false; }
    *name = (span_t){attrs.p + start, i - start};
    while (i < attrs.n && space(attrs.p[i])) ++i;
    if (i == attrs.n || attrs.p[i++] != '=') { *offset = SIZE_MAX; return false; }
    while (i < attrs.n && space(attrs.p[i])) ++i;
    if (i == attrs.n || (attrs.p[i] != '\'' && attrs.p[i] != '"')) { *offset = SIZE_MAX; return false; }
    char quote = attrs.p[i++]; start = i;
    while (i < attrs.n && attrs.p[i] != quote) { if (attrs.p[i] == '<') { *offset = SIZE_MAX; return false; } ++i; }
    if (i == attrs.n) { *offset = SIZE_MAX; return false; }
    *value = (span_t){attrs.p + start, i - start}; *offset = i + 1; return true;
}
static bool attribute(token_t t, const char *wanted, char *out, size_t cap) {
    size_t offset = 0; span_t name, value; bool found = false; out[0] = 0;
    while (attr_next(t.attrs, &offset, &name, &value)) if (equal(name, wanted)) {
        if (found || !decode(value, out, cap, false, false)) return false;
        found = true;
    }
    return offset != SIZE_MAX;
}
static bool xml_next(xml_t *xml, token_t *t) {
    memset(t, 0, sizeof(*t));
    while (xml->p < xml->end && !xml->failed) {
        const char *p = xml->p;
        if (*p != '<') {
            const char *start = p; while (p < xml->end && *p != '<') ++p;
            if (!xml->depth) {
                const char *q = start; while (q < p && space(*q)) ++q;
                if (q != p) break;
            }
            t->kind = XML_TEXT; t->text = (span_t){start, (size_t)(p - start)}; t->depth = xml->depth; xml->p = p; return true;
        }
        if (begins(p, xml->end, "<!--") || begins(p, xml->end, "<?")) {
            bool comment = p[1] == '!'; const char *marker = comment ? "-->" : "?>";
            const char *end = find_end(p + (comment ? 4 : 2), xml->end, marker);
            if (!end) break;
            xml->p = end + strlen(marker); continue;
        }
        if (begins(p, xml->end, "<![CDATA[")) {
            if (!xml->depth) break;
            const char *end = find_end(p + 9, xml->end, "]]>"); if (!end) break;
            t->kind = XML_TEXT; t->cdata = true; t->text = (span_t){p + 9, (size_t)(end - p - 9)}; t->depth = xml->depth; xml->p = end + 3; return true;
        }
        if (begins(p, xml->end, "<!DOCTYPE")) {
            // 跳过声明但从不读取外部 DTD；内部实体也不展开。/ Skip declarations without loading external DTDs or expanding internal entities.
            int brackets = 0; char quote = 0; p += 9;
            while (p < xml->end) {
                char c = *p++;
                if (quote) { if (c == quote) quote = 0; continue; }
                if (c == '\'' || c == '"') quote = c;
                else if (c == '[') ++brackets;
                else if (c == ']') { if (!brackets) break; --brackets; }
                else if (c == '>' && !brackets) { xml->p = p; break; }
            }
            if (xml->p != p || quote || brackets) break;
            continue;
        }
        ++p; bool closing = p < xml->end && *p == '/'; if (closing) ++p;
        const char *name = p; while (p < xml->end && name_char(*p)) ++p;
        if (p == name) break;
        t->name = (span_t){name, (size_t)(p - name)};
        const char *attrs = p; char quote = 0;
        while (p < xml->end) {
            if (quote) { if (*p == quote) quote = 0; }
            else if (*p == '\'' || *p == '"') quote = *p;
            else if (*p == '>') break;
            ++p;
        }
        if (p == xml->end || quote) break;
        const char *end = p; while (end > attrs && space(end[-1])) --end;
        if (end > attrs && end[-1] == '/') { t->empty = true; --end; }
        t->attrs = (span_t){attrs, (size_t)(end - attrs)};
        size_t at = 0; span_t an, av; while (attr_next(t->attrs, &at, &an, &av)) {}
        if (at == SIZE_MAX) break;
        if (closing) {
            if (t->empty || !xml->depth || t->attrs.n) {
                bool only_space = !t->empty && xml->depth;
                for (size_t i = 0; i < t->attrs.n; ++i) if (!space(t->attrs.p[i])) only_space = false;
                if (!only_space) break;
            }
            span_t top = xml->stack[xml->depth - 1];
            if (top.n != t->name.n || memcmp(top.p, t->name.p, top.n)) break;
            t->kind = XML_CLOSE; t->depth = xml->depth; --xml->depth;
        } else {
            if (xml->depth == EPUB_XML_DEPTH) break;
            if (!xml->depth && ++xml->roots != 1) break;
            t->kind = XML_OPEN; t->depth = xml->depth + 1;
            if (!t->empty) xml->stack[xml->depth++] = t->name;
        }
        xml->p = p + 1; return true;
    }
    if (xml->p != xml->end || xml->depth || xml->roots != 1) xml->failed = true;
    return false;
}
static void xml_reader(xml_t *xml, const char *text, size_t n) {
    memset(xml, 0, sizeof(*xml)); xml->p = text; xml->end = text + n;
    if (memchr(text, 0, n)) xml->failed = true;
    if (n >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) xml->p += 3;
}

/* ---- ZIP 路径及内容 / ZIP paths and content ---- */

static bool resolve_path(const char *base, const char *href, char out[EPUB_PATH_CAP]) {
    char decoded[EPUB_PATH_CAP]; size_t used = 0;
    for (size_t i = 0; href[i] && href[i] != '#'; ++i) {
        unsigned char c = (unsigned char)href[i];
        if (c == '%') {
            if (!href[i + 1] || !href[i + 2]) return false;
            int a = hex(href[i + 1]), b = hex(href[i + 2]); if (a < 0 || b < 0) return false;
            c = (unsigned char)((a << 4) | b); i += 2;
        }
        if (c < 32 || c == 127 || c == '\\' || c == ':' || c == '?' || used + 1 >= sizeof(decoded)) return false;
        decoded[used++] = (char)c;
    }
    decoded[used] = 0;
    if (!used) {
        if (href[0] != '#' || !base[0] || strlen(base) >= EPUB_PATH_CAP) return false;
        strcpy(out, base); return true;
    }
    if (decoded[0] == '/') return false;
    size_t length = 0;
    const char *slash = strrchr(base, '/'); if (slash) length = (size_t)(slash - base);
    if (length >= EPUB_PATH_CAP) return false;
    memcpy(out, base, length);
    for (size_t i = 0; decoded[i];) {
        size_t start = i; while (decoded[i] && decoded[i] != '/') ++i;
        size_t n = i - start; if (decoded[i]) ++i;
        if (!n || (n == 1 && decoded[start] == '.')) continue;
        if (n == 2 && decoded[start] == '.' && decoded[start + 1] == '.') {
            if (!length) return false;
            while (length && out[length - 1] != '/') --length;
            if (length) --length;
            continue;
        }
        if (length + (length != 0) + n >= EPUB_PATH_CAP) return false;
        if (length) out[length++] = '/';
        memcpy(out + length, decoded + start, n); length += n;
    }
    out[length] = 0; return length != 0;
}
static esp_err_t load_entry_limit(book_epub_t *book, int index, char **out, size_t *len, size_t limit) {
    *out = NULL; *len = 0;
    if (index < 0) return ESP_ERR_NOT_FOUND;
    size_t n = zip_entry_size(book->zip, index); if (n > limit) return ESP_ERR_INVALID_SIZE;
    char *text = psram(n + 1); if (!text) return ESP_ERR_NO_MEM;
    esp_err_t err = zip_extract(book->zip, index, text, n);
    if (err != ESP_OK) { free(text); return err; }
    text[n] = 0; *out = text; *len = n; return ESP_OK;
}
static esp_err_t load_entry(book_epub_t *book, int index, char **out, size_t *len) {
    return load_entry_limit(book, index, out, len, EPUB_ENTRY_MAX);
}
static bool word(const char *list, const char *needle) {
    size_t n = strlen(needle);
    while (*list) {
        while (space(*list)) ++list;
        const char *start = list; while (*list && !space(*list)) ++list;
        if ((size_t)(list - start) == n && !memcmp(start, needle, n)) return true;
    }
    return false;
}
static esp_err_t container_path(book_epub_t *book, char out[EPUB_PATH_CAP]) {
    char *text; size_t len; esp_err_t err = load_entry(book, zip_find(book->zip, "META-INF/container.xml"), &text, &len);
    if (err != ESP_OK) return err;
    xml_t xml; xml_reader(&xml, text, len); token_t t; bool found = false, root = false;
    while (xml_next(&xml, &t)) if (t.kind == XML_OPEN) {
        if (t.depth == 1 && local_name(t.name, "container")) root = true;
        if (root && local_name(t.name, "rootfile") && !found) {
            char href[EPUB_PATH_CAP], media[80];
            if (!attribute(t, "full-path", href, sizeof(href)) || !attribute(t, "media-type", media, sizeof(media))) { xml.failed = true; break; }
            if ((!media[0] || !strcmp(media, "application/oebps-package+xml")) && href[0]) {
                if (!resolve_path("", href, out)) { xml.failed = true; break; } found = true;
            }
        }
    }
    free(text); return !xml.failed && root && found ? ESP_OK : ESP_ERR_INVALID_ARG;
}

/* ---- manifest 与 spine / Manifest and spine ---- */

static int item_find(const item_t *items, size_t count, const char *id) {
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int order = strcmp(items[mid].id, id);
        if (!order) return (int)mid;
        if (order < 0) lo = mid + 1; else hi = mid;
    }
    return -1;
}
static int item_compare(const void *a, const void *b) {
    return strcmp(((const item_t*)a)->id, ((const item_t*)b)->id);
}
// 先计数再分配，扩大上限不增加小书常驻内存；超限立即退出。
// Count before allocation so raising the limit does not enlarge small books; stop immediately on overflow.
static esp_err_t package_counts(const char *text, size_t len, size_t *items, size_t *chapters) {
    *items = *chapters = 0;
    xml_t xml; xml_reader(&xml, text, len); token_t t;
    size_t manifest = 0, spine = 0;
    while (xml_next(&xml, &t)) {
        if (t.kind == XML_OPEN && local_name(t.name, "manifest")) manifest = t.depth;
        if (t.kind == XML_OPEN && local_name(t.name, "spine")) spine = t.depth;
        if (t.kind == XML_CLOSE) {
            if (t.depth == manifest) manifest = 0;
            if (t.depth == spine) spine = 0;
        }
        if (t.kind != XML_OPEN) continue;
        if (manifest && t.depth == manifest + 1 && local_name(t.name, "item")) ++*items;
        if (spine && t.depth == spine + 1 && local_name(t.name, "itemref")) ++*chapters;
        if (*items > EPUB_ITEMS_MAX || *chapters > EPUB_ITEMS_MAX) return ESP_ERR_INVALID_SIZE;
    }
    return xml.failed || !*items || !*chapters ? ESP_ERR_INVALID_ARG : ESP_OK;
}

static esp_err_t package_parse(book_epub_t *book, const char *opf, char ncx[EPUB_PATH_CAP], char nav[EPUB_PATH_CAP]) {
    char *text; size_t len; esp_err_t err = load_entry_limit(book, zip_find(book->zip, opf), &text, &len, ZIP_OUTPUT_MAX);
    if (err != ESP_OK) return err;
    size_t item_count, chapter_count;
    err = package_counts(text, len, &item_count, &chapter_count);
    if (err != ESP_OK) { free(text); return err; }
    // AJie：顺带取 dc:title，开书不必再为书名打开一次 ZIP。/ AJie: take dc:title here so opening needs no second ZIP pass for it.
    {
        xml_t meta; token_t mt; bool in_title = false; char title[EPUB_TITLE_CAP];
        xml_reader(&meta, text, len);
        while (!book->title && xml_next(&meta, &mt)) {
            if (mt.kind == XML_OPEN && local_name(mt.name, "title")) in_title = !mt.empty;
            else if (mt.kind == XML_TEXT && in_title) {
                if (decode(mt.text, title, sizeof(title), true, mt.cdata) && title[0]) {
                    book->title = psram(strlen(title) + 1);
                    if (book->title) strcpy(book->title, title);
                }
                in_title = false;
            } else if (mt.kind == XML_CLOSE) in_title = false;
            if (mt.kind == XML_OPEN && local_name(mt.name, "manifest")) break;
        }
    }
    item_t *items = psram(item_count * sizeof(*items));
    uint16_t *spine_entries = psram(chapter_count * sizeof(*spine_entries));
    if (!items || !spine_entries) { free(items); free(spine_entries); free(text); return ESP_ERR_NO_MEM; }
    size_t count = 0, manifest_depth = 0; bool root = false;
    xml_t xml; xml_reader(&xml, text, len); token_t t;
    while (xml_next(&xml, &t)) {
        if (t.kind == XML_OPEN && t.depth == 1 && local_name(t.name, "package")) root = true;
        if (t.kind == XML_OPEN && local_name(t.name, "manifest")) manifest_depth = t.depth;
        if (t.kind == XML_CLOSE && t.depth == manifest_depth) manifest_depth = 0;
        if (t.kind != XML_OPEN || !manifest_depth || t.depth != manifest_depth + 1 || !local_name(t.name, "item")) continue;
        if (count == item_count) { err = ESP_ERR_INVALID_SIZE; break; }
        item_t *item = &items[count]; memset(item, 0, sizeof(*item));
        char id[EPUB_ID_CAP], href[EPUB_PATH_CAP], path[EPUB_PATH_CAP], media[80], properties[256];
        if (!attribute(t, "id", id, sizeof(id)) || !attribute(t, "href", href, sizeof(href)) || !attribute(t, "media-type", media, sizeof(media)) || !attribute(t, "properties", properties, sizeof(properties)) || !id[0] || !href[0] || !resolve_path(opf, href, path)) { err = ESP_ERR_INVALID_ARG; break; }
        item->id = psram(strlen(id) + 1);
        if (!item->id) { err = ESP_ERR_NO_MEM; break; }
        strcpy(item->id, id);
        item->zip_index = zip_find(book->zip, path);
        item->nav = word(properties, "nav"); item->ncx = !strcmp(media, "application/x-dtbncx+xml");
        if (!nav[0] && item->nav) strcpy(nav, path);
        if (!ncx[0] && item->ncx) strcpy(ncx, path);
        item->html = !strcmp(media, "application/xhtml+xml") || !strcmp(media, "text/html"); ++count;
    }
    if (xml.failed || !root || !count) err = ESP_ERR_INVALID_ARG;
    qsort(items, count, sizeof(*items), item_compare);
    for (size_t i = 1; i < count; ++i) if (!strcmp(items[i - 1].id, items[i].id)) err = ESP_ERR_INVALID_ARG;
    if (err == ESP_OK) {
        xml_reader(&xml, text, len); size_t spine_depth = 0; bool seen_spine = false;
        while (xml_next(&xml, &t)) {
            if (t.kind == XML_OPEN && local_name(t.name, "spine")) {
                if (seen_spine) { err = ESP_ERR_INVALID_ARG; break; }
                seen_spine = true; spine_depth = t.depth; char toc[EPUB_ID_CAP];
                if (!attribute(t, "toc", toc, sizeof(toc))) { err = ESP_ERR_INVALID_ARG; break; }
                int index = item_find(items, count, toc);
                if (index >= 0 && items[index].ncx) {
                    const char *path = zip_entry_name(book->zip, items[index].zip_index);
                    if (path) strcpy(ncx, path); else ncx[0] = 0;
                }
            }
            if (t.kind == XML_CLOSE && t.depth == spine_depth) spine_depth = 0;
            if (t.kind != XML_OPEN || !spine_depth || t.depth != spine_depth + 1 || !local_name(t.name, "itemref")) continue;
            if (book->count == chapter_count) { err = ESP_ERR_INVALID_SIZE; break; }
            char id[EPUB_ID_CAP]; if (!attribute(t, "idref", id, sizeof(id))) { err = ESP_ERR_INVALID_ARG; break; }
            int item_index = item_find(items, count, id);
            if (item_index < 0 || !items[item_index].html) { err = ESP_ERR_NOT_SUPPORTED; break; }
            int entry = items[item_index].zip_index;
            if (entry < 0) { err = ESP_ERR_NOT_FOUND; break; }
            size_t bytes = zip_entry_size(book->zip, entry);
            if (bytes > EPUB_ENTRY_MAX || bytes > UINT32_MAX - book->total) { err = ESP_ERR_INVALID_SIZE; break; }
            spine_entries[book->count] = (uint16_t)entry;
            book->total += (uint32_t)bytes; ++book->count;
        }
        if (xml.failed || !book->count) err = ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < count; ++i) free(items[i].id);
    free(items); free(text);
    // 释放 OPF 和 manifest 后才创建常驻章节表，减少开书峰值。/ Create resident chapters after releasing OPF and manifest to reduce opening peaks.
    if (err == ESP_OK) {
        book->chapters = psram(book->count * sizeof(*book->chapters));
        if (!book->chapters) err = ESP_ERR_NO_MEM;
        else {
            memset(book->chapters, 0, book->count * sizeof(*book->chapters));
            uint32_t offset = 0;
            for (size_t i = 0; i < book->count; ++i) {
                chapter_t *chapter = &book->chapters[i];
                chapter->zip_index = spine_entries[i]; chapter->offset = offset;
                offset += (uint32_t)zip_entry_size(book->zip, spine_entries[i]);
            }
        }
    }
    free(spine_entries);
    return err;
}

/* ---- NCX 与 EPUB 3 导航 / NCX and EPUB 3 navigation ---- */

static void assign_title(book_epub_t *book, const char *base, const char *href, char title[EPUB_TITLE_CAP]) {
    size_t n = strlen(title); while (n && title[n - 1] == ' ') title[--n] = 0;
    if (!n || !href[0]) return;
    char path[EPUB_PATH_CAP]; if (!resolve_path(base, href, path)) return;
    int index = zip_find(book->zip, path); if (index < 0) return;
    for (int i = book->heads[index]; i >= 0; i = book->chapters[i].next) if (!book->chapters[i].title) {
        if (n + 1 > 1024U * 1024U - book->title_bytes) return;
        char *copy = psram(n + 1);
        if (!copy) return;
        memcpy(copy, title, n + 1); book->chapters[i].title = copy; book->title_bytes += n + 1;
    }
}
typedef struct {
    size_t depth, label_depth; ///< 节点与标签深度 / Node and label depths
    char href[EPUB_PATH_CAP]; ///< 内容目标 / Content target
    char title[EPUB_TITLE_CAP]; ///< 当前节点标题 / Current node title
} nav_node_t;
static esp_err_t navigation_parse(book_epub_t *book, const char *path, bool ncx) {
    char *text; size_t len; esp_err_t err = load_entry_limit(book, zip_find(book->zip, path), &text, &len, ZIP_OUTPUT_MAX);
    if (err != ESP_OK) return err;
    nav_node_t *nodes = psram(sizeof(*nodes) * EPUB_XML_DEPTH);
    if (!nodes) { free(text); return ESP_ERR_NO_MEM; }
    unsigned char previously_titled[EPUB_ITEMS_MAX / 8] = {0};
    for (size_t i = 0; i < book->count; ++i) if (book->chapters[i].title) previously_titled[i / 8] |= (unsigned char)(1u << (i % 8));
    size_t count = 0, toc_depth = 0; xml_t xml; xml_reader(&xml, text, len); token_t t;
    while (xml_next(&xml, &t)) {
        if (!ncx && t.kind == XML_OPEN && local_name(t.name, "nav")) {
            char type[128]; if (!attribute(t, "epub:type", type, sizeof(type))) { xml.failed = true; break; }
            if (!t.empty && word(type, "toc")) toc_depth = t.depth;
        }
        if (!ncx && t.kind == XML_CLOSE && t.depth == toc_depth) toc_depth = 0;
        bool node_open = t.kind == XML_OPEN && (ncx ? local_name(t.name, "navPoint") : toc_depth && local_name(t.name, "a"));
        if (node_open) {
            if (count == EPUB_XML_DEPTH) { xml.failed = true; break; }
            nav_node_t *node = &nodes[count++]; memset(node, 0, sizeof(*node)); node->depth = t.depth;
            if (!ncx) { node->label_depth = t.depth; if (!attribute(t, "href", node->href, sizeof(node->href))) { xml.failed = true; break; } }
            if (t.empty) --count;
            continue;
        }
        if (!count) continue;
        nav_node_t *node = &nodes[count - 1];
        if (ncx && t.kind == XML_OPEN && local_name(t.name, "navLabel")) node->label_depth = t.depth;
        if (t.kind == XML_TEXT && node->label_depth && !decode(t.text, node->title, sizeof(node->title), true, t.cdata)) { xml.failed = true; break; }
        if (ncx && t.kind == XML_OPEN && local_name(t.name, "content")) {
            if (!attribute(t, "src", node->href, sizeof(node->href))) { xml.failed = true; break; }
            assign_title(book, path, node->href, node->title);
        }
        if (t.kind == XML_CLOSE && t.depth == node->label_depth) node->label_depth = 0;
        if (t.kind == XML_CLOSE && t.depth == node->depth) {
            assign_title(book, path, node->href, node->title); --count;
        }
    }
    if (xml.failed) {
        err = ESP_ERR_INVALID_ARG;
        // 损坏目录不留下部分命名，确保备用目录可完整接管。/ A broken TOC leaves no partial labels so fallback navigation can take over fully.
        for (size_t i = 0; i < book->count; ++i) if (!(previously_titled[i / 8] & (1u << (i % 8)))) {
            if (book->chapters[i].title) book->title_bytes -= strlen(book->chapters[i].title) + 1;
            free(book->chapters[i].title); book->chapters[i].title = NULL;
        }
    }
    free(nodes); free(text); return err;
}

/* ---- AJie：插图尺寸探测 / AJie: illustration size probe ---- */

// 渐进读图头：先 4 KB，不够再 32 KB（JPEG 带大 EXIF 时 SOF 靠后）。/ Progressive header reads: 4 KB first, then 32 KB
// when needed (a big EXIF block pushes the JPEG SOF back).
#define PROBE_FIRST (4u * 1024u)
#define PROBE_BYTES (32u * 1024u)
static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
// 从文件头读 PNG/JPEG 原图宽高：1 成功，0 不是能解的图（GIF/SVG 等，保持小占位），-1 数据不够还要多读。
// Read PNG/JPEG dimensions: 1 found, 0 not decodable (GIF/SVG keep the small placeholder), -1 needs more bytes.
static int image_dims(const uint8_t *d, size_t n, unsigned *w, unsigned *h) {
    if (n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
        if (n < 24) return -1;
        if (memcmp(d + 12, "IHDR", 4)) return 0;
        *w = (unsigned)d[16] << 24 | (unsigned)d[17] << 16 | (unsigned)d[18] << 8 | d[19];
        *h = (unsigned)d[20] << 24 | (unsigned)d[21] << 16 | (unsigned)d[22] << 8 | d[23];
        return *w && *h;
    }
    if (n < 4 || d[0] != 0xff || d[1] != 0xd8) return 0;
    size_t at = 2;
    for (;;) {
        if (at + 4 > n) return -1;
        if (d[at] != 0xff) return 0;
        unsigned marker = d[at + 1];
        if (marker == 0xff) { ++at; continue; }
        if (marker == 0xd8 || marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) { at += 2; continue; }
        if (marker == 0xd9 || marker == 0xda) return 0;
        unsigned len = be16(d + at + 2);
        if (len < 2) return 0;
        bool sof = marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc;
        if (sof) {
            if (at + 9 > n) return -1;
            *h = be16(d + at + 5); *w = be16(d + at + 7);
            return *w && *h;
        }
        at += 2 + len;
    }
}
esp_err_t book_epub_probe_image(book_epub_t *book, blk_t *block) {
    if (!book || !block) return ESP_ERR_INVALID_ARG;
    block->image_probed = true;
    if (!block->image_entry || block->image_entry > zip_entry_count(book->zip)) return ESP_ERR_NOT_FOUND;
    int entry = block->image_entry - 1;
    size_t total = zip_entry_size(book->zip, entry);
    uint8_t *buf = psram(PROBE_FIRST);
    if (!buf) return ESP_ERR_NO_MEM;
    esp_err_t err = ESP_ERR_NOT_SUPPORTED;
    unsigned w = 0, h = 0;
    for (size_t cap = PROBE_FIRST;; cap = PROBE_BYTES) {
        size_t got = 0;
        if (zip_extract_prefix(book->zip, entry, buf, cap, &got) != ESP_OK) { err = ESP_ERR_INVALID_SIZE; break; }
        int found = image_dims(buf, got, &w, &h);
        if (found > 0) { err = ESP_OK; break; }
        // 已经读完整个条目、到 32 KB 上限或格式不对就放弃。/ Give up at the entry end, the 32 KB cap, or a wrong format.
        if (found == 0 || got >= total || cap >= PROBE_BYTES) break;
        free(buf);
        buf = psram(PROBE_BYTES);
        if (!buf) { err = ESP_ERR_NO_MEM; break; }
    }
    free(buf);
    // 解码器上限 8192。/ The decoder caps at 8192.
    if (err == ESP_OK && (w > 8192 || h > 8192)) err = ESP_ERR_INVALID_SIZE;
    if (err == ESP_OK) { block->image_width = (uint16_t)w; block->image_height = (uint16_t)h; }
    return err;
}
const char *book_epub_title(const book_epub_t *book) { return book ? book->title : NULL; }

/* ---- 后端公共接口 / Backend public interface ---- */

/* ---- AJie 书目索引缓存 / AJie book index cache ---- */
// 主机测试可把根目录换到临时目录。/ Host tests may move the root to a temp directory.
#ifndef EPUB_IDX_ROOT
#define EPUB_IDX_ROOT "/sdcard"
#endif
#define IDX_DIR EPUB_IDX_ROOT "/.ajie/bookidx"
#define IDX_VERSION 1
#define IDX_MAX (8u * 1024u * 1024u)
typedef struct {
    char magic[4];          // "AJBX"
    uint16_t version, entry_size;
    uint32_t file_size;
    int64_t mtime;
    uint32_t path_len, zip_dir, zip_count, chapters, total, title_len, entries_bytes, chapter_bytes;
} idx_head_t;
static book_epub_timing_t s_timing;
void book_epub_last_timing(book_epub_timing_t *out) { if (out) *out = s_timing; }
static uint32_t path_hash(const char *p) {
    uint32_t h = 2166136261u;
    while (*p) { h ^= (uint8_t)*p++; h *= 16777619u; }
    return h;
}
#define IDX_PATH_CAP 256
static void index_path(const char *path, char out[IDX_PATH_CAP]) {
    snprintf(out, IDX_PATH_CAP, IDX_DIR "/%08x.bin", (unsigned)path_hash(path));
}
// 单个整数域的读写游标。/ A read cursor over the payload.
typedef struct { const uint8_t *p, *end; } cur_t;
static bool take(cur_t *c, void *dst, size_t n) {
    if ((size_t)(c->end - c->p) < n) return false;
    memcpy(dst, c->p, n); c->p += n; return true;
}
static esp_err_t index_load(const char *path, const struct stat *st, book_epub_t **out) {
    char ip[IDX_PATH_CAP]; index_path(path, ip);
    FILE *f = fopen(ip, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;
    idx_head_t h;
    esp_err_t err = ESP_ERR_INVALID_SIZE;
    uint8_t *body = NULL; book_epub_t *book = NULL; zip_reader_t *zip = NULL;
    if (fread(&h, 1, sizeof(h), f) != sizeof(h) || memcmp(h.magic, "AJBX", 4) || h.version != IDX_VERSION ||
        h.file_size != (uint32_t)st->st_size || h.mtime != (int64_t)st->st_mtime || h.path_len != strlen(path) ||
        !h.chapters || h.chapters > EPUB_ITEMS_MAX || h.zip_count > ZIP_ENTRY_MAX) goto done;
    const size_t body_n = (size_t)h.path_len + h.title_len + h.entries_bytes + h.chapter_bytes;
    if (body_n > IDX_MAX) goto done;
    body = psram(body_n ? body_n : 1);
    err = ESP_ERR_NO_MEM;
    if (!body) goto done;
    err = ESP_ERR_INVALID_SIZE;
    if (fread(body, 1, body_n, f) != body_n || memcmp(body, path, h.path_len)) goto done;
    cur_t c = { body + h.path_len + h.title_len + h.entries_bytes, body + body_n };
    err = zip_open_cached(path, h.file_size, h.zip_dir, (uint16_t)h.zip_count, body + h.path_len + h.title_len,
                          h.entries_bytes, &zip);
    if (err != ESP_OK) goto done;
    err = ESP_ERR_NO_MEM;
    book = psram(sizeof(*book));
    if (!book) goto done;
    memset(book, 0, sizeof(*book));
    book->zip = zip; zip = NULL;
    book->chapters = psram(h.chapters * sizeof(*book->chapters));
    if (!book->chapters) goto done;
    memset(book->chapters, 0, h.chapters * sizeof(*book->chapters));
    book->count = h.chapters; book->total = h.total;
    if (h.title_len) {
        book->title = psram(h.title_len + 1);
        if (!book->title) goto done;
        memcpy(book->title, body + h.path_len, h.title_len); book->title[h.title_len] = 0;
    }
    err = ESP_ERR_INVALID_SIZE;
    for (size_t i = 0; i < h.chapters; ++i) {
        int32_t zi; uint32_t off; uint16_t tl;
        if (!take(&c, &zi, 4) || !take(&c, &off, 4) || !take(&c, &tl, 2)) goto done;
        if (zi < 0 || (uint32_t)zi >= h.zip_count || off > h.total) goto done;
        chapter_t *ch = &book->chapters[i];
        ch->zip_index = zi; ch->offset = off; ch->next = -1;
        if (tl) {
            if (tl >= EPUB_TITLE_CAP || (size_t)(c.end - c.p) < tl) goto done;
            ch->title = psram((size_t)tl + 1);
            if (!ch->title) { err = ESP_ERR_NO_MEM; goto done; }
            memcpy(ch->title, c.p, tl); ch->title[tl] = 0; c.p += tl;
            book->title_bytes += (size_t)tl + 1;
        }
    }
    err = ESP_OK;
    *out = book; book = NULL;
done:
    fclose(f);
    free(body);
    zip_close(zip);
    book_epub_close(book);
    return err;
}
static void index_save(const char *path, const struct stat *st, const book_epub_t *book) {
    idx_head_t h = { .magic = {'A', 'J', 'B', 'X'}, .version = IDX_VERSION, .entry_size = 0,
                     .file_size = (uint32_t)st->st_size, .mtime = (int64_t)st->st_mtime,
                     .path_len = (uint32_t)strlen(path), .chapters = (uint32_t)book->count, .total = book->total,
                     .title_len = book->title ? (uint32_t)strlen(book->title) : 0 };
    uint16_t count; const void *entries; size_t entries_bytes; uint32_t fsize;
    zip_dir_export(book->zip, &fsize, &h.zip_dir, &count, &entries, &entries_bytes);
    h.zip_count = count; h.entries_bytes = (uint32_t)entries_bytes;
    size_t chapter_bytes = 0;
    for (size_t i = 0; i < book->count; ++i) {
        const char *t = book->chapters[i].title;
        size_t tl = t ? strlen(t) : 0;
        chapter_bytes += 10 + (tl < EPUB_TITLE_CAP ? tl : 0);
    }
    h.chapter_bytes = (uint32_t)chapter_bytes;
    if (fsize != h.file_size) return;
    mkdir(EPUB_IDX_ROOT "/.ajie", 0777);
    mkdir(IDX_DIR, 0777);
    char ip[IDX_PATH_CAP], tmp[IDX_PATH_CAP + 8]; index_path(path, ip);
    snprintf(tmp, sizeof(tmp), "%s.tmp", ip);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    bool ok = fwrite(&h, 1, sizeof(h), f) == sizeof(h) && fwrite(path, 1, h.path_len, f) == h.path_len &&
              (!h.title_len || fwrite(book->title, 1, h.title_len, f) == h.title_len) &&
              (!entries_bytes || fwrite(entries, 1, entries_bytes, f) == entries_bytes);
    for (size_t i = 0; ok && i < book->count; ++i) {
        const chapter_t *ch = &book->chapters[i];
        size_t tl = ch->title ? strlen(ch->title) : 0;
        if (tl >= EPUB_TITLE_CAP) tl = 0;
        int32_t zi = ch->zip_index; uint32_t off = ch->offset; uint16_t t16 = (uint16_t)tl;
        ok = fwrite(&zi, 4, 1, f) == 1 && fwrite(&off, 4, 1, f) == 1 && fwrite(&t16, 2, 1, f) == 1 &&
             (!tl || fwrite(ch->title, 1, tl, f) == tl);
    }
    ok = fclose(f) == 0 && ok;
    // 先写临时文件再改名，断电不会留下半截索引。/ Write a temp file then rename, so power loss never leaves half an index.
    if (ok) { remove(ip); ok = rename(tmp, ip) == 0; }
    if (!ok) remove(tmp);
}

esp_err_t book_epub_open(const char *path, book_epub_t **out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL; if (!path || !*path) return ESP_ERR_INVALID_ARG;
    memset(&s_timing, 0, sizeof(s_timing));
    const int t0 = EPUB_NOW_MS();
    struct stat st;
    const bool cacheable = !strncmp(path, EPUB_IDX_ROOT "/", sizeof(EPUB_IDX_ROOT)) && stat(path, &st) == 0;
    if (cacheable && index_load(path, &st, out) == ESP_OK) {
        s_timing.cached = true;
        s_timing.zip_ms = EPUB_NOW_MS() - t0;
        return ESP_OK;
    }
    book_epub_t *book = psram(sizeof(*book)); if (!book) return ESP_ERR_NO_MEM;
    memset(book, 0, sizeof(*book));
    char (*paths)[EPUB_PATH_CAP] = psram(3 * EPUB_PATH_CAP);
    if (!paths) { free(book); return ESP_ERR_NO_MEM; }
    memset(paths, 0, 3 * EPUB_PATH_CAP);
    char *opf = paths[0], *ncx = paths[1], *nav = paths[2];
    esp_err_t err = zip_open(path, &book->zip);
    const int t_zip = EPUB_NOW_MS();
    if (err == ESP_OK) err = container_path(book, opf);
    if (err == ESP_OK) err = package_parse(book, opf, ncx, nav);
    const int t_opf = EPUB_NOW_MS();
    if (err == ESP_OK) {
        book->heads = psram(ZIP_ENTRY_MAX * sizeof(*book->heads));
        if (!book->heads) err = ESP_ERR_NO_MEM;
        else {
            for (size_t i = 0; i < ZIP_ENTRY_MAX; ++i) book->heads[i] = -1;
            for (size_t i = 0; i < book->count; ++i) {
                chapter_t *chapter = &book->chapters[i];
                chapter->next = book->heads[chapter->zip_index]; book->heads[chapter->zip_index] = (int)i;
            }
        }
    }
    if (err == ESP_OK) {
        // 导航损坏不阻止阅读；NAV 补全 NCX 未命中的章节。/ Broken navigation never blocks reading; NAV fills chapters not named by NCX.
        if (ncx[0]) (void)navigation_parse(book, ncx, true);
        if (nav[0]) (void)navigation_parse(book, nav, false);
    }
    free(book->heads); book->heads = NULL;
    free(paths);
    const int t_nav = EPUB_NOW_MS();
    if (err != ESP_OK) { book_epub_close(book); return err; }
    if (cacheable) index_save(path, &st, book);
    s_timing.zip_ms = t_zip - t0; s_timing.opf_ms = t_opf - t_zip; s_timing.nav_ms = t_nav - t_opf;
    s_timing.save_ms = EPUB_NOW_MS() - t_nav;
    *out = book; return ESP_OK;
}
void book_epub_close(book_epub_t *book) {
    if (!book) return;
    if (book->chapters) for (size_t i = 0; i < book->count; ++i) free(book->chapters[i].title);
    zip_close(book->zip); free(book->heads); free(book->chapters); free(book->image_first); free(book->title_images);
    free(book->title); free(book);
}
size_t book_epub_chapter_count(const book_epub_t *book) { return book ? book->count : 0; }
esp_err_t book_epub_chapter_title(const book_epub_t *book, size_t i, char *buf, size_t cap) {
    if (!book || i >= book->count || !buf || !cap) return ESP_ERR_INVALID_ARG;
    buf[0] = 0;
    if (!book->chapters[i].title) {
        int n = snprintf(buf, cap, "第 %u 节", (unsigned)i + 1);
        return n < 0 || (size_t)n >= cap ? ESP_ERR_INVALID_SIZE : ESP_OK;
    }
    size_t n = strlen(book->chapters[i].title);
    if (n >= cap) return ESP_ERR_INVALID_SIZE;
    memcpy(buf, book->chapters[i].title, n + 1); return ESP_OK;
}
esp_err_t book_epub_load(book_epub_t *book, size_t i, html_text_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out)); if (!book || i >= book->count) return ESP_ERR_INVALID_ARG;
    char *text; size_t len; esp_err_t err = load_entry(book, book->chapters[i].zip_index, &text, &len);
    if (err != ESP_OK) return err;
    err = html_to_blocks(text, len, out); free(text);
    if (err != ESP_OK) return err;
    // 仅把章首连续图片后紧接标题的结构当作标题图，普通正文前图不推断。
    // Identify title images only when opening image blocks lead directly into a heading, not ordinary body text.
    size_t leading = 0;
    while (leading < out->count && out->blocks[leading].image_src) ++leading;
    if (leading < out->count && out->blocks[leading].heading)
        for (size_t b = 0; b < leading; ++b) out->blocks[b].image_title = true;
    // 只查引用的 ZIP 索引，不读取图片内容；重复提示不假定未读章节。
    // Resolve ZIP indices without reading image contents; repeat hints make no claims about unread chapters.
    char base[EPUB_PATH_CAP];
    const char* source_path = zip_entry_name(book->zip, book->chapters[i].zip_index);
    if (!source_path || strlen(source_path) >= sizeof(base)) return ESP_OK;
    strcpy(base, source_path);
    for (size_t b = 0; b < out->count; ++b) {
        blk_t* block = &out->blocks[b];
        if (!block->image_src) continue;
        char path[EPUB_PATH_CAP];
        if (!resolve_path(base, block->image_src, path)) continue;
        int entry = zip_find(book->zip, path);
        if (entry < 0) continue;
        // AJie：只记 ZIP 序号，尺寸等排版排到这幅图时再探测。/ AJie: record the ZIP index; size is probed when layout reaches the image.
        block->image_width = block->image_height = 0;
        block->image_probed = false;
        block->image_entry = entry < UINT16_MAX ? (uint16_t)(entry + 1) : 0;
        if (block->image_title && !book->title_images) {
            size_t bytes = (zip_entry_count(book->zip) + 7) / 8;
            book->title_images = psram(bytes);
            if (book->title_images) memset(book->title_images, 0, bytes);
        }
        if (book->title_images) {
            if (block->image_title) book->title_images[entry / 8] |= (uint8_t)(1u << (entry % 8));
            block->image_title = (book->title_images[entry / 8] & (1u << (entry % 8))) != 0;
        }
        if (!book->image_first) {
            size_t count = zip_entry_count(book->zip);
            book->image_first = psram(count * sizeof(*book->image_first));
            if (!book->image_first) break;
            for (size_t j = 0; j < count; ++j) book->image_first[j] = UINT16_MAX;
        }
        if (book->image_first[entry] > i) book->image_first[entry] = (uint16_t)i;
        block->image_first_chapter = book->image_first[entry];
        block->image_repeated = book->image_first[entry] < i;
    }
    return ESP_OK;
}
esp_err_t book_epub_load_image(book_epub_t *book, size_t i, const char *reference,
                              uint8_t **pixels, uint16_t *width, uint16_t *height) {
    return book_epub_load_image_fit(book, i, reference, 0, 0, pixels, width, height);
}
esp_err_t book_epub_load_image_fit(book_epub_t *book, size_t i, const char *reference, unsigned max_w, unsigned max_h,
                                   uint8_t **pixels, uint16_t *width, uint16_t *height) {
    if (!pixels || !width || !height) return ESP_ERR_INVALID_ARG;
    *pixels = NULL; *width = *height = 0;
    if (!book || i >= book->count || !reference || !*reference) return ESP_ERR_INVALID_ARG;
    const char *base = zip_entry_name(book->zip, book->chapters[i].zip_index);
    char path[EPUB_PATH_CAP];
    if (!base || !resolve_path(base, reference, path)) return ESP_ERR_NOT_SUPPORTED;
    char *data; size_t size;
    esp_err_t err = load_entry(book, zip_find(book->zip, path), &data, &size);
    if (err != ESP_OK) return err;
    bool decoded = max_w && max_h
        ? book_image_decode_fit((const uint8_t*)data, size, 2u * 1024u * 1024u, max_w, max_h, pixels, width, height)
        : book_image_decode((const uint8_t*)data, size, 2u * 1024u * 1024u, pixels, width, height);
    free(data);
    return decoded ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}
uint32_t book_epub_total_bytes(const book_epub_t *book) { return book ? book->total : 0; }
uint32_t book_epub_chapter_byte_offset(const book_epub_t *book, size_t i) { return book && i < book->count ? book->chapters[i].offset : 0; }

/* ---- AJie：封面与书名作者 / AJie: cover, title and author ---- */

// 只读 container 与 OPF，不建章节表；书架和首页用。
// Reads container and OPF only, without building chapters; for the shelf and launcher.
esp_err_t book_epub_info_ex(const char *path, char *title, size_t title_cap, char *author, size_t author_cap,
                            char *series, size_t series_cap, char *publisher, size_t publisher_cap,
                            uint8_t **cover, size_t *cover_len, size_t cover_limit) {
    if (title && title_cap) title[0] = 0;
    if (author && author_cap) author[0] = 0;
    if (series && series_cap) series[0] = 0;
    if (publisher && publisher_cap) publisher[0] = 0;
    if (cover) *cover = NULL;
    if (cover_len) *cover_len = 0;
    book_epub_t book = {0};
    esp_err_t err = zip_open(path, &book.zip);
    if (err != ESP_OK) return err;
    char *opf = psram(EPUB_PATH_CAP);
    char *cover_path = psram(EPUB_PATH_CAP);
    char *text = NULL; size_t len = 0;
    if (!opf || !cover_path) err = ESP_ERR_NO_MEM;
    if (err == ESP_OK) err = container_path(&book, opf);
    if (err == ESP_OK) err = load_entry_limit(&book, zip_find(book.zip, opf), &text, &len, ZIP_OUTPUT_MAX);
    if (err == ESP_OK) {
        char meta_cover[EPUB_ID_CAP] = "", id[EPUB_ID_CAP], href[EPUB_PATH_CAP], media[80], props[160], name[40], content[EPUB_ID_CAP];
        cover_path[0] = 0;
        int cover_rank = 0;  // 3 = properties cover-image，2 = meta cover，1 = id/href 含 cover
        xml_t xml; token_t t; int in_field = 0;
        // 第一遍：元数据。/ Pass one: metadata.
        xml_reader(&xml, text, len);
        while (xml_next(&xml, &t)) {
            if (t.kind == XML_OPEN && local_name(t.name, "title") && title && title_cap && !title[0]) in_field = t.empty ? 0 : 1;
            else if (t.kind == XML_OPEN && local_name(t.name, "creator") && author && author_cap && !author[0]) in_field = t.empty ? 0 : 2;
            else if (t.kind == XML_OPEN && local_name(t.name, "publisher") && publisher && publisher_cap && !publisher[0]) in_field = t.empty ? 0 : 3;
            else if (t.kind == XML_OPEN && local_name(t.name, "meta") && series && series_cap && !series[0] && !t.empty &&
                     attribute(t, "property", name, sizeof(name)) && !strcmp(name, "belongs-to-collection")) in_field = 4;
            else if (t.kind == XML_TEXT && in_field == 1) { (void)decode(t.text, title, title_cap, true, t.cdata); }
            else if (t.kind == XML_TEXT && in_field == 2) { (void)decode(t.text, author, author_cap, true, t.cdata); }
            else if (t.kind == XML_TEXT && in_field == 3) { (void)decode(t.text, publisher, publisher_cap, true, t.cdata); }
            else if (t.kind == XML_TEXT && in_field == 4) { (void)decode(t.text, series, series_cap, true, t.cdata); }
            else if (t.kind == XML_CLOSE) in_field = 0;
            if (t.kind == XML_OPEN && local_name(t.name, "meta") && attribute(t, "name", name, sizeof(name)) &&
                !strcmp(name, "cover") && attribute(t, "content", content, sizeof(content))) {
                snprintf(meta_cover, sizeof(meta_cover), "%s", content);
            }
            // calibre 的系列：<meta name="calibre:series" content="…"/>。/ calibre's series.
            if (t.kind == XML_OPEN && local_name(t.name, "meta") && series && series_cap && attribute(t, "name", name, sizeof(name)) &&
                !strcmp(name, "calibre:series") && attribute(t, "content", content, sizeof(content))) {
                snprintf(series, series_cap, "%s", content);
            }
        }
        // 第二遍：manifest 里的封面图。/ Pass two: the cover image in the manifest.
        xml_reader(&xml, text, len);
        while (xml_next(&xml, &t)) {
            if (t.kind != XML_OPEN || !local_name(t.name, "item")) continue;
            if (!attribute(t, "id", id, sizeof(id)) || !attribute(t, "href", href, sizeof(href)) ||
                !attribute(t, "media-type", media, sizeof(media)) || !attribute(t, "properties", props, sizeof(props))) continue;
            if (strncmp(media, "image/", 6) != 0) continue;
            int rank = 0;
            if (word(props, "cover-image")) rank = 3;
            else if (meta_cover[0] && !strcmp(id, meta_cover)) rank = 2;
            else {
                char low[EPUB_PATH_CAP];
                size_t i = 0;
                for (; href[i] && i + 1 < sizeof(low); ++i) low[i] = (char)tolower((unsigned char)href[i]);
                low[i] = 0;
                char lid[EPUB_ID_CAP];
                for (i = 0; id[i] && i + 1 < sizeof(lid); ++i) lid[i] = (char)tolower((unsigned char)id[i]);
                lid[i] = 0;
                if (strstr(low, "cover") || strstr(lid, "cover")) rank = 1;
            }
            if (rank > cover_rank && resolve_path(opf, href, cover_path)) cover_rank = rank;
        }
        free(text);
        text = NULL;
        if (cover && cover_len && cover_rank > 0) {
            int index = zip_find(book.zip, cover_path);
            if (index >= 0 && zip_entry_size(book.zip, index) <= cover_limit) {
                size_t n = zip_entry_size(book.zip, index);
                uint8_t *data = psram(n ? n : 1);
                if (data && zip_extract(book.zip, index, data, n) == ESP_OK) { *cover = data; *cover_len = n; }
                else free(data);
            }
        }
    }
    free(text);
    free(opf);
    free(cover_path);
    zip_close(book.zip);
    return err;
}

esp_err_t book_epub_info(const char *path, char *title, size_t title_cap, char *author, size_t author_cap,
                         uint8_t **cover, size_t *cover_len, size_t cover_limit) {
    return book_epub_info_ex(path, title, title_cap, author, author_cap, NULL, 0, NULL, 0, cover, cover_len, cover_limit);
}

// AJie：识别固定版式（pre-paginated）与朗读同步（media overlay）的 EPUB 3，只用于给用户一个提示；不影响阅读。
// AJie: recognise fixed-layout (pre-paginated) and media-overlay EPUB 3 books, only to give the user a hint; reading is unaffected.
unsigned book_epub_layout_flags(const char *path) {
    book_epub_t book = {0};
    unsigned flags = 0;
    if (zip_open(path, &book.zip) != ESP_OK) return 0;
    char *opf = psram(EPUB_PATH_CAP);
    char *text = NULL; size_t len = 0;
    if (opf && container_path(&book, opf) == ESP_OK && load_entry_limit(&book, zip_find(book.zip, opf), &text, &len, ZIP_OUTPUT_MAX) == ESP_OK) {
        xml_t xml; token_t t; char name[48], mo[EPUB_ID_CAP];
        int in_layout = 0;
        xml_reader(&xml, text, len);
        while (xml_next(&xml, &t)) {
            if (t.kind == XML_OPEN && local_name(t.name, "meta") && !t.empty && attribute(t, "property", name, sizeof(name)) && !strcmp(name, "rendition:layout")) in_layout = 1;
            else if (t.kind == XML_TEXT && in_layout) { for (size_t k = 0; k + 13 <= t.text.n; k++) if (!memcmp(t.text.p + k, "pre-paginated", 13)) { flags |= BOOK_EPUB_FIXED_LAYOUT; break; }
                in_layout = 0;
            }
            else if (t.kind == XML_CLOSE) in_layout = 0;
            if (t.kind == XML_OPEN && local_name(t.name, "item") && attribute(t, "media-overlay", mo, sizeof(mo))) flags |= BOOK_EPUB_MEDIA_OVERLAY;
        }
    }
    free(text);
    free(opf);
    zip_close(book.zip);
    return flags;
}
