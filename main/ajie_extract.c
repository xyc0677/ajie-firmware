/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 网页与订阅解析。见 ajie_extract.h。/ AJie web and feed parsing. See ajie_extract.h.
 */
#include "ajie_extract.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ============================================================================================
 * 缓冲 / Buffer
 * ========================================================================================== */

void aj_sb_put(aj_sbuf_t* b, const char* s, size_t n) {
    if (b->fail || !n) return;
    if (b->limit && b->len + n > b->limit) { b->fail = true; return; }
    if (b->len + n + 1 > b->cap) {
        size_t want = b->cap ? b->cap * 2 : 1024;
        while (want < b->len + n + 1) want *= 2;
        char* p = realloc(b->p, want);
        if (!p) { b->fail = true; return; }
        b->p = p;
        b->cap = want;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

void aj_sb_str(aj_sbuf_t* b, const char* s) { if (s) aj_sb_put(b, s, strlen(s)); }

void aj_sb_xml(aj_sbuf_t* b, const char* s, size_t n) {
    const char* run = s;
    for (const char* p = s; p < s + n; p++) {
        const char* rep = NULL;
        switch (*p) {
            case '&': rep = "&amp;"; break;
            case '<': rep = "&lt;"; break;
            case '>': rep = "&gt;"; break;
            case '"': rep = "&quot;"; break;
            case '\'': rep = "&#39;"; break;
            default:
                // XML 1.0 不允许的控制字符丢掉。/ Drop control characters XML 1.0 forbids.
                if ((unsigned char)*p < 0x20 && *p != '\t' && *p != '\n') rep = "";
                break;
        }
        if (!rep) continue;
        aj_sb_put(b, run, (size_t)(p - run));
        aj_sb_str(b, rep);
        run = p + 1;
    }
    aj_sb_put(b, run, (size_t)(s + n - run));
}

void aj_sb_free(aj_sbuf_t* b) {
    free(b->p);
    memset(b, 0, sizeof(*b));
}

/* ============================================================================================
 * 小工具 / Helpers
 * ========================================================================================== */

uint32_t aj_fnv1a(const char* s) {
    uint32_t h = 2166136261u;
    for (; s && *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
    return h;
}

void aj_utf8_copy(char* out, size_t cap, const char* s, size_t n) {
    if (!cap) return;
    if (n >= cap) {
        n = cap - 1;
        // 别切断多字节字符。/ Do not split a multi-byte character.
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    }
    memcpy(out, s, n);
    out[n] = 0;
}

static void put_cp(aj_sbuf_t* b, unsigned cp) {
    char t[4];
    size_t n;
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) cp = 0xFFFD;
    if (cp < 0x80) { t[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { t[0] = (char)(0xC0 | cp >> 6); t[1] = (char)(0x80 | (cp & 63)); n = 2; }
    else if (cp < 0x10000) { t[0] = (char)(0xE0 | cp >> 12); t[1] = (char)(0x80 | ((cp >> 6) & 63)); t[2] = (char)(0x80 | (cp & 63)); n = 3; }
    else { t[0] = (char)(0xF0 | cp >> 18); t[1] = (char)(0x80 | ((cp >> 12) & 63)); t[2] = (char)(0x80 | ((cp >> 6) & 63)); t[3] = (char)(0x80 | (cp & 63)); n = 4; }
    aj_sb_put(b, t, n);
}

static const struct { const char* name; unsigned cp; } k_ent[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", ' ' },
    { "ensp", ' ' }, { "emsp", ' ' }, { "thinsp", ' ' }, { "mdash", 0x2014 }, { "ndash", 0x2013 },
    { "hellip", 0x2026 }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "ldquo", 0x201C }, { "rdquo", 0x201D },
    { "middot", 0xB7 }, { "bull", 0x2022 }, { "laquo", 0xAB }, { "raquo", 0xBB }, { "copy", 0xA9 },
    { "reg", 0xAE }, { "trade", 0x2122 }, { "times", 0xD7 }, { "yen", 0xA5 }, { "deg", 0xB0 },
    { "zwnj", 0x200C }, { "zwj", 0x200D }, { "shy", 0xAD }, { "cent", 0xA2 }, { "pound", 0xA3 }, { "euro", 0x20AC },
};

// s 指向 '&'；认识就写码点并返回实体后的位置，否则返回 NULL。/ s at '&'; decode a known entity or return NULL.
static const char* entity(const char* s, const char* e, unsigned* cp) {
    const char* semi = s + 1;
    while (semi < e && semi - s < 12 && *semi != ';' && (isalnum((unsigned char)*semi) || *semi == '#')) semi++;
    if (semi >= e || *semi != ';') return NULL;
    const char* k = s + 1;
    size_t n = (size_t)(semi - k);
    if (n > 1 && *k == '#') {
        unsigned long v = (k[1] == 'x' || k[1] == 'X') ? strtoul(k + 2, NULL, 16) : strtoul(k + 1, NULL, 10);
        *cp = v ? (unsigned)v : 0xFFFD;
        return semi + 1;
    }
    for (size_t i = 0; i < sizeof(k_ent) / sizeof(k_ent[0]); i++) {
        if (strlen(k_ent[i].name) == n && !memcmp(k_ent[i].name, k, n)) { *cp = k_ent[i].cp; return semi + 1; }
    }
    return NULL;
}

void aj_xml_unescape(const char* s, const char* e, aj_sbuf_t* out) {
    while (s < e) {
        if (e - s >= 9 && !memcmp(s, "<![CDATA[", 9)) {
            s += 9;
            const char* z = s;
            while (z + 2 < e && memcmp(z, "]]>", 3)) z++;
            if (z + 2 >= e) z = e;
            aj_sb_put(out, s, (size_t)(z - s));
            s = z < e ? z + 3 : e;
            continue;
        }
        if (*s == '&') {
            unsigned cp;
            const char* n = entity(s, e, &cp);
            if (n) {
                // 双重转义（&amp;lt;）在 HTML 解析时再解一次。/ Double escapes resolve again in the HTML pass.
                put_cp(out, cp);
                s = n;
                continue;
            }
        }
        const char* run = s;
        while (s < e && *s != '&' && !(*s == '<' && e - s >= 9 && !memcmp(s, "<![CDATA[", 9))) s++;
        if (s == run) s++;
        aj_sb_put(out, run, (size_t)(s - run));
    }
}

bool aj_html_is_gbk(const char* html, size_t len) {
    size_t n = len < 4096 ? len : 4096;
    for (size_t i = 0; i + 8 < n; i++) {
        if (strncasecmp(html + i, "charset", 7)) continue;
        size_t j = i + 7;
        while (j < n && (html[j] == ' ' || html[j] == '=' || html[j] == '"' || html[j] == '\'')) j++;
        if (j + 2 < n && !strncasecmp(html + j, "gb", 2)) return true;
        if (j + 2 < n) return false;
    }
    return false;
}

/* ---- 地址 / URLs ---- */

static bool has_scheme(const char* s) {
    const char* c = s;
    while (*c && (isalnum((unsigned char)*c) || *c == '+' || *c == '-' || *c == '.')) c++;
    return c > s && *c == ':';
}

// 去掉路径里的 ./ 与 ../（path 从 '/' 开始）。/ Remove ./ and ../ segments (path starts with '/').
static void norm_path(char* path) {
    char* out = path;
    char* p = path;
    while (*p && *p != '?' && *p != '#') {
        if (p[0] == '/' && p[1] == '.' && (p[2] == '/' || !p[2] || p[2] == '?' || p[2] == '#')) { p += 2; continue; }
        if (p[0] == '/' && p[1] == '.' && p[2] == '.' && (p[3] == '/' || !p[3] || p[3] == '?' || p[3] == '#')) {
            p += 3;
            while (out > path && *--out != '/') {}
            continue;
        }
        *out++ = *p++;
    }
    if (out == path) *out++ = '/';
    memmove(out, p, strlen(p) + 1);
}

void aj_url_join(const char* base, const char* ref, char* out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    while (*ref == ' ' || *ref == '\t' || *ref == '\n' || *ref == '\r') ref++;
    if (has_scheme(ref) || !base || !base[0]) { aj_utf8_copy(out, cap, ref, strlen(ref)); goto trim; }
    const char* sch = strstr(base, "://");
    if (!sch) { aj_utf8_copy(out, cap, ref, strlen(ref)); goto trim; }
    size_t scheme_len = (size_t)(sch - base);
    const char* host_end = strchr(sch + 3, '/');
    if (!host_end) host_end = sch + 3 + strcspn(sch + 3, "?#");
    size_t origin = (size_t)(host_end - base);
    char* tmp = malloc(cap + 8);
    if (!tmp) return;
    if (ref[0] == '/' && ref[1] == '/') snprintf(tmp, cap, "%.*s:%s", (int)scheme_len, base, ref);
    else if (ref[0] == '/') snprintf(tmp, cap, "%.*s%s", (int)origin, base, ref);
    else if (ref[0] == '?' || ref[0] == '#' || !ref[0]) {
        size_t keep = strcspn(base, ref[0] == '#' ? "#" : "?#");
        snprintf(tmp, cap, "%.*s%s", (int)keep, base, ref);
    } else {
        size_t pathless = strcspn(base, "?#");
        size_t dir = pathless;
        while (dir > origin && base[dir - 1] != '/') dir--;
        if (dir <= origin) snprintf(tmp, cap, "%.*s/%s", (int)origin, base, ref);
        else snprintf(tmp, cap, "%.*s%s", (int)dir, base, ref);
    }
    // 路径部分规整。/ Normalize the path part.
    const char* tsch = strstr(tmp, "://");
    char* path = tsch ? strchr((char*)tsch + 3, '/') : NULL;
    if (path) norm_path(path);
    aj_utf8_copy(out, cap, tmp, strlen(tmp));
    free(tmp);
trim:;
    // 去掉片段与结尾空白。/ Drop the fragment and trailing blanks.
    char* h = strchr(out, '#');
    if (h) *h = 0;
    size_t n = strlen(out);
    while (n && isspace((unsigned char)out[n - 1])) out[--n] = 0;
}

/* ---- 日期 / Dates ---- */

static int64_t days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

static int num(const char** p, int max_digits) {
    int v = 0, n = 0;
    while (n < max_digits && isdigit((unsigned char)**p)) { v = v * 10 + (**p - '0'); (*p)++; n++; }
    return n ? v : -1;
}

static int zone(const char* p) {
    while (*p == ' ') p++;
    if (*p == '+' || *p == '-') {
        int sign = *p == '-' ? -1 : 1;
        p++;
        int h = num(&p, 2);
        if (*p == ':') p++;
        int m = num(&p, 2);
        return sign * ((h > 0 ? h : 0) * 60 + (m > 0 ? m : 0));
    }
    static const struct { const char* n; int off; } z[] = {
        { "EST", -300 }, { "EDT", -240 }, { "CST", -360 }, { "CDT", -300 }, { "MST", -420 }, { "MDT", -360 },
        { "PST", -480 }, { "PDT", -420 }, { "CET", 60 }, { "CEST", 120 }, { "JST", 540 }, { "BST", 60 },
    };
    for (size_t i = 0; i < sizeof(z) / sizeof(z[0]); i++) if (!strncasecmp(p, z[i].n, strlen(z[i].n))) return z[i].off;
    return 0;  // GMT / UT / Z / 未知 / unknown
}

int64_t aj_parse_date(const char* s) {
    static const char mons[] = "janfebmaraprmayjunjulaugsepoctnovdec";
    if (!s) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    int y = -1, mo = -1, d = -1, hh = 0, mm = 0, ss = 0, tz = 0;
    const char* p = s;
    if (isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) &&
        isdigit((unsigned char)p[3]) && p[4] == '-') {
        // ISO 8601
        y = num(&p, 4);
        if (*p == '-') p++;
        mo = num(&p, 2);
        if (*p == '-') p++;
        d = num(&p, 2);
        if (*p == 'T' || *p == 't' || *p == ' ') {
            p++;
            hh = num(&p, 2);
            if (*p == ':') p++;
            mm = num(&p, 2);
            if (*p == ':') { p++; ss = num(&p, 2); }
            if (*p == '.') { p++; while (isdigit((unsigned char)*p)) p++; }
            tz = (*p == 'Z' || *p == 'z') ? 0 : zone(p);
        }
    } else {
        // RFC 822：可选“星期,”，日 月 年 时:分[:秒] 时区。/ Optional "Day,", then day month year time zone.
        const char* c = strchr(p, ',');
        if (c && c - p < 12) p = c + 1;
        while (*p == ' ') p++;
        d = num(&p, 2);
        while (*p == ' ' || *p == '-') p++;
        for (int i = 0; i < 12; i++) if (!strncasecmp(p, mons + i * 3, 3)) mo = i + 1;
        while (*p && *p != ' ' && *p != '-') p++;
        while (*p == ' ' || *p == '-') p++;
        y = num(&p, 4);
        if (y >= 0 && y < 100) y += y < 70 ? 2000 : 1900;
        while (*p == ' ') p++;
        hh = num(&p, 2);
        if (*p == ':') { p++; mm = num(&p, 2); }
        if (*p == ':') { p++; ss = num(&p, 2); }
        tz = zone(p);
    }
    if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
    if (hh < 0) hh = 0;
    if (mm < 0) mm = 0;
    if (ss < 0) ss = 0;
    return days_from_civil(y, mo, d) * 86400 + hh * 3600 + mm * 60 + ss - (int64_t)tz * 60;
}

/* ============================================================================================
 * XML 扫描（订阅）/ XML scanning (feeds)
 * ========================================================================================== */

static bool local_is(const char* s, const char* e, const char* name) {
    const char* local = s;
    for (const char* c = s; c < e; c++) if (*c == ':') local = c + 1;
    size_t n = strlen(name);
    return (size_t)(e - local) == n && !strncasecmp(local, name, n);
}

// 下一个本地名为 name 的开始标签；返回 '<'，*gt 指向 '>'。跳过注释与 CDATA。
// Next start tag with this local name; returns '<' and sets *gt to '>'. Skips comments and CDATA.
static const char* x_open(const char* p, const char* end, const char* name, const char** gt) {
    while (p && p < end && (p = memchr(p, '<', (size_t)(end - p)))) {
        const char* q = p + 1;
        if (q >= end) return NULL;
        if (end - p >= 9 && !memcmp(p, "<![CDATA[", 9)) {
            const char* z = p + 9;
            while (z + 2 < end && memcmp(z, "]]>", 3)) z++;
            p = z + 3;
            continue;
        }
        if (end - p >= 4 && !memcmp(p, "<!--", 4)) {
            const char* z = p + 4;
            while (z + 2 < end && memcmp(z, "-->", 3)) z++;
            p = z + 3;
            continue;
        }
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

static const char* x_close(const char* p, const char* end, const char* name) {
    while (p && p < end && (p = memchr(p, '<', (size_t)(end - p)))) {
        if (end - p >= 9 && !memcmp(p, "<![CDATA[", 9)) {
            const char* z = p + 9;
            while (z + 2 < end && memcmp(z, "]]>", 3)) z++;
            p = z + 3;
            continue;
        }
        if (p + 1 < end && p[1] == '/') {
            const char* s = p + 2, *q = s;
            while (q < end && *q != '>' && !isspace((unsigned char)*q)) q++;
            if (local_is(s, q, name)) return p;
        }
        p++;
    }
    return NULL;
}

static bool x_attr(const char* t, const char* gt, const char* name, char* out, size_t cap) {
    out[0] = 0;
    size_t n = strlen(name);
    for (const char* p = t; p + n + 2 < gt; p++) {
        if (!isspace((unsigned char)p[0]) || strncasecmp(p + 1, name, n)) continue;
        const char* q = p + 1 + n;
        while (q < gt && *q == ' ') q++;
        if (*q != '=') continue;
        q++;
        while (q < gt && *q == ' ') q++;
        char quote = *q;
        const char* s, *e;
        if (quote == '"' || quote == '\'') {
            s = q + 1;
            e = memchr(s, quote, (size_t)(gt - s));
            if (!e) return false;
        } else {
            s = q;
            e = s;
            while (e < gt && !isspace((unsigned char)*e) && *e != '/') e++;
        }
        aj_sbuf_t b = {0};
        aj_xml_unescape(s, e, &b);
        aj_utf8_copy(out, cap, b.p ? b.p : "", b.len);
        aj_sb_free(&b);
        return true;
    }
    return false;
}

// 元素文本：解实体，去掉里面的标签，空白折叠。/ Element text: entities decoded, inner tags dropped, blanks collapsed.
static void flat_text(const char* s, const char* e, char* out, size_t cap) {
    aj_sbuf_t raw = {0};
    aj_xml_unescape(s, e, &raw);
    size_t o = 0;
    bool space = false;
    const char* p = raw.p ? raw.p : "";
    const char* pe = p + raw.len;
    char* tmp = malloc(cap);
    if (!tmp) { aj_sb_free(&raw); out[0] = 0; return; }
    while (p < pe && o + 1 < cap) {
        if (*p == '<') {
            const char* g = memchr(p, '>', (size_t)(pe - p));
            p = g ? g + 1 : pe;
            continue;
        }
        if (*p == '&') {
            unsigned cp;
            const char* n = entity(p, pe, &cp);
            if (n) {
                aj_sbuf_t one = {0};
                put_cp(&one, cp);
                if (cp == ' ' || cp == '\n') space = o > 0;
                else if (one.len && o + one.len + 1 < cap) {
                    if (space) { tmp[o++] = ' '; space = false; }
                    memcpy(tmp + o, one.p, one.len);
                    o += one.len;
                }
                aj_sb_free(&one);
                p = n;
                continue;
            }
        }
        if (isspace((unsigned char)*p)) { space = o > 0; p++; continue; }
        if (space) { tmp[o++] = ' '; space = false; if (o + 1 >= cap) break; }
        tmp[o++] = *p++;
    }
    aj_utf8_copy(out, cap, tmp, o);
    free(tmp);
    aj_sb_free(&raw);
}

static bool child(const char* s, const char* e, const char* name, const char** in, const char** in_end, const char** tag_gt) {
    const char* gt;
    const char* t = x_open(s, e, name, &gt);
    if (!t) return false;
    if (tag_gt) *tag_gt = gt;
    if (gt[-1] == '/') { *in = *in_end = gt; return true; }
    const char* c = x_close(gt + 1, e, name);
    *in = gt + 1;
    *in_end = c ? c : e;
    return true;
}

static bool child_text(const char* s, const char* e, const char* name, char* out, size_t cap) {
    const char* a, *b;
    out[0] = 0;
    if (!child(s, e, name, &a, &b, NULL)) return false;
    flat_text(a, b, out, cap);
    return true;
}

int aj_rss_parse(const char* xml, size_t len, const char* base, char* feed_title, size_t tcap, aj_rss_cb_t cb, void* user) {
    const char* end = xml + len;
    const char* root_gt;
    const bool atom = x_open(xml, end, "feed", &root_gt) && !x_open(xml, end, "rss", NULL);
    if (!atom && !x_open(xml, end, "rss", NULL) && !x_open(xml, end, "RDF", NULL) && !x_open(xml, end, "channel", NULL)) return -1;
    const char* item_name = atom ? "entry" : "item";
    const char* first = x_open(xml, end, item_name, NULL);
    if (feed_title && tcap) child_text(xml, first ? first : end, "title", feed_title, tcap);
    aj_rss_item_t* it = malloc(sizeof(*it));
    char* tmp = malloc(400);
    if (!it || !tmp) { free(it); free(tmp); return 0; }
    int count = 0;
    for (const char* p = first, *gt; p && (p = x_open(p, end, item_name, &gt));) {
        const char* close = x_close(gt, end, item_name);
        const char* ie = close ? close : end;
        const char* is = gt + 1;
        memset(it, 0, sizeof(*it));
        child_text(is, ie, "title", it->title, sizeof(it->title));
        // 链接：Atom 用 href（rel 为空或 alternate），RSS 用文本。/ Link: Atom href (rel empty/alternate), RSS text.
        for (const char* l = is, *lgt; (l = x_open(l, ie, "link", &lgt)); l = lgt) {
            char rel[24];
            if (x_attr(l, lgt, "href", tmp, 400) && tmp[0]) {
                x_attr(l, lgt, "rel", rel, sizeof(rel));
                if (!rel[0] || !strcasecmp(rel, "alternate")) { aj_url_join(base, tmp, it->link, sizeof(it->link)); break; }
                continue;
            }
            if (lgt[-1] != '/') {
                const char* c = x_close(lgt + 1, ie, "link");
                flat_text(lgt + 1, c ? c : ie, tmp, 400);
                if (tmp[0]) { aj_url_join(base, tmp, it->link, sizeof(it->link)); break; }
            }
        }
        if (!child_text(is, ie, "guid", tmp, 400) || !tmp[0]) child_text(is, ie, "id", tmp, 400);
        it->id = aj_fnv1a(tmp[0] ? tmp : it->link[0] ? it->link : it->title);
        const char* a, *b;
        if (child(is, ie, "author", &a, &b, NULL)) {
            if (!child_text(a, b, "name", it->author, sizeof(it->author)) || !it->author[0]) flat_text(a, b, it->author, sizeof(it->author));
        }
        if (!it->author[0]) child_text(is, ie, "creator", it->author, sizeof(it->author));
        static const char* const dates[] = { "pubDate", "published", "updated", "date", "issued" };
        for (size_t i = 0; i < 5 && !it->when; i++) if (child_text(is, ie, dates[i], tmp, 64)) it->when = aj_parse_date(tmp);
        // 正文：content:encoded / Atom content 优先（跳过 media:content 这类空标签）。
        // Body: content:encoded / Atom content first (skipping empty tags such as media:content).
        static const char* const bodies[] = { "encoded", "content", "description", "summary" };
        for (size_t i = 0; i < 4 && !it->body; i++) {
            const char* from = is;
            const char* tg;
            while (child(from, ie, bodies[i], &a, &b, &tg)) {
                if (b > a) { it->body = a; it->body_end = b; break; }
                from = tg + 1;
            }
        }
        if (!it->body) it->body = it->body_end = is;
        count++;
        if (cb && !cb(it, user)) break;
        p = ie;
    }
    free(it);
    free(tmp);
    return count;
}

/* ============================================================================================
 * HTML
 * ========================================================================================== */

typedef struct {
    const char* lt;   ///< '<'
    const char* gt;   ///< '>'
    char name[12];    ///< 小写，截断 / lower-case, truncated
    bool close, self;
} tag_t;

// p 指向 '<'。是标签就填 t 并返回 true（注释 / 声明按 name="!" 返回）。/ p at '<'; fill t for a tag.
static bool read_tag(const char* p, const char* end, tag_t* t) {
    memset(t, 0, sizeof(*t));
    t->lt = p;
    const char* q = p + 1;
    if (q >= end) return false;
    if (end - p >= 4 && !memcmp(p, "<!--", 4)) {
        const char* z = p + 4;
        while (z + 2 < end && memcmp(z, "-->", 3)) z++;
        t->gt = z + 2 < end ? z + 2 : end - 1;
        t->name[0] = '!';
        return true;
    }
    if (*q == '!' || *q == '?') {
        const char* g = memchr(q, '>', (size_t)(end - q));
        t->gt = g ? g : end - 1;
        t->name[0] = '!';
        return true;
    }
    if (*q == '/') { t->close = true; q++; }
    if (q >= end || !isalpha((unsigned char)*q)) return false;
    size_t n = 0;
    while (q < end && (isalnum((unsigned char)*q) || *q == '-' || *q == ':')) {
        if (n + 1 < sizeof(t->name)) t->name[n++] = (char)tolower((unsigned char)*q);
        q++;
    }
    t->name[n] = 0;
    // 找 '>'，跳过引号里的。/ Find '>' outside quotes.
    char quote = 0;
    while (q < end) {
        if (quote) { if (*q == quote) quote = 0; }
        else if (*q == '"' || *q == '\'') quote = *q;
        else if (*q == '>') break;
        q++;
    }
    if (q >= end) return false;
    t->gt = q;
    t->self = q[-1] == '/';
    return true;
}

static bool tag_attr(const tag_t* t, const char* name, char* out, size_t cap) {
    return x_attr(t->lt, t->gt, name, out, cap);
}

static bool name_in(const char* name, const char* const* set) {
    for (; *set; set++) if (!strcmp(name, *set)) return true;
    return false;
}

static const char* const k_skip[] = { "script", "style", "noscript", "template", "svg", "math", "iframe", "object",
                                      "select", "textarea", "button", "head", "title", "canvas", "video", "audio", NULL };
static const char* const k_skip_strict[] = { "nav", "footer", "aside", "form", "menu", NULL };
static const char* const k_block[] = { "p", "div", "br", "h1", "h2", "h3", "h4", "h5", "h6", "li", "blockquote", "pre",
                                       "tr", "td", "th", "section", "article", "figure", "figcaption", "dd", "dt", "hr",
                                       "table", "ul", "ol", "dl", "main", "header", "footer", "caption", "address",
                                       "center", "body", NULL };

// 跳到 </name> 之后。/ Jump past the matching </name>.
static const char* skip_element(const char* from, const char* end, const char* name) {
    size_t n = strlen(name);
    for (const char* p = from; p && p < end && (p = memchr(p, '<', (size_t)(end - p))); p++) {
        if (p + 2 + n <= end && p[1] == '/' && !strncasecmp(p + 2, name, n)) {
            const char* g = memchr(p, '>', (size_t)(end - p));
            return g ? g + 1 : end;
        }
    }
    return end;
}

typedef struct {
    aj_sbuf_t* out;
    aj_sbuf_t para;
    const char* base;
    char type;
    int pre, quote;
    int images, max_images;
    bool space;
    size_t text;
} walk_t;

static void flush(walk_t* w) {
    aj_sbuf_t* p = &w->para;
    size_t n = p->len;
    while (n && p->p[n - 1] == ' ') n--;
    size_t s = 0;
    while (s < n && p->p[s] == ' ') s++;
    if (n > s) {
        char t = w->pre ? 'C' : w->quote ? 'Q' : w->type;
        aj_sb_put(w->out, &t, 1);
        aj_sb_put(w->out, p->p + s, n - s);
        aj_sb_put(w->out, "\n", 1);
        w->text += n - s;
    }
    p->len = 0;
    if (p->p) p->p[0] = 0;
    w->space = false;
    w->type = 'P';
}

static void text_run(walk_t* w, const char* s, const char* e) {
    while (s < e) {
        unsigned char c = (unsigned char)*s;
        if (c == '&') {
            unsigned cp;
            const char* n = entity(s, e, &cp);
            if (n) {
                if (cp == ' ' && !w->pre) w->space = w->para.len > 0;
                else if (cp != 0x200C && cp != 0x200D && cp != 0xAD) {
                    if (w->space) { aj_sb_put(&w->para, " ", 1); w->space = false; }
                    put_cp(&w->para, cp);
                }
                s = n;
                continue;
            }
        }
        if (w->pre && c == '\n') { flush(w); s++; continue; }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
            if (w->pre && c != '\r') aj_sb_put(&w->para, " ", 1);
            else w->space = w->para.len > 0;
            s++;
            continue;
        }
        // 全角空格（U+3000）也当空白。/ The ideographic space counts as blank.
        if (!w->pre && c == 0xE3 && e - s >= 3 && (unsigned char)s[1] == 0x80 && (unsigned char)s[2] == 0x80) {
            w->space = w->para.len > 0;
            s += 3;
            continue;
        }
        if (c < 0x20) { s++; continue; }
        if (w->space) { aj_sb_put(&w->para, " ", 1); w->space = false; }
        const char* run = s;
        while (s < e && *s != '&' && (unsigned char)*s > ' ' && *s != '<' &&
               !((unsigned char)*s == 0xE3 && e - s >= 3 && (unsigned char)s[1] == 0x80 && (unsigned char)s[2] == 0x80)) s++;
        if (s == run) s++;
        aj_sb_put(&w->para, run, (size_t)(s - run));
    }
}

static void image(walk_t* w, const tag_t* t) {
    if (w->images >= w->max_images) return;
    char* src = malloc(400);
    char* abs = malloc(400);
    if (!src || !abs) { free(src); free(abs); return; }
    static const char* const keys[] = { "data-original", "data-src", "data-actualsrc", "data-lazy-src", "src" };
    src[0] = 0;
    for (size_t i = 0; i < 5 && !src[0]; i++) tag_attr(t, keys[i], src, 400);
    char wv[16];
    bool tiny = (tag_attr(t, "width", wv, sizeof(wv)) && atoi(wv) > 0 && atoi(wv) < 8) ||
                (tag_attr(t, "height", wv, sizeof(wv)) && atoi(wv) > 0 && atoi(wv) < 8);
    if (src[0] && !tiny && strncmp(src, "data:", 5)) {
        aj_url_join(w->base, src, abs, 400);
        if (!strncmp(abs, "http", 4) && !strchr(abs, '\n')) {
            flush(w);
            aj_sb_put(w->out, "I", 1);
            aj_sb_str(w->out, abs);
            aj_sb_put(w->out, "\n", 1);
            w->images++;
        }
    }
    free(src);
    free(abs);
}

static void walk(const char* s, const char* e, const char* base, aj_sbuf_t* out, int max_images, bool strict, size_t* text) {
    walk_t w = { .out = out, .base = base, .type = 'P', .max_images = max_images };
    w.para.limit = 64 * 1024;
    const char* p = s;
    while (p < e) {
        const char* lt = memchr(p, '<', (size_t)(e - p));
        if (!lt) lt = e;
        if (lt > p) text_run(&w, p, lt);
        if (lt >= e) break;
        tag_t t;
        if (!read_tag(lt, e, &t)) { text_run(&w, lt, lt + 1); p = lt + 1; continue; }
        p = t.gt + 1;
        if (t.name[0] == '!') {
            if (e - lt >= 9 && !memcmp(lt, "<![CDATA[", 9)) {
                const char* z = lt + 9;
                while (z + 2 < e && memcmp(z, "]]>", 3)) z++;
                text_run(&w, lt + 9, z);
                p = z + 2 < e ? z + 3 : e;
            }
            continue;
        }
        if (!t.close && !t.self && (name_in(t.name, k_skip) || (strict && name_in(t.name, k_skip_strict)))) {
            p = skip_element(p, e, t.name);
            continue;
        }
        if (!strcmp(t.name, "img") && !t.close) { image(&w, &t); continue; }
        if (!name_in(t.name, k_block)) continue;
        flush(&w);
        if (!strcmp(t.name, "pre")) { w.pre += t.close ? (w.pre > 0 ? -1 : 0) : 1; continue; }
        if (!strcmp(t.name, "blockquote")) { w.quote += t.close ? (w.quote > 0 ? -1 : 0) : 1; continue; }
        if (t.close) continue;
        if (t.name[0] == 'h' && t.name[1] >= '1' && t.name[1] <= '6' && !t.name[2]) w.type = 'H';
        else if (!strcmp(t.name, "li") || !strcmp(t.name, "dt")) w.type = 'L';
    }
    flush(&w);
    aj_sb_free(&w.para);
    if (text) *text += w.text;
}

size_t aj_html_blocks(const char* html, size_t len, const char* base, aj_sbuf_t* out, int max_images) {
    size_t text = 0;
    walk(html, html + len, base, out, max_images, false, &text);
    return text;
}

size_t aj_blocks_text_len(const char* blocks, size_t len) {
    size_t n = 0;
    for (const char* p = blocks, *e = blocks + len; p < e;) {
        const char* nl = memchr(p, '\n', (size_t)(e - p));
        if (!nl) nl = e;
        if (*p != 'I' && nl > p) n += (size_t)(nl - p - 1);
        p = nl + 1;
    }
    return n;
}

/* ---- 正文提取 / Content extraction ---- */

#define NODE_MAX 6000
#define STACK_MAX 200

typedef struct {
    uint32_t start, end;
    int32_t parent;
    float score;
    uint32_t text, link, loose;
    uint16_t loose_commas;
    int8_t weight;
    bool scored;
} node_t;

static const char* const k_container[] = { "div", "article", "section", "main", "td", "body", "blockquote", "center", NULL };

static int class_weight(const tag_t* t) {
    static const char* const pos[] = { "article", "content", "entry", "main", "post", "text", "story", "body", "blog",
                                       "detail", "rich_media", "markdown", "prose", NULL };
    static const char* const neg[] = { "comment", "footer", "sidebar", "side", "nav", "menu", "share", "related",
                                       "recommend", "advert", "banner", "promo", "header", "meta", "breadcrumb",
                                       "widget", "social", "subscribe", "copyright", "login", "hot", "rank", NULL };
    char v[160];
    int w = 0;
    for (int k = 0; k < 2; k++) {
        if (!tag_attr(t, k ? "id" : "class", v, sizeof(v)) || !v[0]) continue;
        for (char* c = v; *c; c++) *c = (char)tolower((unsigned char)*c);
        for (int i = 0; neg[i]; i++) if (strstr(v, neg[i])) { w -= 25; break; }
        for (int i = 0; pos[i]; i++) if (strstr(v, pos[i])) { w += 25; break; }
    }
    return w;
}

static unsigned commas(const char* s, const char* e) {
    unsigned n = 0;
    for (const char* p = s; p < e; p++) {
        if (*p == ',') n++;
        // “，”EF BC 8C 与“。”E3 80 82 / Full-width comma and full stop.
        else if ((unsigned char)*p == 0xEF && e - p >= 3 && (unsigned char)p[1] == 0xBC && (unsigned char)p[2] == 0x8C) n++;
        else if ((unsigned char)*p == 0xE3 && e - p >= 3 && (unsigned char)p[1] == 0x80 && (unsigned char)p[2] == 0x82) n++;
    }
    return n;
}

static unsigned visible(const char* s, const char* e) {
    unsigned n = 0;
    for (const char* p = s; p < e; p++) if (!isspace((unsigned char)*p)) n++;
    return n;
}

typedef struct {
    node_t* nodes;
    int count;
    int stack[STACK_MAX];
    int depth;
    // 当前段落 / Current paragraph
    bool in_p;
    uint32_t p_text;
    unsigned p_commas;
    int a_depth;
} score_t;

static int top(const score_t* s) { return s->depth ? s->stack[s->depth - 1] : -1; }

static void add_score(score_t* s, int node, float v) {
    if (node < 0) return;
    s->nodes[node].score += v;
    s->nodes[node].scored = true;
    int parent = s->nodes[node].parent;
    if (parent >= 0) { s->nodes[parent].score += v / 2; s->nodes[parent].scored = true; }
}

static float para_score(uint32_t text, unsigned c) {
    float len = (float)text / 150.0f;  // 约 50 个汉字 / about 50 CJK characters
    return 1.0f + (float)c + (len > 3 ? 3 : len);
}

static void end_p(score_t* s) {
    if (!s->in_p) return;
    s->in_p = false;
    if (s->p_text >= 40) add_score(s, top(s), para_score(s->p_text, s->p_commas));
}

static void close_node(score_t* s, uint32_t at) {
    int i = top(s);
    if (i < 0) return;
    node_t* n = &s->nodes[i];
    n->end = at;
    if (n->loose >= 120) {
        // 直接放字的容器（br 分段的老网页）自己算一段。/ A container holding loose text (br-split pages) scores itself.
        float v = para_score(n->loose, n->loose_commas);
        n->score += v;
        n->scored = true;
        if (n->parent >= 0) { s->nodes[n->parent].score += v / 2; s->nodes[n->parent].scored = true; }
    }
    if (n->parent >= 0) { s->nodes[n->parent].text += n->text; s->nodes[n->parent].link += n->link; }
    s->depth--;
}

static void count_text(score_t* s, const char* a, const char* b) {
    unsigned v = visible(a, b);
    if (!v) return;
    int t = top(s);
    if (t < 0) return;
    node_t* n = &s->nodes[t];
    n->text += v;
    if (s->a_depth > 0) n->link += v;
    if (s->in_p) { s->p_text += v; s->p_commas += commas(a, b); }
    else if (s->a_depth == 0) { n->loose += v; n->loose_commas = (uint16_t)(n->loose_commas + commas(a, b)); }
}

static void page_title(const char* html, const char* end, char* title, size_t cap) {
    title[0] = 0;
    const char* limit = end - html > 256 * 1024 ? html + 256 * 1024 : end;
    char* v = malloc(cap > 64 ? cap : 64);
    if (!v) return;
    for (const char* p = html; p < limit && (p = memchr(p, '<', (size_t)(limit - p)));) {
        tag_t t;
        if (!read_tag(p, limit, &t)) { p++; continue; }
        p = t.gt + 1;
        if (t.close) { if (!strcmp(t.name, "head")) break; continue; }
        if (!strcmp(t.name, "meta") && tag_attr(&t, "property", v, cap) && !strcasecmp(v, "og:title") &&
            tag_attr(&t, "content", v, cap) && v[0]) {
            flat_text(v, v + strlen(v), title, cap);
            break;
        }
        if (!strcmp(t.name, "title") && !title[0]) {
            const char* c = x_close(p, limit, "title");
            flat_text(p, c ? c : p, title, cap);
        }
    }
    free(v);
    // 去掉“ - 站点名”尾巴（尾巴比正文短才去）。/ Drop a " - Site" tail when it is the shorter part.
    static const char* const seps[] = { " - ", " | ", " _ ", "_", " — ", NULL };
    for (int i = 0; seps[i]; i++) {
        char* cut = strstr(title, seps[i]);
        char* last = cut;
        while (cut) { last = cut; cut = strstr(cut + 1, seps[i]); }
        if (last && strlen(last) <= (size_t)(last - title) && last - title >= 6) { *last = 0; break; }
    }
}

bool aj_extract_article(const char* html, size_t len, const char* base, aj_sbuf_t* out, char* title, size_t tcap,
                        int max_images) {
    const char* end = html + len;
    if (title && tcap) page_title(html, end, title, tcap);
    score_t* s = calloc(1, sizeof(*s));
    if (!s) return false;
    s->nodes = malloc(sizeof(node_t) * NODE_MAX);
    if (!s->nodes) { free(s); return false; }
    const char* p = html;
    while (p < end) {
        const char* lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) lt = end;
        if (lt > p) count_text(s, p, lt);
        if (lt >= end) break;
        tag_t t;
        if (!read_tag(lt, end, &t)) { p = lt + 1; continue; }
        p = t.gt + 1;
        if (t.name[0] == '!') continue;
        if (!t.close && !t.self && (name_in(t.name, k_skip) || name_in(t.name, k_skip_strict))) {
            p = skip_element(p, end, t.name);
            continue;
        }
        if (!strcmp(t.name, "a")) { s->a_depth += t.close ? (s->a_depth > 0 ? -1 : 0) : (t.self ? 0 : 1); continue; }
        const bool cont = name_in(t.name, k_container);
        const bool para = !strcmp(t.name, "p") || !strcmp(t.name, "pre");
        if (para || cont || name_in(t.name, k_block)) {
            if (!(t.close && para) && strcmp(t.name, "br")) end_p(s);
            if (para) {
                if (t.close) end_p(s);
                else { s->in_p = true; s->p_text = 0; s->p_commas = 0; }
            }
        }
        if (!cont || t.self) continue;
        if (!t.close) {
            if (s->count >= NODE_MAX || s->depth >= STACK_MAX) continue;
            node_t* n = &s->nodes[s->count];
            memset(n, 0, sizeof(*n));
            n->start = (uint32_t)(t.lt - html);
            n->end = (uint32_t)len;
            n->parent = top(s);
            int w = class_weight(&t);
            if (!strcmp(t.name, "article") || !strcmp(t.name, "main")) w += 10;
            else if (!strcmp(t.name, "div")) w += 5;
            else if (!strcmp(t.name, "td") || !strcmp(t.name, "blockquote")) w += 3;
            else if (!strcmp(t.name, "body")) w -= 10;
            n->weight = (int8_t)(w > 100 ? 100 : w < -100 ? -100 : w);
            s->stack[s->depth++] = s->count++;
        } else {
            // 关到最近的同名容器；对不上就忽略。/ Close up to the nearest matching container; ignore strays.
            int k = s->depth - 1;
            while (k >= 0) {
                const node_t* n = &s->nodes[s->stack[k]];
                tag_t ot;
                if (read_tag(html + n->start, end, &ot) && !strcmp(ot.name, t.name)) break;
                k--;
            }
            if (k < 0) continue;
            while (s->depth > k) close_node(s, (uint32_t)(p - html));
        }
    }
    end_p(s);
    while (s->depth) close_node(s, (uint32_t)len);
    int best = -1;
    float best_score = 0;
    for (int i = 0; i < s->count; i++) {
        node_t* n = &s->nodes[i];
        if (!n->scored || n->text < 200) continue;
        float ld = n->text ? (float)n->link / (float)n->text : 0;
        float v = (n->score + n->weight) * (1.0f - ld);
        if (v > best_score) { best_score = v; best = i; }
    }
    bool ok = false;
    if (best >= 0) {
        node_t b = s->nodes[best];
        // 正文被拆在几个兄弟容器里：父容器字多且链接少就用父容器。
        // The article split across sibling containers: take the parent when it adds text with few links.
        // 最多往上两层（维基百科手机版把每节包成 <section>）。/ Up to two levels (mobile Wikipedia wraps each section).
        for (int up = 0; up < 2 && b.parent >= 0; up++) {
            const node_t* pn = &s->nodes[b.parent];
            float bld = b.text ? (float)b.link / (float)b.text : 0;
            float pld = pn->text ? (float)pn->link / (float)pn->text : 1;
            float lim = bld + 0.1f > 0.25f ? bld + 0.1f : 0.25f;
            if (pn->text * 2 < b.text * 3 || pld > lim || pn->score + pn->weight < best_score * 0.3f) break;
            b = *pn;
        }
        size_t before = out->len;
        size_t text = 0;
        walk(html + b.start, html + b.end, base, out, max_images, true, &text);
        ok = text >= 120;
        if (!ok) { out->len = before; if (out->p) out->p[before] = 0; }
    }
    free(s->nodes);
    free(s);
    return ok;
}

/* ---- 输出 / Output ---- */

void aj_blocks_xhtml(const char* blocks, size_t len, aj_sbuf_t* out, aj_img_map_t img, void* user) {
    bool in_pre = false;
    for (const char* p = blocks, *e = blocks + len; p < e;) {
        const char* nl = memchr(p, '\n', (size_t)(e - p));
        if (!nl) nl = e;
        char t = *p;
        const char* s = p + 1;
        size_t n = nl > s ? (size_t)(nl - s) : 0;
        if (in_pre && t != 'C') { aj_sb_str(out, "</pre>\n"); in_pre = false; }
        switch (t) {
            case 'H': aj_sb_str(out, "<h3>"); aj_sb_xml(out, s, n); aj_sb_str(out, "</h3>\n"); break;
            case 'Q': aj_sb_str(out, "<blockquote><p>"); aj_sb_xml(out, s, n); aj_sb_str(out, "</p></blockquote>\n"); break;
            case 'L': aj_sb_str(out, "<p>· "); aj_sb_xml(out, s, n); aj_sb_str(out, "</p>\n"); break;
            case 'C':
                if (!in_pre) { aj_sb_str(out, "<pre>"); in_pre = true; }
                else aj_sb_str(out, "\n");
                aj_sb_xml(out, s, n);
                break;
            case 'I': {
                char url[400];
                aj_utf8_copy(url, sizeof(url), s, n);
                const char* href = img ? img(url, user) : NULL;
                if (href) { aj_sb_str(out, "<div class=\"img\"><img src=\""); aj_sb_xml(out, href, strlen(href)); aj_sb_str(out, "\" alt=\"\"/></div>\n"); }
                break;
            }
            default: if (n) { aj_sb_str(out, "<p>"); aj_sb_xml(out, s, n); aj_sb_str(out, "</p>\n"); } break;
        }
        p = nl + 1;
    }
    if (in_pre) aj_sb_str(out, "</pre>\n");
}

void aj_blocks_text(const char* blocks, size_t len, aj_sbuf_t* out) {
    char prev = 0;
    for (const char* p = blocks, *e = blocks + len; p < e;) {
        const char* nl = memchr(p, '\n', (size_t)(e - p));
        if (!nl) nl = e;
        char t = *p;
        const char* s = p + 1;
        size_t n = nl > s ? (size_t)(nl - s) : 0;
        if (t != 'I' && n) {
            if (prev && !(prev == 'C' && t == 'C')) aj_sb_str(out, "\n");
            if (t == 'L') aj_sb_str(out, "· ");
            else if (t == 'P' || t == 'Q') aj_sb_str(out, "　　");
            aj_sb_put(out, s, n);
            aj_sb_str(out, "\n");
            prev = t;
        }
        p = nl + 1;
    }
}
