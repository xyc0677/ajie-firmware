/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 快速绘制原语回归：在真实的 4bpp 物理帧缓冲上（四种旋转），用固定种子跑一串随机绘制
 * （填充、横线、圆角填充/描边、斜纹、小方块、图标、灰度图、卡片、按钮、开关、进度条、页头、列表行、生成封面……），
 * 坐标故意包含越界与负数，帧缓冲先填随机字节（检查半字节邻居不被误改），最后把整块帧缓冲写到文件。
 * run_ajie_ui_fast_host_test.sh 用同一份脚本分别链接“参考实现”（逐像素 epd_draw_pixel）与“快速实现”
 * （AJ_FB_DIRECT 直写），逐字节比较，并打印两边的耗时。
 *
 * AJie fast-drawing regression: on a real 4bpp physical framebuffer (all four rotations) run a fixed-seed
 * series of random draws (fills, rules, rounded fills/strokes, hatching, squares, icons, gray blits, cards,
 * buttons, switches, progress bars, headers, list rows, generated covers...) with deliberately out-of-range and
 * negative coordinates on a framebuffer pre-filled with random bytes (so neighbouring nibbles are checked), then
 * dump the whole framebuffer. run_ajie_ui_fast_host_test.sh links the same script against the reference
 * (per-pixel epd_draw_pixel) and the fast (AJ_FB_DIRECT) builds, compares byte for byte and prints timings.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "esp_err.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"

/* ---- epdiy 的逐像素路径（与 components/epdiy/src/epdiy.c 相同）/ epdiy's per-pixel path (same as epdiy.c) ---- */

#define PW 1216
#define PH 684
static enum EpdRotation s_rot = EPD_ROT_INVERTED_PORTRAIT;
int epd_width(void) { return PW; }
int epd_height(void) { return PH; }
enum EpdRotation epd_get_rotation(void) { return s_rot; }
void epd_set_rotation(enum EpdRotation r) { s_rot = r; }

typedef struct { uint16_t x, y; } coord_t;
#define SWAP(a, b) { int t = a; a = b; b = t; }
static coord_t rotate(uint16_t x, uint16_t y) {
    switch (s_rot) {
        case EPD_ROT_LANDSCAPE: break;
        case EPD_ROT_PORTRAIT: SWAP(x, y); x = epd_width() - x - 1; break;
        case EPD_ROT_INVERTED_LANDSCAPE: x = epd_width() - x - 1; y = epd_height() - y - 1; break;
        case EPD_ROT_INVERTED_PORTRAIT: SWAP(x, y); y = epd_height() - y - 1; break;
    }
    return (coord_t){ x, y };
}
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* framebuffer) {
    coord_t c = rotate(x, y);
    x = c.x;
    y = c.y;
    if (x < 0 || x >= epd_width()) return;
    if (y < 0 || y >= epd_height()) return;
    uint8_t* p = &framebuffer[y * epd_width() / 2 + x / 2];
    if (x % 2) *p = (*p & 0x0F) | (color & 0xF0);
    else *p = (*p & 0xF0) | (color >> 4);
}
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb) {
    for (int i = r.y; i < r.y + r.height; i++)
        for (int k = 0; k < r.width; k++) epd_draw_pixel(r.x + k, i, color, fb);
}

/* ---- 其余依赖的桩 / Stubs for the remaining dependencies ---- */

int ttf_get_weight(void) { return 400; }
void ttf_set_weight(int w) { (void)w; }
int ttf_ascender_px(int px) { return px * 4 / 5; }
int ttf_text_width_px(int px, const char* t) { return (int)strlen(t) * px / 2; }
// 假字形：每个字节一个实心小块，两种实现共用，只为让文字路径参与比较。
// Fake glyphs: one block per byte, shared by both builds so the text path takes part.
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* t, enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    (void)align; (void)bg;
    for (const char* p = t; *p; p++, x += px / 2)
        for (int j = 0; j < px / 2; j++)
            for (int i = 1; i < px / 2 - 1; i++) epd_draw_pixel(x + i, y - px / 2 + j, (uint8_t)(fg << 4), fb);
}
int ajie_prefs_tz_offset_min(void) { return 480; }
// 主题开关（系统功能那边加的）：按旋转轮换，让各分支都参与比较。/ Theme switches: rotate per pass so every branch is compared.
static int s_deco = 1, s_icon_style;
int ajie_prefs_deco(void) { return s_deco; }
int ajie_prefs_icon_style(void) { return s_icon_style; }
const aj_poem_src_t* ajie_prefs_poem_src(void) { return NULL; }
static pmu_snapshot_t s_pmu = { .status_ok = true, .time_ok = true, .soc_permille = 760, .unix_sec = 1795845900u, .time_synced = 1 };
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
uint32_t esp_random(void) { return 4; }
int64_t esp_timer_get_time(void) { return 0; }

/* ---- 随机脚本 / Random script ---- */

static uint32_t s_seed;
static int rnd(int n) { s_seed = s_seed * 1103515245u + 12345u; return (int)((s_seed >> 8) % (uint32_t)n); }
static int coord(int span) { return rnd(span + 240) - 120; }

static uint8_t s_img[300 * 300];

static void script(uint8_t* fb, int ops) {
    for (int k = 0; k < ops; k++) {
        const int lw = (s_rot == EPD_ROT_PORTRAIT || s_rot == EPD_ROT_INVERTED_PORTRAIT) ? PH : PW;
        const int lh = lw == PH ? PW : PH;
        EpdRect r = { coord(lw), coord(lh), rnd(lw / 2) - 4, rnd(lh / 3) - 4 };
        const uint8_t g = (uint8_t)rnd(256);
        switch (rnd(22)) {
            case 0: aj_fill(fb, r, g); break;
            case 1: aj_hline(fb, r.x, r.y, r.width, g); break;
            case 2: aj_round_fill(fb, r, rnd(80), g); break;
            case 3: aj_round_stroke(fb, r, rnd(80), 1 + rnd(6), g); break;
            case 4: aj_hatch(fb, r, 2 + rnd(12), 1 + rnd(4)); break;
            case 5: aj_squares(fb, r.x, r.y, rnd(6), 2 + rnd(12), g); break;
            case 6: aj_icon(fb, r.x, r.y, (aj_icon_t)rnd(AJ_ICON_COUNT), rnd(2) ? 64 : 40, g, (uint8_t)rnd(256)); break;
            case 7: {
                const int w = 1 + rnd(300), h = 1 + rnd(300);
                aj_blit_gray(fb, r.x, r.y, w, h, s_img, 300);
                break;
            }
            case 8: aj_progress(fb, r, rnd(120) - 10, g); break;
            case 9: aj_card(fb, r); break;
            case 10: aj_card_dark(fb, r); break;
            case 11: aj_rule_deco(fb, r.x, r.y, 110 + rnd(500)); break;
            case 12: aj_corner_marks(fb, r, rnd(40), 1 + rnd(6)); break;
            case 13: aj_dots(fb, r.x, r.y, rnd(8), rnd(8)); break;
            case 14: aj_switch(fb, r.x, r.y, rnd(2)); break;
            case 15: aj_button(fb, r, "OK", rnd(2)); break;
            case 16: aj_group_title(fb, r.x, r.y, r.width, "T"); break;
            case 17: aj_icon_tile(fb, r, (aj_icon_t)rnd(AJ_ICON_COUNT), "L", rnd(2)); break;
            case 18: aj_generated_cover(fb, r, "Book", "A"); break;
            case 19: aj_list_row(fb, r.y, (aj_icon_t)rnd(AJ_ICON_COUNT + 1), "row", "v", rnd(2), rnd(2), NULL); break;
            case 20: aj_header(fb, "Head", rnd(2), "r"); break;
            default: aj_status_bar(fb, rnd(2)); break;
        }
    }
}

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

// 典型页面的工作量：整屏白底、十几张卡片、一排图标、几十条细线、一个封面灰度图。
// A typical page workload: white page, a dozen cards, a row of icons, dozens of rules and one gray cover.
static void page_workload(uint8_t* fb) {
    aj_fill(fb, (EpdRect){ 0, 0, AJ_W, AJ_H }, AJ_WHITE);
    for (int i = 0; i < 12; i++) aj_card(fb, (EpdRect){ AJ_MARGIN, 160 + i * 84, AJ_W - 2 * AJ_MARGIN, 76 });
    for (int i = 0; i < 8; i++) aj_icon(fb, 40 + i * 76, 100, (aj_icon_t)(i % AJ_ICON_COUNT), 64, AJ_INK, AJ_WHITE);
    for (int i = 0; i < 40; i++) aj_hline(fb, AJ_MARGIN, 170 + i * 25, AJ_W - 2 * AJ_MARGIN, AJ_LINE);
    for (int i = 0; i < 6; i++) aj_round_fill(fb, (EpdRect){ 60 + i * 100, 1000, 88, 48 }, 24, AJ_INK);
    aj_rule_deco(fb, AJ_MARGIN, 150, AJ_W - 2 * AJ_MARGIN);
    aj_blit_gray(fb, 100, 300, 180, 252, s_img, 300);
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s out.bin\n", argv[0]); return 2; }
    static uint8_t fb[PW / 2 * PH];
    for (int i = 0; i < (int)sizeof(s_img); i++) s_img[i] = (uint8_t)((i * 37 + (i / 300) * 11) & 0xFF);
    FILE* out = fopen(argv[1], "wb");
    if (!out) { perror(argv[1]); return 1; }
    for (int rot = 0; rot < 4; rot++) {
        s_rot = (enum EpdRotation)rot;
        s_seed = 1234u + (uint32_t)rot;
        s_deco = rot % 3;
        s_icon_style = rot & 1;
        for (size_t i = 0; i < sizeof(fb); i++) fb[i] = (uint8_t)rnd(256);
        script(fb, 4000);
        fwrite(fb, 1, sizeof(fb), out);
    }
    fclose(out);

    // 计时：竖屏（设备方向）下单项原语与典型页面。/ Timing in the device rotation: single primitives and a typical page.
    s_rot = EPD_ROT_INVERTED_PORTRAIT;
    struct { const char* name; int reps; } items[] = {
        { "fill_full", 20 }, { "card_x12", 50 }, { "round_fill", 200 }, { "hatch", 500 },
        { "icon64", 2000 }, { "blit_gray", 50 }, { "page", 20 },
    };
    for (size_t t = 0; t < sizeof(items) / sizeof(items[0]); t++) {
        double t0 = now_ms();
        for (int k = 0; k < items[t].reps; k++) {
            switch (t) {
                case 0: aj_fill(fb, (EpdRect){ 0, 0, AJ_W, AJ_H }, (uint8_t)(k * 16)); break;
                case 1: for (int i = 0; i < 12; i++) aj_card(fb, (EpdRect){ AJ_MARGIN, 160 + i * 84, AJ_W - 2 * AJ_MARGIN, 76 }); break;
                case 2: aj_round_fill(fb, (EpdRect){ 100, 200, 400, 300 }, 40, AJ_INK); break;
                case 3: aj_hatch(fb, (EpdRect){ 200, 200, 104, 15 }, 8, 3); break;
                case 4: aj_icon(fb, 300, 500, AJ_ICON_BACK, 64, AJ_INK, AJ_WHITE); break;
                case 5: aj_blit_gray(fb, 100, 300, 180, 252, s_img, 300); break;
                default: page_workload(fb); break;
            }
        }
        printf("%-10s %8.3f ms/op\n", items[t].name, (now_ms() - t0) / items[t].reps);
    }
    return 0;
}
