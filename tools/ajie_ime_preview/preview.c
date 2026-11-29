/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 共用输入页的主机预览：用真实的 app_ajie_textinput.c 与 ajie_ime.c 绘制，输出 684x1216 灰度 PGM。
 * 只依赖绘制原语和内置字体，不需要整套预览（那套把所有页面都链进来）。
 * Host preview of the shared input page: draws with the real app_ajie_textinput.c and ajie_ime.c into 684x1216 PGMs.
 * It needs only the drawing primitives and the built-in font, not the whole preview that links every page.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_ime.h"
#include "ajie_prefs.h"
#include "ajie_textinput.h"
#include "ajie_ui.h"
#include "app.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define W 684
#define H 1216

/* ---- 画布 / Canvas ---- */

#ifdef AJ_PREVIEW_PHYS
// 物理画布：与设备相同的 1216×684 4bpp 帧缓冲、倒置竖屏旋转（run_phys_compare.sh 用它比对绘制原语改动前后）。
// Physical canvas: the device's 1216x684 4bpp framebuffer in inverted portrait (run_phys_compare.sh diffs
// drawing-primitive changes with it).
#define FB_BYTES (1216 / 2 * 684)
static uint8_t s_fb[FB_BYTES];
int epd_width(void) { return 1216; }
int epd_height(void) { return 684; }
enum EpdRotation epd_get_rotation(void) { return EPD_ROT_INVERTED_PORTRAIT; }
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    if (x < 0 || x >= W || y < 0 || y >= H) return;
    const int px = y, py = 684 - 1 - x;
    uint8_t* p = &fb[py * 608 + px / 2];
    if (px % 2) *p = (*p & 0x0F) | (color & 0xF0);
    else *p = (*p & 0xF0) | (color >> 4);
}
static uint8_t logical_px(int x, int y) {
    const int px = y, py = 684 - 1 - x;
    const uint8_t b = s_fb[py * 608 + px / 2];
    return (uint8_t)((px % 2) ? (b & 0xF0) : (uint8_t)(b << 4));
}
void ui_clear_page(uint8_t* fb) { memset(fb, 0xFF, FB_BYTES); }
#else
static uint8_t s_fb[W * H];
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = color;
}
void ui_clear_page(uint8_t* fb) { memset(fb, 0xFF, W * H); }
#endif
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb) {
    for (int y = r.y; y < r.y + r.height; y++)
        for (int x = r.x; x < r.x + r.width; x++) epd_draw_pixel(x, y, color, fb);
}
void ui_clear_rect_fast(uint8_t* fb, EpdRect r) { epd_fill_rect(r, 0xFF, fb); }
bool ui_rect_hit(EpdRect r, uint16_t x, uint16_t y) {
    return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}
void ui_draw_full_image(uint8_t* fb, const uint8_t* img) { (void)img; ui_clear_page(fb); }
void ui_menu_handle_set_enabled(bool enabled) { (void)enabled; }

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
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* text,
                      enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    (void)align;
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    float cx = (float)x;
    const int bold = 0;  // 真机内置字体是固定字重，预览也不加粗。/ The device font is static; no fake bold.
    for (const char* p = text; *p;) {
        int cp = utf8_decode(&p);
        if (!stbtt_FindGlyphIndex(&s_font, cp) && cp > 0x20) fprintf(stderr, "missing glyph U+%04X\n", cp);
        int adv, lsb, x0, y0, x1, y1;
        stbtt_GetCodepointHMetrics(&s_font, cp, &adv, &lsb);
        stbtt_GetCodepointBitmapBox(&s_font, cp, sc, sc, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0) {
            unsigned char* bm = calloc((size_t)(gw * gh), 1);
            stbtt_MakeCodepointBitmap(&s_font, bm, gw, gh, gw, sc, sc, cp);
            for (int b = 0; b <= bold; b++)
                for (int j = 0; j < gh; j++)
                    for (int i = 0; i < gw; i++) {
                        int a = bm[j * gw + i];
                        if (a < 40) continue;
                        int X = (int)cx + x0 + i + b, Y = y + y0 + j;
                        if (X < 0 || X >= W || Y < 0 || Y >= H) continue;
                        int v = (bg + a * (fg - bg) / 255) << 4;
#ifdef AJ_PREVIEW_PHYS
                        epd_draw_pixel(X, Y, (uint8_t)v, fb);
                        continue;
#endif
                        int old = fb[Y * W + X];
                        fb[Y * W + X] = (uint8_t)(b ? (fg < bg ? (v < old ? v : old) : (v > old ? v : old)) : v);
                    }
            free(bm);
        }
        cx += adv * sc;
    }
}


/* ---- 设备数据的最小替身 / Minimal device stand-ins ---- */
static pmu_snapshot_t s_pmu = { .status_ok = true, .time_ok = true, .battery_mv = 3987, .soc_permille = 760,
                                .charge_state = PMU_CHARGE_NOT_CHARGING, .unix_sec = 1795845900u, .time_synced = 1 };
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
uint32_t esp_random(void) { return 4; }
int64_t esp_timer_get_time(void) { return 0; }

/* ---- 键盘按键网格（取自 ajie_life.c，免得链接整套生活应用）/ Keypad grid (from ajie_life.c, to avoid linking the whole life app) ---- */
void aj_keypad(uint8_t* fb, EpdRect a, int cols, int rows, const char* const* labels, uint32_t dark, EpdRect* rects) {
    const int gap = 12, kw = (a.width - (cols - 1) * gap) / cols, kh = (a.height - (rows - 1) * gap) / rows;
    for (int i = 0; i < cols * rows; i++) {
        EpdRect k = { a.x + (i % cols) * (kw + gap), a.y + (i / cols) * (kh + gap), kw, kh };
        rects[i] = labels[i][0] ? k : (EpdRect){ 0 };
        if (!labels[i][0]) continue;
        const bool dk = (dark >> i) & 1u;
        aj_button(fb, k, "", dk);
        const int sh = aj_style() == 0 ? 6 : 0;
        const int px = strlen(labels[i]) <= 2 ? 52 : AJ_PX_BODY;
        aj_text_center_t(fb, k.x + (kw - sh) / 2, k.y + (kh - sh) / 2 - px / 2 - 4, px, labels[i], true, dk ? 15 : AJ_T_INK, dk ? 0 : 15);
    }
}

int aj_keypad_hit(const EpdRect* rects, const char* const* labels, int n, int x, int y) {
    for (int i = 0; i < n; i++)
        if (labels[i][0] && rects[i].width && x >= rects[i].x && x < rects[i].x + rects[i].width && y >= rects[i].y &&
            y < rects[i].y + rects[i].height)
            return i;
    return -1;
}
void ajie_rel_nvs_guard(void) {}
void book_image_set_autolevel(int on) { (void)on; }

static void save(const char* dir, const char* name) {
    char p[256];
    snprintf(p, sizeof(p), "%s/%s.pgm", dir, name);
    FILE* f = fopen(p, "wb");
    if (!f) { perror(p); return; }
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    fwrite(s_fb, 1, W * H, f);
    fclose(f);
}

static void snap(const char* dir, const char* name, app_ctx_t* ctx) {
    app_ajie_textinput.render(ctx, s_fb);
    save(dir, name);
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    app_ctx_t ctx = { .fb = s_fb };
    ajie_prefs_set_ime_zh(false);
    ajie_textinput_open(&ctx, "设备名称", "留空恢复默认名称", "Read", 16, 0, true, NULL);
    app_ajie_textinput.on_enter(&ctx);
    snap(argv[2], "ime-1-english", &ctx);
    ajie_prefs_set_ime_zh(true);
    ajie_textinput_open(&ctx, "设备名称", "留空恢复默认名称", "小明", 16, 0, true, NULL);
    snap(argv[2], "ime-2-pinyin-empty", &ctx);
    for (const char* c = "nihao"; *c; c++) ajie_ime_push(*c);
    snap(argv[2], "ime-3-nihao", &ctx);
    ajie_ime_reset();
    for (const char* c = "shi"; *c; c++) ajie_ime_push(*c);
    snap(argv[2], "ime-4-shi-paging", &ctx);
    // 点候选上屏：模拟点第一个候选。/ Tap the first candidate.
    ui_gesture_event_t t = { .type = UI_GESTURE_TAP, .x0 = 120, .y0 = 410, .x = 120, .y = 410 };
    app_ajie_textinput.on_gesture(&ctx, &t);
    snap(argv[2], "ime-5-after-pick", &ctx);
    return 0;
}
