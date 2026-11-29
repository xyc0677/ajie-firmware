/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读二期主机预览：编译真实的 book_layout（竖排、生词释义、旋转画字）、ajie_zhconv、ajie_gloss、
 * book_comic（CBZ / 图片目录 / PDF 解析）、book_image 区域解码、ajie_reader_comic（裁白边、抖动、九宫格、菜单）
 * 和 ajie_reader_more（转屏去抖、阅读计划算术），输出 684x1216 的 PGM（面板实际看到的竖屏帧缓冲），并做自检。
 * 画布按 epdiy 的旋转公式换算，与真机一致：竖屏帧缓冲 = INVERTED_PORTRAIT 的逻辑坐标。
 * AJie reading phase 2 host preview: compiles the real book_layout (vertical text, glosses, rotated glyphs),
 * ajie_zhconv, ajie_gloss, book_comic (CBZ / folder / PDF parsing), book_image region decoding, ajie_reader_comic
 * (crop, dithering, nine-grid, menu) and ajie_reader_more (rotation debounce, plan arithmetic); writes 684x1216 PGMs
 * (the portrait framebuffer the panel shows) and self-checks. The canvas applies epdiy's rotation formulas, as on
 * the device: the portrait framebuffer is INVERTED_PORTRAIT logical coordinates.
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

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: preview2 font.ttf fixtures outdir\n"); return 2; }
    font_load(argv[1]);
    const char* fx = argv[2];
    s_dir = argv[3];

    /* 1. 简繁转换 / Chinese conversion */
    char t1[] = "后来他发现头发里有一根白发，干净的台灯下，皇后说：这里面的系统很复杂。";
    size_t len1 = strlen(t1);
    size_t ch = ajie_zhconv_apply(t1, len1, AJ_ZH_S2T);
    printf("s2t: %s (%zu changed)\n", t1, ch);
    CHECK(strlen(t1) == len1 && ch > 10);
    CHECK(strstr(t1, "頭髮") && strstr(t1, "後來") && strstr(t1, "乾淨") && strstr(t1, "皇后"));
    char t2[] = "後來他發現頭髮裡有一根白髮。";
    ajie_zhconv_apply(t2, strlen(t2), AJ_ZH_T2S);
    printf("t2s: %s\n", t2);
    CHECK(strstr(t2, "后来他发现头发里") != NULL);

    /* 2. 竖排（简→繁）/ Vertical text (Simplified to Traditional) */
    const char* zh[] = {
        "第三章　白鸟",
        "清早的雾还没散，河面上浮着一层薄薄的白。渡口的老人把船拴好，坐在石阶上抽烟，看对岸的灯一盏一盏灭下去。",
        "他说：「这条河以前很宽，涨水的时候连堤都看不见。」现在两岸修了路（2019 年通车），船也少了……",
        "我问他为什么不走。他想了想，说走了也没地方去——这里的水认得他，他也认得这里的水。",
        "太阳出来以后，雾慢慢退到芦苇里去，河面亮起来，一只白鸟贴着水飞过，翅膀几乎碰到浪尖。",
    };
    chapter(zh, 5);
    ajie_zhconv_apply(s_text, strlen(s_text), AJ_ZH_S2T);
    EpdRect body = { 40, 64, W - 80, 1148 - 64 };
    size_t vp = layout(body, 40, true, false);
    printf("vertical pages=%zu vertical=%d\n", vp, book_layout_vertical());
    CHECK(vp >= 1 && book_layout_vertical());
    ui_clear_page(s_fb);
    book_layout_draw_page(s_fb, 0, body, 40);
    mark_t m = { s_fb, 0 };
    const char* hit = strstr(s_text, "渡口");
    book_layout_text_spans(0, body, (size_t)(hit - s_text), (size_t)(hit - s_text) + 6, mark_span, &m);
    CHECK(m.n == 1);
    // 命中：点在“渡”字上应回到它的偏移。/ Hit test: tapping the glyph returns its offset.
    size_t off = book_layout_text_at(0, body, s_last.x + s_last.width / 2, s_last.y + 10);
    printf("vertical hit off=%zu want=%zu\n", off, (size_t)(hit - s_text));
    CHECK(off == (size_t)(hit - s_text));
    ttf_draw_text_px(s_fb, 40, 40, 24, "竖排预览 · 简→繁 · 第 1 页（从右往左）", EPD_DRAW_ALIGN_LEFT, 0, 15);
    save("01-vertical-s2t");
    if (vp > 1) { ui_clear_page(s_fb); book_layout_draw_page(s_fb, 1, body, 40); save("01b-vertical-p2"); }
    // 竖排里所有字都在版心内。/ Every glyph stays inside the body.
    int outside = 0;
    ui_clear_page(s_fb);
    book_layout_draw_page(s_fb, 0, body, 40);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x)
        if (s_fb[y * W + x] < 0x80 && (x < body.x - 4 || x >= body.x + body.width + 4 || y < body.y - 8 || y >= body.y + body.height + 8)) outside++;
    printf("vertical ink outside body=%d\n", outside);
    CHECK(outside == 0);

    /* 3. 生词释义 / Glosses */
    CHECK(ajie_gloss_load() >= 4);
    char sm[32];
    ajie_gloss_short("v. 蜿蜒而流, 漫步", sm, sizeof(sm)); CHECK(!strcmp(sm, "蜿蜒而流"));
    ajie_gloss_short("n. 渡船；渡口\\nv. 渡运", sm, sizeof(sm)); CHECK(!strcmp(sm, "渡船"));
    char mean[32];
    CHECK(!ajie_gloss_word("river", mean, sizeof(mean)));        // 四级词算简单 / CET-4 counts as easy
    CHECK(ajie_gloss_word("meandered", mean, sizeof(mean)) && !strcmp(mean, "蜿蜒而流"));
    const char* en[] = {
        "Chapter Three",
        "The morning mist had not yet dissipated, and a thin white film floated over the river. The old man at the ferry tied up his boat.",
        "He said the river used to be very wide. When the water rose you could not even see the embankment, and the stream meandered for miles.",
        "A heron skimmed the water, its wings almost touching the crests of the waves.",
    };
    chapter(en, 4);
    book_layout_set_gloss(ajie_gloss_paragraph, NULL);
    size_t gp = layout(body, 36, false, true);
    ui_clear_page(s_fb);
    book_layout_draw_page(s_fb, 0, body, 36);
    save("02-gloss");
    size_t gp0 = layout(body, 36, false, false);
    printf("gloss pages=%zu without=%zu\n", gp, gp0);
    char gl[400];
    size_t gn = ajie_gloss_paragraph(en[1], 0, strlen(en[1]), gl, sizeof(gl), NULL);
    printf("gloss line: %s\n", gl);
    CHECK(gn > 0 && strstr(gl, "dissipated 消散") && strstr(gl, "ferry 渡船") && !strstr(gl, "river"));

    /* 4. 横屏 / Landscape */
    chapter(zh, 5);
    epd_set_rotation(EPD_ROT_INVERTED_LANDSCAPE);
    EpdRect lbody = { 40, 28, NW - 80, NH - 28 - 64 };
    size_t lp = layout(lbody, 36, false, false);
    ui_clear_page(s_fb);
    book_layout_draw_page(s_fb, 0, lbody, 36);
    ttf_draw_text_px(s_fb, 40, NH - 22, 24, "第三章 白鸟                                    1/3  37%", EPD_DRAW_ALIGN_LEFT, 0, 15);
    epd_set_rotation(EPD_ROT_INVERTED_PORTRAIT);
    printf("landscape pages=%zu\n", lp);
    CHECK(lp >= 1);
    save("03-landscape-90");
    // 横屏 + 竖排：旋转字要在横屏坐标里再转。/ Landscape plus vertical: rotated glyphs rotate again inside landscape.
    epd_set_rotation(EPD_ROT_LANDSCAPE);
    layout(lbody, 36, true, false);
    ui_clear_page(s_fb);
    book_layout_draw_page(s_fb, 0, lbody, 36);
    epd_set_rotation(EPD_ROT_INVERTED_PORTRAIT);
    save("03b-landscape-270-vertical");
    book_layout_free();

    /* 5. 转屏去抖与计划 / Rotation debounce and plans */
    CHECK(aj_orient_from_accel(0, -980, 50) == 0 && aj_orient_from_accel(980, 0, 50) == 1);
    CHECK(aj_orient_from_accel(0, 980, 0) == 2 && aj_orient_from_accel(-980, 0, 0) == 3);
    CHECK(aj_orient_from_accel(100, 80, 990) == -1 && aj_orient_from_accel(600, 600, 0) == -1);
    aj_orient_t o = { .stable = 0, .candidate = -1 };
    CHECK(!aj_orient_feed(&o, 1, 0, 1200) && !aj_orient_feed(&o, 1, 600, 1200) && !aj_orient_feed(&o, 0, 700, 1200));
    CHECK(!aj_orient_feed(&o, 1, 800, 1200) && aj_orient_feed(&o, 1, 2100, 1200) && o.stable == 1);
    aj_plan_today_t pt;
    aj_plan_calc(40, 6, 47, &pt);
    CHECK(pt.goal_pct == 10 && pt.done_pct == 7 && pt.days_left == 6 && !pt.late);
    aj_plan_calc(90, 0, 92, &pt);
    CHECK(pt.late && pt.goal_pct == 10);
    CHECK(aj_plan_next_days(0) == 7 && aj_plan_next_days(60) == 0);

    /* 6. 图片书 / Picture books */
    CHECK(book_comic_natcmp("page2.jpg", "page10.jpg") < 0 && book_comic_natcmp("a01", "a1") == 0);
    char path[512];
    snprintf(path, sizeof(path), "%s/text.pdf", fx);
    CHECK(book_comic_open(path) == ESP_ERR_NOT_SUPPORTED);
    printf("text pdf: %s\n", book_comic_error());
    CHECK(strstr(book_comic_error(), "文字型") != NULL);
    const char* kinds[] = { "scan.pdf", "test.cbz", "dir" };
    for (int k = 0; k < 3; ++k) {
        snprintf(path, sizeof(path), "%s/%s", fx, kinds[k]);
        CHECK(book_comic_path(path));
        bool ok = aj_cm_open(path, 0);
        printf("%s open=%d pages=%zu err=%s\n", kinds[k], ok, aj_cm_pages(), aj_cm_error());
        CHECK(ok && aj_cm_pages() == 3);
        if (!ok) continue;
        aj_cm_draw(s_fb);
        char nm[64];
        snprintf(nm, sizeof(nm), "04-comic-%s", kinds[k]);
        save(nm);
        // 裁白边后内容应几乎铺满宽度。/ After cropping the content should span nearly the full width.
        int lmost = W, rmost = 0;
        for (int y = 300; y < 900; ++y) for (int x = 0; x < W; ++x) if (s_fb[y * W + x] < 0x80) { if (x < lmost) lmost = x; if (x > rmost) rmost = x; }
        printf("  ink x %d..%d\n", lmost, rmost);
        CHECK(lmost < 30 && rmost > W - 30);
        if (k == 1) {
            aj_cm_idle();
            CHECK(aj_cm_step(1) == 1 && aj_cm_page() == 1);
            CHECK(aj_cm_step(1) == 1 && aj_cm_page() == 2);
            CHECK(aj_cm_step(1) == 0);
            aj_cm_draw(s_fb); save("04b-comic-cbz-last-page10");
            CHECK(aj_cm_zoom_toggle() && aj_cm_zoomed());
            aj_cm_draw(s_fb); save("05-comic-zoom-tile1");
            for (int t = 0; t < 4; ++t) aj_cm_step(1);
            aj_cm_draw(s_fb); save("05b-comic-zoom-tile5");
            aj_cm_zoom_toggle();
            aj_cm_draw(s_fb); aj_cm_draw_menu(s_fb, "测试漫画"); save("06-comic-menu");
            CHECK(aj_cm_menu_hit(W / 2, 170 + 150 + 10) == AJ_CM_M_DIR && aj_cm_menu_hit(5, 5) == -2);
        }
        aj_cm_close();
    }
    printf("missing glyphs=%d fails=%d\n", s_missing, fails);
    ajie_gloss_free();
    return fails ? 1 : 0;
}
