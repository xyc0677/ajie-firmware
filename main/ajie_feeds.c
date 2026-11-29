/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书源：OPDS 与 WebDAV。见 ajie_feeds.h。/ AJie book sources: OPDS and WebDAV. See ajie_feeds.h.
 */
#include "ajie_feeds.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_httpx.h"
#include "ajie_kosync.h"
#include "ajie_session.h"
#include "book_store.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char* TAG = "ajie_feeds";

#define LIST_MAX (512 * 1024)

/* ---- 极简 XML 扫描 / Minimal XML scanning ---- */

static bool local_is(const char* s, const char* e, const char* name) {
    const char* local = s;
    for (const char* c = s; c < e; c++) if (*c == ':') local = c + 1;
    size_t n = strlen(name);
    return (size_t)(e - local) == n && !strncasecmp(local, name, n);
}

// 下一个本地名为 name 的开始标签；返回 '<'，*gt 指向 '>'。/ Next start tag with this local name.
static const char* tag_open(const char* p, const char* end, const char* name, const char** gt) {
    while (p && p < end && (p = memchr(p, '<', (size_t)(end - p)))) {
        const char* q = p + 1;
        if (q >= end) return NULL;
        if (*q == '/' || *q == '?' || *q == '!') { p = q; continue; }
        const char* s = q;
        while (q < end && !isspace((unsigned char)*q) && *q != '>' && *q != '/') q++;
        if (local_is(s, q, name)) {
            const char* g = memchr(q, '>', (size_t)(end - q));
            if (!g) return NULL;
            if (gt) *gt = g;
            return p;
        }
        p = q;
    }
    return NULL;
}

static const char* tag_close(const char* p, const char* end, const char* name) {
    while (p && p < end && (p = memchr(p, '<', (size_t)(end - p)))) {
        if (p + 1 < end && p[1] == '/') {
            const char* s = p + 2, *q = s;
            while (q < end && *q != '>' && !isspace((unsigned char)*q)) q++;
            if (local_is(s, q, name)) return p;
        }
        p++;
    }
    return NULL;
}

static void put_utf8(char* out, size_t* o, size_t cap, unsigned cp) {
    char b[4];
    int n;
    if (cp < 0x80) { b[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { b[0] = (char)(0xC0 | cp >> 6); b[1] = (char)(0x80 | (cp & 63)); n = 2; }
    else if (cp < 0x10000) { b[0] = (char)(0xE0 | cp >> 12); b[1] = (char)(0x80 | ((cp >> 6) & 63)); b[2] = (char)(0x80 | (cp & 63)); n = 3; }
    else { b[0] = (char)(0xF0 | cp >> 18); b[1] = (char)(0x80 | ((cp >> 12) & 63)); b[2] = (char)(0x80 | ((cp >> 6) & 63)); b[3] = (char)(0x80 | (cp & 63)); n = 4; }
    if (*o + (size_t)n >= cap) return;
    memcpy(out + *o, b, (size_t)n);
    *o += (size_t)n;
}

// 解实体、去 CDATA、空白折成一个空格并去首尾。/ Decode entities, strip CDATA, collapse and trim whitespace.
static void xml_copy(const char* s, const char* e, char* out, size_t cap) {
    size_t o = 0;
    bool space = false;
    while (s < e && o + 1 < cap) {
        if (e - s >= 9 && !memcmp(s, "<![CDATA[", 9)) {
            s += 9;
            const char* z = s;
            while (z + 2 < e && memcmp(z, "]]>", 3)) z++;
            while (s < z && o + 1 < cap) { if (isspace((unsigned char)*s)) { space = o > 0; s++; continue; } if (space) { out[o++] = ' '; space = false; } out[o++] = *s++; }
            s = z + 3;
            continue;
        }
        if (*s == '<') { const char* g = memchr(s, '>', (size_t)(e - s)); s = g ? g + 1 : e; space = o > 0; continue; }
        if (isspace((unsigned char)*s)) { space = o > 0; s++; continue; }
        if (space) { out[o++] = ' '; space = false; }
        if (*s == '&') {
            const char* semi = memchr(s, ';', (size_t)(e - s) < 10 ? (size_t)(e - s) : 10);
            if (semi) {
                size_t n = (size_t)(semi - s - 1);
                const char* k = s + 1;
                unsigned cp = 0;
                if (n == 3 && !memcmp(k, "amp", 3)) cp = '&';
                else if (n == 2 && !memcmp(k, "lt", 2)) cp = '<';
                else if (n == 2 && !memcmp(k, "gt", 2)) cp = '>';
                else if (n == 4 && !memcmp(k, "quot", 4)) cp = '"';
                else if (n == 4 && !memcmp(k, "apos", 4)) cp = '\'';
                else if (n > 1 && *k == '#') cp = (unsigned)(k[1] == 'x' || k[1] == 'X' ? strtoul(k + 2, NULL, 16) : strtoul(k + 1, NULL, 10));
                if (cp) { put_utf8(out, &o, cap, cp); s = semi + 1; continue; }
            }
        }
        out[o++] = *s++;
    }
    out[o] = 0;
}

// 子元素文本；找不到返回 false。/ Text of a child element.
static bool child_text(const char* p, const char* end, const char* name, char* out, size_t cap) {
    out[0] = 0;
    const char* gt;
    const char* t = tag_open(p, end, name, &gt);
    if (!t) return false;
    if (gt[-1] == '/') return true;
    const char* c = tag_close(gt + 1, end, name);
    xml_copy(gt + 1, c ? c : end, out, cap);
    return true;
}

static bool attr(const char* t, const char* gt, const char* name, char* out, size_t cap) {
    out[0] = 0;
    size_t n = strlen(name);
    for (const char* p = t; p + n + 2 < gt; p++) {
        if (!isspace((unsigned char)p[0]) || strncasecmp(p + 1, name, n) || p[1 + n] != '=') continue;
        char q = p[2 + n];
        if (q != '"' && q != '\'') continue;
        const char* s = p + 3 + n;
        const char* e = memchr(s, q, (size_t)(gt - s));
        if (!e) return false;
        xml_copy(s, e, out, cap);
        return true;
    }
    return false;
}

/* ---- 列表 / Listing ---- */

static void add_item(aj_feed_t* f, int kind, const char* title, const char* author, const char* href, uint32_t size) {
    if (f->count >= AJ_FEED_MAX || !href[0]) return;
    aj_feed_item_t* it = &f->items[f->count++];
    memset(it, 0, sizeof(*it));
    it->kind = (uint8_t)kind;
    snprintf(it->title, sizeof(it->title), "%s", title[0] ? title : "（无标题）");
    snprintf(it->author, sizeof(it->author), "%s", author);
    snprintf(it->href, sizeof(it->href), "%s", href);
    it->size = size;
}

static void parse_opds(const char* base, const char* body, size_t len, aj_feed_t* f) {
    const char* end = body + len;
    const char* first = tag_open(body, end, "entry", NULL);
    const char* head_end = first ? first : end;
    child_text(body, head_end, "title", f->title, sizeof(f->title));
    char* rel = malloc(160), *type = malloc(160), *href = malloc(AJ_FEED_HREF_MAX), *abs = malloc(AJ_FEED_HREF_MAX);
    char* title = malloc(AJ_FEED_TITLE_MAX), *author = malloc(48), *folder = malloc(AJ_FEED_HREF_MAX), *book = malloc(AJ_FEED_HREF_MAX);
    if (!rel || !type || !href || !abs || !title || !author || !folder || !book) goto out;
    // 页头里的下一页链接。/ The feed-level next link.
    for (const char* p = body, *gt; (p = tag_open(p, head_end, "link", &gt)); p = gt) {
        attr(p, gt, "rel", rel, 160);
        if (!strcmp(rel, "next") && attr(p, gt, "href", href, AJ_FEED_HREF_MAX)) ajx_resolve(base, href, f->next, sizeof(f->next));
        // 搜索链接：带 {searchTerms} 的 Atom 模板优先，其次 OpenSearch 描述。
        // Search link: an Atom template with {searchTerms} wins over an OpenSearch description.
        if (!strcmp(rel, "search") && attr(p, gt, "href", href, AJ_FEED_HREF_MAX) && href[0]) {
            const bool tpl = strstr(href, "{searchTerms}") != NULL;
            if (tpl || !f->search[0]) ajx_resolve(base, href, f->search, sizeof(f->search));
        }
    }
    for (const char* e = first, *egt; e && (e = tag_open(e, end, "entry", &egt));) {
        const char* close = tag_close(egt, end, "entry");
        const char* ee = close ? close : end;
        child_text(egt, ee, "title", title, AJ_FEED_TITLE_MAX);
        author[0] = 0;
        const char* agt;
        const char* a = tag_open(egt, ee, "author", &agt);
        if (a) child_text(agt, ee, "name", author, 48);
        folder[0] = book[0] = 0;
        int kind = -1;
        for (const char* p = egt, *gt; (p = tag_open(p, ee, "link", &gt)); p = gt) {
            attr(p, gt, "rel", rel, 160);
            attr(p, gt, "type", type, 160);
            if (!attr(p, gt, "href", href, AJ_FEED_HREF_MAX) || !href[0]) continue;
            bool acq = strstr(rel, "opds-spec.org/acquisition") != NULL;
            if (acq && strstr(type, "epub")) { ajx_resolve(base, href, book, AJ_FEED_HREF_MAX); kind = AJ_FEED_EPUB; }
            else if (acq && strstr(type, "text/plain") && kind != AJ_FEED_EPUB) { ajx_resolve(base, href, book, AJ_FEED_HREF_MAX); kind = AJ_FEED_TXT; }
            else if (!acq && strstr(type, "atom+xml") && !folder[0] && strcmp(rel, "self") && strcmp(rel, "alternate"))
                ajx_resolve(base, href, folder, AJ_FEED_HREF_MAX);
        }
        if (kind >= 0) add_item(f, kind, title, author, book, 0);
        else if (folder[0]) add_item(f, AJ_FEED_FOLDER, title, "", folder, 0);
        e = ee;
        if (close) {
            // 页尾也可能有下一页链接。/ A next link may also follow the entries.
            const char* after = tag_open(ee, end, "entry", NULL);
            if (!after && !f->next[0]) {
                for (const char* p = ee, *gt; (p = tag_open(p, end, "link", &gt)); p = gt) {
                    attr(p, gt, "rel", rel, 160);
                    if (!strcmp(rel, "next") && attr(p, gt, "href", href, AJ_FEED_HREF_MAX)) ajx_resolve(base, href, f->next, sizeof(f->next));
                }
            }
        }
    }
out:
    free(rel); free(type); free(href); free(abs); free(title); free(author); free(folder); free(book);
}

static void url_path(const char* url, char* out, size_t cap) {
    const char* p = strstr(url, "://");
    p = p ? strchr(p + 3, '/') : NULL;
    ajx_url_decode(p ? p : "/", out, cap);
    size_t n = strcspn(out, "?#");
    out[n] = 0;
    while (n > 1 && out[n - 1] == '/') out[--n] = 0;
}

static bool s_images;  // AJie 相框：列图片而不是书 / AJie frame: list images instead of books

static bool book_name(const char* name, int* kind) {
    const char* e = strrchr(name, '.');
    if (!e) return false;
    if (s_images) {
        if (strcasecmp(e, ".jpg") && strcasecmp(e, ".jpeg") && strcasecmp(e, ".png")) return false;
        *kind = AJ_FEED_IMAGE;
        return true;
    }
    if (!strcasecmp(e, ".epub")) { *kind = AJ_FEED_EPUB; return true; }
    if (!strcasecmp(e, ".txt")) { *kind = AJ_FEED_TXT; return true; }
    return false;
}

static void parse_dav(const char* base, const char* body, size_t len, aj_feed_t* f) {
    const char* end = body + len;
    char* self = malloc(AJ_FEED_HREF_MAX), *href = malloc(AJ_FEED_HREF_MAX), *path = malloc(AJ_FEED_HREF_MAX);
    char* abs = malloc(AJ_FEED_HREF_MAX + 2), *num = malloc(24);
    if (!self || !href || !path || !abs || !num) goto out;
    url_path(base, self, AJ_FEED_HREF_MAX);
    const char* name = strrchr(self, '/');
    snprintf(f->title, sizeof(f->title), "%s", name && name[1] ? name + 1 : "WebDAV");
    for (const char* r = body, *rgt; (r = tag_open(r, end, "response", &rgt));) {
        const char* close = tag_close(rgt, end, "response");
        const char* re = close ? close : end;
        r = re;
        if (!child_text(rgt, re, "href", href, AJ_FEED_HREF_MAX) || !href[0]) continue;
        ajx_resolve(base, href, abs, AJ_FEED_HREF_MAX);
        url_path(abs, path, AJ_FEED_HREF_MAX);
        if (!strcmp(path, self)) continue;  // 目录自己 / The folder itself
        const char* leaf = strrchr(path, '/');
        leaf = leaf ? leaf + 1 : path;
        if (!leaf[0] || leaf[0] == '.') continue;
        bool dir = tag_open(rgt, re, "collection", NULL) != NULL;
        int kind = AJ_FEED_FOLDER;
        if (dir) {
            size_t n = strlen(abs);
            if (n && abs[n - 1] != '/' && n + 1 < AJ_FEED_HREF_MAX) { abs[n] = '/'; abs[n + 1] = 0; }
        } else if (!book_name(leaf, &kind)) continue;
        child_text(rgt, re, "getcontentlength", num, 24);
        add_item(f, kind, leaf, "", abs, (uint32_t)strtoul(num, NULL, 10));
    }
out:
    free(self); free(href); free(path); free(abs); free(num);
}

static int item_cmp(const void* a, const void* b) {
    const aj_feed_item_t* x = a, *y = b;
    if ((x->kind == AJ_FEED_FOLDER) != (y->kind == AJ_FEED_FOLDER)) return x->kind == AJ_FEED_FOLDER ? -1 : 1;
    return strcmp(x->title, y->title);
}

esp_err_t ajie_feed_list(aj_src_t src, const char* url, aj_feed_t* out) {
    out->count = 0;
    out->title[0] = out->next[0] = out->search[0] = 0;
    if (src == AJ_SRC_KOSYNC || src >= AJ_SRC_COUNT || !out->items) return ESP_ERR_INVALID_ARG;
    aj_src_cfg_t* c = malloc(sizeof(*c));
    if (!c) return ESP_ERR_NO_MEM;
    if (!ajie_sync_cfg_get(src, c)) { free(c); return ESP_ERR_NOT_SUPPORTED; }
    const bool dav = src == AJ_SRC_DAV;
    if (dav && !(url && url[0])) {
        // 坚果云等要求目录地址以 / 结尾，否则 PROPFIND 可能 404/405。/ Jianguoyun and others want folder URLs to end in /.
        size_t n = strlen(c->url);
        if (n && c->url[n - 1] != '/' && n + 1 < sizeof(c->url)) { c->url[n] = '/'; c->url[n + 1] = 0; }
    }
    const char* target = url && url[0] ? url : c->url;
    static const char k_propfind[] =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?><d:propfind xmlns:d=\"DAV:\"><d:prop>"
        "<d:resourcetype/><d:getcontentlength/></d:prop></d:propfind>";
    // 坚果云：PROPFIND 必须带 Depth: 1（不接受 infinity）和 XML 请求体。/ Jianguoyun needs Depth: 1 and an XML body.
    const char* dav_hdr[] = { "Depth", "1", "Accept", "text/xml, application/xml, */*", NULL };
    const char* opds_hdr[] = { "Accept", "application/atom+xml, application/xml, text/xml, */*", NULL };
    ajx_req_t q = {
        .method = dav ? "PROPFIND" : "GET", .url = target, .user = c->user, .pass = c->pass,
        .headers = dav ? dav_hdr : opds_hdr, .body = dav ? k_propfind : NULL, .body_len = dav ? sizeof(k_propfind) - 1 : 0,
        .content_type = "text/xml; charset=utf-8", .max = LIST_MAX, .timeout_ms = 20000,
    };
    ajx_resp_t r;
    esp_err_t err = ajx_request(&q, &r);
    if (err == ESP_OK) {
        if (r.status == 401 || r.status == 403) err = ESP_ERR_INVALID_STATE;
        else if (r.status == 404) err = ESP_ERR_NOT_FOUND;
        else if (r.status < 200 || r.status >= 300) err = ESP_ERR_INVALID_RESPONSE;
    }
    if (err == ESP_OK && r.body) {
        if (dav) parse_dav(target, r.body, r.len, out);
        else parse_opds(target, r.body, r.len, out);
        // 只给 WebDAV 排序；OPDS 保留服务器顺序（热门、最新、搜索相关度）。/ Sort WebDAV only; OPDS order is meaningful.
        if (dav && out->count > 1) qsort(out->items, (size_t)out->count, sizeof(aj_feed_item_t), item_cmp);
        // 古登堡的目录万一没带搜索链接，用它公开的搜索地址兜底。/ Fallback to Gutenberg's public search URL.
        if (!dav && !out->search[0] && strstr(target, "gutenberg.org/ebooks"))
            snprintf(out->search, sizeof(out->search), "https://www.gutenberg.org/ebooks/search.opds/?query={searchTerms}");
        if (dav) out->next[0] = 0;
    }
    ESP_LOGI(TAG, "list %s: %s status=%d items=%d", dav ? "dav" : "opds", esp_err_to_name(err), r.status, out->count);
    ajx_resp_free(&r);
    memset(c, 0, sizeof(*c));
    free(c);
    return err;
}

esp_err_t ajie_feed_list_images(const char* url, aj_feed_t* out) {
    s_images = true;
    esp_err_t err = ajie_feed_list(AJ_SRC_DAV, url, out);
    s_images = false;
    return err;
}

/* ---- OPDS 搜索 / OPDS search ---- */

// 展开 OpenSearch 模板：{searchTerms} 填百分号编码的搜索词，常见分页参数给默认值，其他可选参数留空。
// Expand an OpenSearch template: percent-encoded terms, defaults for common paging params, other optionals empty.
static void expand_template(const char* tpl, const char* terms, char* out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const char* p = tpl; *p && o + 1 < cap;) {
        if (*p != '{') { out[o++] = *p++; continue; }
        const char* e = strchr(p, '}');
        if (!e) { out[o++] = *p++; continue; }
        size_t n = (size_t)(e - p - 1);
        const char* name = p + 1;
        if (n && name[n - 1] == '?') n--;
        const char* val = "";
        if (n == 11 && !memcmp(name, "searchTerms", 11)) {
            for (const unsigned char* t = (const unsigned char*)terms; *t && o + 4 < cap; t++) {
                if (isalnum(*t) || strchr("-._~", *t)) out[o++] = (char)*t;
                else { out[o++] = '%'; out[o++] = hex[*t >> 4]; out[o++] = hex[*t & 15]; }
            }
        } else if (n == 5 && !memcmp(name, "count", 5)) val = "30";
        else if ((n == 9 && !memcmp(name, "startPage", 9)) || (n == 10 && !memcmp(name, "startIndex", 10))) val = "1";
        for (; *val && o + 1 < cap; val++) out[o++] = *val;
        p = e + 1;
    }
    out[o] = 0;
}

esp_err_t ajie_feed_search(aj_src_t src, const char* link, const char* terms, aj_feed_t* out, char* url_out, size_t cap) {
    if (url_out && cap) url_out[0] = 0;
    if (!link || !link[0] || !terms || !terms[0]) return ESP_ERR_INVALID_ARG;
    char* tpl = malloc(AJ_FEED_HREF_MAX);
    char* url = malloc(AJ_FEED_HREF_MAX + 64);
    if (!tpl || !url) { free(tpl); free(url); return ESP_ERR_NO_MEM; }
    esp_err_t err = ESP_OK;
    if (strstr(link, "{searchTerms}")) snprintf(tpl, AJ_FEED_HREF_MAX, "%s", link);
    else {
        // 取 OpenSearch 描述，挑 OPDS 采集 / Atom 类型的 Url 模板。/ Fetch the description; pick an OPDS / Atom Url template.
        tpl[0] = 0;
        aj_src_cfg_t* c = malloc(sizeof(*c));
        if (!c) err = ESP_ERR_NO_MEM;
        else {
            ajie_sync_cfg_get(src, c);
            const char* hdr[] = { "Accept", "application/opensearchdescription+xml, application/xml, */*", NULL };
            ajx_req_t q = { .method = "GET", .url = link, .user = c->user, .pass = c->pass, .headers = hdr,
                            .max = 64 * 1024, .timeout_ms = 20000 };
            ajx_resp_t r;
            err = ajx_request(&q, &r);
            if (err == ESP_OK && (r.status == 401 || r.status == 403)) err = ESP_ERR_INVALID_STATE;
            else if (err == ESP_OK && (r.status < 200 || r.status >= 300)) err = ESP_ERR_INVALID_RESPONSE;
            if (err == ESP_OK && r.body) {
                char type[160];
                int best = 0;
                const char* end = r.body + r.len;
                for (const char* p = r.body, *gt; (p = tag_open(p, end, "Url", &gt)); p = gt) {
                    attr(p, gt, "type", type, sizeof(type));
                    int score = strstr(type, "opds-catalog") ? 3 : strstr(type, "atom") ? 2 : 0;
                    if (score > best && attr(p, gt, "template", url, AJ_FEED_HREF_MAX) && strstr(url, "{searchTerms}")) {
                        ajx_resolve(link, url, tpl, AJ_FEED_HREF_MAX);
                        best = score;
                    }
                }
            }
            ajx_resp_free(&r);
            memset(c, 0, sizeof(*c));
            free(c);
        }
        if (err == ESP_OK && !tpl[0]) err = ESP_ERR_NOT_FOUND;
    }
    if (err == ESP_OK) {
        expand_template(tpl, terms, url, AJ_FEED_HREF_MAX);
        if (url_out && cap) snprintf(url_out, cap, "%s", url);
        err = ajie_feed_list(src, url, out);
    }
    ESP_LOGI(TAG, "search: %s", esp_err_to_name(err));
    free(tpl);
    free(url);
    return err;
}

/* ---- 下载 / Download ---- */

static void safe_name(const char* in, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < cap; i++) {
        unsigned char ch = (unsigned char)in[i];
        out[o++] = (ch < 0x20 || strchr("/\\:*?\"<>|", ch)) ? '_' : (char)ch;
    }
    // 截断时别切断 UTF-8。/ Do not split a UTF-8 sequence when truncating.
    while (o && ((unsigned char)out[o - 1] & 0xC0) == 0x80) {
        size_t k = o - 1;
        while (k && ((unsigned char)out[k] & 0xC0) == 0x80) k--;
        unsigned char lead = (unsigned char)out[k];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        if (o - k >= need) break;
        o = k;
    }
    while (o && (out[o - 1] == ' ' || out[o - 1] == '.')) o--;
    out[o] = 0;
    if (!o) snprintf(out, cap, "book");
}

esp_err_t ajie_feed_download(aj_src_t src, const aj_feed_item_t* item, char* out_path, size_t cap,
                             aj_feed_progress_t cb, void* user, volatile bool* cancel) {
    out_path[0] = 0;
    if (item->kind == AJ_FEED_FOLDER) return ESP_ERR_INVALID_ARG;
    book_store_root_t root;
    if (book_store_upload_root(&root) != ESP_OK) return ESP_ERR_NOT_FOUND;
    aj_src_cfg_t* c = malloc(sizeof(*c));
    char* name = malloc(112);
    char* part = malloc(BOOK_STORE_PATH_MAX + 8);
    if (!c || !name || !part) { free(c); free(name); free(part); return ESP_ERR_NO_MEM; }
    ajie_sync_cfg_get(src, c);
    const char* ext = item->kind == AJ_FEED_EPUB ? ".epub" : ".txt";
    char base[100];
    safe_name(item->title, base, sizeof(base));
    size_t bl = strlen(base);
    if (bl > 5 && !strcasecmp(base + bl - (item->kind == AJ_FEED_EPUB ? 5 : 4), ext)) base[bl - strlen(ext)] = 0;
    struct stat st;
    for (int i = 1; i < 10; i++) {
        if (i == 1) snprintf(name, 112, "%s%s", base, ext);
        else snprintf(name, 112, "%s (%d)%s", base, i, ext);
        snprintf(out_path, cap, "%s/%s", root.path, name);
        if (stat(out_path, &st) != 0) break;
    }
    snprintf(part, BOOK_STORE_PATH_MAX + 8, "%s.part", out_path);
    uint64_t free_b = book_store_free_bytes(&root);
    size_t limit = book_store_file_limit(&root);
    if (free_b > 64 * 1024 && free_b - 64 * 1024 < limit) limit = (size_t)(free_b - 64 * 1024);
    esp_err_t err = ESP_OK;
    if (item->size && item->size > limit) err = ESP_ERR_INVALID_SIZE;
    // 上次断线留下的 .part：接着下。/ A .part left by a dropped connection: resume it.
    size_t have = 0;
    if (err == ESP_OK && stat(part, &st) == 0 && st.st_size > 0 && (!item->size || (uint32_t)st.st_size < item->size))
        have = (size_t)st.st_size;
    FILE* f = err == ESP_OK ? fopen(part, have ? "ab" : "wb") : NULL;
    if (err == ESP_OK && !f) err = ESP_FAIL;
    ajx_resp_t r = {0};
    if (err == ESP_OK) {
        const char* hdr[] = { "Accept", "*/*", NULL };
        ajx_req_t q = { .method = "GET", .url = item->href, .user = c->user, .pass = c->pass, .headers = hdr,
                        .sink = f, .sink_limit = limit == SIZE_MAX ? 0 : limit, .progress = cb, .progress_user = user,
                        .cancel = cancel, .timeout_ms = 20000, .resume_from = have };
        err = ajx_request(&q, &r);
        if (have) ESP_LOGI(TAG, "resume from %u: %s", (unsigned)have, r.partial ? "206" : "restart");
        if (fclose(f) != 0 && err == ESP_OK) err = ESP_FAIL;
        if (err == ESP_OK && (r.status == 401 || r.status == 403)) err = ESP_ERR_INVALID_STATE;
        else if (err == ESP_OK && (r.status < 200 || r.status >= 300)) err = ESP_ERR_INVALID_RESPONSE;
        const bool keep = err != ESP_OK && err != ESP_ERR_INVALID_RESPONSE && err != ESP_ERR_INVALID_SIZE &&
                          err != ESP_ERR_INVALID_STATE && !(cancel && *cancel);
        if (err == ESP_OK && item->kind == AJ_FEED_EPUB) {
            // 拿到的可能是登录页之类的网页，看 ZIP 头。/ It may be a login page; check the ZIP magic.
            char magic[2] = {0};
            FILE* m = fopen(part, "rb");
            if (m) { fread(magic, 1, 2, m); fclose(m); }
            if (magic[0] != 'P' || magic[1] != 'K') err = ESP_ERR_INVALID_RESPONSE;
        }
        if (err == ESP_OK && rename(part, out_path) != 0) err = ESP_FAIL;
        // 网络中断就留着 .part 等续传；取消、出错、放不下才删。/ Keep the .part on a dropped connection for resuming.
        if (err != ESP_OK && !keep) unlink(part);
    }
    if (err != ESP_OK) out_path[0] = 0;
    ESP_LOGI(TAG, "download %s: %s %u bytes", name, esp_err_to_name(err), (unsigned)r.len);
    memset(c, 0, sizeof(*c));
    free(c); free(name); free(part);
    return err;
}

/* ---- WebDAV 备份 / WebDAV backup ---- */

static void url_encode_path(const char* in, char* out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 4 < cap; i++) {
        unsigned char ch = (unsigned char)in[i];
        if (isalnum(ch) || strchr("-._~/", ch)) out[o++] = (char)ch;
        else { out[o++] = '%'; out[o++] = hex[ch >> 4]; out[o++] = hex[ch & 15]; }
    }
    out[o] = 0;
}

static esp_err_t dav_put(const aj_src_cfg_t* c, const char* url, const char* body) {
    ajx_req_t q = { .method = "PUT", .url = url, .user = c->user, .pass = c->pass, .body = body,
                    .body_len = strlen(body), .content_type = "application/json", .max = 4096, .timeout_ms = 20000 };
    ajx_resp_t r;
    esp_err_t err = ajx_request(&q, &r);
    if (err == ESP_OK && (r.status == 401 || r.status == 403)) err = ESP_ERR_INVALID_STATE;
    else if (err == ESP_OK && (r.status < 200 || r.status >= 300)) err = ESP_ERR_INVALID_RESPONSE;
    ajx_resp_free(&r);
    return err;
}

static void visit_progress(const char* path, const book_progress_t* p, void* user) {
    cJSON* o = cJSON_CreateObject();
    const char* n = strrchr(path, '/');
    cJSON_AddStringToObject(o, "file", n ? n + 1 : path);
    cJSON_AddStringToObject(o, "path", path);
    cJSON_AddNumberToObject(o, "size", p->file_size);
    cJSON_AddNumberToObject(o, "pct", p->pct);
    cJSON_AddNumberToObject(o, "chapter", p->chapter);
    cJSON_AddNumberToObject(o, "offset", p->byte_off);
    cJSON_AddItemToArray((cJSON*)user, o);
}

esp_err_t ajie_dav_backup(int* books) {
    *books = 0;
    aj_src_cfg_t* c = malloc(sizeof(*c));
    char* url = malloc(AJ_SYNC_URL_MAX + 200);
    char* dir = malloc(200);
    if (!c || !url || !dir) { free(c); free(url); free(dir); return ESP_ERR_NO_MEM; }
    esp_err_t err = ESP_OK;
    if (!ajie_sync_cfg_get(AJ_SRC_DAV, c)) err = ESP_ERR_NOT_SUPPORTED;
    if (err == ESP_OK) {
        char raw[64];
        ajie_dav_backup_dir(raw, sizeof(raw));
        url_encode_path(raw, dir, 200);
        size_t n = strlen(c->url);
        snprintf(url, AJ_SYNC_URL_MAX + 200, "%s%s%s/", c->url, n && c->url[n - 1] == '/' ? "" : "/", dir);
        ajx_req_t q = { .method = "MKCOL", .url = url, .user = c->user, .pass = c->pass, .max = 4096, .timeout_ms = 20000 };
        ajx_resp_t r;
        err = ajx_request(&q, &r);
        // 405 = 目录已存在。/ 405 = folder already exists.
        if (err == ESP_OK && (r.status == 401 || r.status == 403)) err = ESP_ERR_INVALID_STATE;
        else if (err == ESP_OK && r.status >= 300 && r.status != 405) err = ESP_ERR_INVALID_RESPONSE;
        ajx_resp_free(&r);
    }
    size_t ul = strlen(url);
    if (err == ESP_OK) {
        const read_pico_transfer_hooks_t* h = ajie_web_hooks();
        char* stats = h && h->stats_get ? h->stats_get(h->ctx) : NULL;
        if (!stats) err = ESP_ERR_NO_MEM;
        else {
            snprintf(url + ul, AJ_SYNC_URL_MAX + 200 - ul, "stats.json");
            err = dav_put(c, url, stats);
            free(stats);
        }
    }
    if (err == ESP_OK) {
        cJSON* root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "device", "AJie");
        cJSON* arr = cJSON_AddArrayToObject(root, "books");
        *books = ajie_books_with_progress(visit_progress, arr, NULL);
        char* body = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        if (!body) err = ESP_ERR_NO_MEM;
        else {
            snprintf(url + ul, AJ_SYNC_URL_MAX + 200 - ul, "progress.json");
            err = dav_put(c, url, body);
            cJSON_free(body);
        }
    }
    memset(c, 0, sizeof(*c));
    free(c); free(url); free(dir);
    return err;
}
