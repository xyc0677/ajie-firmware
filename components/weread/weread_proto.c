/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-FileCopyrightText: 2026 CrossMux / CrossPoint Reader contributors (WeReadWebApi)
 * SPDX-License-Identifier: MIT
 *
 * 微信读书协议纯函数。签名、_e()、交换还原、base64url、appId 与请求体格式逐行移植自
 * CrossMux WeReadProtocol.cpp / WeReadClient.cpp（MIT，见 LICENSE-CrossMux-MIT.txt）；
 * XHTML 清洗参照 WeReadXhtmlCodec.cpp 改写为内存版，并补上标签配平。
 *
 * Pure WeRead protocol helpers. Signing, _e(), swap restore, base64url, appId and request-body
 * layout are ported line by line from CrossMux WeReadProtocol.cpp / WeReadClient.cpp (MIT, see
 * LICENSE-CrossMux-MIT.txt); the XHTML sanitiser follows WeReadXhtmlCodec.cpp, rewritten in memory
 * with tag balancing added.
 */
#include "weread_proto.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

// ============================================================================================
// 内存：设备上优先 PSRAM。/ Memory: prefer PSRAM on the device.
// ============================================================================================
void* wr_malloc(size_t n) {
#ifdef ESP_PLATFORM
    void* p = heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n ? n : 1);
#else
    return malloc(n ? n : 1);
#endif
}

void* wr_realloc(void* p, size_t n) {
#ifdef ESP_PLATFORM
    void* q = heap_caps_realloc(p, n ? n : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return q ? q : realloc(p, n ? n : 1);
#else
    return realloc(p, n ? n : 1);
#endif
}

// ============================================================================================
// MD5（RFC 1321）/ MD5 (RFC 1321)
// ============================================================================================
typedef struct {
    uint32_t h[4];
    uint64_t len;
    uint8_t buf[64];
    size_t n;
} md5_ctx_t;

static const uint32_t MD5_K[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
};
static const uint8_t MD5_R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                  5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

static uint32_t rol32(uint32_t x, unsigned c) { return (x << c) | (x >> (32 - c)); }

static void md5_block(md5_ctx_t* c, const uint8_t* p) {
    uint32_t m[16];
    for (int i = 0; i < 16; ++i)
        m[i] = (uint32_t)p[i * 4] | ((uint32_t)p[i * 4 + 1] << 8) | ((uint32_t)p[i * 4 + 2] << 16) |
               ((uint32_t)p[i * 4 + 3] << 24);
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    for (int i = 0; i < 64; ++i) {
        uint32_t f;
        int g;
        if (i < 16) {
            f = (b & cc) | (~b & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | (~d & cc);
            g = (5 * i + 1) & 15;
        } else if (i < 48) {
            f = b ^ cc ^ d;
            g = (3 * i + 5) & 15;
        } else {
            f = cc ^ (b | ~d);
            g = (7 * i) & 15;
        }
        uint32_t t = d;
        d = cc;
        cc = b;
        b = b + rol32(a + f + MD5_K[i] + m[g], MD5_R[i]);
        a = t;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += cc;
    c->h[3] += d;
}

static void md5_update(md5_ctx_t* c, const uint8_t* p, size_t len) {
    c->len += len;
    while (len) {
        size_t take = 64 - c->n < len ? 64 - c->n : len;
        memcpy(c->buf + c->n, p, take);
        c->n += take;
        p += take;
        len -= take;
        if (c->n == 64) {
            md5_block(c, c->buf);
            c->n = 0;
        }
    }
}

void wr_md5_hex(const void* data, size_t len, char out[33]) {
    md5_ctx_t c = {{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476}, 0, {0}, 0};
    md5_update(&c, (const uint8_t*)data, len);
    uint64_t bits = c.len * 8;
    uint8_t pad = 0x80, zero = 0;
    md5_update(&c, &pad, 1);
    while (c.n != 56) md5_update(&c, &zero, 1);
    uint8_t lenb[8];
    for (int i = 0; i < 8; ++i) lenb[i] = (uint8_t)(bits >> (8 * i));
    md5_update(&c, lenb, 8);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) {
        uint8_t v = (uint8_t)(c.h[i / 4] >> (8 * (i % 4)));
        out[i * 2] = hex[v >> 4];
        out[i * 2 + 1] = hex[v & 15];
    }
    out[32] = 0;
}

// ============================================================================================
// SHA-256（FIPS 180-4）/ SHA-256 (FIPS 180-4)
// ============================================================================================
static const uint32_t SHA_K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    size_t n;
} sha_ctx_t;

static uint32_t ror32(uint32_t x, unsigned c) { return (x >> c) | (x << (32 - c)); }

static void sha_block(sha_ctx_t* c, const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) | ((uint32_t)p[i * 4 + 2] << 8) |
               (uint32_t)p[i * 4 + 3];
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4], f = c->h[5], g = c->h[6],
             h = c->h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + SHA_K[i] + w[i];
        uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t mj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + mj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = cc;
        cc = b;
        b = a;
        a = t1 + t2;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += cc;
    c->h[3] += d;
    c->h[4] += e;
    c->h[5] += f;
    c->h[6] += g;
    c->h[7] += h;
}

static void sha_update(sha_ctx_t* c, const uint8_t* p, size_t len) {
    c->len += len;
    while (len) {
        size_t take = 64 - c->n < len ? 64 - c->n : len;
        memcpy(c->buf + c->n, p, take);
        c->n += take;
        p += take;
        len -= take;
        if (c->n == 64) {
            sha_block(c, c->buf);
            c->n = 0;
        }
    }
}

void wr_sha256_hex(const void* data, size_t len, char out[65]) {
    sha_ctx_t c = {{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19},
                   0,
                   {0},
                   0};
    sha_update(&c, (const uint8_t*)data, len);
    uint64_t bits = c.len * 8;
    uint8_t pad = 0x80, zero = 0;
    sha_update(&c, &pad, 1);
    while (c.n != 56) sha_update(&c, &zero, 1);
    uint8_t lenb[8];
    for (int i = 0; i < 8; ++i) lenb[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_update(&c, lenb, 8);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        uint8_t v = (uint8_t)(c.h[i / 4] >> (24 - 8 * (i % 4)));
        out[i * 2] = hex[v >> 4];
        out[i * 2 + 1] = hex[v & 15];
    }
    out[64] = 0;
}

// ============================================================================================
// CRC32 / FNV-1a
// ============================================================================================
uint32_t wr_crc32(uint32_t crc, const void* data, size_t len) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320U & (0U - (c & 1U)));
            table[i] = c;
        }
        ready = true;
    }
    const uint8_t* p = (const uint8_t*)data;
    crc = ~crc;
    while (len--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

uint32_t wr_fnv1a(const char* s) {
    uint32_t h = 2166136261U;
    for (; s && *s; ++s) h = (h ^ (uint8_t)*s) * 16777619U;
    return h;
}

// ============================================================================================
// 有界追加（与 CrossMux append 语义相同：总要留 NUL 位）
// Bounded append (same semantics as CrossMux append: always keep room for NUL)
// ============================================================================================
typedef struct {
    char* p;
    size_t cap, pos;
    bool ok;
} sbuf_t;

static void sb_init(sbuf_t* b, char* p, size_t cap) {
    b->p = p;
    b->cap = cap;
    b->pos = 0;
    b->ok = p && cap;
    if (b->ok) p[0] = 0;
}
static void sb_add(sbuf_t* b, const char* v, size_t len) {
    if (!b->ok || !v || b->pos + len >= b->cap) {
        b->ok = false;
        return;
    }
    memcpy(b->p + b->pos, v, len);
    b->pos += len;
    b->p[b->pos] = 0;
}
static void sb_str(sbuf_t* b, const char* v) { sb_add(b, v, v ? strlen(v) : 0); if (!v) b->ok = false; }
static void sb_u64(sbuf_t* b, uint64_t v) {
    char t[24];
    int n = snprintf(t, sizeof(t), "%llu", (unsigned long long)v);
    sb_add(b, t, (size_t)n);
}

// ============================================================================================
// _e() / s 签名 / URL 编码 / appId
// _e() / s signature / URL encoding / appId
// ============================================================================================
bool wr_encode_id(const char* value, char* out, size_t cap) {
    if (!value || !value[0] || !out || cap < 24) return false;
    const size_t n = strlen(value);
    char first[33];
    wr_md5_hex(value, n, first);
    sbuf_t b;
    sb_init(&b, out, cap);
    sb_add(&b, first, 3);
    bool numeric = true;
    for (size_t i = 0; i < n; ++i)
        if (value[i] < '0' || value[i] > '9') {
            numeric = false;
            break;
        }
    char c = numeric ? '3' : '4';
    sb_add(&b, &c, 1);
    sb_add(&b, "2", 1);
    sb_add(&b, first + 30, 2);
    if (numeric) {
        for (size_t off = 0; off < n; off += 9) {
            if (off) sb_add(&b, "g", 1);
            size_t cnt = n - off < 9 ? n - off : 9;
            uint32_t num = 0;
            for (size_t i = 0; i < cnt; ++i) num = num * 10 + (uint32_t)(value[off + i] - '0');
            char chunk[16], lenhex[16];
            int cl = snprintf(chunk, sizeof(chunk), "%x", (unsigned)num);
            snprintf(lenhex, sizeof(lenhex), "%02x", (unsigned)cl);
            sb_add(&b, lenhex, 2);
            sb_add(&b, chunk, (size_t)cl);
        }
    } else {
        // 与 CrossMux 一样：每字节 %x（不补零），总长写成两位十六进制（超过两位时截断）。
        // As in CrossMux: each byte as %x (no zero pad), total length as two hex digits (truncated).
        char enc[260];
        sbuf_t e;
        sb_init(&e, enc, sizeof(enc));
        for (size_t i = 0; i < n; ++i) {
            char bh[4];
            int bl = snprintf(bh, sizeof(bh), "%x", (unsigned)(uint8_t)value[i]);
            sb_add(&e, bh, (size_t)bl);
        }
        if (!e.ok) return false;
        char lenhex[16];
        snprintf(lenhex, sizeof(lenhex), "%02x", (unsigned)e.pos);
        sb_add(&b, lenhex, 2);
        sb_add(&b, enc, e.pos);
    }
    while (b.ok && b.pos < 20) {
        size_t cnt = 20 - b.pos < 32 ? 20 - b.pos : 32;
        sb_add(&b, first, cnt);
    }
    if (!b.ok) return false;
    char fin[33];
    wr_md5_hex(out, b.pos, fin);
    sb_add(&b, fin, 3);
    return b.ok;
}

bool wr_sign_query(const char* query, char* out, size_t cap) {
    if (!query || !out || cap < 9) return false;
    const size_t length = strlen(query);
    int64_t a = 0x15051505, b = a;
    size_t i = length;
    while (i > 1) {
        const uint8_t cur = (uint8_t)query[i - 1];
        const uint8_t prev = (uint8_t)query[i - 2];
        a = (a ^ ((int64_t)cur << ((length - i + 1) % 30))) & 0x7fffffff;
        b = (b ^ ((int64_t)prev << ((i - 1) % 30))) & 0x7fffffff;
        i -= 2;
    }
    int n = snprintf(out, cap, "%llx", (unsigned long long)(a + b));
    return n > 0 && (size_t)n < cap;
}

static bool unreserved(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
           c == '.' || c == '~';
}

bool wr_url_encode(const char* value, char* out, size_t cap) {
    if (!value || !out || !cap) return false;
    static const char hex[] = "0123456789ABCDEF";
    sbuf_t b;
    sb_init(&b, out, cap);
    for (const uint8_t* p = (const uint8_t*)value; *p; ++p) {
        if (unreserved(*p)) {
            sb_add(&b, (const char*)p, 1);
        } else {
            char e[3] = {'%', hex[*p >> 4], hex[*p & 15]};
            sb_add(&b, e, 3);
        }
    }
    return b.ok;
}

bool wr_make_app_id(const char* ua, char* out, size_t cap) {
    if (!ua || !out || !cap) return false;
    char prefix[13] = {0};
    size_t plen = 0;
    const char* cur = ua;
    while (*cur && plen < 12) {
        while (*cur == ' ') ++cur;
        const char* start = cur;
        while (*cur && *cur != ' ') ++cur;
        if (cur == start) break;
        prefix[plen++] = (char)('0' + ((cur - start) % 10));
    }
    uint32_t hash = 0;
    for (const uint8_t* p = (const uint8_t*)ua; *p; ++p) hash = (131U * hash + *p) & 0x7fffffffU;
    int n = snprintf(out, cap, "wb%.*sh%u", (int)plen, prefix, (unsigned)hash);
    return n > 0 && (size_t)n < cap;
}

bool wr_safe_token(const char* v) {
    if (!v || !v[0]) return false;
    for (const uint8_t* p = (const uint8_t*)v; *p; ++p)
        if (!isalnum(*p) && *p != '-' && *p != '_') return false;
    return true;
}

bool wr_reader_url(const char* book_id, const char* chapter_uid, char* out, size_t cap) {
    char eb[128], ec[128];
    if (!wr_encode_id(book_id, eb, sizeof(eb)) || !wr_encode_id(chapter_uid, ec, sizeof(ec))) return false;
    int n = snprintf(out, cap, "https://weread.qq.com/web/reader/%sk%s", eb, ec);
    return n > 0 && (size_t)n < cap;
}

bool wr_make_content_body(const char* book_id, const char* chapter_uid, const char* psvts, uint32_t ts, uint32_t rnd,
                          char* out, size_t cap) {
    if (ts == 0 || !wr_safe_token(psvts) || !out) return false;
    char eb[128], ec[128], tt[16], et[128];
    snprintf(tt, sizeof(tt), "%u", (unsigned)ts);
    if (!wr_encode_id(book_id, eb, sizeof(eb)) || !wr_encode_id(chapter_uid, ec, sizeof(ec)) ||
        !wr_encode_id(tt, et, sizeof(et)))
        return false;
    if (strcmp(et, psvts) == 0) {
        ++ts;
        snprintf(tt, sizeof(tt), "%u", (unsigned)ts);
        if (!wr_encode_id(tt, et, sizeof(et))) return false;
    }
    const uint32_t r = rnd * rnd;
    char eps[256];
    if (!wr_url_encode(psvts, eps, sizeof(eps))) return false;
    int ql = snprintf(out, cap, "b=%s&c=%s&ct=%u&pc=%s&prevChapter=false&ps=%s&r=%u&sc=1&st=0", eb, ec,
                      (unsigned)ts, et, eps, (unsigned)r);
    if (ql <= 0 || (size_t)ql >= cap) return false;
    char sig[24];
    if (!wr_sign_query(out, sig, sizeof(sig))) return false;
    int jl = snprintf(out, cap,
                      "{\"b\":\"%s\",\"c\":\"%s\",\"r\":%u,\"ct\":%u,\"ps\":\"%s\",\"pc\":\"%s\","
                      "\"sc\":1,\"prevChapter\":\"false\",\"st\":0,\"s\":\"%s\"}",
                      eb, ec, (unsigned)r, (unsigned)ts, psvts, et, sig);
    return jl > 0 && (size_t)jl < cap;
}

// UTF-8 前缀：最多 max_cp 个码点，非法 UTF-8 报错（与 CrossMux 相同）。
// UTF-8 prefix: up to max_cp codepoints, invalid UTF-8 fails (same as CrossMux).
static bool cp_width(const uint8_t* c, size_t* w) {
    if ((*c & 0xE0) == 0xC0) *w = 2;
    else if ((*c & 0xF0) == 0xE0) *w = 3;
    else if ((*c & 0xF8) == 0xF0) *w = 4;
    else if (*c >= 0x80) return false;
    else *w = 1;
    for (size_t i = 1; i < *w; ++i)
        if ((c[i] & 0xC0) != 0x80) return false;
    return true;
}

static void sb_url_prefix(sbuf_t* b, const char* v, size_t max_cp) {
    static const char hex[] = "0123456789ABCDEF";
    if (!v) {
        b->ok = false;
        return;
    }
    size_t cps = 0;
    const uint8_t* c = (const uint8_t*)v;
    while (*c && cps < max_cp) {
        size_t w;
        if (!cp_width(c, &w)) {
            b->ok = false;
            return;
        }
        for (size_t i = 0; i < w; ++i) {
            if (unreserved(c[i])) {
                sb_add(b, (const char*)c + i, 1);
            } else {
                char e[3] = {'%', hex[c[i] >> 4], hex[c[i] & 15]};
                sb_add(b, e, 3);
            }
        }
        c += w;
        ++cps;
    }
}

static void sb_json_prefix(sbuf_t* b, const char* v, size_t max_cp) {
    if (!v) {
        b->ok = false;
        return;
    }
    size_t cps = 0;
    const uint8_t* c = (const uint8_t*)v;
    while (*c && cps < max_cp) {
        size_t w;
        if (!cp_width(c, &w)) {
            b->ok = false;
            return;
        }
        if (w == 1 && (*c == '"' || *c == '\\')) {
            char e[2] = {'\\', (char)*c};
            sb_add(b, e, 2);
        } else if (w == 1 && *c < 0x20) {
            // 控制字符直接丢掉。/ Control bytes are dropped.
        } else {
            sb_add(b, (const char*)c, w);
        }
        c += w;
        ++cps;
    }
}

static void sb_encoded_id(sbuf_t* b, const char* v) {
    char w[128];
    if (!wr_encode_id(v, w, sizeof(w))) {
        b->ok = false;
        return;
    }
    sb_str(b, w);
}

static bool usable_pclts(const char* v) { return v && v[0] && strcmp(v, "0") != 0; }

bool wr_make_progress_body(const wr_progress_req_t* q, char* out, size_t cap) {
    if (!q || !out || q->now == 0 || !wr_safe_token(q->book_id) || !wr_safe_token(q->chapter_uid) ||
        !wr_safe_token(q->psvts))
        return false;
    const char* token = q->token && q->token[0] ? q->token : WR_DEFAULT_READER_TOKEN;
    if (!wr_safe_token(token) || (q->pclts && q->pclts[0] && !wr_safe_token(q->pclts))) return false;
    const uint32_t progress = q->progress > 100 ? 100 : q->progress;
    const char* title = q->chapter_title ? q->chapter_title : "";
    char app[64], now_txt[16], sg_src[160], sg[65];
    if (!wr_make_app_id(WR_USER_AGENT, app, sizeof(app))) return false;
    snprintf(now_txt, sizeof(now_txt), "%u", (unsigned)q->now);
    if (q->report) {
        int n = snprintf(sg_src, sizeof(sg_src), "%llu%u%s", (unsigned long long)q->ts_ms, (unsigned)q->rn, token);
        if (n <= 0 || (size_t)n >= sizeof(sg_src)) return false;
        wr_sha256_hex(sg_src, (size_t)n, sg);
    }

    // 先拼 query 串求签名，字段顺序固定。/ Build the query string first for the signature; field order is fixed.
    sbuf_t b;
    sb_init(&b, out, cap);
    sb_str(&b, "appId=");
    sb_str(&b, app);
    sb_str(&b, "&b=");
    sb_encoded_id(&b, q->book_id);
    sb_str(&b, "&c=");
    sb_encoded_id(&b, q->chapter_uid);
    sb_str(&b, "&ci=");
    sb_u64(&b, q->chapter_idx);
    sb_str(&b, "&co=");
    sb_u64(&b, q->chapter_offset);
    sb_str(&b, "&ct=");
    sb_u64(&b, q->now);
    sb_str(&b, "&pc=");
    if (usable_pclts(q->pclts)) sb_str(&b, q->pclts);
    else sb_encoded_id(&b, now_txt);
    sb_str(&b, "&pr=");
    sb_u64(&b, progress);
    sb_str(&b, "&ps=");
    sb_url_prefix(&b, q->psvts, SIZE_MAX);
    if (q->report) {
        sb_str(&b, "&rn=");
        sb_u64(&b, q->rn);
        sb_str(&b, "&sg=");
        sb_str(&b, sg);
    }
    sb_str(&b, "&sm=");
    sb_url_prefix(&b, title, 20);
    if (q->report) {
        sb_str(&b, "&ts=");
        sb_u64(&b, q->ts_ms);
    }
    if (!b.ok) return false;
    char sig[24];
    if (!wr_sign_query(out, sig, sizeof(sig))) return false;

    sb_init(&b, out, cap);
    sb_str(&b, "{\"appId\":\"");
    sb_str(&b, app);
    sb_str(&b, "\",\"b\":\"");
    sb_encoded_id(&b, q->book_id);
    sb_str(&b, "\",\"c\":\"");
    sb_encoded_id(&b, q->chapter_uid);
    sb_str(&b, "\",\"ci\":");
    sb_u64(&b, q->chapter_idx);
    sb_str(&b, ",\"co\":");
    sb_u64(&b, q->chapter_offset);
    sb_str(&b, ",\"sm\":\"");
    sb_json_prefix(&b, title, 20);
    sb_str(&b, "\",\"pr\":");
    sb_u64(&b, progress);
    sb_str(&b, ",\"ct\":");
    sb_u64(&b, q->now);
    sb_str(&b, ",\"ps\":\"");
    sb_str(&b, q->psvts);
    sb_str(&b, "\",\"pc\":\"");
    if (usable_pclts(q->pclts)) sb_str(&b, q->pclts);
    else sb_encoded_id(&b, now_txt);
    sb_str(&b, "\"");
    if (q->report) {
        sb_str(&b, ",\"ts\":");
        sb_u64(&b, q->ts_ms);
        sb_str(&b, ",\"rn\":");
        sb_u64(&b, q->rn);
        sb_str(&b, ",\"sg\":\"");
        sb_str(&b, sg);
        sb_str(&b, "\"");
    }
    sb_str(&b, ",\"s\":\"");
    sb_str(&b, sig);
    sb_str(&b, "\"}");
    return b.ok;
}

// ============================================================================================
// Cookie 合并（移植 mergeRuntimeCookie）/ Cookie merge (port of mergeRuntimeCookie)
// ============================================================================================
static bool cookie_name_ok(const char* n, size_t len) {
    if (!n || len < 4 || memcmp(n, "wr_", 3)) return false;
    for (size_t i = 0; i < len; ++i)
        if (!isalnum((uint8_t)n[i]) && n[i] != '_' && n[i] != '-') return false;
    return true;
}

static bool cookie_value_ok(const char* v, size_t len) {
    if (!v && len) return false;
    for (size_t i = 0; i < len; ++i) {
        uint8_t b = (uint8_t)v[i];
        if (b < 0x21 || b > 0x7E || b == ';') return false;
    }
    return true;
}

bool wr_cookie_merge(char* header, size_t cap, const char* name, size_t nlen, const char* value, size_t vlen) {
    if (!header || !cap || nlen >= cap || vlen >= cap || !cookie_name_ok(name, nlen) || !cookie_value_ok(value, vlen))
        return false;
    const size_t hl = strnlen(header, cap);
    if (hl == cap) return false;
    size_t start = 0;
    while (start < hl) {
        const char* eq = memchr(header + start, '=', hl - start);
        if (!eq) return false;
        const size_t enl = (size_t)(eq - header) - start;
        const char* sep = strstr(eq + 1, "; ");
        const size_t end = sep ? (size_t)(sep - header) : hl;
        if (enl == nlen && !memcmp(header + start, name, nlen)) {
            const size_t vs = (size_t)(eq - header) + 1;
            const size_t ovl = end - vs;
            if (vlen == 0) {
                const size_t rs = start == 0 ? 0 : start - 2;
                const size_t re = start == 0 && sep ? end + 2 : end;
                memmove(header + rs, header + re, hl - re + 1);
                return true;
            }
            if (vlen >= cap - (hl - ovl)) return false;
            memmove(header + vs + vlen, header + end, hl - end + 1);
            memcpy(header + vs, value, vlen);
            return true;
        }
        start = end + (sep ? 2 : 0);
    }
    if (vlen == 0) return true;
    const size_t sl = hl ? 2 : 0, avail = cap - hl - 1, pre = sl + nlen + 1;
    if (pre > avail || vlen > avail - pre) return false;
    size_t p = hl;
    if (sl) header[p++] = ';', header[p++] = ' ';
    memcpy(header + p, name, nlen);
    p += nlen;
    header[p++] = '=';
    memcpy(header + p, value, vlen);
    header[p + vlen] = 0;
    return true;
}

// ============================================================================================
// 章节分片解码 / Chapter shard decoding
// ============================================================================================
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool wr_shard_valid(const uint8_t* data, size_t len) {
    if (!data || len <= 32) return false;
    char actual[33];
    wr_md5_hex(data + 32, len - 32, actual);
    for (int i = 0; i < 32; ++i) {
        int e = hexval((char)data[i]);
        if (e < 0 || e != hexval(actual[i])) return false;
    }
    return true;
}

static size_t decimal_digits(size_t v) {
    size_t d = 1;
    while (v >= 10) {
        v /= 10;
        ++d;
    }
    return d;
}

static uint32_t parse_decimal(const char* v, size_t len) {
    uint32_t r = 0;
    for (size_t i = 0; i < len; ++i) {
        if (v[i] < '0' || v[i] > '9') return 0;
        r = r * 10 + (uint32_t)(v[i] - '0');
    }
    return r;
}

size_t wr_swap_positions(size_t encoded_len, const uint8_t* tail, size_t tail_len, uint32_t out[10]) {
    if (!out || encoded_len < 4) return 0;
    if (encoded_len < 11) {
        out[0] = 0;
        out[1] = 2;
        return 2;
    }
    const size_t expected = (encoded_len + 9) / 10 < 4 ? (encoded_len + 9) / 10 : 4;
    if (!tail || tail_len != expected) return 0;
    char dec[64] = {0};
    size_t dl = 0;
    for (size_t i = tail_len; i > 0; --i) {
        const uint8_t v = tail[i - 1];
        uint32_t t = 0;
        for (uint8_t bit = 0; bit < 8; ++bit)
            if ((v >> bit) & 1U) t += 1U << (2U * bit);
        int w = snprintf(dec + dl, sizeof(dec) - dl, "%u", (unsigned)t);
        if (w <= 0 || (size_t)w >= sizeof(dec) - dl) return 0;
        dl += (size_t)w;
    }
    const size_t modulus = encoded_len - expected - 2;
    if (modulus == 0) return 0;
    const size_t step = decimal_digits(modulus);
    size_t count = 0;
    for (size_t i = 0; count < 10 && i + step < dl; i += step) {
        out[count++] = parse_decimal(dec + i, step) % (uint32_t)modulus;
        out[count++] = parse_decimal(dec + i + 1, step) % (uint32_t)modulus;
    }
    return count;
}

bool wr_reverse_swaps(uint8_t* data, size_t len) {
    if (!data || len < 4) return false;
    const size_t tail_len = (len + 9) / 10 < 4 ? (len + 9) / 10 : 4;
    uint32_t pos[10] = {0};
    const size_t count = wr_swap_positions(len, data + len - tail_len, tail_len, pos);
    if (count == 0 || (count & 1U)) return false;
    for (size_t pair = count; pair >= 2; pair -= 2) {
        for (int delta = 1; delta >= 0; --delta) {
            const size_t l = pos[pair - 1] + (size_t)delta;
            const size_t r = pos[pair - 2] + (size_t)delta;
            if (l >= len || r >= len) continue;
            uint8_t t = data[l];
            data[l] = data[r];
            data[r] = t;
        }
        if (pair == 2) break;
    }
    return true;
}

static uint8_t b64v(uint8_t c) {
    if (c >= 'A' && c <= 'Z') return (uint8_t)(c - 'A');
    if (c >= 'a' && c <= 'z') return (uint8_t)(c - 'a' + 26);
    if (c >= '0' && c <= '9') return (uint8_t)(c - '0' + 52);
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return 0xFF;
}

size_t wr_base64url_decode(const uint8_t* in, size_t len, uint8_t* out) {
    if ((!in && len) || !out) return SIZE_MAX;
    uint8_t q[4] = {0};
    size_t ql = 0, o = 0;
    for (size_t i = 0; i < len; ++i) {
        uint8_t v = b64v(in[i]);
        if (v == 0xFF) continue;
        q[ql++] = v;
        if (ql == 4) {
            out[o++] = (uint8_t)((q[0] << 2) | (q[1] >> 4));
            out[o++] = (uint8_t)((q[1] << 4) | (q[2] >> 2));
            out[o++] = (uint8_t)((q[2] << 6) | q[3]);
            ql = 0;
        }
    }
    if (ql == 1) return SIZE_MAX;
    if (ql) {
        for (size_t k = ql; k < 4; ++k) q[k] = 0;
        const uint8_t d[3] = {(uint8_t)((q[0] << 2) | (q[1] >> 4)), (uint8_t)((q[1] << 4) | (q[2] >> 2)),
                              (uint8_t)((q[2] << 6) | q[3])};
        memcpy(out + o, d, ql - 1);
        o += ql - 1;
    }
    return o;
}

uint8_t* wr_decode_shards(const uint8_t* const* shards, const size_t* lens, size_t count, size_t* out_len) {
    if (!shards || !lens || !count || !out_len) return NULL;
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!shards[i] || lens[i] < 32) return NULL;
        total += lens[i] - 32;
    }
    if (total < 2) return NULL;
    uint8_t* enc = wr_malloc(total);
    if (!enc) return NULL;
    size_t n = 0;
    for (size_t i = 0; i < count; ++i) {
        memcpy(enc + n, shards[i] + 32, lens[i] - 32);
        n += lens[i] - 32;
    }
    // 第一个字节是填充，丢掉。/ The first byte is padding; drop it.
    memmove(enc, enc + 1, n - 1);
    n -= 1;
    uint8_t* dec = NULL;
    if (wr_reverse_swaps(enc, n)) {
        dec = wr_malloc(n / 4 * 3 + 4);
        if (dec) {
            size_t dl = wr_base64url_decode(enc, n, dec);
            if (dl == SIZE_MAX) {
                WR_FREE(dec);
                dec = NULL;
            } else {
                dec[dl] = 0;
                *out_len = dl;
            }
        }
    }
    WR_FREE(enc);
    return dec;
}

// ============================================================================================
// 响应探测 / Response probes
// ============================================================================================
bool wr_find_token(const uint8_t* data, size_t len, const char* key, char* out, size_t cap) {
    // 状态机与 CrossMux PsvtsExtractor 相同：首个匹配定胜负，非法值即放弃。
    // Same state machine as CrossMux PsvtsExtractor: first match decides, an invalid value gives up.
    if (!data || !key || !key[0] || !out || cap < 2) return false;
    enum { SEARCH, COLON, QUOTE, VALUE } st = SEARCH;
    const size_t kl = strlen(key);
    size_t ko = 0, vl = 0;
    out[0] = 0;
    for (size_t i = 0; i < len; ++i) {
        const uint8_t v = data[i];
        switch (st) {
            case SEARCH:
                if (ko == 0) {
                    if (v == '"') ko = 1;
                } else {
                    const uint8_t want = ko - 1 < kl ? (uint8_t)key[ko - 1] : (uint8_t)'"';
                    if (v == want) {
                        if (++ko == kl + 2) st = COLON;
                    } else {
                        ko = v == '"' ? 1 : 0;
                    }
                }
                break;
            case COLON:
                if (isspace(v)) break;
                if (v == ':') st = QUOTE;
                else {
                    st = SEARCH;
                    ko = v == '"' ? 1 : 0;
                }
                break;
            case QUOTE:
                if (isspace(v)) break;
                if (v == '"') {
                    vl = 0;
                    st = VALUE;
                } else {
                    st = SEARCH;
                    ko = v == '"' ? 1 : 0;
                }
                break;
            case VALUE:
                if (v == '"') {
                    if (!vl) return false;
                    out[vl] = 0;
                    return true;
                }
                if ((isalnum(v) || v == '-' || v == '_') && vl + 1 < cap) {
                    out[vl++] = (char)v;
                } else {
                    out[0] = 0;
                    return false;
                }
                break;
        }
    }
    out[0] = 0;
    return false;
}

bool wr_is_empty_object(const uint8_t* d, size_t len) {
    if (!d) return false;
    int st = 0;
    for (size_t i = 0; i < len; ++i) {
        if (isspace(d[i])) continue;
        if (st == 0 && d[i] == '{') st = 1;
        else if (st == 1 && d[i] == '}') st = 2;
        else return false;
    }
    return st == 2;
}

bool wr_is_json_object(const uint8_t* d, size_t len) {
    size_t i = 0;
    if (len >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) i = 3;
    while (i < len && isspace(d[i])) ++i;
    return i < len && d[i] == '{';
}

bool wr_has_session_error(const uint8_t* d, size_t len) {
    static const char k[] = "-2012";
    if (!d || len < 5) return false;
    for (size_t i = 0; i + 5 <= len; ++i)
        if (!memcmp(d + i, k, 5)) return true;
    return false;
}

static const char* const ALLOWED_TAGS[] = {"p",  "div", "section",    "article", "h1", "h2", "h3",     "h4",
                                           "h5", "h6",  "blockquote", "ul",      "ol", "li", "strong", "b",
                                           "em", "i",   "br",         "hr",      "span"};

static bool allowed_tag(const char* name) {
    for (size_t i = 0; i < sizeof(ALLOWED_TAGS) / sizeof(ALLOWED_TAGS[0]); ++i)
        if (!strcmp(name, ALLOWED_TAGS[i])) return true;
    return false;
}

bool wr_html_has_allowed_tag(const uint8_t* d, size_t len) {
    // 移植 XhtmlTagProbe（白名单含 img）。/ Port of XhtmlTagProbe (allow-list includes img).
    enum { OPEN, NAME, SKIP } st = OPEN;
    char name[16];
    size_t nl = 0;
    for (size_t i = 0; i < len; ++i) {
        const uint8_t v = d[i];
        switch (st) {
            case OPEN:
                if (v == '<') {
                    nl = 0;
                    st = NAME;
                }
                break;
            case NAME:
                if (isalnum(v)) {
                    if (nl + 1 >= sizeof(name)) st = SKIP;
                    else name[nl++] = (char)tolower(v);
                } else if (nl && (isspace(v) || v == '/' || v == '>')) {
                    name[nl] = 0;
                    if (allowed_tag(name) || !strcmp(name, "img")) return true;
                    st = v == '>' ? OPEN : SKIP;
                } else {
                    st = v == '<' ? NAME : SKIP;
                    nl = 0;
                }
                break;
            case SKIP:
                if (v == '>') st = OPEN;
                break;
        }
    }
    return false;
}

// ============================================================================================
// 字符串工具 / String helpers
// ============================================================================================

// 合法 UTF-8 序列长度，非法返回 0（拒绝超长编码与代理区）。
// Length of a valid UTF-8 sequence, 0 if invalid (rejects overlongs and surrogates).
static size_t utf8_len(const uint8_t* s, size_t rem) {
    if (!rem) return 0;
    uint8_t c = s[0];
    if (c < 0x80) return 1;
    size_t n;
    uint8_t lo = 0x80, hi = 0xBF;
    if (c >= 0xC2 && c <= 0xDF) n = 2;
    else if (c == 0xE0) n = 3, lo = 0xA0;
    else if ((c >= 0xE1 && c <= 0xEC) || c == 0xEE || c == 0xEF) n = 3;
    else if (c == 0xED) n = 3, hi = 0x9F;
    else if (c == 0xF0) n = 4, lo = 0x90;
    else if (c >= 0xF1 && c <= 0xF3) n = 4;
    else if (c == 0xF4) n = 4, hi = 0x8F;
    else return 0;
    if (rem < n) return 0;
    if (s[1] < lo || s[1] > hi) return 0;
    for (size_t i = 2; i < n; ++i)
        if ((s[i] & 0xC0) != 0x80) return 0;
    return n;
}

size_t wr_utf8_copy(char* dst, size_t cap, const char* src) {
    if (!dst || !cap) return 0;
    size_t o = 0;
    if (src) {
        const uint8_t* s = (const uint8_t*)src;
        size_t rem = strlen(src);
        while (rem) {
            size_t n = utf8_len(s, rem);
            if (!n) {
                ++s;
                --rem;
                continue;
            }
            if (o + n >= cap) break;
            if (!(n == 1 && *s < 0x20 && *s != '\t')) {
                memcpy(dst + o, s, n);
                o += n;
            }
            s += n;
            rem -= n;
        }
    }
    dst[o] = 0;
    return o;
}

void wr_sanitize_filename(const char* title, const char* fallback, char* out, size_t cap, size_t max_bytes) {
    if (!out || !cap) return;
    if (max_bytes + 1 > cap) max_bytes = cap - 1;
    for (int pass = 0; pass < 3; ++pass) {
        const char* src = pass == 0 ? title : pass == 1 ? fallback : "weread";
        size_t o = 0;
        if (src) {
            const uint8_t* s = (const uint8_t*)src;
            size_t rem = strlen(src);
            while (rem) {
                size_t n = utf8_len(s, rem);
                if (!n) {
                    ++s;
                    --rem;
                    continue;
                }
                if (o + n > max_bytes) break;
                if (n == 1) {
                    char c = (char)*s;
                    if ((uint8_t)c < 0x20 || c == 0x7F || strchr("\\/:*?\"<>|", c)) c = '_';
                    if (!(o == 0 && (c == ' ' || c == '.'))) out[o++] = c;
                } else {
                    memcpy(out + o, s, n);
                    o += n;
                }
                s += n;
                rem -= n;
            }
        }
        while (o && (out[o - 1] == ' ' || out[o - 1] == '.')) --o;
        out[o] = 0;
        if (o) return;
    }
}

size_t wr_json_quote(const char* s, char* out, size_t cap) {
    sbuf_t b;
    sb_init(&b, out, cap);
    sb_add(&b, "\"", 1);
    for (const uint8_t* p = (const uint8_t*)(s ? s : ""); *p; ++p) {
        if (*p == '"') sb_add(&b, "\\\"", 2);
        else if (*p == '\\') sb_add(&b, "\\\\", 2);
        else if (*p == '\n') sb_add(&b, "\\n", 2);
        else if (*p == '\r') sb_add(&b, "\\r", 2);
        else if (*p == '\t') sb_add(&b, "\\t", 2);
        else if (*p < 0x20) {
            char e[8];
            snprintf(e, sizeof(e), "\\u%04x", *p);
            sb_add(&b, e, 6);
        } else sb_add(&b, (const char*)p, 1);
    }
    sb_add(&b, "\"", 1);
    return b.ok ? b.pos : SIZE_MAX;
}

char* wr_sidecar_build(const char* book_id, const char* title, const wr_chapter_ref_t* ch, size_t n, size_t* out_len) {
    size_t cap = 256 + n * 400 + (title ? strlen(title) * 6 : 0);
    char* out = wr_malloc(cap);
    if (!out) return NULL;
    char tmp[700];
    sbuf_t b;
    sb_init(&b, out, cap);
    sb_str(&b, "{\"v\":1,\"bookId\":");
    size_t q = wr_json_quote(book_id, tmp, sizeof(tmp));
    if (q == SIZE_MAX) b.ok = false;
    else sb_add(&b, tmp, q);
    sb_str(&b, ",\"title\":");
    q = wr_json_quote(title, tmp, sizeof(tmp));
    if (q == SIZE_MAX) b.ok = false;
    else sb_add(&b, tmp, q);
    sb_str(&b, ",\"chapters\":[\n");
    for (size_t i = 0; b.ok && i < n; ++i) {
        sb_str(&b, i ? ",\n{\"uid\":" : "{\"uid\":");
        q = wr_json_quote(ch[i].uid, tmp, sizeof(tmp));
        if (q == SIZE_MAX) b.ok = false;
        else sb_add(&b, tmp, q);
        sb_str(&b, ",\"idx\":");
        sb_u64(&b, ch[i].idx);
        sb_str(&b, ",\"title\":");
        q = wr_json_quote(ch[i].title, tmp, sizeof(tmp));
        if (q == SIZE_MAX) b.ok = false;
        else sb_add(&b, tmp, q);
        sb_str(&b, "}");
    }
    sb_str(&b, "\n]}\n");
    if (!b.ok) {
        WR_FREE(out);
        return NULL;
    }
    if (out_len) *out_len = b.pos;
    return out;
}

// ============================================================================================
// XHTML 清洗 / XHTML sanitiser
// ============================================================================================
typedef struct {
    char* p;
    size_t n, cap;
    bool fail;
} ob_t;

static void ob_put(ob_t* o, const void* d, size_t len) {
    if (o->fail) return;
    if (o->n + len + 1 > o->cap) {
        size_t nc = o->cap ? o->cap : 4096;
        while (nc < o->n + len + 1) nc *= 2;
        char* np = wr_realloc(o->p, nc);
        if (!np) {
            o->fail = true;
            return;
        }
        o->p = np;
        o->cap = nc;
    }
    memcpy(o->p + o->n, d, len);
    o->n += len;
    o->p[o->n] = 0;
}
static void ob_str(ob_t* o, const char* s) { ob_put(o, s, strlen(s)); }

static void ob_utf8(ob_t* o, uint32_t cp) {
    char e[4];
    size_t n;
    if (cp <= 0x7F) e[0] = (char)cp, n = 1;
    else if (cp <= 0x7FF) e[0] = (char)(0xC0 | (cp >> 6)), e[1] = (char)(0x80 | (cp & 0x3F)), n = 2;
    else if (cp <= 0xFFFF)
        e[0] = (char)(0xE0 | (cp >> 12)), e[1] = (char)(0x80 | ((cp >> 6) & 0x3F)), e[2] = (char)(0x80 | (cp & 0x3F)),
        n = 3;
    else
        e[0] = (char)(0xF0 | (cp >> 18)), e[1] = (char)(0x80 | ((cp >> 12) & 0x3F)),
        e[2] = (char)(0x80 | ((cp >> 6) & 0x3F)), e[3] = (char)(0x80 | (cp & 0x3F)), n = 4;
    ob_put(o, e, n);
}

// 写一段文本：转义 & < >，修正非法 UTF-8，丢 XML 不允许的控制字符。
// Write text: escape & < >, repair invalid UTF-8, drop control chars XML forbids.
static void ob_text(ob_t* o, const uint8_t* s, size_t len) {
    size_t i = 0;
    while (i < len) {
        const uint8_t c = s[i];
        if (c == '&') ob_str(o, "&amp;"), ++i;
        else if (c == '<') ob_str(o, "&lt;"), ++i;
        else if (c == '>') ob_str(o, "&gt;"), ++i;
        else if (c < 0x20) {
            if (c == '\t' || c == '\n') ob_put(o, &c, 1);
            ++i;
        } else {
            size_t n = utf8_len(s + i, len - i);
            if (!n) {
                ob_str(o, "\xEF\xBF\xBD");
                ++i;
            } else {
                // U+FFFE/U+FFFF 在 XML 里非法。/ U+FFFE/U+FFFF are invalid in XML.
                if (n == 3 && s[i] == 0xEF && s[i + 1] == 0xBF && (s[i + 2] == 0xBE || s[i + 2] == 0xBF))
                    ob_str(o, "\xEF\xBF\xBD");
                else ob_put(o, s + i, n);
                i += n;
            }
        }
    }
}

static void ob_text_str(ob_t* o, const char* s) { ob_text(o, (const uint8_t*)s, strlen(s)); }

static bool xml_char_ok(uint32_t cp) {
    return cp == 9 || cp == 10 || cp == 13 || (cp >= 0x20 && cp <= 0xD7FF) || (cp >= 0xE000 && cp <= 0xFFFD) ||
           (cp >= 0x10000 && cp <= 0x10FFFF);
}

static void ob_codepoint_text(ob_t* o, uint32_t cp) {
    if (cp == '&') ob_str(o, "&amp;");
    else if (cp == '<') ob_str(o, "&lt;");
    else if (cp == '>') ob_str(o, "&gt;");
    else if (xml_char_ok(cp)) ob_utf8(o, cp);
}

static void doc_head(ob_t* o, const char* title) {
    ob_str(o,
           "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" "
           "xml:lang=\"zh-CN\" lang=\"zh-CN\">\n<head><title>");
    ob_text_str(o, title && title[0] ? title : "-");
    ob_str(o, "</title></head>\n<body>\n");
}

static char* doc_finish(ob_t* o, size_t* out_len) {
    ob_str(o, "\n</body>\n</html>\n");
    if (o->fail) {
        WR_FREE(o->p);
        return NULL;
    }
    if (out_len) *out_len = o->n;
    return o->p;
}

typedef struct {
    const char* name;
    uint32_t cp;
} named_entity_t;

static const named_entity_t ENTITIES[] = {
    {"amp", '&'},       {"lt", '<'},          {"gt", '>'},        {"quot", '"'},     {"apos", '\''},
    {"nbsp", 0xA0},     {"ensp", 0x2002},     {"emsp", 0x2003},   {"thinsp", 0x2009}, {"zwnj", 0x200C},
    {"zwj", 0x200D},    {"ndash", 0x2013},    {"mdash", 0x2014},  {"lsquo", 0x2018}, {"rsquo", 0x2019},
    {"sbquo", 0x201A},  {"ldquo", 0x201C},    {"rdquo", 0x201D},  {"bdquo", 0x201E}, {"bull", 0x2022},
    {"hellip", 0x2026}, {"middot", 0xB7},     {"laquo", 0xAB},    {"raquo", 0xBB},   {"copy", 0xA9},
    {"reg", 0xAE},      {"trade", 0x2122},    {"times", 0xD7},    {"divide", 0xF7},  {"deg", 0xB0},
    {"plusmn", 0xB1},   {"sect", 0xA7},       {"para", 0xB6},     {"prime", 0x2032}, {"Prime", 0x2033},
    {"lsaquo", 0x2039}, {"rsaquo", 0x203A},   {"shy", 0xAD},      {"iexcl", 0xA1},   {"iquest", 0xBF},
    {"cent", 0xA2},     {"pound", 0xA3},      {"yen", 0xA5},      {"euro", 0x20AC},  {"frac12", 0xBD},
};

// 从 & 开始解析实体，返回消耗的字节数（至少 1）。/ Parse an entity at '&'; return bytes consumed (>= 1).
static size_t emit_entity(ob_t* o, const uint8_t* s, size_t len, bool emit) {
    size_t j = 1;
    while (j < len && j < 32 && s[j] != ';' && s[j] != '&' && s[j] != '<' && !isspace(s[j])) ++j;
    if (j >= len || s[j] != ';' || j == 1) {
        if (emit) ob_str(o, "&amp;");
        return 1;
    }
    char name[32];
    memcpy(name, s + 1, j - 1);
    name[j - 1] = 0;
    if (!emit) return j + 1;
    if (name[0] == '#') {
        const bool hex = name[1] == 'x' || name[1] == 'X';
        const char* d = name + (hex ? 2 : 1);
        uint32_t cp = 0;
        bool ok = *d != 0;
        for (; ok && *d; ++d) {
            int v = hex ? hexval(*d) : (*d >= '0' && *d <= '9' ? *d - '0' : -1);
            if (v < 0 || cp > 0x10FFFF) ok = false;
            else cp = cp * (hex ? 16 : 10) + (uint32_t)v;
        }
        if (ok && xml_char_ok(cp)) ob_codepoint_text(o, cp);
        return j + 1;
    }
    for (size_t k = 0; k < sizeof(ENTITIES) / sizeof(ENTITIES[0]); ++k)
        if (!strcmp(name, ENTITIES[k].name)) {
            ob_codepoint_text(o, ENTITIES[k].cp);
            return j + 1;
        }
    // 未知实体按字面显示（同 CrossMux）。/ Unknown entities are shown literally (as CrossMux does).
    ob_str(o, "&amp;");
    ob_text_str(o, name);
    ob_str(o, ";");
    return j + 1;
}

static bool ieq(const char* a, size_t al, const char* b) {
    if (strlen(b) != al) return false;
    for (size_t i = 0; i < al; ++i)
        if (tolower((uint8_t)a[i]) != tolower((uint8_t)b[i])) return false;
    return true;
}

// 移植 hasAttributeToken：属性值按空白切分后逐个比较。/ Port of hasAttributeToken: compare whitespace tokens.
static bool has_attr_token(const char* tag, const char* want_name, const char* want_token) {
    const char* c = tag;
    while (*c && !isspace((uint8_t)*c)) ++c;
    while (*c) {
        while (isspace((uint8_t)*c) || *c == '/') ++c;
        if (!*c) break;
        const char* name = c;
        while (*c && !isspace((uint8_t)*c) && *c != '=' && *c != '/') ++c;
        size_t nl = (size_t)(c - name);
        while (isspace((uint8_t)*c)) ++c;
        if (*c != '=') {
            while (*c && !isspace((uint8_t)*c) && *c != '/') ++c;
            continue;
        }
        ++c;
        while (isspace((uint8_t)*c)) ++c;
        if (*c != '"' && *c != '\'') {
            while (*c && !isspace((uint8_t)*c) && *c != '/') ++c;
            continue;
        }
        const char q = *c++;
        const char* v = c;
        while (*c && *c != q) ++c;
        if (*c != q) return false;
        const char* ve = c++;
        if (!ieq(name, nl, want_name)) continue;
        while (v < ve) {
            while (v < ve && isspace((uint8_t)*v)) ++v;
            const char* t = v;
            while (v < ve && !isspace((uint8_t)*v)) ++v;
            if (v > t && ieq(t, (size_t)(v - t), want_token)) return true;
        }
    }
    return false;
}

static bool is_annotation_tag(const char* tag) {
    static const char* const pairs[][2] = {
        {"class", "qqreader-footnote"}, {"class", "duokan-footnote"},       {"class", "duokan-footnote-content"},
        {"class", "duokan-footnote-item"}, {"epub:type", "noteref"},        {"epub:type", "footnote"},
        {"epub:type", "endnote"},       {"epub:type", "rearnote"},          {"type", "noteref"},
        {"type", "footnote"},           {"type", "endnote"},                {"type", "rearnote"},
        {"role", "doc-noteref"},        {"role", "doc-footnote"},           {"role", "doc-endnote"},
        {"role", "doc-rearnote"},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
        if (has_attr_token(tag, pairs[i][0], pairs[i][1])) return true;
    return false;
}

// 取 alt 属性（解码基本实体）。/ Get the alt attribute (basic entities decoded).
static bool img_alt(const char* tag, char* alt, size_t cap) {
    alt[0] = 0;
    const char* c = tag;
    while (*c && !isspace((uint8_t)*c)) ++c;
    while (*c) {
        while (isspace((uint8_t)*c) || *c == '/') ++c;
        if (!*c) break;
        const char* name = c;
        while (*c && !isspace((uint8_t)*c) && *c != '=' && *c != '/') ++c;
        size_t nl = (size_t)(c - name);
        while (isspace((uint8_t)*c)) ++c;
        if (*c != '=') continue;
        ++c;
        while (isspace((uint8_t)*c)) ++c;
        if (*c != '"' && *c != '\'') {
            while (*c && !isspace((uint8_t)*c) && *c != '/') ++c;
            continue;
        }
        const char q = *c++;
        const char* v = c;
        while (*c && *c != q) ++c;
        if (*c != q) return false;
        size_t vl = (size_t)(c - v);
        ++c;
        if (ieq(name, nl, "alt") && vl < cap) {
            size_t o = 0;
            for (size_t i = 0; i < vl;) {
                static const struct {
                    const char* e;
                    char d;
                } basic[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
                bool rep = false;
                for (size_t k = 0; k < 5; ++k) {
                    size_t el = strlen(basic[k].e);
                    if (i + el <= vl && !memcmp(v + i, basic[k].e, el)) {
                        alt[o++] = basic[k].d;
                        i += el;
                        rep = true;
                        break;
                    }
                }
                if (!rep) alt[o++] = v[i++];
            }
            alt[o] = 0;
        }
    }
    return alt[0] != 0;
}

// 块级容器映射成 div，内容不会被并成一段。/ Block containers map to div so their content stays separate.
static const char* map_tag(const char* name) {
    static const char* const as_div[] = {"table", "tr",     "dl",      "dt",    "dd",   "figure",
                                         "figcaption", "pre", "center", "header", "footer", "aside",
                                         "nav",   "main",   "address", "caption", "tbody", "thead"};
    // 返回表里的静态串，标签栈要长期持有。/ Return the static table string; the tag stack keeps it.
    for (size_t i = 0; i < sizeof(ALLOWED_TAGS) / sizeof(ALLOWED_TAGS[0]); ++i)
        if (!strcmp(name, ALLOWED_TAGS[i])) return ALLOWED_TAGS[i];
    for (size_t i = 0; i < sizeof(as_div) / sizeof(as_div[0]); ++i)
        if (!strcmp(name, as_div[i])) return "div";
    return NULL;
}

#define WR_TAG_STACK 64

typedef struct {
    ob_t* out;
    bool in_head;
    size_t skip_depth;
    char skip_name[24];
    const char* stack[WR_TAG_STACK];
    size_t depth;
} san_t;

static void process_tag(san_t* s, const char* tag) {
    const char* c = tag;
    while (*c && isspace((uint8_t)*c)) ++c;
    bool closing = false;
    if (*c == '/') closing = true, ++c;
    char name[24];
    size_t nl = 0;
    while (*c && !isspace((uint8_t)*c) && *c != '/' && *c != '>' && nl + 1 < sizeof(name))
        name[nl++] = (char)tolower((uint8_t)*c++);
    name[nl] = 0;
    if (!name[0] || name[0] == '!' || name[0] == '?') return;
    const char* end = tag + strlen(tag);
    while (end > tag && isspace((uint8_t)end[-1])) --end;
    const bool self_closing = end > tag && end[-1] == '/';

    if (s->skip_depth) {
        if (!strcmp(name, s->skip_name)) {
            if (closing) {
                if (--s->skip_depth == 0) s->skip_name[0] = 0;
            } else if (!self_closing) {
                ++s->skip_depth;
            }
        }
        return;
    }
    if (!strcmp(name, "head")) {
        s->in_head = !closing && !self_closing;
        return;
    }
    if (s->in_head) return;
    if (!closing && is_annotation_tag(tag)) {
        if (self_closing || !strcmp(name, "img")) return;
        memcpy(s->skip_name, name, nl + 1);
        s->skip_depth = 1;
        return;
    }
    if (!closing && !self_closing &&
        (!strcmp(name, "script") || !strcmp(name, "style") || !strcmp(name, "rt") || !strcmp(name, "rp") ||
         !strcmp(name, "title"))) {
        memcpy(s->skip_name, name, nl + 1);
        s->skip_depth = 1;
        return;
    }
    if (!strcmp(name, "img")) {
        // 图片先不收，留 alt 文本。/ Images are dropped for now; keep the alt text.
        char alt[256];
        if (!closing && img_alt(tag, alt, sizeof(alt))) ob_text_str(s->out, alt);
        return;
    }
    const char* out_name = map_tag(name);
    if (!out_name) return;
    const bool is_void = !strcmp(out_name, "br") || !strcmp(out_name, "hr");
    if (is_void) {
        if (!closing) {
            ob_str(s->out, "<");
            ob_str(s->out, out_name);
            ob_str(s->out, "/>");
        }
        return;
    }
    if (!closing) {
        if (self_closing || s->depth >= WR_TAG_STACK) return;
        s->stack[s->depth++] = out_name;
        ob_str(s->out, "<");
        ob_str(s->out, out_name);
        ob_str(s->out, ">");
        return;
    }
    // 关闭：栈里找得到才关，中间没关的一并补齐。/ Close only if open; also close anything left open above it.
    size_t k = s->depth;
    while (k && strcmp(s->stack[k - 1], out_name)) --k;
    if (!k) return;
    while (s->depth >= k) {
        ob_str(s->out, "</");
        ob_str(s->out, s->stack[--s->depth]);
        ob_str(s->out, ">");
        if (s->depth == 0) break;
    }
}

char* wr_xhtml_from_html(const uint8_t* in, size_t len, const char* title, size_t* out_len) {
    ob_t o = {0};
    san_t s = {0};
    s.out = &o;
    doc_head(&o, title);
    size_t i = 0;
    if (len >= 3 && in[0] == 0xEF && in[1] == 0xBB && in[2] == 0xBF) i = 3;
    char* tag = wr_malloc(4096);
    if (!tag) {
        WR_FREE(o.p);
        return NULL;
    }
    while (i < len && !o.fail) {
        const uint8_t c = in[i];
        if (c == '<') {
            if (i + 4 <= len && !memcmp(in + i, "<!--", 4)) {
                size_t j = i + 4;
                while (j + 3 <= len && memcmp(in + j, "-->", 3)) ++j;
                i = j + 3 <= len ? j + 3 : len;
                continue;
            }
            if (i + 9 <= len && !memcmp(in + i, "<![CDATA[", 9)) {
                size_t j = i + 9;
                while (j + 3 <= len && memcmp(in + j, "]]>", 3)) ++j;
                if (!s.skip_depth && !s.in_head) ob_text(&o, in + i + 9, (j < len ? j : len) - (i + 9));
                i = j + 3 <= len ? j + 3 : len;
                continue;
            }
            const uint8_t nx = i + 1 < len ? in[i + 1] : 0;
            if (!(isalpha(nx) || nx == '/' || nx == '!' || nx == '?')) {
                // 孤立的 '<' 当文字。/ A stray '<' is text.
                if (!s.skip_depth && !s.in_head) ob_str(&o, "&lt;");
                ++i;
                continue;
            }
            const bool decl = nx == '!' || nx == '?';
            size_t j = i + 1;
            uint8_t q = 0;
            while (j < len) {
                const uint8_t v = in[j];
                if (!decl && q) {
                    if (v == q) q = 0;
                } else if (!decl && (v == '"' || v == '\'')) {
                    q = v;
                } else if (v == '>') {
                    break;
                }
                ++j;
            }
            if (j >= len) break;  // 截断的标签直接丢弃。/ A truncated tag is dropped.
            size_t tl = j - i - 1;
            if (tl > 4095) tl = 4095;  // 超长属性截断，名字仍在开头。/ Overlong attributes truncate; name stays first.
            memcpy(tag, in + i + 1, tl);
            tag[tl] = 0;
            process_tag(&s, tag);
            i = j + 1;
            continue;
        }
        if (s.skip_depth || s.in_head) {
            ++i;
            continue;
        }
        if (c == '&') {
            i += emit_entity(&o, in + i, len - i, true);
            continue;
        }
        // 一段普通文本。/ A run of plain text.
        size_t j = i;
        while (j < len && in[j] != '<' && in[j] != '&') ++j;
        ob_text(&o, in + i, j - i);
        i = j;
    }
    WR_FREE(tag);
    while (s.depth) {
        ob_str(&o, "</");
        ob_str(&o, s.stack[--s.depth]);
        ob_str(&o, ">");
    }
    return doc_finish(&o, out_len);
}

char* wr_xhtml_from_text(const uint8_t* in, size_t len, const char* title, size_t* out_len) {
    ob_t o = {0};
    doc_head(&o, title);
    size_t i = 0;
    if (len >= 3 && in[0] == 0xEF && in[1] == 0xBB && in[2] == 0xBF) i = 3;
    while (i < len && !o.fail) {
        size_t j = i;
        while (j < len && in[j] != '\n' && in[j] != '\r') ++j;
        size_t a = i, b = j;
        // 只去行首尾的 ASCII 空白；全角缩进留给排版。/ Trim ASCII blanks only; leave full-width indents to layout.
        while (a < b && (in[a] == ' ' || in[a] == '\t')) ++a;
        while (b > a && (in[b - 1] == ' ' || in[b - 1] == '\t')) --b;
        if (b > a) {
            ob_str(&o, "<p>");
            ob_text(&o, in + a, b - a);
            ob_str(&o, "</p>\n");
        }
        i = j + 1;
    }
    return doc_finish(&o, out_len);
}
