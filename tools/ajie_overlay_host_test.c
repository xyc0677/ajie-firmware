/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 透明图片屏保主机测试：在真实的 4bpp 物理帧缓冲上（倒置竖屏，和设备一致）用 zlib 现场编码几张 PNG
 * （RGBA / 灰度+Alpha / 调色板+tRNS / RGB+tRNS，五种滤波轮换，IDAT 切成小块），调用 ajie_overlay_blend_file，
 * 与独立算出的参考值比对：
 *   1. 原大小居中：每个像素与 bg×(1-A)+G 的差不超过 1 个灰阶（抖动）；覆盖矩形之外一个字节都不变；
 *   2. 缩小（大图）：面积平均后与常数参考相符；位置（居中 / 右下角 / 铺满）与返回的矩形正确；
 *   3. A=0 的像素保持原样；
 *   4. 坏文件（截断、隔行）返回 false。
 * 另把混合结果写成 PGM 方便肉眼看。
 *
 * AJie transparent-picture host test: on a real 4bpp physical frame buffer (inverted portrait, as on the device)
 * encode a few PNGs on the fly with zlib (RGBA / gray+alpha / palette+tRNS / RGB+tRNS, five filters rotating, IDAT cut
 * into small pieces), call ajie_overlay_blend_file and compare with independently computed references.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "ajie_overlay.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "esp_err.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"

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
    x = c.x; y = c.y;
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

int ttf_get_weight(void) { return 400; }
void ttf_set_weight(int w) { (void)w; }
int ttf_ascender_px(int px) { return px * 4 / 5; }
int ttf_text_width_px(int px, const char* t) { return (int)strlen(t) * px / 2; }
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* t, enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    (void)fb; (void)x; (void)y; (void)px; (void)t; (void)align; (void)fg; (void)bg;
}
int ajie_prefs_tz_offset_min(void) { return 480; }
int ajie_prefs_deco(void) { return 1; }
int ajie_prefs_icon_style(void) { return 0; }
const aj_poem_src_t* ajie_prefs_poem_src(void) { return NULL; }
static pmu_snapshot_t s_pmu = { .status_ok = true, .time_ok = true, .soc_permille = 760, .unix_sec = 1795845900u, .time_synced = 1 };
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
uint32_t esp_random(void) { return 4; }
int64_t esp_timer_get_time(void) { return 0; }

static int s_pick, s_idx;
int ajie_prefs_overlay_pick(void) { return s_pick; }
int ajie_prefs_overlay_index(void) { return s_idx; }
void ajie_prefs_set_overlay_index(int v) { s_idx = v; }
int ajie_prefs_overlay_pos(void) { return 0; }
bool book_image_decode_fit(const uint8_t* d, size_t l, size_t b, unsigned mw, unsigned mh, uint8_t** p, uint16_t* w, uint16_t* h) {
    (void)d; (void)l; (void)b; (void)mw; (void)mh; *p = NULL; *w = *h = 0; return false;
}

/* ---- 读帧缓冲（独立实现，不借 ajie_overlay.c 的）/ Read the frame buffer (independent of ajie_overlay.c) ---- */

static int lvl_get(const uint8_t* fb, int x, int y) {
    coord_t c = rotate((uint16_t)x, (uint16_t)y);
    const uint8_t b = fb[c.y * (PW / 2) + c.x / 2];
    return (c.x % 2) ? (b >> 4) : (b & 15);
}

/* ---- PNG 编码 / PNG encoder ---- */

static void put32(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }
static void chunk(FILE* f, const char* type, const uint8_t* d, uint32_t n) {
    uint8_t h[8];
    put32(h, n);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (n) fwrite(d, 1, n, f);
    uint32_t crc = crc32(0, (const Bytef*)type, 4);
    if (n) crc = crc32(crc, d, n);
    uint8_t c[4];
    put32(c, crc);
    fwrite(c, 1, 4, f);
}
static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
static int chn_of(int type) { return type == 0 ? 1 : type == 2 ? 3 : type == 3 ? 1 : type == 4 ? 2 : 4; }

static void write_png(const char* path, int w, int h, int type, const uint8_t* pix, const uint8_t* pal, int pal_n,
                      const uint8_t* trn, int trn_n, int interlace) {
    const int chn = chn_of(type);
    const size_t rb = (size_t)w * chn;
    uint8_t* raw = malloc((rb + 1) * (size_t)h);
    for (int y = 0; y < h; y++) {
        const int f = y % 5;
        uint8_t* o = raw + (rb + 1) * (size_t)y;
        o[0] = (uint8_t)f;
        for (size_t i = 0; i < rb; i++) {
            const int x = pix[(size_t)y * rb + i];
            const int a = i >= (size_t)chn ? pix[(size_t)y * rb + i - chn] : 0;
            const int b = y ? pix[(size_t)(y - 1) * rb + i] : 0;
            const int c = (y && i >= (size_t)chn) ? pix[(size_t)(y - 1) * rb + i - chn] : 0;
            int pred = f == 0 ? 0 : f == 1 ? a : f == 2 ? b : f == 3 ? (a + b) / 2 : paeth(a, b, c);
            o[1 + i] = (uint8_t)(x - pred);
        }
    }
    uLongf zn = compressBound((uLong)((rb + 1) * (size_t)h));
    uint8_t* z = malloc(zn);
    compress2(z, &zn, raw, (uLong)((rb + 1) * (size_t)h), 6);
    FILE* fp = fopen(path, "wb");
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, fp);
    uint8_t ihdr[13];
    put32(ihdr, (uint32_t)w); put32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8; ihdr[9] = (uint8_t)type; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = (uint8_t)interlace;
    chunk(fp, "IHDR", ihdr, 13);
    if (pal_n) chunk(fp, "PLTE", pal, (uint32_t)(pal_n * 3));
    if (trn_n) chunk(fp, "tRNS", trn, (uint32_t)trn_n);
    for (size_t at = 0; at < zn; at += 1000) chunk(fp, "IDAT", z + at, (uint32_t)(zn - at > 1000 ? 1000 : zn - at));
    chunk(fp, "IEND", NULL, 0);
    fclose(fp);
    free(raw); free(z);
}

/* ---- 检查 / Checks ---- */

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); s_fail++; } } while (0)

static void fill_backdrop(uint8_t* fb) {  // 斜向渐变 + 一道竖条，全部落在 16 级上 / diagonal gradient plus a bar, all on 16 levels
    for (int y = 0; y < AJ_H; y++)
        for (int x = 0; x < AJ_W; x++) {
            int v = ((x + y) / 60) % 16;
            if (x > 300 && x < 330) v = 0;
            epd_draw_pixel(x, y, (uint8_t)(v * 17), fb);
        }
}

static void dump_pgm(const char* path, const uint8_t* fb) {
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P5\n%d %d\n255\n", AJ_W, AJ_H);
    for (int y = 0; y < AJ_H; y++)
        for (int x = 0; x < AJ_W; x++) fputc(lvl_get(fb, x, y) * 17, f);
    fclose(f);
}

// 与独立参考值比较：覆盖矩形内允许 1 个灰阶的抖动差，矩形外必须逐字节相同。
// Compare against the reference: one level of dither slack inside the rectangle, byte-identical outside.
typedef int (*ref_fn)(int bg, int tx, int ty, void* user);
static void verify(const char* name, const uint8_t* before, const uint8_t* after, EpdRect a, ref_fn ref, void* user, double tol) {
    int bad = 0, outside = 0;
    double worst = 0;
    for (int y = 0; y < AJ_H; y++)
        for (int x = 0; x < AJ_W; x++) {
            const int b = lvl_get(before, x, y), n = lvl_get(after, x, y);
            const bool in = x >= a.x && x < a.x + a.width && y >= a.y && y < a.y + a.height;
            if (!in) { if (b != n) outside++; continue; }
            const double r = ref(b * 17, x - a.x, y - a.y, user) * 15.0 / 255.0;
            const double d = n > r ? n - r : r - n;
            if (d > worst) worst = d;
            if (d > tol) bad++;
        }
    CHECK(outside == 0, "%s: %d pixels changed outside the rectangle", name, outside);
    CHECK(bad == 0, "%s: %d pixels off by more than %.2f levels (worst %.2f)", name, bad, tol, worst);
    printf("%-28s rect %dx%d at (%d,%d)  worst %.2f levels  outside changed %d\n", name, a.width, a.height, a.x, a.y, worst, outside);
}

typedef struct { const uint8_t* px; int type, w; const uint8_t* pal; const uint8_t* trn; int trn_n; } src_t;

static void ga(const src_t* s, int x, int y, int* g, int* a) {
    const int chn = chn_of(s->type);
    const uint8_t* p = s->px + ((size_t)y * (size_t)s->w + (size_t)x) * (size_t)chn;
    *a = 255;
    if (s->type == 0) *g = p[0];
    else if (s->type == 4) { *g = p[0]; *a = p[1]; }
    else if (s->type == 3) { *g = (77 * s->pal[p[0] * 3] + 150 * s->pal[p[0] * 3 + 1] + 29 * s->pal[p[0] * 3 + 2]) >> 8; if (p[0] < s->trn_n) *a = s->trn[p[0]]; }
    else { *g = (77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8; if (s->type == 6) *a = p[3]; }
}
static int ref_1to1(int bg, int tx, int ty, void* user) {
    const src_t* s = user;
    int g, a;
    ga(s, tx, ty, &g, &a);
    int v = (bg * (255 - a) + 127) / 255 + (g * a + 127) / 255;
    return v > 255 ? 255 : v;
}

int main(int argc, char** argv) {
    const char* out = argc > 1 ? argv[1] : ".";
    char path[512];
    uint8_t* fb = calloc(1, (size_t)PW * PH / 2);
    uint8_t* before = calloc(1, (size_t)PW * PH / 2);
    uint8_t* tmp = malloc((size_t)PW * PH / 2);

    /* 1. RGBA，原大小（400×300）居中 */
    {
        const int w = 400, h = 300;
        uint8_t* px = malloc((size_t)w * h * 4);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                uint8_t* p = px + ((size_t)y * w + x) * 4;
                const int dx = x - 200, dy = y - 150;
                p[0] = (uint8_t)(x * 255 / w); p[1] = (uint8_t)(y * 255 / h); p[2] = 40;
                p[3] = dx * dx + dy * dy < 120 * 120 ? 255 : (x < 60 ? 0 : (uint8_t)(255 - x * 255 / w));
            }
        snprintf(path, sizeof(path), "%s/rgba.png", out);
        write_png(path, w, h, 6, px, NULL, 0, NULL, 0, 0);
        fill_backdrop(fb); memcpy(before, fb, (size_t)PW * PH / 2);
        EpdRect a = { 0 };
        CHECK(ajie_overlay_blend_file(fb, path, 0, &a), "rgba: blend failed");
        CHECK(a.width == 400 && a.height == 300 && a.x == (AJ_W - 400) / 2 && a.y == (AJ_H - 300) / 2, "rgba: wrong rect %d,%d %dx%d", a.x, a.y, a.width, a.height);
        src_t s = { px, 6, w, NULL, NULL, 0 };
        verify("RGBA 1:1 centred", before, fb, a, ref_1to1, &s, 1.05);
        snprintf(path, sizeof(path), "%s/rgba_out.pgm", out);
        dump_pgm(path, fb);
        free(px);
    }

    /* 2. 灰度+Alpha（type 4）、调色板+tRNS（type 3）、RGB+tRNS（type 2）、灰度+tRNS（type 0） */
    {
        const int w = 123, h = 77;  // 故意取奇数尺寸 / odd sizes on purpose
        uint8_t* g2 = malloc((size_t)w * h * 2);
        uint8_t* pi = malloc((size_t)w * h);
        uint8_t* rgb = malloc((size_t)w * h * 3);
        uint8_t* gr = malloc((size_t)w * h);
        uint8_t pal[16 * 3], trn[16];
        for (int i = 0; i < 16; i++) { pal[i * 3] = (uint8_t)(i * 17); pal[i * 3 + 1] = (uint8_t)(255 - i * 17); pal[i * 3 + 2] = (uint8_t)(i * 9); trn[i] = (uint8_t)(i * 17); }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const size_t i = (size_t)y * w + x;
                g2[i * 2] = (uint8_t)((x * 7 + y * 3) & 255); g2[i * 2 + 1] = (uint8_t)((x * 255) / w);
                pi[i] = (uint8_t)((x / 8 + y / 8) & 15);
                rgb[i * 3] = (uint8_t)(x * 2); rgb[i * 3 + 1] = (uint8_t)(y * 3); rgb[i * 3 + 2] = (uint8_t)(x + y);
                gr[i] = (uint8_t)(((x / 10) % 2) ? 255 : 20);
            }
        // RGB 的 tRNS 色键：把 (0,0,0) 当透明；灰度：255 当透明。/ RGB colour key (0,0,0); gray key 255.
        rgb[0] = rgb[1] = rgb[2] = 0;
        uint8_t key_rgb[6] = { 0, 0, 0, 0, 0, 0 }, key_gray[2] = { 0, 255 };
        struct { const char* name; int type; const uint8_t* px; const uint8_t* pal; int pal_n; const uint8_t* trn; int trn_n; } t[4] = {
            { "gray+alpha", 4, g2, NULL, 0, NULL, 0 }, { "palette+tRNS", 3, pi, pal, 16, trn, 16 },
            { "rgb+tRNS key", 2, rgb, NULL, 0, key_rgb, 6 }, { "gray+tRNS key", 0, gr, NULL, 0, key_gray, 2 } };
        for (int k = 0; k < 4; k++) {
            snprintf(path, sizeof(path), "%s/t%d.png", out, t[k].type);
            write_png(path, w, h, t[k].type, t[k].px, t[k].pal, t[k].pal_n, t[k].trn, t[k].trn_n, 0);
            fill_backdrop(fb); memcpy(before, fb, (size_t)PW * PH / 2);
            EpdRect a = { 0 };
            CHECK(ajie_overlay_blend_file(fb, path, 1, &a), "%s: blend failed", t[k].name);
            CHECK(a.width == w && a.height == h && a.x == AJ_W - 24 - w && a.y == AJ_H - 24 - h, "%s: wrong bottom-right rect", t[k].name);
            src_t s = { t[k].px, t[k].type, w, t[k].pal, t[k].type == 3 ? t[k].trn : NULL, t[k].type == 3 ? t[k].trn_n : 0 };
            // 色键类型的参考：键色透明 / colour-key references: the key colour is transparent
            if (t[k].type == 2 || t[k].type == 0) {
                // 逐像素手算：键色 A=0。/ hand-compute: key colour gives A=0.
                int bad = 0;
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) {
                        int g, aa;
                        ga(&s, x, y, &g, &aa);
                        const int pr = t[k].type == 2 ? (rgb[((size_t)y * w + x) * 3] == 0 && rgb[((size_t)y * w + x) * 3 + 1] == 0 && rgb[((size_t)y * w + x) * 3 + 2] == 0)
                                                      : gr[(size_t)y * w + x] == 255;
                        if (!pr) continue;
                        const int b = lvl_get(before, a.x + x, a.y + y), n = lvl_get(fb, a.x + x, a.y + y);
                        if (b != n) bad++;
                    }
                CHECK(bad == 0, "%s: %d colour-key pixels were not left untouched", t[k].name, bad);
                printf("%-28s rect %dx%d  key pixels untouched: %s\n", t[k].name, a.width, a.height, bad ? "NO" : "yes");
            } else {
                verify(t[k].name, before, fb, a, ref_1to1, &s, 1.05);
            }
            snprintf(path, sizeof(path), "%s/t%d_out.pgm", out, t[k].type);
            dump_pgm(path, fb);
        }
        free(g2); free(pi); free(rgb); free(gr);
    }

    /* 3. 缩小：1368×2432 常数 RGBA（A=128），面积平均后应得到常数混合 */
    {
        const int w = 1368, h = 2432;
        uint8_t* px = malloc((size_t)w * h * 4);
        for (size_t i = 0; i < (size_t)w * h; i++) { px[i * 4] = 0; px[i * 4 + 1] = 0; px[i * 4 + 2] = 0; px[i * 4 + 3] = 128; }
        snprintf(path, sizeof(path), "%s/big.png", out);
        write_png(path, w, h, 6, px, NULL, 0, NULL, 0, 0);
        fill_backdrop(fb); memcpy(before, fb, (size_t)PW * PH / 2);
        EpdRect a = { 0 };
        CHECK(ajie_overlay_blend_file(fb, path, 0, &a), "big: blend failed");
        CHECK(a.width == AJ_W && a.height == AJ_H, "big: expected %dx%d got %dx%d", AJ_W, AJ_H, a.width, a.height);
        // 黑色、A=128：out = bg*(127/255)。/ black at A=128: out = bg*(127/255).
        src_t s = { px, 6, w, NULL, NULL, 0 };
        (void)s;
        int bad = 0;
        double worst = 0;
        for (int y = 0; y < AJ_H; y++)
            for (int x = 0; x < AJ_W; x++) {
                const double r = lvl_get(before, x, y) * 17 * 127.0 / 255.0 * 15.0 / 255.0;
                const double d = fabs((double)lvl_get(fb, x, y) - r);
                if (d > worst) worst = d;
                if (d > 1.05) bad++;
            }
        CHECK(bad == 0, "big: %d pixels off (worst %.2f)", bad, worst);
        printf("%-28s rect %dx%d  worst %.2f levels\n", "RGBA downscale 2x", a.width, a.height, worst);
        free(px);
    }

    /* 4. 铺满（裁成屏幕宽高比）、位置 */
    {
        const int w = 1000, h = 1000;
        uint8_t* px = calloc((size_t)w * h, 2);
        for (size_t i = 0; i < (size_t)w * h; i++) { px[i * 2] = 0; px[i * 2 + 1] = 255; }
        snprintf(path, sizeof(path), "%s/sq.png", out);
        write_png(path, w, h, 4, px, NULL, 0, NULL, 0, 0);
        fill_backdrop(fb);
        EpdRect a = { 0 };
        CHECK(ajie_overlay_blend_file(fb, path, 2, &a), "fill: blend failed");
        CHECK(a.height == 1000 && a.width == 562, "fill: expected crop 562x1000 got %dx%d", a.width, a.height);
        CHECK(a.x == (AJ_W - a.width) / 2 && a.y == (AJ_H - a.height) / 2, "fill: not centred");
        printf("%-28s rect %dx%d at (%d,%d)\n", "fill (crop to aspect)", a.width, a.height, a.x, a.y);
        free(px);
    }

    /* 5. 坏文件：截断、隔行 */
    {
        const int w = 50, h = 50;
        uint8_t* px = calloc((size_t)w * h, 4);
        snprintf(path, sizeof(path), "%s/ok.png", out);
        write_png(path, w, h, 6, px, NULL, 0, NULL, 0, 0);
        FILE* f = fopen(path, "rb");
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t* buf = malloc((size_t)n);
        fread(buf, 1, (size_t)n, f);
        fclose(f);
        snprintf(path, sizeof(path), "%s/trunc.png", out);
        f = fopen(path, "wb"); fwrite(buf, 1, (size_t)n / 2, f); fclose(f);
        fill_backdrop(fb);
        CHECK(!ajie_overlay_blend_file(fb, path, 0, NULL), "truncated PNG should fail");
        snprintf(path, sizeof(path), "%s/adam7.png", out);
        write_png(path, w, h, 6, px, NULL, 0, NULL, 0, 1);
        CHECK(!ajie_overlay_blend_file(fb, path, 0, NULL), "interlaced PNG should be refused");
        CHECK(!ajie_overlay_blend_file(fb, "/nonexistent.png", 0, NULL), "missing file should fail");
        printf("%-28s ok\n", "bad files refused");
        free(px); free(buf);
    }

    (void)tmp;
    printf(s_fail ? "RESULT: FAIL (%d)\n" : "RESULT: PASS\n", s_fail);
    return s_fail ? 1 : 0;
}
