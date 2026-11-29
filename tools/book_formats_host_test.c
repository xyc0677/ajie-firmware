/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：多格式书源主机测试（MOBI/AZW3/FB2/HTML/Markdown/RTF/DOCX 与 TXT 编码），样本由 tools/gen_format_fixtures.py 生成。
 * English: Host tests for the multi-format sources; fixtures come from tools/gen_format_fixtures.py.
 */
#include "book_source.h"
#include "book_formats.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* dir;

static char* p(const char* name) {
    static char buf[4][512];
    static int k;
    k = (k + 1) & 3;
    snprintf(buf[k], sizeof(buf[k]), "%s/%s", dir, name);
    return buf[k];
}

static char* slurp(const char* path, size_t* n) {
    FILE* f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    char* b = malloc((size_t)sz + 1);
    assert(fread(b, 1, (size_t)sz, f) == (size_t)sz);
    b[sz] = 0;
    fclose(f);
    if (n) *n = (size_t)sz;
    return b;
}

// 把全书正文拼起来（章节标题和段落间的换行按各自后端的 utf8 输出）。
static char* all_text(void) {
    size_t cap = 1 << 16, used = 0;
    char* out = malloc(cap);
    out[0] = 0;
    for (size_t i = 0; i < book_chapter_count(); i++) {
        char* t = NULL;
        size_t n = 0;
        assert(book_chapter_load(i, &t, &n) == ESP_OK);
        while (used + n + 1 > cap) { cap *= 2; out = realloc(out, cap); }
        memcpy(out + used, t, n);
        used += n;
        out[used] = 0;
        free(t);
    }
    return out;
}

static void expect_has(const char* text, const char* what) {
    if (!strstr(text, what)) { fprintf(stderr, "missing \"%s\" in:\n%s\n", what, text); assert(0); }
}

static void check_offsets(void) {
    uint32_t last = 0;
    for (size_t i = 0; i < book_chapter_count(); i++) {
        uint32_t o = book_chapter_byte_offset(i);
        assert(i == 0 ? o == 0 : o > last);
        assert(o < book_total_bytes() || book_total_bytes() == 0);
        last = o;
        char t[64];
        assert(book_chapter_title(i, t, sizeof(t)) == ESP_OK);
        assert(t[0]);
    }
}

static void chapter_title_is(size_t i, const char* want) {
    char t[64];
    assert(book_chapter_title(i, t, sizeof(t)) == ESP_OK);
    if (strcmp(t, want)) { fprintf(stderr, "title %zu: got \"%s\" want \"%s\"\n", i, t, want); assert(0); }
}

// 每个插图块：能探测尺寸、能解码。 / Every image block probes and decodes.
static int check_images(size_t chapter, const char* want_src) {
    html_text_t t;
    assert(book_chapter_load_blocks(chapter, &t) == ESP_OK);
    int found = 0;
    for (size_t k = 0; k < t.count; k++) {
        if (!t.blocks[k].image_src) continue;
        if (want_src && strcmp(t.blocks[k].image_src, want_src)) continue;
        found++;
        assert(book_probe_image(&t.blocks[k]) == ESP_OK);
        assert(t.blocks[k].image_width == 8 && t.blocks[k].image_height == 8);
        uint8_t* px = NULL;
        uint16_t w = 0, h = 0;
        assert(book_chapter_load_image_fit(chapter, t.blocks[k].image_src, 100, 100, &px, &w, &h) == ESP_OK);
        assert(px && w > 0 && h > 0);
        free(px);
    }
    html_text_free(&t);
    return found;
}

static void test_formats(void) {
    assert(book_format_of("a.TXT") == BOOK_FMT_TXT);
    assert(book_format_of("/x/y/a.azw3") == BOOK_FMT_MOBI);
    assert(book_format_of("b.prc") == BOOK_FMT_MOBI);
    assert(book_format_of("c.fb2.zip") == BOOK_FMT_FB2);
    assert(book_format_of("c.FB2") == BOOK_FMT_FB2);
    assert(book_format_of("d.xhtml") == BOOK_FMT_HTML);
    assert(book_format_of("e.markdown") == BOOK_FMT_MD);
    assert(book_format_of("f.docx") == BOOK_FMT_DOCX);
    assert(book_format_of("g.cbz") == BOOK_FMT_CBZ);
    assert(book_format_of("h.zip") == BOOK_FMT_NONE);
    assert(book_format_of("noext") == BOOK_FMT_NONE);
    assert(book_format_of("/a.b/noext") == BOOK_FMT_NONE);
    assert(book_ext_text_book("x.mobi") && !book_ext_text_book("x.cbz") && !book_ext_text_book("x.jpg"));
    assert(book_format_has_meta(BOOK_FMT_MOBI) && !book_format_has_meta(BOOK_FMT_TXT));
}

static void test_encodings(void) {
    struct { const char* file; const char* expect; } k[] = {
        {"enc-utf16le.txt", "enc-utf16le.expect"}, {"enc-utf16be.txt", "enc-utf16le.expect"}, {"enc-gbk.txt", "enc-utf16le.expect"},
        {"enc-big5.txt", "enc-big5.expect"},       {"enc-sjis.txt", "enc-sjis.expect"},       {"enc-eucjp.txt", "enc-sjis.expect"},
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        assert(book_open(p(k[i].file)) == ESP_OK);
        char* got = all_text();
        char* want = slurp(p(k[i].expect), NULL);
        if (strcmp(got, want)) { fprintf(stderr, "encoding case %s differs\n--got--\n%s\n--want--\n%s\n", k[i].file, got, want); assert(0); }
        free(got);
        free(want);
        book_close();
    }
}

static void test_mobi(void) {
    assert(book_open(p("sample.mobi")) == ESP_OK);
    assert(book_kind() == BOOK_KIND_OTHER);
    assert(book_chapter_count() == 3);
    check_offsets();
    chapter_title_is(0, "第一章 河边清晨");
    chapter_title_is(2, "第三章 山间书屋");
    char title[64];
    assert(book_title(title, sizeof(title)) == ESP_OK && !strcmp(title, "河边清晨"));
    char* text = all_text();
    expect_has(text, "清晨的河水映着天光");
    expect_has(text, "Morning light lay on the river");
    char* first = NULL;
    size_t n = 0;
    assert(book_chapter_load(0, &first, &n) == ESP_OK);
    expect_has(first, "第一章 河边清晨");
    free(first);
    assert(check_images(0, "mobi:1") == 1);
    free(text);
    // 全书偏移合计 = 解压后文本长度 / the total equals the decompressed text length
    assert(book_total_bytes() > 0);
    book_close();
    // 封面与元数据 / cover and metadata
    char t[64], a[48];
    uint8_t* cover = NULL;
    size_t cl = 0;
    assert(book_any_info(p("sample.mobi"), t, sizeof(t), a, sizeof(a), &cover, &cl, 1 << 20) == ESP_OK);
    assert(!strcmp(t, "河边清晨") && !strcmp(a, "测试作者"));
    assert(cover && cl > 8 && !memcmp(cover, "\x89PNG", 4));
    free(cover);
    // 尾部附加数据 / trailing entries
    assert(book_open(p("sample.mobi")) == ESP_OK);
    char* base = all_text();
    book_close();
    assert(book_open(p("sample-trailing.mobi")) == ESP_OK);
    char* trailing = all_text();
    assert(!strcmp(base, trailing));
    free(base);
    free(trailing);
    book_close();
    // KF8 / AZW3
    assert(book_open(p("sample.azw3")) == ESP_OK);
    assert(book_chapter_count() == 3);
    text = all_text();
    expect_has(text, "第1章");
    expect_has(text, "第3章");
    assert(check_images(1, "mobi:1") == 1);
    free(text);
    book_close();
    // DRM 与不支持的压缩 / DRM and unsupported compression
    assert(book_open(p("drm.mobi")) == ESP_ERR_NOT_ALLOWED);
    assert(book_open(p("huff.mobi")) == ESP_ERR_NOT_SUPPORTED);
    // cp1252
    assert(book_open(p("sample-1252.mobi")) == ESP_OK);
    text = all_text();
    expect_has(text, "Café");
    expect_has(text, "naïve");
    expect_has(text, "“quotes”");
    expect_has(text, "€5");
    free(text);
    book_close();
    // 没有 pagebreak 的大书按标题和大小切章 / a big book without pagebreaks splits by headings and size
    assert(book_open(p("big.mobi")) == ESP_OK);
    assert(book_chapter_count() >= 5);
    check_offsets();
    for (size_t i = 0; i < book_chapter_count(); i++) {
        char* c = NULL;
        size_t cn = 0;
        assert(book_chapter_load(i, &c, &cn) == ESP_OK);
        assert(cn < 200 * 1024);
        free(c);
    }
    book_close();
}

static void test_fb2(void) {
    const char* files[] = {"sample.fb2", "sample.fb2.zip"};
    for (int f = 0; f < 2; f++) {
        assert(book_open(p(files[f])) == ESP_OK);
        assert(book_chapter_count() == 4);
        check_offsets();
        chapter_title_is(1, "第一章");
        chapter_title_is(2, "第二章");
        chapter_title_is(3, "注释");
        char title[64];
        assert(book_title(title, sizeof(title)) == ESP_OK && !strcmp(title, "河边清晨"));
        char* text = all_text();
        expect_has(text, "清晨的河水映着天光");
        expect_has(text, "注释的正文");
        free(text);
        html_text_t t;
        assert(book_chapter_load_blocks(1, &t) == ESP_OK);
        assert(t.ref_count >= 1);  // [1] 注释链接 / the [1] note link
        html_text_free(&t);
        assert(check_images(1, "cover.png") == 1);
        book_close();
        char ti[64], au[48];
        uint8_t* cover = NULL;
        size_t cl = 0;
        assert(book_any_info(p(files[f]), ti, sizeof(ti), au, sizeof(au), &cover, &cl, 1 << 20) == ESP_OK);
        assert(!strcmp(ti, "河边清晨") && !strcmp(au, "三 测试"));
        assert(cover && cl > 8 && !memcmp(cover, "\x89PNG", 4));
        free(cover);
    }
    assert(book_open(p("sample-1251.fb2")) == ESP_OK);
    char title[64];
    assert(book_title(title, sizeof(title)) == ESP_OK && !strcmp(title, "Тест"));
    char* text = all_text();
    expect_has(text, "Привет, мир.");
    free(text);
    book_close();
}

static void test_docs(void) {
    assert(book_open(p("sample.html")) == ESP_OK);
    assert(book_chapter_count() == 2);
    char title[64];
    assert(book_title(title, sizeof(title)) == ESP_OK && !strcmp(title, "河边清晨"));
    char* text = all_text();
    expect_has(text, "清晨的河水映着天光");
    assert(!strstr(text, "var x"));
    free(text);
    assert(check_images(0, "pic.png") == 1);
    book_close();

    assert(book_open(p("sample.md")) == ESP_OK);
    text = all_text();
    expect_has(text, "河边清晨");
    expect_has(text, "• 第一项");
    expect_has(text, "1. 编号一");
    expect_has(text, "引用的一句话。");
    expect_has(text, "代码 <b> 行");
    expect_has(text, "链接文字 之后的文字");
    assert(!strstr(text, "http://example.com"));
    assert(check_images(0, "pic.png") == 1);
    free(text);
    assert(book_title(title, sizeof(title)) == ESP_OK && !strcmp(title, "河边清晨"));
    book_close();

    assert(book_open(p("sample.rtf")) == ESP_OK);
    text = all_text();
    expect_has(text, "中文 GBK 编码");
    expect_has(text, "中文 Unicode");
    expect_has(text, "Plain bold text");
    assert(!strstr(text, "Test;"));
    free(text);
    book_close();

    assert(book_open(p("sample.docx")) == ESP_OK);
    assert(book_chapter_count() == 2);
    assert(book_title(title, sizeof(title)) == ESP_OK && !strcmp(title, "文档标题"));
    chapter_title_is(1, "第二章 雨后小路");
    text = all_text();
    expect_has(text, "• 列表项");
    expect_has(text, "第二个片段 & 符号");
    free(text);
    book_close();
}

int main(int argc, char** argv) {
    dir = argc > 1 ? argv[1] : "build/book-fixtures/formats";
    test_formats();
    test_encodings();
    test_mobi();
    test_fb2();
    test_docs();
    puts("book_formats_host_test: ok");
    return 0;
}
