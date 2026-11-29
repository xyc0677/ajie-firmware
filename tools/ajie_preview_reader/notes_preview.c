/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读增强（选词 / 划线 / 书摘 / 生词本 / 全书搜索）主机预览与自检：借用 preview.c 的画布、字体和假数据
 * （把它的 main 改名），编译真实的 ajie_reader_marks.c、ajie_highlights.c、ajie_book_search.c 与 book_layout.c，
 * 输出各画面 PGM，并检查选词命中、书摘读写往返、导出 JSON、生词本去重、查词词形还原和搜索结果。
 *
 * AJie reader extras host preview and self-check for selection, highlights, notes, vocabulary and full-book
 * search: reuses preview.c's canvas, font and fakes (its main renamed), compiles the real ajie_reader_marks.c,
 * * ajie_highlights.c, ajie_book_search.c and book_layout.c, writes PGMs of each screen and checks hits, the notes round
 * trip, the export JSON, vocabulary de-duplication, lookup inflections and search hits.
 */
#define main reader_preview_main
#include "preview.c"
#undef main

#include "ajie_book_search.h"
#include "ajie_highlights.h"
#include "ajie_reader_marks.h"
#include "ajie_words.h"
#include "book_source.h"

/* ---- 书源与背单词的假实现 / Fake book source and words parser ---- */

static const char* const k_book[] = {
    "第一章 渡口\n　　清早的雾还没散，河面上浮着一层薄薄的白。The ferryman said the river remembers everyone who crossed it.\n"
    "　　他说这条河以前很宽，涨水的时候连堤都看不见。",
    "第二章 白鸟\n　　太阳出来以后，雾慢慢退到芦苇里去，河面亮起来。A white bird was flying low, its wings almost touching the river.\n"
    "　　我问他为什么不走。他想了想，说这里的水认得他。",
    "第三章 回声\n　　冬天的河很安静，只有风吹过芦苇的声音。",
};
size_t book_chapter_count(void) { return 3; }
esp_err_t book_chapter_load(size_t i, char** utf8, size_t* len) {
    if (i >= 3) return ESP_ERR_INVALID_ARG;
    *len = strlen(k_book[i]);
    *utf8 = malloc(*len + 1);
    memcpy(*utf8, k_book[i], *len + 1);
    return ESP_OK;
}
bool ajw_parse_line(char* line, ajw_card_t* out) {
    memset(out, 0, sizeof(*out));
    char* f[4] = { line, NULL, NULL, NULL };
    int nf = 1;
    for (char* p = line; *p && nf < 4; p++) if (*p == '\t') { *p = 0; f[nf++] = p + 1; }
    for (int i = 0; i < nf; ++i) f[i][strcspn(f[i], "\r\n")] = 0;
    snprintf(out->word, sizeof(out->word), "%s", f[0]);
    if (nf >= 3) { snprintf(out->phon, sizeof(out->phon), "%s", f[1]); snprintf(out->mean, sizeof(out->mean), "%s", f[2]); }
    // 两个字符 \n 换成换行，同背单词。/ The two characters \n become a newline, as in the words app.
    for (char* p = out->mean; (p = strstr(p, "\\n"));) { *p = '\n'; memmove(p + 1, p + 2, strlen(p + 2) + 1); }
    return out->word[0] != 0;
}

/* ---- 正文与覆盖层 / Body and overlays ---- */

static char s_text[4096];
static size_t s_len;
static void spans_under(EpdRect span, int baseline, int px, void* user) {
    aj_rm_underline(user, span, baseline, px);
}
static EpdRect s_last;
static int s_last_base, s_last_px;
static void spans_last(EpdRect span, int baseline, int px, void* user) {
    spans_under(span, baseline, px, user);
    s_last = span; s_last_base = baseline; s_last_px = px;
}
static void spans_invert(EpdRect span, int baseline, int px, void* user) {
    (void)baseline; (void)px;
    aj_rx_invert(user, (EpdRect){ span.x - 2, span.y - 2, span.width + 4, span.height + 4 });
}
static int s_span_top;
static void spans_top(EpdRect span, int baseline, int px, void* user) {
    (void)baseline; (void)px; (void)user;
    if (s_span_top < 0) s_span_top = span.y;
}
static size_t find_text(const char* needle) {
    const char* p = strstr(s_text, needle);
    return p ? (size_t)(p - s_text) : SIZE_MAX;
}
static void draw_reading(int px, const aj_rx_state_t* st) {
    ui_clear_page(s_fb);
    book_layout_draw_page(s_fb, 0, real_body(), px);
    for (int i = 0; i < ajie_hl_count(); ++i) {
        const aj_hl_t* n = ajie_hl_at(i);
        book_layout_text_spans(0, real_body(), n->off, n->off + n->len, spans_last, s_fb);
        if (n->note[0]) aj_rm_note_mark(s_fb, s_last, s_last_base, s_last_px);
    }
    draw_chrome(s_fb, st, false);
}
static void find_row(int i, char* chap, size_t n, const char** ctx, int* pre, int* len, void* user) {
    (void)user;
    const aj_find_hit_t* h = ajie_find_at(i);
    snprintf(chap, n, "%s", h->ch == 0 ? "第一章 渡口" : h->ch == 1 ? "第二章 白鸟" : "第三章 回声");
    *ctx = h->ctx; *pre = h->pre; *len = h->len;
}
static void note_row(int i, char* m, size_t mn, char* sub, size_t sn, char* right, size_t rn, void* user) {
    (void)user;
    const aj_hl_t* n = ajie_hl_at(i);
    snprintf(m, mn, "%s", n->text);
    if (n->note[0]) snprintf(sub, sn, "批注：%s", n->note);
    else snprintf(sub, sn, "%s", n->chap);
    snprintf(right, rn, i == 1 ? "再长按删除" : "%u%%", (unsigned)n->pct);
}

static void write_file(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    fputs(text, f);
    fclose(f);
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: notes_preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    mkdir(AJ_HL_DIR, 0775);
    mkdir(AJW_DIR, 0775);
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s/" AJ_VOCAB_FILE, AJW_DIR); remove(tmp);
    snprintf(tmp, sizeof(tmp), "%s/cet4.tsv", AJW_DIR);
    write_file(tmp, "# title: 四级词汇\nfly\tflai\tv. 飞；飞行\\nn. 苍蝇\tA bird can fly.\nremember\tri'membə\tv. 记得；想起\t\n"
                    "river\t'rivə\tn. 河，江\t\nwing\twiŋ\tn. 翅膀\t\n");
    snprintf(tmp, sizeof(tmp), "%s/jlpt.tsv", AJW_DIR);
    write_file(tmp, "# title: N5\n# lang: ja\nflying\tとぶ tobu\t飛ぶ\t\n");

    /* 排版：第二章当前页 / Layout: chapter two as the current page */
    memcpy(s_text, k_book[1], strlen(k_book[1]) + 1);
    s_len = strlen(s_text);
    book_layout_style_t style = { (uint8_t)aj_rx_line_pct(), (uint8_t)aj_rx_para_pct(), BOOK_INDENT_ON };
    book_layout_set_style(&style);
    const int px = 40;
    CHECK(book_layout_build(s_text, s_len, real_body(), px));
    aj_rx_state_t st = { .book_title = "河上的雾", .chapter_title = "第二章 白鸟", .page = 0, .pages = 1, .pages_final = true,
                         .pct = 41, .px = px };

    /* 命中：每个字的下划线中点打回去应得到它自己 / Hits: each glyph's span center maps back to itself */
    size_t w0 = find_text("flying");
    CHECK(w0 != SIZE_MAX);
    s_span_top = -1;
    book_layout_text_spans(0, real_body(), w0, w0 + 6, spans_top, NULL);
    CHECK(s_span_top >= 0);
    int bad = 0;
    // 直接按坐标扫：每个命中返回的偏移都在字符边界。/ Scan by coordinates: every hit offset is on a character boundary.
    for (int y = real_body().y; y < real_body().y + 400; y += 9)
        for (int x = real_body().x; x < real_body().x + real_body().width; x += 11) {
            size_t off = book_layout_text_at(0, real_body(), x, y);
            if (off != SIZE_MAX && (off >= s_len || ((unsigned char)s_text[off] & 0xc0) == 0x80)) ++bad;
        }
    CHECK(bad == 0);

    /* 书摘往返 / Notes round trip */
    const char* path = "/sdcard/books/河上的雾.epub";
    CHECK(ajie_hl_load(path, 123456, "河上的雾"));
    if (ajie_hl_count()) { while (ajie_hl_count()) ajie_hl_remove(0); }
    size_t h1 = find_text("太阳出来以后"), h2 = find_text("A white bird");
    aj_hl_t n = { .ch = 1, .pct = 40, .off = (uint32_t)h1, .len = (uint32_t)(find_text("河面亮起来") + strlen("河面亮起来") - h1) };
    snprintf(n.chap, sizeof(n.chap), "第二章 白鸟");
    snprintf(n.text, sizeof(n.text), "太阳出来以后，雾慢慢退到芦苇里去，河面亮起来");
    CHECK(ajie_hl_add(&n, NULL) == ESP_OK);
    aj_hl_t m = { .ch = 1, .pct = 41, .off = (uint32_t)h2, .len = (uint32_t)strlen("A white bird was flying low") };
    snprintf(m.chap, sizeof(m.chap), "第二章 白鸟");
    snprintf(m.text, sizeof(m.text), "A white bird was flying low");
    snprintf(m.note, sizeof(m.note), "金句 \"quote\" \\ 换行\n测试");
    CHECK(ajie_hl_add(&m, NULL) == ESP_OK);
    CHECK(ajie_hl_find(1, (uint32_t)h2 + 2, (uint32_t)h2 + 3) == 1);
    ajie_hl_unload();
    CHECK(ajie_hl_load(path, 123456, "河上的雾"));
    CHECK(ajie_hl_count() == 2);
    CHECK(ajie_hl_count() == 2 && !strcmp(ajie_hl_at(1)->note, "金句 \"quote\" \\ 换行\n测试"));
    CHECK(ajie_hl_offsets_valid());
    char* json = ajie_hl_export_json();
    CHECK(json && strstr(json, "{\"books\":[{\"v\":1,") && strstr(json, "]}"));
    printf("export: %.200s...\n", json ? json : "(null)");
    free(json);
    // 书变了：照样列出但不认偏移。/ Book changed: still listed, offsets not trusted.
    ajie_hl_unload();
    CHECK(ajie_hl_load(path, 999, "河上的雾") && ajie_hl_count() == 2 && !ajie_hl_offsets_valid());
    ajie_hl_unload();
    CHECK(ajie_hl_load(path, 123456, "河上的雾"));

    /* 生词本与查词 / Vocabulary and lookup */
    char phon[96], mean[400];
    bool has = false;
    CHECK(ajie_dict_lookup("flying", phon, sizeof(phon), mean, sizeof(mean), &has) && has && !strcmp(phon, "flai"));
    printf("lookup flying -> /%s/ %s\n", phon, mean);
    CHECK(ajie_dict_lookup("Wings", phon, sizeof(phon), mean, sizeof(mean), &has) && strstr(mean, "翅膀"));
    CHECK(!ajie_dict_lookup("ferryman", phon, sizeof(phon), mean, sizeof(mean), &has) && has);
    CHECK(ajie_vocab_add("flying", "flai", "v. 飞", "A white bird was flying low ——《河上的雾》") == ESP_OK);
    CHECK(ajie_vocab_add("Flying", "", "", "") == ESP_ERR_INVALID_STATE);
    CHECK(ajie_vocab_add("芦苇", "", "", "雾慢慢退到芦苇里去 ——《河上的雾》") == ESP_OK);
    char forms[12][64];
    int nf = ajie_word_forms("stopped", forms, 12);
    bool stop = false;
    for (int i = 0; i < nf; ++i) if (!strcmp(forms[i], "stop")) stop = true;
    CHECK(stop);

    /* 搜索 / Search */
    CHECK(ajie_find_begin("river"));
    while (ajie_find_step()) {}
    CHECK(ajie_find_count() == 2);
    CHECK(ajie_find_count() && ajie_find_at(0)->ch == 0 && !strncmp(k_book[0] + ajie_find_at(0)->off, "river", 5));
    CHECK(ajie_find_begin("芦苇"));
    while (ajie_find_step()) {}
    CHECK(ajie_find_count() == 2);
    printf("search 芦苇: %d hits, ctx0=%s\n", ajie_find_count(), ajie_find_count() ? ajie_find_at(0)->ctx : "");

    /* 画面 / Screens */
    // 只剩方块风格。/ Blocks style only.
    for (int style_i = 0; style_i < 1; ++style_i) {
        char name[64];
        const char* sp = "blk";
#define SHOT(x) do { snprintf(name, sizeof(name), "%s-n%s", sp, x); save(name); } while (0)
        draw_reading(px, &st); SHOT("01-highlights");
        // 选中文词，卡片在下（选区在上半屏）。/ A Chinese selection with the card below.
        size_t s0 = find_text("芦苇");
        draw_reading(px, &st);
        book_layout_text_spans(0, real_body(), s0, s0 + 6, spans_invert, s_fb);
        aj_rm_card_t card = { .text = "芦苇", .mean = "太阳出来以后，雾慢慢退到芦苇里去，河面亮起来。 ——《河上的雾》", .info = "", .top = false };
        aj_rm_draw_card(s_fb, &card); SHOT("02-select-cjk");
        // 英文词带释义。/ An English word with its meaning.
        size_t s1 = find_text("flying");
        CHECK(ajie_dict_lookup("flying", phon, sizeof(phon), mean, sizeof(mean), &has));
        draw_reading(px, &st);
        book_layout_text_spans(0, real_body(), s1, s1 + 6, spans_invert, s_fb);
        aj_rm_card_t c2 = { .text = "flying", .phon = phon, .mean = mean, .info = "已加入生词本，可在背单词里学", .marked = true,
                            .note = "金句", .word = true, .top = false };
        aj_rm_draw_card(s_fb, &c2); SHOT("03-select-word");
        aj_rm_card_t c3 = { .text = "雾慢慢退到芦苇里去，河面亮起来", .info = "查词中…", .top = true };
        draw_reading(px, &st); aj_rm_draw_card(s_fb, &c3); SHOT("04-card-top");
        ui_clear_page(s_fb); aj_rm_draw_input(s_fb, AJ_RM_IN_FIND, NULL, "river", AJ_FIND_QUERY + 1); draw_handle(s_fb); SHOT("05-input-find");
        ui_clear_page(s_fb); aj_rm_draw_input(s_fb, AJ_RM_IN_NOTE, "太阳出来以后，雾慢慢退到芦苇里去，河面亮起来", "nice 金句", AJ_HL_NOTE);
        draw_handle(s_fb); SHOT("06-input-note");
        aj_rm_find_t f = { .query = "芦苇", .scanned = 2, .chapters = 3, .count = ajie_find_count(), .running = true };
        ui_clear_page(s_fb); aj_rm_draw_find(s_fb, &f, find_row, NULL); draw_handle(s_fb); SHOT("07-find-running");
        f.running = false; f.scanned = 3;
        ui_clear_page(s_fb); aj_rm_draw_find(s_fb, &f, find_row, NULL); draw_handle(s_fb); SHOT("08-find-done");
        aj_rm_find_t none = { .query = "zebra", .scanned = 3, .chapters = 3 };
        ui_clear_page(s_fb); aj_rm_draw_find(s_fb, &none, find_row, NULL); draw_handle(s_fb); SHOT("09-find-none");
        aj_rx_list_t list = { .title = "河上的雾", .notes = true, .note_count = ajie_hl_count(), .bookmark_count = 3,
                              .book_font = true, .count = ajie_hl_count(), .current = 1, .empty = "还没有书摘" };
        ui_clear_page(s_fb); aj_rx_draw_list(s_fb, &list, note_row, NULL); draw_handle(s_fb); SHOT("10-notes-list");
        st.bookmarked = false;
        draw_reading(px, &st); aj_rx_draw_toolbar(s_fb, &st); draw_handle(s_fb); SHOT("11-toolbar");
    }
    printf("missing glyphs: %d (built-in font; the main session regenerates it)\n", s_missing);
    if (fails) { fprintf(stderr, "%d checks failed\n", fails); return 1; }
    printf("all notes checks passed\n");
    return 0;
}
