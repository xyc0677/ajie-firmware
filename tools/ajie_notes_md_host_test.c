/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 阅读笔记 Markdown 输出主机测试：转义、文件名、时间、整份文档。
 * Reading-notes Markdown host test: escaping, file names, time, a whole document.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_notes_md.h"

static int g_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

typedef struct { char* b; size_t n, cap; } buf_t;
static void sink(void* u, const char* s, size_t n) {
    buf_t* b = u;
    if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2; b->b = realloc(b->b, b->cap); }
    memcpy(b->b + b->n, s, n);
    b->n += n;
    b->b[b->n] = 0;
}

static void test_escape(void) {
    char o[128];
    ajie_md_escape(o, sizeof(o), "a*b_c [d] <e> `f` |g| ~h~ \\i", NULL);
    CHECK(!strcmp(o, "a\\*b\\_c \\[d\\] \\<e\\> \\`f\\` \\|g\\| \\~h\\~ \\\\i"));
    ajie_md_escape(o, sizeof(o), "# 标题\n- 列表\n+ 加\n正常 - 中间", "\n> ");
    CHECK(!strcmp(o, "\\# 标题\n> \\- 列表\n> \\+ 加\n> 正常 - 中间"));
    ajie_md_escape(o, sizeof(o), "一行\r\n二行", NULL);
    CHECK(!strcmp(o, "一行 二行"));
    // 放不下停在字符边界，不切开汉字。 / Stops on a character boundary when full.
    char small[8];
    size_t n = ajie_md_escape(small, sizeof(small), "汉字汉字汉字", NULL);
    CHECK(n == 6 && !strcmp(small, "汉字"));
    CHECK(ajie_md_escape(o, 1, "x", NULL) == 0 && o[0] == 0);
}

static void test_name(void) {
    char o[64];
    ajie_notes_sanitize_name("明朝那些事儿: 套装/全7册?", o, sizeof(o), 100);
    CHECK(!strcmp(o, "明朝那些事儿_ 套装_全7册_"));
    ajie_notes_sanitize_name("  ..隐藏 ", o, sizeof(o), 100);
    CHECK(!strcmp(o, "隐藏"));
    ajie_notes_sanitize_name("", o, sizeof(o), 100);
    CHECK(!strcmp(o, "notes"));
    ajie_notes_sanitize_name("...", o, sizeof(o), 100);
    CHECK(!strcmp(o, "notes"));
    size_t n = ajie_notes_sanitize_name("一二三四五六七八九十", o, sizeof(o), 10);
    CHECK(n == 9 && !strcmp(o, "一二三"));
    // max_bytes 大于 cap-1 时按 cap 截。 / max_bytes above cap-1 is clamped.
    char tiny[7];
    n = ajie_notes_sanitize_name("一二三四五", tiny, sizeof(tiny), 100);
    CHECK(n == 6 && !strcmp(tiny, "一二"));
    ajie_notes_sanitize_name("a\tb\x01" "c", o, sizeof(o), 100);
    CHECK(!strcmp(o, "a_b_c"));
}

static void test_time(void) {
    char o[32];
    ajie_notes_fmt_time(0, 480, true, o, sizeof(o));
    CHECK(o[0] == 0);
    ajie_notes_fmt_time(1700000000u, 0, true, o, sizeof(o));  // 2023-11-14 22:13:20 UTC
    CHECK(!strcmp(o, "2023-11-14 22:13"));
    ajie_notes_fmt_time(1700000000u, 480, true, o, sizeof(o));  // +8h → 2023-11-15 06:13
    CHECK(!strcmp(o, "2023-11-15 06:13"));
    ajie_notes_fmt_time(1700000000u, -300, false, o, sizeof(o));
    CHECK(!strcmp(o, "2023-11-14"));
    ajie_notes_fmt_time(1709164800u, 0, false, o, sizeof(o));  // 2024-02-29（闰日）
    CHECK(!strcmp(o, "2024-02-29"));
    ajie_notes_fmt_time(951782400u, 0, false, o, sizeof(o));   // 2000-02-29
    CHECK(!strcmp(o, "2000-02-29"));
}

static void test_render(void) {
    aj_hl_t hl[3];
    memset(hl, 0, sizeof(hl));
    hl[0] = (aj_hl_t){ .ch = 0, .pct = 3, .off = 10, .len = 30, .t = 1700000000u };
    snprintf(hl[0].chap, sizeof(hl[0].chap), "第一章 起");
    snprintf(hl[0].text, sizeof(hl[0].text), "这是一段 *重点* 文字\n第二行 # 不是标题");
    snprintf(hl[0].note, sizeof(hl[0].note), "我的批注 [链接]");
    hl[1] = (aj_hl_t){ .ch = 0, .pct = 4, .off = 90, .len = 20, .t = 0 };
    snprintf(hl[1].chap, sizeof(hl[1].chap), "第一章 起");
    snprintf(hl[1].text, sizeof(hl[1].text), "第二条");
    hl[2] = (aj_hl_t){ .ch = 2, .pct = 40, .off = 5, .len = 9, .t = 1700003600u };  // 没有章节名 / no chapter name
    snprintf(hl[2].text, sizeof(hl[2].text), "第三条");
    aj_bookmark_t bm[1];
    memset(bm, 0, sizeof(bm));
    bm[0].chapter = 1; bm[0].pct = 22;
    snprintf(bm[0].snippet, sizeof(bm[0].snippet), "书签处的一句话");
    aj_notes_word_t w[1];
    memset(w, 0, sizeof(w));
    snprintf(w[0].word, sizeof(w[0].word), "serendipity");
    snprintf(w[0].phon, sizeof(w[0].phon), "ˌserənˈdɪpəti");
    snprintf(w[0].mean, sizeof(w[0].mean), "n. 意外发现珍奇事物的运气");
    snprintf(w[0].src, sizeof(w[0].src), "《Test \"Book\"》第3章第7页");
    aj_notes_book_t b = { .title = "测试书 \"引号\"", .author = "某某", .path = "/sdcard/books/t.epub", .hl = hl, .n_hl = 3,
                          .bm = bm, .n_bm = 1, .words = w, .n_words = 1, .tz_min = 0, .exported = 1700000000u };
    buf_t out = { 0 };
    ajie_notes_md_render(&b, sink, &out);
    const char* md = out.b;
    CHECK(md && strstr(md, "---\ntitle: \"测试书 \\\"引号\\\"\"\nauthor: \"某某\"\nsource: \"AJie\"\n"));
    CHECK(strstr(md, "path: \"/sdcard/books/t.epub\"\nexported: 2023-11-14\nhighlights: 3\nbookmarks: 1\nwords: 1\n---"));
    CHECK(strstr(md, "# 测试书 \"引号\"\n\n作者：某某 · 划线 3 条 · 书签 1 个 · 生词 1 个\n"));
    CHECK(strstr(md, "## 第一章 起\n\n> 这是一段 \\*重点\\* 文字\n> 第二行 # 不是标题\n"));
    CHECK(strstr(md, "**批注**：我的批注 \\[链接\\]\n"));
    CHECK(strstr(md, "<sub>进度 3% · 2023-11-14 22:13</sub>"));
    CHECK(strstr(md, "> 第二条\n\n<sub>进度 4%</sub>"));  // 没有时间就不写 / no time, none written
    CHECK(strstr(md, "## 第 3 章\n\n> 第三条"));
    CHECK(strstr(md, "## 书签\n\n- 第 2 章 · 进度 22% · 「书签处的一句话」\n"));
    CHECK(strstr(md, "## 生词\n\n- **serendipity** /ˌserənˈdɪpəti/ n. 意外发现珍奇事物的运气 — 《Test \"Book\"》第3章第7页\n"));
    CHECK(strstr(md, "第一章 起") == strstr(md, "## 第一章 起") + 3);  // 同章只出现一个标题 / one heading per chapter
    // 同一章的两条划线之间只有一个章节标题。 / Only one heading between two highlights of a chapter.
    const char* first = strstr(md, "## 第一章 起");
    CHECK(first && !strstr(first + 5, "## 第一章 起"));
    free(out.b);

    // 空书：没有划线、书签、生词也能渲染。 / An empty book still renders.
    aj_notes_book_t e = { .title = NULL, .path = NULL };
    buf_t o2 = { 0 };
    ajie_notes_md_render(&e, sink, &o2);
    CHECK(o2.b && strstr(o2.b, "title: \"未命名\"") && strstr(o2.b, "highlights: 0") && !strstr(o2.b, "## 书签"));
    free(o2.b);

    // 很长的文本不会溢出内部分块。 / A very long text does not overflow the internal chunks.
    aj_hl_t big;
    memset(&big, 0, sizeof(big));
    for (int i = 0; i < AJ_HL_TEXT - 4; i += 3) memcpy(big.text + i, "汉", 3);
    big.len = 1;
    aj_notes_book_t lb = { .title = "长", .hl = &big, .n_hl = 1 };
    buf_t o3 = { 0 };
    ajie_notes_md_render(&lb, sink, &o3);
    CHECK(o3.b && strstr(o3.b, "> 汉汉汉"));
    free(o3.b);
}

int main(void) {
    test_escape();
    test_name();
    test_time();
    test_render();
    if (g_fail) { printf("RESULT: FAIL (%d)\n", g_fail); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
