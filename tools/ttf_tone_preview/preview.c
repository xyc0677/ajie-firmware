/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 出字清晰度主机预览：编译真实的 main/font/ttf_font.c（含 gvar 字重、加粗、色调曲线、16 级量化），
 * 用内置字体把同一段中英文按各档模式、各字号画出来，并模拟阈值 DU（目标 0-7→黑、8-15→白）。
 * 输出 PNG（无依赖的存储式 PNG）与一张指标表：
 *   gray%  = 着墨像素里中间灰（1..14）的比例 —— 越低边缘越“实”，GL16 后越不发虚；
 *   flip%  = 着墨像素里 GL16 结果与 DU 结果相差 ≥5 级的比例 —— 越低，“DU 先上屏、GL16 再整理”时变化越小；
 *   mass   = 墨量（Σ(15-v)）相对“旧曲线”的比值 —— 衡量字重变化，>1 更黑更粗。
 *
 * Text-clarity host preview: compiles the real main/font/ttf_font.c (gvar weight, embolden, tone curve,
 * 16-level quantization), renders the same CJK/Latin sample at each mode and size with the built-in font,
 * and simulates the threshold DU (dest 0-7 to black, 8-15 to white). Writes stored-deflate PNGs and a metric
 * table: gray% = share of inked pixels that are mid gray (1..14); flip% = share of inked pixels whose GL16 and
 * DU values differ by >= 5 levels; mass = ink sum relative to the legacy curve.
 *
 * 用法 / Usage: tools/ttf_tone_preview/run.sh [out_dir]
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_assets.h"
#include "ttf_font.h"

/* ---- 画布 / Canvas ---- */
static int s_w, s_h;
static uint8_t* s_fb;  // 每像素一字节，高 4 位是灰度 / One byte per pixel, gray in the high nibble

void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    if (x < 0 || y < 0 || x >= s_w || y >= s_h) return;
    fb[(size_t)y * s_w + x] = color & 0xF0;
}

/* ---- 内置字体 / Built-in font ---- */
static uint8_t* s_font;
static size_t s_font_len;

bool ajie_assets_find(const char* name, const uint8_t** data, size_t* len) {
    (void)name;
    if (s_font == NULL) return false;
    *data = s_font;
    *len = s_font_len;
    return true;
}

static bool load_font(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    s_font_len = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    s_font = malloc(s_font_len);
    const bool ok = s_font && fread(s_font, 1, s_font_len, f) == s_font_len;
    fclose(f);
    return ok;
}

/* ---- 最小 PNG（灰度 8 位，存储式 deflate）/ Minimal PNG (8-bit gray, stored deflate) ---- */
static uint32_t crc_table[256];
static void crc_init(void) {
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}
static uint32_t crc_upd(uint32_t c, const uint8_t* b, size_t n) {
    for (size_t i = 0; i < n; i++) c = crc_table[(c ^ b[i]) & 0xFF] ^ (c >> 8);
    return c;
}
static void be32w(FILE* f, uint32_t v) {
    uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    fwrite(b, 1, 4, f);
}
static void chunk(FILE* f, const char* type, const uint8_t* data, size_t n) {
    be32w(f, (uint32_t)n);
    fwrite(type, 1, 4, f);
    if (n) fwrite(data, 1, n, f);
    uint32_t c = crc_upd(0xFFFFFFFFu, (const uint8_t*)type, 4);
    c = crc_upd(c, data, n);
    be32w(f, c ^ 0xFFFFFFFFu);
}
// 把 0..0xF0 的画布按 16 级灰度（0→黑、15→白）写成 PNG，scale 倍最近邻放大。
// Write the canvas (0..0xF0) as 16-level gray (0 black, 15 white), nearest-neighbour upscaled by `scale`.
static void write_png(const char* path, const uint8_t* fb, int w, int h, int scale) {
    const int ow = w * scale, oh = h * scale;
    const size_t raw_n = (size_t)(ow + 1) * oh;
    uint8_t* raw = malloc(raw_n);
    for (int y = 0; y < oh; y++) {
        uint8_t* r = raw + (size_t)y * (ow + 1);
        r[0] = 0;
        for (int x = 0; x < ow; x++) r[1 + x] = (uint8_t)((fb[(size_t)(y / scale) * w + x / scale] >> 4) * 17);
    }
    const size_t blocks = (raw_n + 65534) / 65535;
    const size_t z_n = 2 + raw_n + blocks * 5 + 4;
    uint8_t* z = malloc(z_n);
    size_t o = 0;
    z[o++] = 0x78;
    z[o++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_n; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    for (size_t p = 0; p < raw_n; p += 65535) {
        const size_t n = raw_n - p < 65535 ? raw_n - p : 65535;
        z[o++] = p + n >= raw_n ? 1 : 0;
        z[o++] = (uint8_t)n;
        z[o++] = (uint8_t)(n >> 8);
        z[o++] = (uint8_t)~n;
        z[o++] = (uint8_t)(~n >> 8);
        memcpy(z + o, raw + p, n);
        o += n;
    }
    const uint32_t ad = (b << 16) | a;
    z[o++] = (uint8_t)(ad >> 24); z[o++] = (uint8_t)(ad >> 16); z[o++] = (uint8_t)(ad >> 8); z[o++] = (uint8_t)ad;
    FILE* f = fopen(path, "wb");
    if (!f) { free(raw); free(z); return; }
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13] = { (uint8_t)(ow >> 24), (uint8_t)(ow >> 16), (uint8_t)(ow >> 8), (uint8_t)ow,
                         (uint8_t)(oh >> 24), (uint8_t)(oh >> 16), (uint8_t)(oh >> 8), (uint8_t)oh, 8, 0, 0, 0, 0 };
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, o);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
}

/* ---- 样张 / Sample ---- */
static const char* const k_lines[] = {
    "阅读让生活更美好，墨水屏上的字应清晰锐利。",
    "设置 · 显示 · 刷新方式 · 文字清晰度 12:45",
    "The quick brown fox jumps over 1234567890.",
};
#define NLINES 3
static const int k_sizes[] = { 24, 28, 32, 40 };
#define NSIZES 4

// 5 种出字：旧曲线（c^0.6，近似）+ 4 档预设。/ Five renders: the legacy curve (c^0.6, approx.) and the 4 presets.
#define NMODES 5
static const char* const k_mode_tag[NMODES] = { "legacy", "soft", "standard", "sharp", "bw" };

static void set_mode(int m) {
    if (m == 0) {
        const ttf_tone_t legacy = { 0, 255, 60, 0, 128, false };
        ttf_set_render_tone(TTF_SLOT_SYS, &legacy);
    } else {
        ttf_set_render_mode(TTF_SLOT_SYS, (ttf_render_mode_t)(m - 1));
    }
}

#define COL_W 820
#define BLOCK_H 290

// 一个模式一个字号的一块样张。/ One sample block for one mode and size.
static void draw_block(uint8_t* fb, int x, int y, int px, int weight) {
    ttf_set_weight(weight);
    for (int i = 0; i < NLINES; i++) {
        ttf_draw_text_px(fb, x, y + ttf_ascender_px(px) + i * (px + px / 2), px, k_lines[i], EPD_DRAW_ALIGN_LEFT, 0, 15);
    }
}

typedef struct { long ink, gray, flip; double mass; } metric_t;

static metric_t measure(const uint8_t* fb, int w, int x0, int y0, int bw, int bh) {
    metric_t m = { 0 };
    for (int y = y0; y < y0 + bh; y++) {
        for (int x = x0; x < x0 + bw; x++) {
            const int v = fb[(size_t)y * w + x] >> 4;
            if (v == 15) continue;
            m.ink++;
            if (v != 0) m.gray++;
            const int du = v <= 7 ? 0 : 15;
            if (abs(du - v) >= 5) m.flip++;
            m.mass += 15 - v;
        }
    }
    return m;
}

static void du_sim(uint8_t* dst, const uint8_t* src, size_t n) {
    for (size_t i = 0; i < n; i++) dst[i] = (src[i] >> 4) <= 7 ? 0x00 : 0xF0;
}

int main(int argc, char** argv) {
    const char* font = argc > 1 ? argv[1] : "main/assets/builtin.ttf";
    const char* out = argc > 2 ? argv[2] : "build/ttf-tone-preview";
    crc_init();
    if (!load_font(font)) { fprintf(stderr, "cannot read %s\n", font); return 1; }
    if (ttf_font_init() != ESP_OK) { fprintf(stderr, "ttf_font_init failed\n"); return 1; }

    // 总图：行 = 字号，列 = 模式；上半 GL16（16 级），下半模拟 DU。
    // Overview: rows = sizes, columns = modes; top half GL16 (16 levels), bottom half simulated DU.
    s_w = COL_W * NMODES;
    s_h = BLOCK_H * NSIZES;
    const size_t n = (size_t)s_w * s_h;
    s_fb = malloc(n);
    memset(s_fb, 0xF0, n);
    metric_t met[NMODES][NSIZES];
    for (int m = 0; m < NMODES; m++) {
        set_mode(m);
        for (int s = 0; s < NSIZES; s++) {
            const int x = m * COL_W + 16, y = s * BLOCK_H + 12;
            draw_block(s_fb, x, y, k_sizes[s], 400);
            met[m][s] = measure(s_fb, s_w, m * COL_W, s * BLOCK_H, COL_W, BLOCK_H);
        }
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/tone_gl16.png", out);
    write_png(path, s_fb, s_w, s_h, 1);
    uint8_t* du = malloc(n);
    du_sim(du, s_fb, n);
    snprintf(path, sizeof(path), "%s/tone_du.png", out);
    write_png(path, du, s_w, s_h, 1);

    // 放大 4 倍的局部：每个模式 24 px 第一行的前 6 个字，上 GL16 下 DU。
    // 4x crop: the first 6 glyphs of the 24 px first line per mode, GL16 above, DU below.
    const int cw = 160, ch = 34;
    const int zw = cw * NMODES, zh = ch * 2;
    uint8_t* z = malloc((size_t)zw * zh);
    for (int m = 0; m < NMODES; m++) {
        for (int y = 0; y < ch; y++) {
            for (int x = 0; x < cw; x++) {
                const uint8_t v = s_fb[(size_t)(12 + y) * s_w + m * COL_W + 16 + x];
                z[(size_t)y * zw + m * cw + x] = v;
                z[(size_t)(y + ch) * zw + m * cw + x] = (v >> 4) <= 7 ? 0x00 : 0xF0;
            }
        }
    }
    snprintf(path, sizeof(path), "%s/tone_zoom24.png", out);
    write_png(path, z, zw, zh, 4);

    // 粗体（700）同样再出一张。/ The same at weight 700.
    memset(s_fb, 0xF0, n);
    for (int m = 0; m < NMODES; m++) {
        set_mode(m);
        for (int s = 0; s < NSIZES; s++) draw_block(s_fb, m * COL_W + 16, s * BLOCK_H + 12, k_sizes[s], 700);
    }
    snprintf(path, sizeof(path), "%s/tone_gl16_bold.png", out);
    write_png(path, s_fb, s_w, s_h, 1);

    printf("mode       px   gray%%   flip%%   mass(vs legacy)\n");
    for (int m = 0; m < NMODES; m++) {
        for (int s = 0; s < NSIZES; s++) {
            const metric_t* t = &met[m][s];
            printf("%-9s %3d  %6.1f  %6.1f   %5.2f\n", k_mode_tag[m], k_sizes[s],
                   t->ink ? 100.0 * t->gray / t->ink : 0, t->ink ? 100.0 * t->flip / t->ink : 0,
                   met[0][s].mass > 0 ? t->mass / met[0][s].mass : 0);
        }
    }
    free(du);
    free(z);
    free(s_fb);
    return 0;
}
