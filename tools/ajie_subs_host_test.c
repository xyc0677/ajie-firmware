/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 主机测试：订阅解析、正文提取、EPUB 写入、微信读书笔记转 Markdown。用 tools/run_ajie_subs_host_test.sh 跑。
 * Host test: feed parsing, content extraction, EPUB writing and WeRead notes to Markdown.
 * Run with tools/run_ajie_subs_host_test.sh.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_epubw.h"
#include "ajie_extract.h"
#include "ajie_wrnotes_fmt.h"

static int s_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); s_fail++; } } while (0)

static void test_dates(void) {
    CHECK(aj_parse_date("Sat, 28 Nov 2026 08:00:00 +0800") == 1795824000LL);
    CHECK(aj_parse_date("Sat, 28 Nov 2026 00:00:00 GMT") == 1795824000LL);
    CHECK(aj_parse_date("2026-11-28T00:00:00Z") == 1795824000LL);
    CHECK(aj_parse_date("2026-11-28T08:00:00.123+08:00") == 1795824000LL);
    CHECK(aj_parse_date("28 Nov 26 00:00 GMT") == 1795824000LL);
    CHECK(aj_parse_date("2026-11-28") == 1795824000LL);
    CHECK(aj_parse_date("nonsense") == 0);
}

static void test_urls(void) {
    char out[256];
    aj_url_join("https://a.com/x/y.html?q=1", "img/p.jpg", out, sizeof(out));
    CHECK(!strcmp(out, "https://a.com/x/img/p.jpg"));
    aj_url_join("https://a.com/x/y.html", "../p.jpg", out, sizeof(out));
    CHECK(!strcmp(out, "https://a.com/p.jpg"));
    aj_url_join("https://a.com/x/y.html", "/p.jpg#f", out, sizeof(out));
    CHECK(!strcmp(out, "https://a.com/p.jpg"));
    aj_url_join("https://a.com/x/y.html", "//cdn.b.com/p.jpg", out, sizeof(out));
    CHECK(!strcmp(out, "https://cdn.b.com/p.jpg"));
    aj_url_join("https://a.com", "p.jpg", out, sizeof(out));
    CHECK(!strcmp(out, "https://a.com/p.jpg"));
    aj_url_join("https://a.com/x/", "http://c.org/z", out, sizeof(out));
    CHECK(!strcmp(out, "http://c.org/z"));
}

typedef struct { int n; char titles[4][192]; char links[4][400]; size_t body[4]; int64_t when[4]; } feed_t;

static bool on_item(const aj_rss_item_t* it, void* user) {
    feed_t* f = user;
    if (f->n < 4) {
        strcpy(f->titles[f->n], it->title);
        strcpy(f->links[f->n], it->link);
        f->body[f->n] = (size_t)(it->body_end - it->body);
        f->when[f->n] = it->when;
    }
    f->n++;
    return true;
}

static void test_rss(void) {
    const char* rss =
        "<?xml version=\"1.0\"?><rss version=\"2.0\" xmlns:content=\"http://purl.org/rss/1.0/modules/content/\">"
        "<channel><title>示例 &amp; 日报</title><link>https://ex.com/</link>"
        "<item><title><![CDATA[第一篇 <b>标题</b>]]></title><link>https://ex.com/1</link>"
        "<pubDate>Sat, 28 Nov 2026 08:00:00 +0800</pubDate><description>&lt;p&gt;摘要&lt;/p&gt;</description>"
        "<content:encoded><![CDATA[<p>正文一</p><p>正文二 <img src=\"/a.jpg\"></p>]]></content:encoded></item>"
        "<item><title>第二篇</title><link>/2</link><guid>g2</guid><description>只有摘要</description></item>"
        "</channel></rss>";
    feed_t f = {0};
    char title[96];
    int n = aj_rss_parse(rss, strlen(rss), "https://ex.com/feed", title, sizeof(title), on_item, &f);
    CHECK(n == 2);
    CHECK(!strcmp(title, "示例 & 日报"));
    CHECK(!strcmp(f.titles[0], "第一篇 标题"));
    CHECK(!strcmp(f.links[1], "https://ex.com/2"));
    CHECK(f.when[0] == 1795824000LL);
    CHECK(f.body[0] > 30);  // content:encoded 优先 / content:encoded wins

    const char* atom =
        "<feed xmlns=\"http://www.w3.org/2005/Atom\"><title type=\"text\">Atom 源</title>"
        "<entry><title>A1</title><link rel=\"alternate\" href=\"https://b.org/a1\"/><id>tag:1</id>"
        "<updated>2026-11-28T00:00:00Z</updated><content type=\"html\">&lt;p&gt;Hello &amp;amp; bye&lt;/p&gt;</content></entry>"
        "</feed>";
    feed_t g = {0};
    n = aj_rss_parse(atom, strlen(atom), "https://b.org/feed", title, sizeof(title), on_item, &g);
    CHECK(n == 1);
    CHECK(!strcmp(title, "Atom 源"));
    CHECK(!strcmp(g.links[0], "https://b.org/a1"));
    CHECK(g.when[0] == 1795824000LL);
    CHECK(aj_rss_parse("<html><body>no</body></html>", 28, "", NULL, 0, on_item, &g) == -1);
}

static void test_blocks(void) {
    const char* html = "<div><h2>小标题</h2><p>第一段&nbsp;文字，<a href=x>链接</a>。</p><script>var x=1;</script>"
                       "<ul><li>甲</li><li>乙</li></ul><blockquote>引用</blockquote><pre>a\nb</pre>"
                       "<img src=\"p.png\" width=1><img data-src=\"q.jpg\" src=\"data:x\"></div>";
    aj_sbuf_t b = {0};
    aj_html_blocks(html, strlen(html), "https://x.com/d/e.html", &b, 4);
    const char* want = "H小标题\nP第一段 文字，链接。\nL甲\nL乙\nQ引用\nCa\nCb\nIhttps://x.com/d/q.jpg\n";
    if (strcmp(b.p, want)) printf("blocks got:\n%s\n", b.p);
    CHECK(!strcmp(b.p, want));
    aj_sbuf_t x = {0};
    aj_blocks_xhtml(b.p, b.len, &x, NULL, NULL);
    CHECK(strstr(x.p, "<pre>a\nb</pre>") != NULL);
    CHECK(strstr(x.p, "<img") == NULL);
    aj_sbuf_t t = {0};
    aj_blocks_text(b.p, b.len, &t);
    CHECK(strstr(t.p, "· 甲") != NULL);
    aj_sb_free(&b);
    aj_sb_free(&x);
    aj_sb_free(&t);
}

static void test_article(void) {
    aj_sbuf_t page = {0};
    aj_sb_str(&page, "<html><head><title>好文章标题 - 某某网站</title></head><body>"
                     "<div class=\"nav\"><a href=/>首页</a><a href=/a>分类一</a><a href=/b>分类二</a></div>"
                     "<div id=\"sidebar\"><p>热门推荐：<a href=1>某某</a>、<a href=2>某某某某某某某某某某</a></p></div>"
                     "<div class=\"article-content\">");
    for (int i = 0; i < 8; i++)
        aj_sb_str(&page, "<p>这是正文的一段文字，内容相当充实，用来测试正文提取的打分规则，逗号越多分数越高，长度也算分。"
                         "再补一些字，让每段超过一百个汉字的长度，这样每段都能拿到满分的长度加成。</p>");
    aj_sb_str(&page, "<p><img src=\"/pic/1.jpg\"></p></div><div class=\"comment\"><p>评论：写得好，写得好，写得好。</p></div>"
                     "<footer>版权所有</footer></body></html>");
    aj_sbuf_t out = {0};
    char title[128];
    bool ok = aj_extract_article(page.p, page.len, "https://news.cn/2026/a.html", &out, title, sizeof(title), 4);
    CHECK(ok);
    CHECK(!strcmp(title, "好文章标题"));
    CHECK(out.p && strstr(out.p, "这是正文的一段文字") != NULL);
    CHECK(out.p && strstr(out.p, "热门推荐") == NULL);
    CHECK(out.p && strstr(out.p, "评论") == NULL);
    CHECK(out.p && strstr(out.p, "Ihttps://news.cn/pic/1.jpg") != NULL);
    // br 分段的老网页。/ An old br-split page.
    aj_sbuf_t old = {0};
    aj_sb_str(&old, "<html><body><table><tr><td class=menu><a href=1>栏目</a></td><td>");
    for (int i = 0; i < 6; i++) aj_sb_str(&old, "　　这一段直接放在单元格里，用两个换行分隔，没有段落标签，老网站常见的写法，逗号，句号。<br><br>");
    aj_sb_str(&old, "</td></tr></table></body></html>");
    aj_sbuf_t o2 = {0};
    ok = aj_extract_article(old.p, old.len, "http://old.cn/", &o2, NULL, 0, 0);
    CHECK(ok);
    CHECK(o2.p && strstr(o2.p, "P这一段直接放在") != NULL);
    CHECK(o2.p && strstr(o2.p, "栏目") == NULL);
    aj_sb_free(&page);
    aj_sb_free(&out);
    aj_sb_free(&old);
    aj_sb_free(&o2);
}

static void test_epub(const char* dir) {
    char path[512];
    snprintf(path, sizeof(path), "%s/test.epub", dir);
    aj_epub_t* e = aj_epub_begin(path, "示例 日报 2026-11-28", "AJie", "2026-11-28T00:00:00Z");
    CHECK(e != NULL);
    static const unsigned char jpg[] = { 0xFF, 0xD8, 0xFF, 0xE0, 0, 0x10, 'J', 'F', 'I', 'F', 0, 0xFF, 0xD9 };
    const char* href = aj_epub_image(e, jpg, sizeof(jpg), false);
    CHECK(href && !strcmp(href, "img/i000.jpg"));
    const char* body = "<h2>第一篇</h2><p>正文 &amp; 内容</p><div class=\"img\"><img src=\"img/i000.jpg\" alt=\"\"/></div>";
    CHECK(aj_epub_chapter(e, "第一篇", body, strlen(body)));
    CHECK(aj_epub_chapter(e, "第二篇 <&>", "<p>二</p>", 10));
    CHECK(aj_epub_finish(e));
}

static void test_notes(void) {
    const char* marks =
        "{\"updated\":[{\"chapterUid\":2,\"markText\":\"第二章的划线\",\"range\":\"10-20\",\"createTime\":1795824000},"
        "{\"chapterUid\":1,\"markText\":\"第一章划线乙\",\"range\":\"50-60\",\"createTime\":1795824000},"
        "{\"chapterUid\":1,\"markText\":\"第一章划线甲\",\"range\":\"5-9\",\"createTime\":1795824000}],"
        "\"chapters\":[{\"chapterUid\":1,\"title\":\"第一章\"},{\"chapterUid\":2,\"title\":\"第二章\"}]}";
    const char* reviews =
        "{\"reviews\":[{\"review\":{\"chapterUid\":1,\"abstract\":\"第一章划线甲\",\"content\":\"我的想法\",\"range\":\"5-9\","
        "\"createTime\":1795824000}},{\"review\":{\"content\":\"整本书的书评\",\"type\":4,\"createTime\":1795824000}}]}";
    char* md = NULL;
    int n = wrn_format_markdown("测试书", "作者甲", marks, reviews, &md);
    CHECK(n == 5);
    CHECK(md != NULL);
    if (md) {
        const char* c1 = strstr(md, "## 第一章");
        const char* a = strstr(md, "> 第一章划线甲");
        const char* b = strstr(md, "> 第一章划线乙");
        const char* c2 = strstr(md, "## 第二章");
        CHECK(c1 && a && b && c2 && c1 < a && a < b && b < c2);
        CHECK(strstr(md, "我的想法") != NULL);
        CHECK(strstr(md, "整本书的书评") != NULL);
        CHECK(strstr(md, "# 测试书") == md);
        free(md);
    }
}

int main(int argc, char** argv) {
    test_dates();
    test_urls();
    test_rss();
    test_blocks();
    test_article();
    test_epub(argc > 1 ? argv[1] : ".");
    test_notes();
    printf(s_fail ? "%d failure(s)\n" : "all ok\n", s_fail);
    return s_fail ? 1 : 0;
}
