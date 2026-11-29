/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读器增强主机预览：编译真实的 ajie_reader_extras.c 与 ajie_bookmarks.c（AJie 界面原语照用），
 * 正文用内置字体按阅读器同样的行距假排几段，输出工具栏、阅读设置、读完卡片、目录/书签列表、辅助线、
 * 提示条的 684x1216 灰度 PGM，并把一屏截图存成 BMP 再读回比对。app_book.c 本身依赖排版/书源/预渲染任务，
 * 不在主机上编译；页脚与正文的拼装在这里按 app_book.c 的 draw_reader 照抄一份。
 *
 * AJie reader extras host preview: compiles the real ajie_reader_extras.c and ajie_bookmarks.c on top of
 * the AJie UI primitives, fakes a page of body text with the built-in font at the reader's line pitch,
 * writes 684x1216 grayscale PGMs of the toolbar, settings sheet, end card, contents/bookmark lists, guide
 * lines and toast, and saves one screen as a BMP and reads it back. app_book.c itself depends on layout,
 * book sources and the preparation task and is not compiled here; the footer/body composition mirrors
 * its draw_reader.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_bookmarks.h"
#include "book_layout.h"
#include "ajie_prefs.h"
#include "ajie_reader_extras.h"
#include "ajie_ui.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"
#include "ui_kit.h"

#define W 684
#define H 1216
static uint8_t s_fb[W * H];
static int s_missing;

/* ---- 画布 / Canvas ---- */

void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = color;
}
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb) {
    for (int y = r.y; y < r.y + r.height; y++)
        for (int x = r.x; x < r.x + r.width; x++) epd_draw_pixel(x, y, color, fb);
}
void ui_clear_page(uint8_t* fb) { memset(fb, 0xFF, W * H); }
// 与 ui_kit.c 同公式。/ Same formula as ui_kit.c.
EpdRect ui_bar_rect(int col, int cols) {
    const int right = W - UI_BAR_MARGIN - UI_MENU_BTN_SIZE - UI_GAP;
    const int avail = right - UI_MARGIN;
    const int w = (avail - (cols - 1) * UI_GAP) / cols;
    return (EpdRect){ UI_MARGIN + col * (w + UI_GAP), UI_BAR_TOP, w, UI_BAR_H };
}
// 底栏把手（真机在 ui_menu.c）。/ Bar handle (ui_menu.c on the device).
static void draw_handle(uint8_t* fb) {
    EpdRect btn = { W - UI_BAR_MARGIN - UI_MENU_BTN_SIZE, UI_BAR_TOP, UI_MENU_BTN_SIZE, UI_BAR_H };
    aj_card(fb, btn);
    aj_icon(fb, btn.x + (btn.width - 40) / 2, btn.y + (btn.height - 40) / 2, AJ_ICON_HOME, 40, AJ_INK, AJ_WHITE);
}

/* ---- 字体 / Font ---- */

static stbtt_fontinfo s_font;
static unsigned char* s_font_data;
static int s_weight = 400;

static void font_load(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    s_font_data = malloc((size_t)n);
    if (fread(s_font_data, 1, (size_t)n, f) != (size_t)n) exit(1);
    fclose(f);
    if (!stbtt_InitFont(&s_font, s_font_data, 0)) { fprintf(stderr, "bad font\n"); exit(1); }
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
bool ttf_font_is_builtin(void) { return true; }
// 主机只有一套字体：阅读槽切换是空操作。/ The host has one font: switching to the reading slot is a no-op.
void ttf_scope_begin(ttf_scope_t* scope, int slot) { (void)scope; (void)slot; }
void ttf_scope_end(ttf_scope_t* scope) { (void)scope; }
int ttf_ascender_px(int px) {
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&s_font, &asc, &desc, &gap);
    return (int)lroundf(asc * stbtt_ScaleForPixelHeight(&s_font, (float)px));
}
int ttf_text_width_px(int px, const char* text) {
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    float w = 0;
    for (const char* p = text; *p;) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&s_font, utf8_decode(&p), &adv, &lsb);
        w += adv * sc;
    }
    return (int)lroundf(w);
}
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* text, enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    (void)align;
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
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
                    int X = (int)cx + x0 + i, Y = y + y0 + j;
                    if (X < 0 || X >= W || Y < 0 || Y >= H) continue;
                    fb[Y * W + X] = (uint8_t)((bg + a * (fg - bg) / 255) << 4);
                }
            free(bm);
        }
        cx += adv * sc;
    }
}

/* ---- 设备假数据 / Device fakes ---- */

static pmu_snapshot_t s_pmu = {
    .status_ok = true, .time_ok = true, .battery_mv = 3987, .soc_permille = 760,
    .charge_state = PMU_CHARGE_NOT_CHARGING, .unix_sec = 1795845900u, .time_synced = 1,
};
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
esp_err_t read_pico_pmu_refresh(void) { return ESP_OK; }
esp_err_t read_pico_pmu_poll(void) { return ESP_OK; }
uint32_t esp_random(void) { return 4; }
// 可靠性模块的低电量判断：主机上永远不是低电量。/ Reliability low-battery check: never low on the host.
bool ajie_rel_low_power(void) { return false; }
int64_t esp_timer_get_time(void) { return 0; }

/* ---- 假正文：与 book_layout 同行距（px*1.5，段末加 1/3 行）/ Fake body: same pitch as book_layout ---- */

static const char* const k_paras[] = {
    "　　清早的雾还没散，河面上浮着一层薄薄的白。渡口的老人把船拴好，坐在石阶上抽烟，看对岸的灯一盏一盏灭下去。",
    "　　他说这条河以前很宽，涨水的时候连堤都看不见，现在两岸修了路，船也少了，只剩他一个人还守着这个渡口。",
    "　　我问他为什么不走。他想了想，说走了也没地方去，这里的水认得他，他也认得这里的水。",
    "　　太阳出来以后，雾慢慢退到芦苇里去，河面亮起来，一只白鸟贴着水飞过，翅膀几乎碰到浪尖。",
};

static EpdRect body_rect(void) { return (EpdRect){ aj_rx_margin_px(), 24, W - 2 * aj_rx_margin_px(), aj_rx_body_bottom() - 24 }; }

static void draw_body(uint8_t* fb, int px) {
    EpdRect r = body_rect();
    int used = 0;
    const int lh = px + px / 2;
    for (int k = 0; used + lh <= r.height; k++) {
        const char* p = k_paras[k % 4];
        while (*p && used + lh <= r.height) {
            char line[512];
            size_t n = 0;
            while (p[n]) {
                size_t step = (unsigned char)p[n] < 0x80 ? 1 : (unsigned char)p[n] < 0xe0 ? 2 : (unsigned char)p[n] < 0xf0 ? 3 : 4;
                memcpy(line, p, n + step);
                line[n + step] = 0;
                if (ttf_text_width_px(px, line) > r.width) break;
                n += step;
            }
            memcpy(line, p, n);
            line[n] = 0;
            ttf_draw_text_px(fb, r.x, r.y + used + ttf_ascender_px(px), px, line, EPD_DRAW_ALIGN_LEFT, 0, 15);
            used += lh;
            p += n;
        }
        used += lh / 3;
    }
}

// 照 app_book.c draw_reader 的页眉页脚拼装。/ Header/footer composition mirrored from app_book.c draw_reader.
static void draw_chrome(uint8_t* fb, const aj_rx_state_t* st, bool toolbar) {
    if (st->bookmarked) aj_rx_draw_ribbon(fb);
    if (aj_rx_header_on()) {
        int m = aj_rx_margin_px();
        aj_rx_draw_header(fb, (EpdRect){ m, 16, W - 2 * m, 36 }, st);
    }
    const uint8_t mask = aj_rx_status_mask();
    // 工具栏打开时页脚收进底栏左格（右下角是回首页把手）。/ With the toolbar open the footer narrows to the bar's left cell.
    EpdRect b = ui_bar_rect(0, 1);
    if (mask & AJ_RX_ST_BAR) {
        EpdRect track = aj_rx_footer_track();
        if (toolbar) { track.x = b.x; track.width = b.width; }
        const int ty = track.y;
        aj_fill(fb, (EpdRect){ track.x, ty + 3, track.width, 2 }, AJ_INK);
        for (int i = 1; i < 12; ++i) aj_fill(fb, (EpdRect){ track.x + track.width * i / 12, ty - 3, 2, 14 }, AJ_INK);
        aj_fill(fb, (EpdRect){ track.x, ty, track.width * st->pct / 100, 8 }, AJ_INK);
    }
    if (mask & (AJ_RX_ST_FOOTER & ~AJ_RX_ST_BAR)) {
        EpdRect line = aj_rx_footer_line();
        if (toolbar) { line.x = b.x; line.width = b.width; }
        aj_rx_draw_status(fb, line, st);
    }
    if (toolbar) aj_rx_draw_toolbar(fb, st);
    if (toolbar) draw_handle(fb);
}
static void draw_page(uint8_t* fb, const aj_rx_state_t* st, bool toolbar) {
    ui_clear_page(fb);
    draw_body(fb, st->px);
    aj_rx_draw_guides(fb, body_rect(), st->px, aj_rx_guide());
    draw_chrome(fb, st, toolbar);
}

/* ---- 真排版：book_layout + 假插图 / Real layout: book_layout with a fake illustration ---- */

// 与 app_book.c body_rect 同公式（非内建字体）。/ Same formula as app_book.c body_rect (non-builtin font).
static EpdRect real_body(void) {
    int top = aj_rx_header_on() ? 16 + 48 : 24;
    int m = aj_rx_margin_px();
    return (EpdRect){ m, top, W - 2 * m, aj_rx_body_bottom() - top };
}
static uint8_t* s_fake_img;
enum { FAKE_W = 600, FAKE_H = 400 };
static bool fake_drawer(uint8_t* fb, size_t block, EpdRect box, void* user) {
    (void)block; (void)user;
    aj_rx_blit_image(fb, box, s_fake_img, FAKE_W, FAKE_H);
    return true;
}
static char s_chapter_text[8192];
static blk_t s_chapter_blocks[32];
static size_t s_chapter_count;
// 段落块 + 一幅 600x400 插图 + 一幅 1200x1800 整页大图。/ Paragraph blocks, a 600x400 picture and a 1200x1800 full-page image.
static void build_chapter(void) {
    size_t len = 0;
    s_chapter_count = 0;
    const char* parts[] = { "第三章 白鸟", NULL, NULL, NULL, "IMG", NULL, NULL, "BIG", NULL, NULL, NULL, NULL };
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i) {
        const char* t = parts[i] ? parts[i] : k_paras[i % 4];
        bool img = parts[i] && !strcmp(parts[i], "IMG"), big = parts[i] && !strcmp(parts[i], "BIG");
        if (img || big) t = "[图片]";
        if (s_chapter_count) s_chapter_text[len++] = '\n';
        blk_t* b = &s_chapter_blocks[s_chapter_count++];
        memset(b, 0, sizeof(*b));
        b->offset = len;
        b->len = strlen(t);
        b->heading = i == 0;
        if (img || big) {
            b->image_src = (char*)"images/fig.jpg";
            b->image_width = img ? 600 : 1200;
            b->image_height = img ? 400 : 1800;
        }
        memcpy(s_chapter_text + len, t, b->len);
        len += b->len;
    }
    s_chapter_text[len] = 0;
}
static size_t real_layout(int px) {
    book_layout_style_t style = { (uint8_t)aj_rx_line_pct(), (uint8_t)aj_rx_para_pct(),
                                  aj_rx_indent() ? BOOK_INDENT_ON : BOOK_INDENT_OFF };
    book_layout_set_style(&style);
    book_layout_set_image_drawer(fake_drawer, NULL);
    if (!book_layout_build_blocks(s_chapter_text, strlen(s_chapter_text), s_chapter_blocks, s_chapter_count, real_body(), px)) {
        fprintf(stderr, "layout failed\n");
        return 0;
    }
    return book_layout_page_count();
}
static void draw_real(uint8_t* fb, size_t page, int px, const aj_rx_state_t* st) {
    ui_clear_page(fb);
    book_layout_draw_page(fb, page, real_body(), px);
    aj_rx_draw_guides(fb, real_body(), px, aj_rx_guide());
    draw_chrome(fb, st, false);
}

/* ---- 列表数据 / List data ---- */

static const char* const k_chapters[] = {
    "序", "第一章 渡口", "第二章 雾里的灯", "第三章 白鸟", "第四章 涨水的那年", "第五章 堤上的路",
    "第六章 芦苇荡", "第七章 守船的人", "第八章 对岸", "第九章 冬天的河", "第十章 回声", "第十一章 一只旧船", "后记",
};
static void toc_row(int i, char* m, size_t mn, char* sub, size_t sn, char* right, size_t rn, void* user) {
    (void)sub; (void)sn; (void)user;
    snprintf(m, mn, "%s", k_chapters[i]);
    if (i == 3) snprintf(right, rn, "在读");
}
static void bm_row(int i, char* m, size_t mn, char* sub, size_t sn, char* right, size_t rn, void* user) {
    (void)user;
    const aj_bookmark_t* b = ajie_bookmarks_at(i);
    snprintf(m, mn, "%s", k_chapters[b->chapter]);
    snprintf(sub, sn, "%s", b->snippet);
    snprintf(right, rn, "%u%%", (unsigned)b->pct);
}

/* ---- 输出 / Output ---- */

static const char* s_dir;
static void save(const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", s_dir, name);
    FILE* f = fopen(path, "wb");
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) {
        uint8_t v = s_fb[i] & 0xF0;
        fputc(v | (v >> 4), f);
    }
    fclose(f);
    printf("wrote %s\n", path);
}

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    aj_rx_state_t st = {
        .book_title = "河上的雾", .chapter_title = "第三章 白鸟", .page = 11, .pages = 30, .pages_final = true,
        .pct = 37, .px = 40, .bookmarked = true, .auto_step = 0, .shake = false, .direct = true,
    };
    for (int style = 0; style < 2; style++) {
        char n[64];
        const char* sp = style == 0 ? "blk" : "smp";
#define SAVE(name) do { snprintf(n, sizeof(n), "%s-%s", sp, name); save(n); } while (0)
        st.auto_step = 0;
        draw_page(s_fb, &st, false); SAVE("01-reading");
        draw_page(s_fb, &st, true); SAVE("02-toolbar");
        st.auto_step = 2; st.shake = true;
        draw_page(s_fb, &st, true); SAVE("02b-toolbar-active");
        draw_page(s_fb, &st, false); SAVE("03-reading-auto");
        st.shake = false; st.auto_step = 0;
        draw_page(s_fb, &st, false); aj_rx_draw_sheet(s_fb); SAVE("04-sheet");
        draw_page(s_fb, &st, false); aj_rx_draw_end(s_fb, st.book_title, "人类简史：从动物到上帝", false); SAVE("05-end-next");
        draw_page(s_fb, &st, false); aj_rx_draw_end(s_fb, st.book_title, NULL, true); SAVE("05b-end-none");
        draw_page(s_fb, &st, false); aj_rx_draw_toast(s_fb, "已加书签"); SAVE("06-toast");
        aj_rx_list_t list = { .title = st.book_title, .bookmarks = false, .bookmark_count = 3, .count = 13, .leaf = 0,
                              .current = 3, .empty = "这本书没有目录" };
        ui_clear_page(s_fb); aj_rx_draw_list(s_fb, &list, toc_row, NULL); draw_handle(s_fb); SAVE("07-toc");
        ajie_prefs_cycle_style();
    }

    // 辅助线三种样式与状态行各项开关。/ The three guide styles and status item toggles.
    aj_rx_cycle_guide();  // 实线 / solid
    draw_page(s_fb, &st, false); save("08-guide-solid");
    aj_rx_cycle_guide();  // 虚线 / dashed
    draw_page(s_fb, &st, false); save("08b-guide-dashed");
    aj_rx_cycle_guide();  // 点线 / dotted
    st.px = 52;
    draw_page(s_fb, &st, false); save("08c-guide-dotted-52px");
    st.px = 40;
    aj_rx_cycle_guide();  // 关 / off
    CHECK(aj_rx_guide() == AJ_RX_GUIDE_OFF);
    aj_rx_toggle_status(AJ_RX_ST_CLOCK); aj_rx_toggle_status(AJ_RX_ST_BATTERY); aj_rx_toggle_status(AJ_RX_ST_CHAPTER);
    draw_page(s_fb, &st, false); save("09-status-minimal");
    aj_rx_toggle_status(AJ_RX_ST_CLOCK); aj_rx_toggle_status(AJ_RX_ST_BATTERY); aj_rx_toggle_status(AJ_RX_ST_CHAPTER);
    CHECK(aj_rx_status_mask() == AJ_RX_ST_DEFAULT);

    // 书签：在主机临时目录里不可写（/sdcard 不存在），走内存回退；验证排序、查找、删除、摘录。
    // Bookmarks: /sdcard is absent on the host, so the RAM fallback runs; check order, find, remove, snippets.
    ajie_bookmarks_load("/sdcard/books/river.epub", 123456);
    const char* text = "\n\n　　清早的雾还没散，河面上浮着一层薄薄的白。\n渡口的老人把船拴好，坐在石阶上抽烟。";
    aj_bookmark_t b = { .chapter = 3, .pct = 37, .byte_off = 100 };
    ajie_bookmark_snippet(text, strlen(text), 0, b.snippet, sizeof(b.snippet));
    CHECK(!strncmp(b.snippet, "清早", 6));
    CHECK(strlen(b.snippet) < AJ_BM_SNIPPET);
    CHECK(!strchr(b.snippet, '\n'));
    esp_err_t e1 = ajie_bookmarks_add(&b);
    b.chapter = 1; b.byte_off = 500; b.pct = 9;
    snprintf(b.snippet, sizeof(b.snippet), "他说这条河以前很宽，涨水的时候连堤都看不见");
    esp_err_t e2 = ajie_bookmarks_add(&b);
    b.chapter = 3; b.byte_off = 40; b.pct = 35;
    snprintf(b.snippet, sizeof(b.snippet), "太阳出来以后，雾慢慢退到芦苇里去，河面亮起来");
    ajie_bookmarks_add(&b);
    CHECK(e1 == ESP_ERR_INVALID_STATE && e2 == ESP_ERR_INVALID_STATE);  // 没有卡：内存回退 / No card: RAM fallback
    CHECK(ajie_bookmarks_count() == 3);
    CHECK(ajie_bookmarks_at(0)->chapter == 1 && ajie_bookmarks_at(1)->byte_off == 40 && ajie_bookmarks_at(2)->byte_off == 100);
    CHECK(ajie_bookmarks_find(3, 90, 200) == 2);
    CHECK(ajie_bookmarks_find(3, 101, 200) == -1);
    CHECK(ajie_bookmarks_total() == 3);
    aj_rx_list_t list = { .title = st.book_title, .bookmarks = true, .bookmark_count = ajie_bookmarks_count(),
                          .count = ajie_bookmarks_count(), .leaf = 0, .current = -1, .empty = "" };
    ui_clear_page(s_fb); aj_rx_draw_list(s_fb, &list, bm_row, NULL); draw_handle(s_fb); save("10-bookmarks");
    // 卸载再装同一本：内存里的保留。/ Unload and reload the same book: RAM entries survive.
    ajie_bookmarks_unload();
    CHECK(ajie_bookmarks_count() == 0);
    ajie_bookmarks_load("/sdcard/books/river.epub", 123456);
    CHECK(ajie_bookmarks_count() == 3);
    ajie_bookmarks_remove(1);
    CHECK(ajie_bookmarks_count() == 2 && ajie_bookmarks_total() == 2);
    list.count = list.bookmark_count = 0;
    list.empty = "还没有书签，在工具栏点「加书签」";
    ui_clear_page(s_fb); aj_rx_draw_list(s_fb, &list, bm_row, NULL); draw_handle(s_fb); save("10b-bookmarks-empty");

    // 截图：存 BMP 后逐像素和画面比对。/ Screenshot: save a BMP and compare pixel by pixel.
    draw_page(s_fb, &st, false);
    char name[64] = "";
    CHECK(aj_rx_screenshot(s_fb, name, sizeof(name)) == ESP_OK);
    printf("screenshot %s\n", name);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", AJ_RX_SHOT_DIR, name);
    FILE* f = fopen(path, "rb");
    CHECK(f != NULL);
    if (f) {
        static uint8_t bmp[118 + 344 * H];
        size_t got = fread(bmp, 1, sizeof(bmp), f);
        fclose(f);
        CHECK(got == sizeof(bmp));
        int bad = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                uint8_t byte = bmp[118 + (size_t)(H - 1 - y) * 344 + x / 2];
                uint8_t v = x & 1 ? byte & 0x0F : byte >> 4;
                if (v != s_fb[y * W + x] >> 4) bad++;
            }
        CHECK(bad == 0);
        printf("bmp compare mismatches=%d\n", bad);
    }
    // 真排版：默认样式、沉浸、页眉、紧凑/宽边距/不缩进、整页大图、两页设置面板。
    // Real layout: default style, immersive, header, tight/wide/no-indent, full-page image, both settings tabs.
    s_fake_img = malloc(FAKE_W * FAKE_H);
    for (int y = 0; y < FAKE_H; y++)
        for (int x = 0; x < FAKE_W; x++) {
            int v = x * 255 / FAKE_W;
            if ((x - 300) * (x - 300) + (y - 200) * (y - 200) < 120 * 120) v = 255 - v;
            s_fake_img[y * FAKE_W + x] = (uint8_t)v;
        }
    build_chapter();
    st.bookmarked = false;
    size_t pages = real_layout(40);
    printf("real layout pages=%zu\n", pages);
    CHECK(pages >= 3);
    for (size_t pg = 0; pg < pages && pg < 4; ++pg) {
        char nm[48]; snprintf(nm, sizeof(nm), "11-real-p%zu", pg + 1);
        draw_real(s_fb, pg, 40, &st); save(nm);
    }
    // 整页大图恰好出现在一页上：前面剩的地方够大就缩进那页，否则独占一页。
    // The full-page image is on exactly one page: shrunk into the rest of a page when that is big enough, else alone.
    size_t big_pages = 0;
    for (size_t pg = 0; pg < pages; ++pg) {
        size_t ids[4]; size_t n = book_layout_page_images(pg, ids, 4);
        for (size_t k = 0; k < n && k < 4; ++k) if (ids[k] == 7) big_pages++;
    }
    CHECK(big_pages == 1);
    // 沉浸：页脚全关，正文多排。/ Immersive: footer off, the body grows.
    aj_rx_sheet_reset();
    for (int k = 0; k < 6 && aj_rx_footer_on(); k++) aj_rx_sheet_apply(AJ_RX_S_PRESET);
    CHECK(!aj_rx_footer_on());
    size_t imm_pages = real_layout(40);
    CHECK(imm_pages <= pages);
    draw_real(s_fb, 0, 40, &st); save("12-immersive");
    aj_rx_sheet_apply(AJ_RX_S_HEADER);
    real_layout(40);
    draw_real(s_fb, 0, 40, &st); save("12b-immersive-header");
    aj_rx_sheet_apply(AJ_RX_S_HEADER);
    aj_rx_sheet_apply(AJ_RX_S_PRESET);  // 仅页码 / page only
    aj_rx_sheet_apply(AJ_RX_S_PRESET);  // 仅百分比 / percent only
    aj_rx_sheet_apply(AJ_RX_S_PRESET);  // 时间+进度 / clock + progress
    real_layout(40);
    draw_real(s_fb, 0, 40, &st); save("13-clock-progress");
    aj_rx_sheet_apply(AJ_RX_S_PRESET);  // 完整 / full
    CHECK((aj_rx_status_mask() & AJ_RX_ST_FOOTER) == AJ_RX_ST_FOOTER);
    // 紧凑行距 + 宽边距 + 不缩进 + 无段距。/ Tight pitch, wide margins, no indent, no paragraph gap.
    aj_rx_sheet_apply(AJ_RX_S_LINE); aj_rx_sheet_apply(AJ_RX_S_LINE);   // 标准→宽松→紧凑 / normal→loose→tight
    aj_rx_sheet_apply(AJ_RX_S_MARGIN);                                    // 中→宽 / medium→wide
    aj_rx_sheet_apply(AJ_RX_S_INDENT);
    aj_rx_sheet_apply(AJ_RX_S_PARA); aj_rx_sheet_apply(AJ_RX_S_PARA);   // 小→大→无 / small→large→none
    CHECK(aj_rx_line_pct() == 130 && aj_rx_margin_px() == 64 && !aj_rx_indent() && aj_rx_para_pct() == 0);
    real_layout(40);
    draw_real(s_fb, 0, 40, &st); save("14-tight-wide-noindent");
    aj_rx_sheet_apply(AJ_RX_S_LINE); aj_rx_sheet_apply(AJ_RX_S_LINE);   // 宽松 / loose
    aj_rx_sheet_apply(AJ_RX_S_MARGIN);                                    // 窄 / narrow
    aj_rx_sheet_apply(AJ_RX_S_INDENT);
    aj_rx_sheet_apply(AJ_RX_S_PARA); aj_rx_sheet_apply(AJ_RX_S_PARA);   // 大 / large
    real_layout(40);
    draw_real(s_fb, 0, 40, &st); save("14b-loose-narrow-indent");
    aj_rx_sheet_apply(AJ_RX_S_LINE); aj_rx_sheet_apply(AJ_RX_S_LINE); aj_rx_sheet_apply(AJ_RX_S_MARGIN);
    aj_rx_sheet_apply(AJ_RX_S_PARA); aj_rx_sheet_apply(AJ_RX_S_PARA);   // 回默认 / back to defaults
    CHECK(aj_rx_line_pct() == 150 && aj_rx_margin_px() == 40 && aj_rx_indent() && aj_rx_para_pct() == 33);
    real_layout(40);
    draw_real(s_fb, 0, 40, &st); aj_rx_draw_sheet(s_fb); save("15-sheet-display");
    CHECK(aj_rx_sheet_apply(AJ_RX_S_TAB_TYPE) == AJ_RX_SA_SHEET);
    CHECK(aj_rx_anim() == AJ_RX_ANIM_CURL);    // 默认仿真翻页 / Page curl by default
    CHECK(aj_rx_refresh() == AJ_RX_RF_TEXT);   // 默认清晰文字 / Crisp text by default
    CHECK(aj_rx_flash_every() == 6);            // 默认每 6 页整屏刷新 / Full refresh every 6 pages by default
    draw_real(s_fb, 0, 40, &st); aj_rx_draw_sheet(s_fb); save("15b-sheet-layout");
    // AJie 刷新改版：「翻页」页 4 行均分 8 行高（640/4）：刷新方式、翻页动画、整屏刷新、换章全刷。
    // AJie refresh revision: the Turning tab's 4 rows share 8 rows' height (640/4): mode, animation, interval, chapter flash.
    CHECK(aj_rx_sheet_apply(AJ_RX_S_TAB_TURN) == AJ_RX_SA_SHEET);
    draw_real(s_fb, 0, 40, &st); aj_rx_draw_sheet(s_fb); save("15c-sheet-turning");
    EpdRect hr;
    CHECK(aj_rx_sheet_hit(aj_rx_sheet_rect().x + 100, aj_rx_sheet_rect().y + 196 + 640 * 0 / 4 + 40, &hr) == AJ_RX_S_REFRESH);
    CHECK(aj_rx_sheet_hit(aj_rx_sheet_rect().x + 100, aj_rx_sheet_rect().y + 196 + 640 * 1 / 4 + 40, &hr) == AJ_RX_S_ANIM);
    CHECK(aj_rx_sheet_hit(aj_rx_sheet_rect().x + 100, aj_rx_sheet_rect().y + 196 + 640 * 2 / 4 + 40, &hr) == AJ_RX_S_FLASH);
    CHECK(aj_rx_sheet_hit(aj_rx_sheet_rect().x + 100, aj_rx_sheet_rect().y + 196 + 640 * 3 / 4 + 40, &hr) == AJ_RX_S_CHFLASH);
    aj_rx_sheet_apply(AJ_RX_S_ANIM);
    CHECK(aj_rx_anim() == AJ_RX_ANIM_OFF);
    aj_rx_sheet_apply(AJ_RX_S_ANIM);
    CHECK(aj_rx_sheet_apply(AJ_RX_S_REFRESH) == AJ_RX_SA_REPAINT && aj_rx_refresh() == AJ_RX_RF_GRAY);
    for (int k = 0; k < 3; ++k) aj_rx_sheet_apply(AJ_RX_S_REFRESH);
    CHECK(aj_rx_refresh() == AJ_RX_RF_TEXT && aj_rx_refresh_binary());
    CHECK(aj_rx_chapter_flash());
    aj_rx_sheet_apply(AJ_RX_S_CHFLASH); CHECK(!aj_rx_chapter_flash());
    aj_rx_sheet_apply(AJ_RX_S_CHFLASH); CHECK(aj_rx_chapter_flash());
    for (int k = 0; k < 3; ++k) aj_rx_sheet_apply(AJ_RX_S_FLASH);
    CHECK(aj_rx_flash_every() == 1);            // 6 → 10 → 从不 → 每页 / 6 → 10 → never → every page
    aj_rx_sheet_apply(AJ_RX_S_FLASH); aj_rx_sheet_apply(AJ_RX_S_FLASH);
    CHECK(aj_rx_flash_every() == 6);
    // 页脚几何：贴底，正文紧接其上。/ Footer geometry: hugging the bottom, body right above.
    CHECK(aj_rx_footer_top() == 1152 && aj_rx_body_bottom() == 1148);
    CHECK(aj_rx_footer_line().y + aj_rx_footer_line().height == H - 3);
    CHECK(aj_rx_sheet_apply(AJ_RX_S_DONE) == AJ_RX_SA_CLOSE);
    // 纯文字长章：排满的页末行贴版心下沿（纵向对齐），页脚开/关各看一页。
    // Long text-only chapter: full pages end on the body's bottom edge (vertical justification), footer on and off.
    {
        size_t len = 0;
        s_chapter_count = 0;
        for (int i = 0; i < 24; ++i) {
            const char* t = i == 0 ? "第四章 涨水的那年" : k_paras[i % 4];
            if (s_chapter_count) s_chapter_text[len++] = '\n';
            blk_t* b = &s_chapter_blocks[s_chapter_count++];
            memset(b, 0, sizeof(*b));
            b->offset = len; b->len = strlen(t); b->heading = i == 0;
            memcpy(s_chapter_text + len, t, b->len);
            len += b->len;
        }
        s_chapter_text[len] = 0;
        size_t tp = real_layout(40);
        CHECK(tp >= 3);
        draw_real(s_fb, 1, 40, &st); save("16-justified-footer");
        // 末行字底离页脚不超过一行。/ The last glyph row is within one line of the footer.
        int last = 0;
        for (int y = 0; y < aj_rx_footer_top(); ++y)
            for (int x = 0; x < W; ++x) if (s_fb[y * W + x] < 0x80) { last = y; break; }
        printf("justified last ink y=%d body_bottom=%d\n", last, aj_rx_body_bottom());
        CHECK(last > aj_rx_body_bottom() - 40);
        for (int k = 0; k < 6 && aj_rx_footer_on(); k++) aj_rx_sheet_apply(AJ_RX_S_PRESET);
        real_layout(40);
        draw_real(s_fb, 1, 40, &st); save("16b-justified-immersive");
        last = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) if (s_fb[y * W + x] < 0x80) { last = y; break; }
        printf("immersive last ink y=%d (bottom gap %d)\n", last, H - 1 - last);
        CHECK(H - 1 - last >= 24 && H - 1 - last <= 64);
        while ((aj_rx_status_mask() & AJ_RX_ST_FOOTER) != AJ_RX_ST_FOOTER) aj_rx_sheet_apply(AJ_RX_S_PRESET);
    }
    book_layout_free();
    free(s_fake_img);
    printf("missing glyphs=%d fails=%d\n", s_missing, fails);
    return fails ? 1 : 0;
}
