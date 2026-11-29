/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：第二批格式主机测试：MOBI 的 NCX 目录与脚注链接、KF8 骨架/片段/NCX、HUFF/CDIC、章节表缓存、DOCX 表格/图片/脚注、文字型 PDF，
 *       以及对这些样本的截断/乱改模糊测试。样本由 tools/gen_format_fixtures2.py 生成。
 * English: Second-batch format host tests: MOBI NCX contents and footnote links, KF8 skeleton/fragments/NCX, HUFF/CDIC, the chapter-table
 *          cache, DOCX tables/images/footnotes, text PDFs, and truncate/mangle fuzzing of those samples. Fixtures come from tools/gen_format_fixtures2.py. */
#include "book_comic.h"
#include "book_epub.h"
#include "book_formats.h"
#include "book_source.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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

static void expect_has(const char* text, const char* what) {
    if (!strstr(text, what)) { fprintf(stderr, "missing \"%s\" in:\n%s\n", what, text); assert(0); }
}

static char* chapter_text(size_t i) {
    char* t = NULL;
    size_t n = 0;
    assert(book_chapter_load(i, &t, &n) == ESP_OK);
    return t;
}

static char* all_text(void) {
    size_t cap = 1 << 16, used = 0;
    char* out = malloc(cap);
    out[0] = 0;
    for (size_t i = 0; i < book_chapter_count(); i++) {
        char* t = chapter_text(i);
        size_t n = strlen(t);
        while (used + n + 1 > cap) { cap *= 2; out = realloc(out, cap); }
        memcpy(out + used, t, n + 1);
        used += n;
        free(t);
    }
    return out;
}

// 章 i 里是否有指向 id 的链接，且该 id 也有锚点。 / Does chapter i hold a link whose target id also has an anchor?
static int linked_anchors(size_t i, char* first_id, size_t cap) {
    html_text_t t = {0};
    assert(book_chapter_load_blocks(i, &t) == ESP_OK);
    int hits = 0;
    for (size_t r = 0; r < t.ref_count; r++) {
        for (size_t a = 0; a < t.anchor_count; a++) {
            if (!strcmp(t.refs[r].id, t.anchors[a].id)) {
                if (!hits && first_id) snprintf(first_id, cap, "%s", t.refs[r].id);
                hits++;
            }
        }
    }
    html_text_free(&t);
    return hits;
}

static void test_ncx6(void) {
    assert(book_open(p("ncx6.mobi")) == ESP_OK);
    assert(book_chapter_count() == 4);  // 前言 + 三章；二级条目被忽略 / preface + three chapters; the sub-section is ignored
    char t[64];
    assert(book_chapter_title(0, t, sizeof(t)) == ESP_OK);
    assert(!strncmp(t, "前言", 6));
    assert(book_chapter_title(1, t, sizeof(t)) == ESP_OK && !strcmp(t, "第一章 河边清晨"));
    assert(book_chapter_title(2, t, sizeof(t)) == ESP_OK && !strcmp(t, "第二章 雨后小路"));
    assert(book_chapter_title(3, t, sizeof(t)) == ESP_OK && !strcmp(t, "第三章 山间书屋"));
    char* c1 = chapter_text(1);
    expect_has(c1, "河水映着天光");
    expect_has(c1, "注释的正文");
    free(c1);
    char id[32] = "";
    assert(linked_anchors(1, id, sizeof(id)) >= 1);  // filepos 脚注链接 → #fpN 与锚点 / the filepos footnote link → #fpN with an anchor
    assert(!strncmp(id, "fp", 2));
    uint32_t last = 0;
    for (size_t i = 0; i < book_chapter_count(); i++) { assert(book_chapter_byte_offset(i) >= last); last = book_chapter_byte_offset(i); }
    book_close();
    // 第二次打开走章节表缓存：结果必须一模一样。 / The second open reads the chapter-table cache and must give the same result.
    struct stat st;
    assert(stat("build/book-fixtures/.ajie/cache/open", &st) == 0);
    assert(book_open(p("ncx6.mobi")) == ESP_OK);
    assert(book_chapter_count() == 4);
    assert(book_chapter_title(2, t, sizeof(t)) == ESP_OK && !strcmp(t, "第二章 雨后小路"));
    assert(linked_anchors(1, id, sizeof(id)) >= 1);
    book_close();
}

static void test_kf8(void) {
    assert(book_open(p("kf8.azw3")) == ESP_OK);
    size_t n = 0;
    char* expect = slurp(p("kf8.expect"), &n);
    assert(book_chapter_count() == 3);  // 第一个骨架没有可见文字，并进第一章 / the first skeleton has no visible text and folds into chapter one
    char joined[256] = "", t[64];
    for (size_t i = 0; i < 3; i++) {
        assert(book_chapter_title(i, t, sizeof(t)) == ESP_OK);
        if (i) strcat(joined, "|");
        strcat(joined, t);
    }
    if (strcmp(joined, expect)) { fprintf(stderr, "kf8 titles: %s != %s\n", joined, expect); assert(0); }
    free(expect);
    char* c0 = chapter_text(0);
    expect_has(c0, "第1章 样章");
    expect_has(c0, "脚注正文：KF8 的注释");
    assert(!strstr(c0, "kindle:pos"));
    free(c0);
    char id[32];
    assert(linked_anchors(0, id, sizeof(id)) >= 1);  // kindle:pos:fid 脚注链接 / the kindle:pos:fid footnote link
    char* c2 = chapter_text(2);
    expect_has(c2, "第3章 样章");
    free(c2);
    book_close();
}

static void test_huff(void) {
    assert(book_open(p("huff2.mobi")) == ESP_OK);
    char* all = all_text();
    expect_has(all, "第1章");
    expect_has(all, "第3章");
    expect_has(all, "清晨的河水映着天光");
    expect_has(all, "我们带上纸笔，沿着岸边的小路记录今天看到的景色。");
    expect_has(all, "每一次出发都有新的发现");
    free(all);
    book_close();
}

static void test_docx2(void) {
    assert(book_open(p("sample2.docx")) == ESP_OK);
    assert(book_chapter_count() == 2);
    char* c0 = chapter_text(0);
    expect_has(c0, "姓名 | 地点 | 数量");
    expect_has(c0, "小明 | 河边 石桥 | 3");
    expect_has(c0, "表格之后的文字。");
    expect_has(c0, "[1] 第一条脚注的文字");
    expect_has(c0, "[2] 第二条脚注的文字");
    free(c0);
    char* c1 = chapter_text(1);
    assert(!strstr(c1, "脚注"));  // 注释放在所在章末，不漏到下一章 / the notes stay at the end of their chapter
    free(c1);
    char id[32];
    assert(linked_anchors(0, id, sizeof(id)) >= 2);
    // 图片：行内图，能探测尺寸也能解码。 / The inline image: size probing and decoding both work.
    html_text_t t = {0};
    assert(book_chapter_load_blocks(0, &t) == ESP_OK);
    int imgs = 0;
    for (size_t b = 0; b < t.count; b++) {
        if (!t.blocks[b].image_src) continue;
        imgs++;
        assert(!strcmp(t.blocks[b].image_src, "docx:word/media/image1.png"));
        assert(book_probe_image(&t.blocks[b]) == ESP_OK && t.blocks[b].image_width == 16 && t.blocks[b].image_height == 16);
        uint8_t* px = NULL;
        uint16_t w = 0, h = 0;
        assert(book_chapter_load_image_fit(0, t.blocks[b].image_src, 100, 100, &px, &w, &h) == ESP_OK && w == 16 && h == 16);
        free(px);
    }
    assert(imgs == 1);
    html_text_free(&t);
    book_close();
}

static void test_pdf(void) {
    // 文字型：WinAnsi。 / Text PDF: WinAnsi.
    assert(book_pdf_text_probe(p("text-winansi.pdf")));
    assert(book_pdf_text_pages() == 3);
    char* t = NULL;
    size_t n = 0;
    assert(book_pdf_text_page(0, &t, &n) == ESP_OK);
    expect_has(t, "Chapter One\n");
    expect_has(t, "The river was quiet in the morning, and a small boat slid under the old stone bridge without a sound. We carried paper and pens along the bank.\n");
    expect_has(t, "Café and naïve “quotes” stay readable.");
    expect_has(t, "Kerned words here");
    free(t);
    assert(book_pdf_text_page(1, &t, &n) == ESP_OK);
    expect_has(t, "A long enough first line that ends with a hyphenated word continues here, and the page ends.");
    free(t);
    assert(book_pdf_text_page(2, &t, &n) == ESP_OK);
    expect_has(t, "Third page: the end.");
    free(t);
    // 走书源接口：probe 留下的打开状态被复用。 / Through the source interface: the open state left by the probe is reused.
    assert(book_open(p("text-winansi.pdf")) == ESP_OK);
    assert(book_chapter_count() == 1);
    char title[64];
    assert(book_chapter_title(0, title, sizeof(title)) == ESP_OK && !strcmp(title, "第 1-3 页"));
    char* all = all_text();
    expect_has(all, "Third page: the end.");
    expect_has(all, "Chapter One");
    free(all);
    book_close();
    // MacRoman。 / MacRoman.
    assert(book_pdf_text_probe(p("text-mac.pdf")));
    assert(book_pdf_text_page(0, &t, &n) == ESP_OK);
    expect_has(t, "Café mac");
    free(t);
    book_pdf_text_close();
    // Type0 + ToUnicode + xref 流 + 对象流。 / Type0 + ToUnicode + xref stream + object stream.
    assert(book_pdf_text_probe(p("text-cid.pdf")));
    assert(book_pdf_text_pages() == 1);
    assert(book_pdf_text_page(0, &t, &n) == ESP_OK);
    size_t en = 0;
    char* expect = slurp(p("text-cid.expect"), &en);
    while (n && (t[n - 1] == '\n' || t[n - 1] == ' ')) t[--n] = 0;
    if (strcmp(t, expect)) { fprintf(stderr, "cid page text:\n%s\n!= expected\n%s\n", t, expect); assert(0); }
    assert(book_pdf_text_undecoded() == 0);
    free(expect);
    free(t);
    book_pdf_text_close();
    // 扫描版与加密：不当文字型。 / Scanned and encrypted PDFs are not text PDFs.
    assert(!book_pdf_text_probe(p("scan.pdf")));
    assert(!book_pdf_text_probe(p("encrypted.pdf")));
    assert(book_comic_open(p("scan.pdf")) == ESP_OK);  // 扫描版仍然能按图片书打开 / a scanned PDF still opens as a picture book
    assert(book_comic_pages() == 1);
    book_comic_close();
    assert(book_comic_open(p("encrypted.pdf")) != ESP_OK);
}

/* ---- 模糊：截断与乱改 / Fuzz: truncate and mangle ---- */
static unsigned s_rng = 12345;
static unsigned rnd(void) { s_rng = s_rng * 1103515245u + 12345u; return (s_rng >> 8) & 0xFFFFFF; }

static void exercise(const char* path) {
    book_format_t f = book_format_of(path);
    if (f == BOOK_FMT_PDF) {
        if (book_pdf_text_probe(path)) {
            for (size_t i = 0; i < book_pdf_text_pages() && i < 4; i++) { char* t = NULL; size_t n = 0; if (book_pdf_text_page(i, &t, &n) == ESP_OK) free(t); }
        }
        book_pdf_text_close();
        if (book_comic_open(path) == ESP_OK) { uint8_t* d = NULL; size_t l = 0; if (book_comic_page_bytes(0, &d, &l) == ESP_OK) free(d); }
        book_comic_close();
        return;
    }
    if (book_open(path) != ESP_OK) { book_close(); return; }
    for (size_t i = 0; i < book_chapter_count() && i < 6; i++) {
        html_text_t t = {0};
        if (book_chapter_load_blocks(i, &t) == ESP_OK) html_text_free(&t);
        char title[64];
        (void)book_chapter_title(i, title, sizeof(title));
    }
    book_close();
}

static void fuzz_file(const char* name) {
    size_t n = 0;
    unsigned char* orig = (unsigned char*)slurp(p(name), &n);
    char tmp[512];
    const char* ext = strrchr(name, '.');
    snprintf(tmp, sizeof(tmp), "build/book-fixtures/fuzz%s", ext);
    for (int it = 0; it < 40; it++) {
        unsigned char* b = malloc(n + 1);
        memcpy(b, orig, n);
        size_t len = n;
        if (it % 4 == 0) len = n ? rnd() % n : 0;           // 截断 / truncate
        else for (int k = 0; k < 1 + (int)(rnd() % 6); k++) if (n) b[rnd() % n] = (unsigned char)rnd();  // 乱改几个字节 / mangle a few bytes
        FILE* f = fopen(tmp, "wb");
        assert(f);
        fwrite(b, 1, len, f);
        fclose(f);
        free(b);
        exercise(tmp);
    }
    free(orig);
}

static void test_epub_flags(void) {
    assert(book_epub_layout_flags(p("fixed.epub")) == (BOOK_EPUB_FIXED_LAYOUT | BOOK_EPUB_MEDIA_OVERLAY));
    assert(book_epub_layout_flags(p("sample.docx")) == 0);  // 不是 EPUB / not an EPUB
    assert(book_open(p("fixed.epub")) == ESP_OK);           // 固定版式照常能读 / a fixed-layout book still reads
    char* t = chapter_text(0);
    expect_has(t, "固定版式的一页");
    free(t);
    book_close();
}

int main(int argc, char** argv) {
    dir = argc > 1 ? argv[1] : "build/book-fixtures/formats";
    if (getenv("FUZZ_SEED")) s_rng = (unsigned)atoi(getenv("FUZZ_SEED"));
    test_ncx6();
    test_kf8();
    test_huff();
    test_docx2();
    test_pdf();
    test_epub_flags();
    static const char* const fz[] = {"ncx6.mobi", "kf8.azw3", "huff2.mobi", "sample2.docx", "text-winansi.pdf", "text-cid.pdf", "text-mac.pdf", "scan.pdf"};
    for (size_t i = 0; i < sizeof(fz) / sizeof(fz[0]); i++) fuzz_file(fz[i]);
    printf("book_formats2_host_test: ok\n");
    return 0;
}
