/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: MIT
 *
 * 微信读书组件的主机测试（不联网）：
 *   vectors        —— 按 weread_vectors.h 输出签名/_e()/散列等结果，与 CrossMux 参考程序逐行比对；
 *   shards <dir>   —— 生成编码分片与期望 MD5，交给参考程序用 CrossMux 逻辑解码比对；
 *   selftest <dir> —— 解码往返、XHTML 清洗、文件名、侧车与 EPUB 写入；带 WR_TEST_BOOK_EPUB 时
 *                     再用 AJie 自己的 book_epub.c / zip_reader.c 打开生成的 EPUB。
 *
 * Host tests for the WeRead component (offline):
 *   vectors        — print signing/_e()/hash results for weread_vectors.h, diffed against CrossMux;
 *   shards <dir>   — write encoded shards plus expected MD5s for CrossMux-logic decoding;
 *   selftest <dir> — decode round trip, XHTML sanitising, file names, sidecar and EPUB writing; with
 *                    WR_TEST_BOOK_EPUB the EPUB is also opened by AJie's own book_epub.c / zip_reader.c.
 *
 * 冻结：仅用于主机测试。/ Frozen: host tests only.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "weread_epub.h"
#include "weread_proto.h"
#include "weread_vectors.h"

#ifdef WR_TEST_BOOK_EPUB
#include "book_epub.h"
#endif

static int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

static void line(const char* tag, size_t i, const char* v) { printf("%s[%zu]\t%s\n", tag, i, v ? v : "FAIL"); }

// ---------------------------------------------------------------------------------------------
static int run_vectors(void) {
    char out[4096];
    for (size_t i = 0; i < WRV_STRING_COUNT; ++i) {
        const char* s = WRV_STRINGS[i];
        char md5[33], sha[65], crc[16];
        wr_md5_hex(s, strlen(s), md5);
        line("md5", i, md5);
        wr_sha256_hex(s, strlen(s), sha);
        line("sha256", i, sha);
        snprintf(crc, sizeof(crc), "%08x", (unsigned)wr_crc32(0, s, strlen(s)));
        line("crc", i, crc);
        line("e", i, wr_encode_id(s, out, 128) ? out : NULL);
        line("s", i, wr_sign_query(s, out, 24) ? out : NULL);
        line("url", i, wr_url_encode(s, out, sizeof(out)) ? out : NULL);
    }
    wr_make_app_id(WR_USER_AGENT, out, sizeof(out));
    line("appid", 0, out);
    for (size_t i = 0; i < WRV_CONTENT_COUNT; ++i) {
        const wrv_content_t* c = &WRV_CONTENT[i];
        line("content", i, wr_make_content_body(c->book, c->chapter, c->psvts, c->ts, c->rnd, out, sizeof(out)) ? out : NULL);
    }
    for (size_t i = 0; i < WRV_PROGRESS_COUNT; ++i) {
        const wrv_progress_t* p = &WRV_PROGRESS[i];
        wr_progress_req_t q = {p->book, p->chapter, p->idx, p->offset, p->title, p->progress, p->now,
                               p->psvts, p->pclts, p->token, p->report != 0, p->ts_ms, p->rn};
        line("progress", i, wr_make_progress_body(&q, out, sizeof(out)) ? out : NULL);
    }
    for (size_t i = 0; i < WRV_SWAP_COUNT; ++i) {
        const wrv_swap_t* s = &WRV_SWAP[i];
        size_t tl = s->len < 11 ? 0 : ((s->len + 9) / 10 < 4 ? (s->len + 9) / 10 : 4);
        uint32_t pos[10] = {0};
        size_t n = wr_swap_positions(s->len, s->tail, tl, pos);
        int o = snprintf(out, sizeof(out), "%zu", n);
        for (size_t k = 0; k < n; ++k) o += snprintf(out + o, sizeof(out) - (size_t)o, " %u", (unsigned)pos[k]);
        line("swap", i, out);
    }
    for (size_t i = 0; i < WRV_B64_COUNT; ++i) {
        uint8_t dec[64];
        size_t n = wr_base64url_decode((const uint8_t*)WRV_B64[i], strlen(WRV_B64[i]), dec);
        if (n == SIZE_MAX) {
            line("b64", i, NULL);
            continue;
        }
        out[0] = 0;
        for (size_t k = 0; k < n; ++k) snprintf(out + k * 2, 3, "%02x", dec[k]);
        line("b64", i, out);
    }
    for (size_t d = 0; d < WRV_TOKEN_DOC_COUNT; ++d) {
        for (size_t k = 0; k < WRV_TOKEN_KEY_COUNT; ++k) {
            char v[64];
            bool ok = wr_find_token((const uint8_t*)WRV_TOKEN_DOCS[d], strlen(WRV_TOKEN_DOCS[d]), WRV_TOKEN_KEYS[k], v,
                                    sizeof(v));
            line("token", d * WRV_TOKEN_KEY_COUNT + k, ok ? v : "NONE");
        }
    }
    for (size_t i = 0; i < WRV_TOKEN_DOC_COUNT; ++i)
        line("empty", i,
             wr_is_empty_object((const uint8_t*)WRV_TOKEN_DOCS[i], strlen(WRV_TOKEN_DOCS[i])) ? "1" : "0");
    return 0;
}

// ---------------------------------------------------------------------------------------------
// 编码器（解码的逆过程，仅测试用）。/ Encoder (inverse of decoding; tests only).
static size_t b64url_encode(const uint8_t* in, size_t len, char* out) {
    static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t o = 0, i = 0;
    for (; i + 3 <= len; i += 3) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out[o++] = a[v >> 18];
        out[o++] = a[(v >> 12) & 63];
        out[o++] = a[(v >> 6) & 63];
        out[o++] = a[v & 63];
    }
    if (len - i == 1) {
        uint32_t v = (uint32_t)in[i] << 16;
        out[o++] = a[v >> 18];
        out[o++] = a[(v >> 12) & 63];
    } else if (len - i == 2) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8);
        out[o++] = a[v >> 18];
        out[o++] = a[(v >> 12) & 63];
        out[o++] = a[(v >> 6) & 63];
    }
    return o;
}

// 正向交换：与 wr_reverse_swaps 顺序相反。/ Forward swaps: the reverse order of wr_reverse_swaps.
static void forward_swaps(uint8_t* d, size_t len) {
    size_t tl = (len + 9) / 10 < 4 ? (len + 9) / 10 : 4;
    uint32_t pos[10] = {0};
    size_t n = wr_swap_positions(len, d + len - tl, tl, pos);
    assert(n && !(n & 1));
    for (size_t pair = 2; pair <= n; pair += 2)
        for (int delta = 0; delta <= 1; ++delta) {
            size_t l = pos[pair - 1] + (size_t)delta, r = pos[pair - 2] + (size_t)delta;
            if (l >= len || r >= len) continue;
            uint8_t t = d[l];
            d[l] = d[r];
            d[r] = t;
        }
}

typedef struct {
    uint8_t* data[3];
    size_t len[3];
    size_t count;
} shards_t;

static void make_shards(const uint8_t* plain, size_t len, size_t count, shards_t* s) {
    char* enc = malloc(len * 2 + 8);
    size_t el = b64url_encode(plain, len, enc + 1);
    forward_swaps((uint8_t*)enc + 1, el);
    enc[0] = 'x';  // 首字节填充 / leading padding byte
    ++el;
    s->count = count;
    size_t off = 0;
    for (size_t k = 0; k < count; ++k) {
        size_t part = k + 1 == count ? el - off : el / count;
        s->data[k] = malloc(32 + part + 1);
        char md5[33];
        wr_md5_hex(enc + off, part, md5);
        memcpy(s->data[k], md5, 32);
        memcpy(s->data[k] + 32, enc + off, part);
        s->len[k] = 32 + part;
        off += part;
    }
    free(enc);
}

static void free_shards(shards_t* s) {
    for (size_t k = 0; k < s->count; ++k) free(s->data[k]);
}

static uint8_t* sample_plain(size_t i, size_t* len) {
    static const char* const heads[] = {
        "<p>\xe4\xbd\xa0\xe5\xa5\xbd</p>",  // 你好
        "<?xml version=\"1.0\"?><html><head><title>t</title></head><body><h2>\xe7\xac\xac\xe4\xb8\x80\xe7\xab\xa0</h2>",
        "PK\x03\x04 whole-book zip marker",
        "plain text line one\nline two\n",
    };
    static const size_t sizes[] = {12, 40, 333, 1024, 4097, 65536, 250000};
    size_t n = sizes[i % (sizeof(sizes) / sizeof(sizes[0]))];
    uint8_t* p = malloc(n + 1);
    const char* h = heads[i % 4];
    for (size_t k = 0; k < n; ++k) p[k] = k < strlen(h) ? (uint8_t)h[k] : (uint8_t)("\xe5\xad\x97 ab<>&\n"[k % 9]);
    *len = n;
    return p;
}

#define SAMPLE_COUNT 14

static int run_shards(const char* dir) {
    char path[512];
    snprintf(path, sizeof(path), "%s/manifest.txt", dir);
    FILE* m = fopen(path, "w");
    if (!m) return 2;
    for (size_t i = 0; i < SAMPLE_COUNT; ++i) {
        size_t len;
        uint8_t* plain = sample_plain(i, &len);
        shards_t s;
        make_shards(plain, len, i % 2 ? 2 : 3, &s);
        fprintf(m, "%zu %zu\n", i, s.count);
        for (size_t k = 0; k < s.count; ++k) {
            snprintf(path, sizeof(path), "%s/s%zu_%zu.bin", dir, i, k);
            FILE* f = fopen(path, "wb");
            fwrite(s.data[k], 1, s.len[k], f);
            fclose(f);
        }
        char md5[33];
        wr_md5_hex(plain, len, md5);
        printf("decode[%zu]\t%s\n", i, md5);
        free_shards(&s);
        free(plain);
    }
    fclose(m);
    return 0;
}

// ---------------------------------------------------------------------------------------------
static void test_decode_roundtrip(void) {
    for (size_t i = 0; i < SAMPLE_COUNT; ++i) {
        size_t len;
        uint8_t* plain = sample_plain(i, &len);
        shards_t s;
        make_shards(plain, len, i % 2 ? 2 : 3, &s);
        for (size_t k = 0; k < s.count; ++k) CHECK(wr_shard_valid(s.data[k], s.len[k]));
        size_t dl = 0;
        uint8_t* dec = wr_decode_shards((const uint8_t* const*)s.data, s.len, s.count, &dl);
        CHECK(dec && dl == len && !memcmp(dec, plain, len));
        free(dec);
        s.data[0][s.len[0] - 1] ^= 1;  // 破坏一个字节，MD5 应失败 / corrupt one byte; MD5 must fail
        CHECK(!wr_shard_valid(s.data[0], s.len[0]));
        free_shards(&s);
        free(plain);
    }
    CHECK(!wr_shard_valid((const uint8_t*)"short", 5));
    printf("decode round trip passed (%d samples)\n", SAMPLE_COUNT);
}

static bool contains(const char* hay, const char* needle) { return strstr(hay, needle) != NULL; }

static void test_xhtml(const char* dir) {
    const char* src =
        "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?><!DOCTYPE html>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>HEADTITLE</title>"
        "<style>p{color:red}</style><link rel=\"stylesheet\" href=\"a.css\"/></head>"
        "<body class=\"x\"><h2 class=\"chapterTitle\">\xe7\xac\xac\xe4\xb8\x80\xe7\xab\xa0 &amp; \xe5\xba\x8f</h2>"
        "<p style=\"a\">\xe6\xad\xa3\xe6\x96\x87&nbsp;&hellip;&#x4E2D;&#22269;&unknown;&bad<b>\xe7\xb2\x97</b></p>"
        "<script>alert('<p>x</p>')</script>"
        "<p>note<sup><a class=\"duokan-footnote\" href=\"#n1\"><img src=\"n.png\" alt=\"FOOT\"/></a></sup></p>"
        "<img class=\"qqreader-footnote\" src=\"x.png\" alt=\"QQNOTE\"/>"
        "<div><img src=\"https://res.weread.qq.com/p.jpg\" alt=\"\xe5\x9b\xbe&quot;1&quot;\"/></div>"
        "<aside epub:type=\"footnote\"><p>ASIDE NOTE</p></aside>"
        "<table><tr><td>cell1</td><td>cell2</td></tr></table>"
        "<p>unclosed <em>em <strong>strong</p><p>after</p>"
        "</span></div><br><hr/>bad\xff\xfe utf8 \xc3\x28 ok \xe4\xb8 x < y > z"
        "<!-- comment <p>hidden</p> --><ruby>\xe6\xbc\xa2<rt>han</rt></ruby>"
        "<p>trunc";
    size_t n = 0;
    char* x = wr_xhtml_from_html((const uint8_t*)src, strlen(src), "\xe7\xac\xac\xe4\xb8\x80\xe7\xab\xa0 <1>", &n);
    CHECK(x && n == strlen(x));
    CHECK(contains(x, "<title>\xe7\xac\xac\xe4\xb8\x80\xe7\xab\xa0 &lt;1&gt;</title>"));
    CHECK(!contains(x, "HEADTITLE"));
    CHECK(!contains(x, "color:red"));
    CHECK(!contains(x, "alert"));
    CHECK(!contains(x, "FOOT") && !contains(x, "QQNOTE") && !contains(x, "ASIDE NOTE"));
    CHECK(contains(x, "<h2>\xe7\xac\xac\xe4\xb8\x80\xe7\xab\xa0 &amp; \xe5\xba\x8f</h2>"));
    CHECK(contains(x, "\xe6\xad\xa3\xe6\x96\x87\xc2\xa0\xe2\x80\xa6\xe4\xb8\xad\xe5\x9b\xbd&amp;unknown;&amp;bad<b>"));
    CHECK(contains(x, "\xe5\x9b\xbe\"1\""));  // alt 文本保留 / alt text kept
    CHECK(!contains(x, "<img") && !contains(x, "style=") && !contains(x, "class="));
    CHECK(contains(x, "<div><div>cell1cell2</div></div>"));
    CHECK(contains(x, "<p>unclosed <em>em <strong>strong</strong></em></p><p>after</p>"));
    CHECK(contains(x, "<br/><hr/>"));
    CHECK(contains(x, "bad\xef\xbf\xbd\xef\xbf\xbd utf8 \xef\xbf\xbd( ok \xef\xbf\xbd"));
    CHECK(contains(x, "x &lt; y &gt; z"));
    CHECK(!contains(x, "hidden") && !contains(x, "han"));
    CHECK(contains(x, "\xe6\xbc\xa2"));
    CHECK(contains(x, "</body>"));
    char path[512];
    snprintf(path, sizeof(path), "%s/sanitized.xhtml", dir);  // 交给脚本做 XML 良构检查 / for the XML check
    FILE* f = fopen(path, "wb");
    CHECK(f && fwrite(x, 1, n, f) == n);
    if (f) fclose(f);
    free(x);

    const char* txt = "\xe7\xac\xac\xe4\xb8\x80\xe7\xab\xa0\r\n\r\n  \xe3\x80\x80\xe6\xad\xa3\xe6\x96\x87 a&b<c>  \n\nlast";
    x = wr_xhtml_from_text((const uint8_t*)txt, strlen(txt), "T", &n);
    CHECK(x && contains(x, "<p>\xe7\xac\xac\xe4\xb8\x80\xe7\xab\xa0</p>\n<p>\xe3\x80\x80\xe6\xad\xa3\xe6\x96\x87 a&amp;b&lt;c&gt;</p>\n<p>last</p>"));
    free(x);

    CHECK(wr_html_has_allowed_tag((const uint8_t*)"<div>x</div>", 12));
    CHECK(!wr_html_has_allowed_tag((const uint8_t*)"<html><body>x", 13));
    CHECK(wr_is_json_object((const uint8_t*)"  {\"a\":1}", 9));
    CHECK(wr_has_session_error((const uint8_t*)"{\"errcode\":-2012}", 17));
    printf("xhtml sanitiser passed\n");
}

static void test_strings(void) {
    char out[128];
    wr_utf8_copy(out, 8, "\xe4\xb9\xa6\xe5\x90\x8d\xe5\xad\x97");  // 3 个汉字，容量 8 只放下 2 个 / 3 hanzi, cap 8 fits 2
    CHECK(!strcmp(out, "\xe4\xb9\xa6\xe5\x90\x8d"));
    wr_utf8_copy(out, sizeof(out), "a\xffz\xe4\xb9");
    CHECK(!strcmp(out, "az"));
    wr_sanitize_filename(" .a\\b/c:d*e?f\"g<h>i|j\x01k. ", "id", out, sizeof(out), 80);
    CHECK(!strcmp(out, "a_b_c_d_e_f_g_h_i_j_k"));
    wr_sanitize_filename("...", "3300048397", out, sizeof(out), 80);
    CHECK(!strcmp(out, "3300048397"));
    wr_sanitize_filename(NULL, NULL, out, sizeof(out), 80);
    CHECK(!strcmp(out, "weread"));
    char long_title[400] = {0};
    for (int i = 0; i < 100; ++i) strcat(long_title, "\xe4\xb9\xa6");
    wr_sanitize_filename(long_title, "x", out, sizeof(out), 80);
    CHECK(strlen(out) == 78);  // 26 个汉字 = 78 字节 ≤ 80 / 26 hanzi = 78 bytes
    // AJie：截断后尾部的点和空格也要去掉（FAT 不允许），四字节字符整字保留或整字丢弃。
    // AJie: dots/spaces left at the end after truncation are trimmed (FAT forbids them); 4-byte chars stay whole.
    char dotted[128] = {0};
    for (int i = 0; i < 9; ++i) strcat(dotted, "abcdefgh");  // 72 字节 / 72 bytes
    strcat(dotted, "abcdef. .xyz");                         // 第 79–80 字节是 ". " / bytes 79-80 are ". "
    wr_sanitize_filename(dotted, "x", out, sizeof(out), 80);
    CHECK(strlen(out) == 78 && out[77] == 'f');
    wr_sanitize_filename("\xf0\x9f\x93\x96 \xe4\xb9\xa6:\xe5\x90\x8d?", "x", out, sizeof(out), 80);
    CHECK(!strcmp(out, "\xf0\x9f\x93\x96 \xe4\xb9\xa6_\xe5\x90\x8d_"));
    wr_sanitize_filename("ab\xf0\x9f\x93\x96", "x", out, sizeof(out), 5);  // 放不下整个 emoji / emoji does not fit
    CHECK(!strcmp(out, "ab"));
    // 最长书名下的派生路径都放得进 weread.c 的缓冲。/ Derived paths for the longest title fit weread.c's buffers.
    wr_sanitize_filename(long_title, "x", out, sizeof(out), 80);
    char final_path[300], sidecar_part[330];
    CHECK(snprintf(final_path, sizeof(final_path), "%s/%s.epub", "/sdcard/books", out) < (int)sizeof(final_path));
    CHECK(snprintf(sidecar_part, sizeof(sidecar_part), "%s.weread.json.part", final_path) < (int)sizeof(sidecar_part));
    char q[64];
    CHECK(wr_json_quote("a\"b\\c\n\x01", q, sizeof(q)) != SIZE_MAX && !strcmp(q, "\"a\\\"b\\\\c\\n\\u0001\""));
    CHECK(wr_json_quote("abc", q, 4) == SIZE_MAX);
    wr_chapter_ref_t ch[2] = {{"1", 1, "\xe5\xba\x8f"}, {"77", 3, "Ch \"2\""}};
    size_t sl = 0;
    char* side = wr_sidecar_build("3300048397", "\xe4\xb9\xa6", ch, 2, &sl);
    CHECK(side && !strcmp(side, "{\"v\":1,\"bookId\":\"3300048397\",\"title\":\"\xe4\xb9\xa6\",\"chapters\":[\n"
                                "{\"uid\":\"1\",\"idx\":1,\"title\":\"\xe5\xba\x8f\"},\n"
                                "{\"uid\":\"77\",\"idx\":3,\"title\":\"Ch \\\"2\\\"\"}\n]}\n"));
    free(side);
    char ck[64] = "";
    CHECK(wr_cookie_merge(ck, sizeof(ck), "wr_vid", 6, "123", 3) && !strcmp(ck, "wr_vid=123"));
    CHECK(wr_cookie_merge(ck, sizeof(ck), "wr_skey", 7, "abc", 3) && !strcmp(ck, "wr_vid=123; wr_skey=abc"));
    CHECK(wr_cookie_merge(ck, sizeof(ck), "wr_vid", 6, "98765", 5) && !strcmp(ck, "wr_vid=98765; wr_skey=abc"));
    CHECK(wr_cookie_merge(ck, sizeof(ck), "wr_vid", 6, "", 0) && !strcmp(ck, "wr_skey=abc"));
    CHECK(!wr_cookie_merge(ck, sizeof(ck), "sid", 3, "x", 1));          // 只收 wr_* / wr_* only
    CHECK(!wr_cookie_merge(ck, sizeof(ck), "wr_x", 4, "a;b", 3));       // 值不能含 ; / no ';' in values
    char url[256];
    CHECK(wr_reader_url("3300048397", "1", url, sizeof(url)) && !strncmp(url, "https://weread.qq.com/web/reader/", 33));
    printf("string helpers passed\n");
}

static bool write_epub(const char* path, size_t chapters, bool cancel) {
    wr_epub_t* e = wr_epub_begin(path, "3300048397", "\xe6\xb5\x8b\xe8\xaf\x95\xe4\xb9\xa6 & <Test>", "\xe4\xbd\x9c\xe8\x80\x85");
    if (!e) return false;
    for (size_t i = 0; i < chapters; ++i) {
        char title[64], body[512];
        snprintf(title, sizeof(title), "\xe7\xac\xac %zu \xe7\xab\xa0 <%zu>", i + 1, i);
        snprintf(body, sizeof(body),
                 "<h2>\xe7\xac\xac %zu \xe7\xab\xa0</h2><p>\xe8\xbf\x99\xe6\x98\xaf\xe6\xad\xa3\xe6\x96\x87 %zu "
                 "&amp; more text for chapter.</p>",
                 i + 1, i);
        size_t n;
        char* x = wr_xhtml_from_html((const uint8_t*)body, strlen(body), title, &n);
        if (!x || !wr_epub_add_chapter(e, title, x, n)) {
            free(x);
            wr_epub_abort(e);
            return false;
        }
        free(x);
    }
    if (cancel) {
        wr_epub_abort(e);
        return false;
    }
    return wr_epub_finish(e);
}

static void test_epub(const char* dir) {
    char path[512];
    struct stat st;
    snprintf(path, sizeof(path), "%s/small.epub", dir);
    CHECK(write_epub(path, 4, false));
    snprintf(path, sizeof(path), "%s/large.epub", dir);
    CHECK(write_epub(path, 1500, false));
    snprintf(path, sizeof(path), "%s/cancelled.epub", dir);
    CHECK(!write_epub(path, 3, true));
    CHECK(stat(path, &st) != 0);  // 取消后不留半成品 / no partial file after cancel
    snprintf(path, sizeof(path), "%s/empty.epub", dir);
    wr_epub_t* e = wr_epub_begin(path, "1", "t", "a");
    CHECK(e && !wr_epub_finish(e));  // 零章节算失败并删除 / zero chapters fails and deletes
    CHECK(stat(path, &st) != 0);

    // mimetype 必须是第一个、存储、无 extra。/ mimetype must be first, stored, without extra.
    snprintf(path, sizeof(path), "%s/small.epub", dir);
    FILE* f = fopen(path, "rb");
    uint8_t h[58];
    CHECK(f && fread(h, 1, sizeof(h), f) == sizeof(h));
    if (f) fclose(f);
    CHECK(h[0] == 'P' && h[1] == 'K' && h[2] == 3 && h[3] == 4 && h[8] == 0 && h[26] == 8 && h[28] == 0 &&
          !memcmp(h + 30, "mimetypeapplication/epub+zip", 28));
    printf("epub writer passed\n");

#ifdef WR_TEST_BOOK_EPUB
    for (int which = 0; which < 2; ++which) {
        snprintf(path, sizeof(path), "%s/%s.epub", dir, which ? "large" : "small");
        book_epub_t* book = NULL;
        CHECK(book_epub_open(path, &book) == ESP_OK && book);
        if (!book) continue;
        size_t count = book_epub_chapter_count(book);
        CHECK(count == (which ? 1500u : 4u));
        char title[160];
        CHECK(book_epub_chapter_title(book, 0, title, sizeof(title)) == ESP_OK);
        CHECK(!strcmp(title, "\xe7\xac\xac 1 \xe7\xab\xa0 <0>"));
        CHECK(book_epub_chapter_title(book, count - 1, title, sizeof(title)) == ESP_OK);
        char want[64];
        snprintf(want, sizeof(want), "\xe7\xac\xac %zu \xe7\xab\xa0 <%zu>", count, count - 1);
        CHECK(!strcmp(title, want));
        html_text_t text = {0};
        CHECK(book_epub_load(book, count - 1, &text) == ESP_OK);
        CHECK(text.utf8 && strstr(text.utf8, "\xe8\xbf\x99\xe6\x98\xaf\xe6\xad\xa3\xe6\x96\x87"));
        CHECK(text.count >= 2 && text.blocks[0].heading);
        html_text_free(&text);
        book_epub_close(book);
        char t[160] = {0}, a[64] = {0};
        CHECK(book_epub_info(path, t, sizeof(t), a, sizeof(a), NULL, NULL, 0) == ESP_OK);
        CHECK(!strcmp(t, "\xe6\xb5\x8b\xe8\xaf\x95\xe4\xb9\xa6 & <Test>") && !strcmp(a, "\xe4\xbd\x9c\xe8\x80\x85"));
    }
    printf("AJie book_epub open passed (small: 4 chapters, large: 1500 chapters)\n");
#endif
}

int main(int argc, char** argv) {
    if (argc >= 2 && !strcmp(argv[1], "vectors")) return run_vectors();
    if (argc >= 3 && !strcmp(argv[1], "shards")) return run_shards(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "selftest")) {
        test_decode_roundtrip();
        test_xhtml(argv[2]);
        test_strings();
        test_epub(argv[2]);
        if (failures) {
            fprintf(stderr, "%d check(s) failed\n", failures);
            return 1;
        }
        printf("weread selftest passed\n");
        return 0;
    }
    fprintf(stderr, "usage: %s vectors | shards <dir> | selftest <dir>\n", argv[0]);
    return 2;
}
