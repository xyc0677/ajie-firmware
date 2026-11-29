/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * AJie 排版扩展主机预览：真实的 book_layout（自动排版、两端对齐、避头尾、悬挂、字距、中西文间距），输出 PGM 并自检
 * 命中/划线偏移与软换行合并一致。基础设施取自 tools/ajie_preview_reader2/preview2.c。
 * Host preview for the typesetting extras: the real book_layout (auto-format, justification, kinsoku, hanging, tracking,
 * CJK-Latin spacing); writes PGMs and checks that hit/mark offsets agree with merged soft newlines.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_gloss.h"
#include "ajie_reader_comic.h"
#include "ajie_reader_more.h"
#include "ajie_ui.h"
#include "ajie_zhconv.h"
#include "book_comic.h"
#include "book_layout.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"
#include "ui_kit.h"

#define W 684
#define H 1216
#define NW 1216  // 面板原生宽 / Native panel width
#define NH 684
static uint8_t s_fb[W * H];
static int s_missing;
static enum EpdRotation s_rot = EPD_ROT_INVERTED_PORTRAIT;

/* ---- 带旋转的画布 / Canvas with rotation ---- */
enum EpdRotation epd_get_rotation(void) { return s_rot; }
void epd_set_rotation(enum EpdRotation r) { s_rot = r; }
int epd_rotated_display_width(void) { return (s_rot == EPD_ROT_PORTRAIT || s_rot == EPD_ROT_INVERTED_PORTRAIT) ? NH : NW; }
int epd_rotated_display_height(void) { return (s_rot == EPD_ROT_PORTRAIT || s_rot == EPD_ROT_INVERTED_PORTRAIT) ? NW : NH; }
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    int nx, ny;  // epdiy _rotate
    switch (s_rot) {
        case EPD_ROT_LANDSCAPE: nx = x; ny = y; break;
        case EPD_ROT_PORTRAIT: nx = NW - y - 1; ny = x; break;
        case EPD_ROT_INVERTED_LANDSCAPE: nx = NW - x - 1; ny = NH - y - 1; break;
        default: nx = y; ny = NH - x - 1; break;
    }
    if (nx < 0 || nx >= NW || ny < 0 || ny >= NH) return;
    // 原生 → 竖屏帧缓冲（INVERTED_PORTRAIT 的逆）/ Native to the portrait framebuffer (inverse of INVERTED_PORTRAIT).
    int px = NH - 1 - ny, py = nx;
    fb[py * W + px] = color;
}
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb) {
    for (int y = r.y; y < r.y + r.height; y++)
        for (int x = r.x; x < r.x + r.width; x++) epd_draw_pixel(x, y, color, fb);
}
void ui_clear_page(uint8_t* fb) { memset(fb, 0xFF, W * H); }
EpdRect ui_bar_rect(int col, int cols) {
    const int right = W - UI_BAR_MARGIN - UI_MENU_BTN_SIZE - UI_GAP;
    const int w = (right - UI_MARGIN - (cols - 1) * UI_GAP) / cols;
    return (EpdRect){ UI_MARGIN + col * (w + UI_GAP), UI_BAR_TOP, w, UI_BAR_H };
}

/* ---- 字体 / Font ---- */
static stbtt_fontinfo s_font;
static int s_weight = 400;
static void font_load(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char* data = malloc((size_t)n);
    if (fread(data, 1, (size_t)n, f) != (size_t)n) exit(1);
    fclose(f);
    if (!stbtt_InitFont(&s_font, data, 0)) { fprintf(stderr, "bad font\n"); exit(1); }
}
static int utf8_decode(const char** p) {
    const unsigned char* s = (const unsigned char*)*p;
    int c = s[0], n = 1;
    if (c >= 0xF0) { c = ((s[0] & 7) << 18) | ((s[1] & 63) << 12) | ((s[2] & 63) << 6) | (s[3] & 63); n = 4; }
    else if (c >= 0xE0) { c = ((s[0] & 15) << 12) | ((s[1] & 63) << 6) | (s[2] & 63); n = 3; }
    else if (c >= 0xC0) { c = ((s[0] & 31) << 6) | (s[1] & 63); n = 2; }
    *p += n;
    return c;
}
int ttf_get_weight(void) { return s_weight; }
void ttf_set_weight(int w) { s_weight = w; }
bool ttf_font_is_builtin(void) { return false; }
void ttf_scope_begin(ttf_scope_t* scope, int slot) { (void)scope; (void)slot; }
void ttf_scope_end(ttf_scope_t* scope) { (void)scope; }
int ttf_ascender_px(int px) {
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&s_font, &asc, &desc, &gap);
    return (int)lroundf(asc * stbtt_ScaleForPixelHeight(&s_font, (float)px));
}
int ttf_text_width_px(int px, const char* text) {
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px), w = 0;
    for (const char* p = text; *p;) { int adv, lsb; stbtt_GetCodepointHMetrics(&s_font, utf8_decode(&p), &adv, &lsb); w += adv * sc; }
    return (int)lroundf(w);
}
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* text, enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    if (align & EPD_DRAW_ALIGN_CENTER) x -= ttf_text_width_px(px, text) / 2;
    else if (align & EPD_DRAW_ALIGN_RIGHT) x -= ttf_text_width_px(px, text);
    float cx = (float)x;
    for (const char* p = text; *p;) {
        int cp = utf8_decode(&p);
        if (!stbtt_FindGlyphIndex(&s_font, cp) && cp > 0x20) { fprintf(stderr, "missing glyph U+%04X\n", cp); s_missing++; }
        int adv, lsb, x0, y0, x1, y1;
        stbtt_GetCodepointHMetrics(&s_font, cp, &adv, &lsb);
        stbtt_GetCodepointBitmapBox(&s_font, cp, sc, sc, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0) {
            unsigned char* bm = calloc((size_t)(gw * gh), 1);
            stbtt_MakeCodepointBitmap(&s_font, bm, gw, gh, gw, sc, sc, cp);
            for (int j = 0; j < gh; j++)
                for (int i = 0; i < gw; i++) {
                    int a = bm[j * gw + i];
                    if (a < 40) continue;
                    epd_draw_pixel((int)cx + x0 + i, y + y0 + j, (uint8_t)((bg + a * (fg - bg) / 255) << 4), fb);
                }
            free(bm);
        }
        cx += adv * sc;
    }
}

/* ---- 设备假数据 / Device fakes ---- */
static pmu_snapshot_t s_pmu = { .status_ok = true, .time_ok = true, .battery_mv = 3987, .soc_permille = 760,
                                .charge_state = PMU_CHARGE_NOT_CHARGING, .unix_sec = 1795845900u, .time_synced = 1 };
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
esp_err_t read_pico_pmu_refresh(void) { return ESP_OK; }
esp_err_t read_pico_pmu_poll(void) { return ESP_OK; }
uint32_t esp_random(void) { return 4; }
int64_t esp_timer_get_time(void) { return 0; }
// 生词本模块的词形还原（主机只做小写和去 s/ed/ing）。/ Inflections (the host only lowercases and strips s/ed/ing).
int ajie_word_forms(const char* word, char out[][64], int max) {
    int n = 0;
    snprintf(out[n++], 64, "%s", word);
    size_t l = strlen(word);
    if (n < max && l > 4 && !strcmp(word + l - 2, "ed")) { snprintf(out[n], 64, "%.*s", (int)(l - 2), word); n++; }
    if (n < max && l > 4 && !strcmp(word + l - 1, "d")) { snprintf(out[n], 64, "%.*s", (int)(l - 1), word); n++; }
    if (n < max && l > 4 && word[l - 1] == 's') { snprintf(out[n], 64, "%.*s", (int)(l - 1), word); n++; }
    if (n < max && l > 5 && !strcmp(word + l - 3, "ing")) { snprintf(out[n], 64, "%.*s", (int)(l - 3), word); n++; }
    return n;
}

/* ---- 输出 / Output ---- */
static const char* s_dir;
static void save(const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", s_dir, name);
    FILE* f = fopen(path, "wb");
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) { uint8_t v = s_fb[i] & 0xF0; fputc(v | (v >> 4), f); }
    fclose(f);
    printf("wrote %s\n", path);
}
static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char s_text[16384];
static blk_t s_blocks[64];
static size_t s_nblk;
static void chapter(const char* const* parts, size_t n) {
    size_t len = 0;
    s_nblk = 0;
    for (size_t i = 0; i < n; ++i) {
        if (s_nblk) s_text[len++] = '\n';
        blk_t* b = &s_blocks[s_nblk++];
        memset(b, 0, sizeof(*b));
        b->offset = len; b->len = strlen(parts[i]); b->heading = i == 0;
        memcpy(s_text + len, parts[i], b->len);
        len += b->len;
    }
    s_text[len] = 0;
}
static size_t layout(EpdRect body, int px, bool vertical, bool gloss) {
    book_layout_style_t st = { 150, 33, BOOK_INDENT_ON, (uint8_t)vertical, (uint8_t)gloss };
    book_layout_set_style(&st);
    if (!book_layout_build_blocks(s_text, strlen(s_text), s_blocks, s_nblk, body, px)) { fprintf(stderr, "layout failed\n"); return 0; }
    return book_layout_page_count();
}
typedef struct { uint8_t* fb; int n; } mark_t;
static EpdRect s_last;
static void mark_span(EpdRect r, int baseline, int px, void* user) {
    mark_t* m = user;
    (void)px;
    s_last = r;
    if (baseline == BOOK_SPAN_VERTICAL) epd_fill_rect((EpdRect){ r.x - 5, r.y, 3, r.height }, 0, m->fb);
    else epd_fill_rect((EpdRect){ r.x, baseline + 6, r.width, 3 }, 0, m->fb);
    m->n++;
}


static size_t build_txt(const char* text, book_layout_style_t st, EpdRect body, int px) {
    snprintf(s_text, sizeof(s_text), "%s", text);
    s_nblk = 0;
    book_layout_set_style(&st);
    if (!book_layout_build(s_text, strlen(s_text), body, px)) { fprintf(stderr, "layout failed\n"); return 0; }
    book_layout_extend(4096);
    return book_layout_page_count();
}
int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: typo font.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    // 硬折行的 TXT（每行约 20 字）+ 空行连串 + 标题 + 英文硬折行。
    const char* hard =
        "第一章　白鸟\n\n\n"
        "清早的雾还没散，河面上浮着一层薄薄的白。渡口的老人把\n"
        "船拴好，坐在石阶上抽烟，看对岸的灯一盏一盏灭下去。他\n"
        "说：「这条河以前很宽，涨水的时候连堤都看不见。」现在\n"
        "两岸修了路（2019 年通车），船也少了……\n\n\n\n"
        "　　我问他为什么不走。他想了想，说走了也没地方去——这\n"
        "里的水认得他，他也认得这里的水。使用 Kindle 阅读器时，\n"
        "iPhone 15 Pro 也一样。\n"
        "The river was wide in those days and the old man would\n"
        "sit on the stone steps every morning to watch the boats\n"
        "come in from the far bank before the mist lifted.\n";
    EpdRect body = { 40, 64, W - 80, 1000 };
    book_layout_style_t off = BOOK_LAYOUT_STYLE_DEFAULT;
    off.indent = BOOK_INDENT_ON;
    size_t p0 = build_txt(hard, off, body, 36);
    printf("plain pages=%zu\n", p0);
    ui_clear_page(s_fb);
    book_layout_draw_page(s_fb, 0, body, 36);
    save("typo_plain");

    book_layout_style_t on = off;
    on.autofmt = 1; on.justify = 1; on.hang = 1; on.autospace = 1; on.track = 1; on.indent_em = 3;
    size_t p1 = build_txt(hard, on, body, 36);
    printf("auto pages=%zu\n", p1);
    CHECK(p1 >= 1);
    ui_clear_page(s_fb);
    book_layout_draw_page(s_fb, 0, body, 36);
    save("typo_auto");

    // 命中偏移：点在“河”字上应回到它在原文里的偏移（跨过被合并的软换行）。
    const char* want = strstr(s_text, "渡口");
    size_t woff = (size_t)(want - s_text);
    mark_t m = { s_fb, 0 };
    book_layout_text_spans(0, body, woff, woff + 6, mark_span, &m);
    CHECK(m.n >= 1);
    size_t off1 = book_layout_text_at(0, body, s_last.x + 4, s_last.y + 10);
    printf("hit off=%zu want=%zu\n", off1, woff);
    CHECK(off1 == woff);
    // 每个页起点偏移单调，且落在 UTF-8 字边界上。
    size_t prev = 0;
    for (size_t i = 0; i < book_layout_page_count(); ++i) {
        size_t o = book_layout_page_start_offset(i);
        CHECK(o >= prev);
        CHECK(o == 0 || (((unsigned char)s_text[o]) & 0xc0) != 0x80);
        prev = o;
    }
    // 软换行跨行后的每个字的命中都应落在字边界。
    for (int y = 70; y < 1000; y += 9) {
        size_t o = book_layout_text_at(0, body, 200, y);
        if (o != SIZE_MAX) CHECK((((unsigned char)s_text[o]) & 0xc0) != 0x80);
    }
    save("typo_marks");
    printf("%s (fails=%d, missing glyphs=%d)\n", fails ? "FAILED" : "OK", fails, s_missing);
    return fails ? 1 : 0;
}
