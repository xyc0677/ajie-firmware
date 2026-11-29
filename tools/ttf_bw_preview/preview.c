/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 二值字锯齿对比（主机）：同一段中英文，32/40/48 px，按几种“覆盖率 → 黑白”的方法出字，输出 3 倍放大 PNG 和一张
 * 感知误差表。用 stb_truetype 直接光栅化（与固件同一份 main/font/stb_truetype.h），方法：
 *   gray   参照：标准色调曲线量化 16 级（GL16 能显示的样子）
 *   cur    现行“清晰文字”：1× 覆盖率，c + 0.25·max4 加粗，阈值 112
 *   ss4    (a) 4× 超采样光栅化后按面积阈值（stb 的覆盖率本身就是精确面积，所以应与 1× 阈值几乎相同）
 *   ss4d   (a') 4× 超采样下做几何膨胀（向外 1 子像素 = 0.25 px，斜边也准），再按面积 50% 阈值
 *   adapt  (b) 自适应阈值：附近没有满覆盖像素（细笔画）降阈值保连通，四周都满（粗笔画内角）升阈值防糊
 *   b15t96 / b35t128  (c) 加粗 + 阈值组合
 *   ss4da  (a'+b) 几何膨胀 + 自适应阈值
 * 感知误差：两边都用 σ=0.9 px 高斯模糊（约等于 30 cm 看 297 ppi 的眼睛低通），与“精确覆盖率”比 RMSE（0..255）。
 * 锯齿感用另一项：只在边缘带（精确覆盖率 16..239 的像素 ±1）里算的模糊后误差。
 *
 * Binary glyph jaggies comparison (host): the same CJK + Latin sample at 32/40/48 px rendered by several
 * coverage-to-black/white methods; writes 3x PNGs and a perceptual error table (Gaussian sigma 0.9 px on both the
 * binary and the exact coverage, RMSE on 0..255; "edge" restricts it to the antialiased band).
 *
 * 用法 / Usage: tools/ttf_bw_preview/run.sh [out_dir] [font.ttf ...]
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

/* ---- PNG（灰度 8 位，存储式 deflate）/ PNG (8-bit gray, stored deflate) ---- */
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
    uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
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
// img 是 0..255 的“白度”（255 白），scale 倍最近邻放大。/ img is 0..255 whiteness, nearest-neighbour upscaled.
static void write_png(const char* path, const uint8_t* img, int w, int h, int scale) {
    const int ow = w * scale, oh = h * scale;
    const size_t raw_n = (size_t)(ow + 1) * oh;
    uint8_t* raw = malloc(raw_n);
    for (int y = 0; y < oh; y++) {
        uint8_t* r = raw + (size_t)y * (ow + 1);
        r[0] = 0;
        for (int x = 0; x < ow; x++) r[1 + x] = img[(size_t)(y / scale) * w + x / scale];
    }
    const size_t blocks = (raw_n + 65534) / 65535;
    uint8_t* z = malloc(2 + raw_n + blocks * 5 + 4);
    size_t o = 0;
    z[o++] = 0x78; z[o++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_n; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    for (size_t p = 0; p < raw_n; p += 65535) {
        const size_t n = raw_n - p < 65535 ? raw_n - p : 65535;
        z[o++] = p + n >= raw_n ? 1 : 0;
        z[o++] = (uint8_t)n; z[o++] = (uint8_t)(n >> 8); z[o++] = (uint8_t)~n; z[o++] = (uint8_t)(~n >> 8);
        memcpy(z + o, raw + p, n);
        o += n;
    }
    const uint32_t ad = (b << 16) | a;
    z[o++] = (uint8_t)(ad >> 24); z[o++] = (uint8_t)(ad >> 16); z[o++] = (uint8_t)(ad >> 8); z[o++] = (uint8_t)ad;
    FILE* f = fopen(path, "wb");
    if (f) {
        static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        fwrite(sig, 1, 8, f);
        uint8_t ihdr[13] = {(uint8_t)(ow >> 24), (uint8_t)(ow >> 16), (uint8_t)(ow >> 8), (uint8_t)ow,
                            (uint8_t)(oh >> 24), (uint8_t)(oh >> 16), (uint8_t)(oh >> 8), (uint8_t)oh, 8, 0, 0, 0, 0};
        chunk(f, "IHDR", ihdr, 13);
        chunk(f, "IDAT", z, o);
        chunk(f, "IEND", NULL, 0);
        fclose(f);
    }
    free(raw);
    free(z);
}

/* ---- 字体 / Font ---- */
static stbtt_fontinfo s_font;
static uint8_t* load_file(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = malloc((size_t)n);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = NULL; }
    fclose(f);
    return d;
}
static uint32_t utf8(const char** s) {
    const uint8_t* p = (const uint8_t*)*s;
    uint32_t c = *p++;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (n) c &= 0x3F >> n;
    while (n-- && *p) c = (c << 6) | (*p++ & 0x3F);
    *s = (const char*)p;
    return c;
}

/* ---- 覆盖率画布：一整行文字按 ss 倍光栅化 / Coverage canvas: one line rasterized at ss x ---- */
// cov 是 1× 画布上的精确覆盖率（0..255，255 = 墨）。/ cov is exact 1x coverage (255 = ink).
typedef struct { int w, h; uint8_t* c; } canvas_t;

static canvas_t line_coverage(const char* text, int px, int ss, int* base_out) {
    const float scale = stbtt_ScaleForPixelHeight(&s_font, (float)px) * ss;
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&s_font, &asc, &desc, &gap);
    // 基线与前进值都按 1× 取整再乘 ss，各 ss 的字位完全相同。/ Baseline and advances are rounded at 1x, then
    // multiplied by ss, so every ss places glyphs identically.
    const float s1 = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    const int base = ((int)ceilf(asc * s1) + 2) * ss;
    canvas_t cv = {0};
    cv.h = base + ((int)ceilf(-desc * s1) + 2) * ss;
    cv.w = 0;
    int x1 = 4;
    for (const char* p = text; *p;) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&s_font, (int)utf8(&p), &adv, &lsb);
        x1 += (int)lroundf(adv * s1);
    }
    cv.w = (x1 + 4) * ss;
    cv.c = calloc((size_t)cv.w * cv.h, 1);
    int pen = 4;
    for (const char* p = text; *p;) {
        const int cp = (int)utf8(&p);
        const int g = stbtt_FindGlyphIndex(&s_font, cp);
        int adv, lsb;
        stbtt_GetGlyphHMetrics(&s_font, g, &adv, &lsb);
        int bx0, by0, bx1, by1;
        stbtt_GetGlyphBitmapBox(&s_font, g, scale, scale, &bx0, &by0, &bx1, &by1);
        const int gw = bx1 - bx0, gh = by1 - by0;
        if (gw > 0 && gh > 0) {
            uint8_t* tmp = calloc((size_t)gw * gh, 1);
            stbtt_MakeGlyphBitmap(&s_font, tmp, gw, gh, gw, scale, scale, g);
            for (int y = 0; y < gh; y++)
                for (int x = 0; x < gw; x++) {
                    const int X = pen * ss + bx0 + x, Y = base + by0 + y;
                    if (X < 0 || Y < 0 || X >= cv.w || Y >= cv.h) continue;
                    const int v = cv.c[(size_t)Y * cv.w + X] + tmp[(size_t)y * gw + x];
                    cv.c[(size_t)Y * cv.w + X] = (uint8_t)(v > 255 ? 255 : v);
                }
            free(tmp);
        }
        pen += (int)lroundf(adv * s1);
    }
    if (base_out) *base_out = base;
    return cv;
}
// ss 倍画布按面积缩回 1×。/ Box-downsample an ss canvas to 1x by area.
static canvas_t downsample(const canvas_t* big, int ss) {
    canvas_t c = {big->w / ss, big->h / ss, NULL};
    c.c = malloc((size_t)c.w * c.h);
    for (int y = 0; y < c.h; y++)
        for (int x = 0; x < c.w; x++) {
            int s = 0;
            for (int j = 0; j < ss; j++)
                for (int i = 0; i < ss; i++) s += big->c[(size_t)(y * ss + j) * big->w + x * ss + i];
            c.c[(size_t)y * c.w + x] = (uint8_t)((s + ss * ss / 2) / (ss * ss));
        }
    return c;
}
// 几何膨胀：半径 r 子像素的圆盘取最大（在 ss 倍画布上）。/ Geometric dilation: max over a disc of radius r subpixels.
static void dilate(canvas_t* c, int r) {
    if (r <= 0) return;
    uint8_t* src = malloc((size_t)c->w * c->h);
    memcpy(src, c->c, (size_t)c->w * c->h);
    for (int y = 0; y < c->h; y++)
        for (int x = 0; x < c->w; x++) {
            int m = 0;
            for (int j = -r; j <= r; j++)
                for (int i = -r; i <= r; i++) {
                    if (i * i + j * j > r * r) continue;
                    const int X = x + i, Y = y + j;
                    if (X < 0 || Y < 0 || X >= c->w || Y >= c->h) continue;
                    const int v = src[(size_t)Y * c->w + X];
                    if (v > m) m = v;
                }
            c->c[(size_t)y * c->w + x] = (uint8_t)m;
        }
    free(src);
}

/* ---- 方法 / Methods ---- */
// 输出 out：0..255 白度（0 黑）。/ out: 0..255 whiteness (0 black).
static void fw_embolden(uint8_t* o, const uint8_t* c, int w, int h, int bold_x100) {
    const int d = bold_x100 * 256 / 100;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int m = 0;
            if (x > 0 && c[y * w + x - 1] > m) m = c[y * w + x - 1];
            if (x + 1 < w && c[y * w + x + 1] > m) m = c[y * w + x + 1];
            if (y > 0 && c[(y - 1) * w + x] > m) m = c[(y - 1) * w + x];
            if (y + 1 < h && c[(y + 1) * w + x] > m) m = c[(y + 1) * w + x];
            const int v = c[y * w + x] + ((m * d) >> 8);
            o[y * w + x] = (uint8_t)(v > 255 ? 255 : v);
        }
}
static void m_gray(uint8_t* out, const canvas_t* c) {
    // 标准档：lo 24 hi 230 γ 0.8，16 级四舍五入。/ Standard: lo 24, hi 230, gamma 0.8, 16 levels rounded.
    for (int i = 0; i < c->w * c->h; i++) {
        const int v = c->c[i];
        double ink = v <= 24 ? 0 : v >= 230 ? 1 : pow((v - 24) / 206.0, 0.8);
        const int lvl = 15 - (int)lround(ink * 15);
        out[i] = (uint8_t)(lvl * 17);
    }
}
static void m_thresh(uint8_t* out, const canvas_t* c, int bold, int thr) {
    uint8_t* e = malloc((size_t)c->w * c->h);
    fw_embolden(e, c->c, c->w, c->h, bold);
    for (int i = 0; i < c->w * c->h; i++) out[i] = e[i] >= thr ? 0 : 255;
    free(e);
}
// 自适应阈值。/ Adaptive threshold.
static void m_adapt(uint8_t* out, const canvas_t* c, int bold) {
    uint8_t* e = malloc((size_t)c->w * c->h);
    fw_embolden(e, c->c, c->w, c->h, bold);
    const int w = c->w, h = c->h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int v = e[y * w + x];
            int full = 0, mx = 0;
            for (int j = -1; j <= 1; j++)
                for (int i = -1; i <= 1; i++) {
                    const int X = x + i, Y = y + j;
                    if (X < 0 || Y < 0 || X >= w || Y >= h) continue;
                    const int u = e[Y * w + X];
                    if (u >= 250) ++full;
                    if (u > mx) mx = u;
                }
            int thr = 120;
            if (full == 0) thr = mx * 45 / 100 > 56 ? mx * 45 / 100 : 56;  // 细笔画：取局部峰值的 45% / thin: 45% of the local peak
            else if (full >= 7) thr = 150;                                 // 粗笔画内角 / inside a heavy stroke
            out[y * w + x] = v >= thr ? 0 : 255;
        }
    free(e);
}

/* ---- 感知误差 / Perceptual error ---- */
static void blur(double* dst, const double* src, int w, int h, double sigma) {
    const int r = (int)ceil(3 * sigma);
    double k[32];
    double s = 0;
    for (int i = -r; i <= r; i++) s += k[i + r] = exp(-(double)i * i / (2 * sigma * sigma));
    for (int i = 0; i <= 2 * r; i++) k[i] /= s;
    double* t = calloc((size_t)w * h, sizeof(double));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double a = 0;
            for (int i = -r; i <= r; i++) { int X = x + i; X = X < 0 ? 0 : X >= w ? w - 1 : X; a += k[i + r] * src[y * w + X]; }
            t[y * w + x] = a;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double a = 0;
            for (int i = -r; i <= r; i++) { int Y = y + i; Y = Y < 0 ? 0 : Y >= h ? h - 1 : Y; a += k[i + r] * t[Y * w + x]; }
            dst[y * w + x] = a;
        }
    free(t);
}
typedef struct { double all, edge, mass; } err_t;
static err_t perceptual(const uint8_t* img, const canvas_t* ref) {
    const int w = ref->w, h = ref->h, n = w * h;
    double *a = malloc(n * sizeof(double)), *b = malloc(n * sizeof(double)), *ba = malloc(n * sizeof(double)),
           *bb = malloc(n * sizeof(double));
    double ink_img = 0, ink_ref = 0;
    for (int i = 0; i < n; i++) { a[i] = 255 - img[i]; b[i] = ref->c[i]; ink_img += a[i]; ink_ref += b[i]; }
    blur(ba, a, w, h, 0.9);
    blur(bb, b, w, h, 0.9);
    double se = 0, see = 0;
    long ne = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const double d = ba[y * w + x] - bb[y * w + x];
            se += d * d;
            bool edge = false;
            for (int j = -1; j <= 1 && !edge; j++)
                for (int i = -1; i <= 1; i++) {
                    const int X = x + i, Y = y + j;
                    if (X < 0 || Y < 0 || X >= w || Y >= h) continue;
                    const int u = ref->c[Y * w + X];
                    if (u >= 16 && u <= 239) { edge = true; break; }
                }
            if (edge) { see += d * d; ++ne; }
        }
    err_t e = {sqrt(se / n), ne ? sqrt(see / ne) : 0, ink_ref > 0 ? ink_img / ink_ref : 0};
    free(a); free(b); free(ba); free(bb);
    return e;
}

/* ---- 主程序 / Main ---- */
static const char* const k_text[] = {
    "永远的秋天，心灵深处必然流淌着诗意。",
    "Swiftly curving ovals: agesqy & 2026 @%",
};
#define NTEXT 2
static const int k_px[] = {32, 40, 48};
#define NPX 3

typedef enum { M_GRAY, M_CUR, M_SS4, M_SS4D, M_ADAPT, M_B15T96, M_B35T128, M_SS4DA, M_T128, M_DITHER, M_COUNT } method_t;
static const char* const k_name[M_COUNT] = {"gray", "cur", "ss4", "ss4d", "adapt", "b15t96", "b35t128", "ss4da", "t128", "dither"};

// 方法 m 渲一行；ref 返回 1× 精确覆盖率（加粗前）。/ Render one line by method m; ref gets exact 1x coverage.
static uint8_t* render_line(method_t m, const char* text, int px, canvas_t* ref) {
    canvas_t c1 = line_coverage(text, px, 1, NULL);
    canvas_t big = line_coverage(text, px, 4, NULL);
    canvas_t ex = downsample(&big, 4);  // 4× 面积参照 / 4x area reference
    *ref = ex;
    uint8_t* out = malloc((size_t)ex.w * ex.h);
    // c1 与 ex 尺寸相同（宽按 1× 前进值取整），保险起见取 ex 的尺寸。/ c1 and ex share size; use ex's.
    canvas_t c1f = {ex.w, ex.h, calloc((size_t)ex.w * ex.h, 1)};
    for (int y = 0; y < ex.h && y < c1.h; y++) memcpy(c1f.c + (size_t)y * ex.w, c1.c + (size_t)y * c1.w, (size_t)(ex.w < c1.w ? ex.w : c1.w));
    switch (m) {
        case M_GRAY: m_gray(out, &c1f); break;
        case M_CUR: m_thresh(out, &c1f, 25, 112); break;
        case M_SS4: m_thresh(out, &ex, 25, 112); break;
        case M_SS4D: case M_SS4DA: {
            canvas_t d = line_coverage(text, px, 4, NULL);
            dilate(&d, 1);
            canvas_t dd = downsample(&d, 4);
            if (m == M_SS4D) m_thresh(out, &dd, 0, 128);
            else m_adapt(out, &dd, 0);
            free(d.c); free(dd.c);
            break;
        }
        case M_ADAPT: m_adapt(out, &c1f, 25); break;
        case M_B15T96: m_thresh(out, &c1f, getenv("BOLD") ? atoi(getenv("BOLD")) : 15, getenv("THR") ? atoi(getenv("THR")) : 96); break;
        case M_B35T128: m_thresh(out, &c1f, 35, 128); break;
        case M_T128: m_thresh(out, &c1f, 0, 128); break;
        case M_DITHER: {
            // 边缘有序抖动：覆盖率与 4x4 Bayer 阈值（映射到 40..216）比较。/ Fringe ordered dither: coverage against a
            // 4x4 Bayer threshold mapped to 40..216.
            static const uint8_t bay[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
            for (int y = 0; y < c1f.h; y++)
                for (int x = 0; x < c1f.w; x++) {
                    const int t = 40 + bay[y & 3][x & 3] * 176 / 15;
                    out[(size_t)y * c1f.w + x] = c1f.c[(size_t)y * c1f.w + x] >= t ? 0 : 255;
                }
            break;
        }
        default: break;
    }
    free(c1.c); free(big.c); free(c1f.c);
    return out;
}

int main(int argc, char** argv) {
    const char* outdir = argc > 1 ? argv[1] : "build/ttf-bw-preview";
    crc_init();
    for (int fi = 2; fi < argc || fi == 2; ++fi) {
        const char* fpath = fi < argc ? argv[fi] : "sdcard/fonts/ChillDuanSansVF.ttf";
        uint8_t* data = load_file(fpath);
        if (!data || !stbtt_InitFont(&s_font, data, stbtt_GetFontOffsetForIndex(data, 0))) {
            fprintf(stderr, "cannot load %s\n", fpath);
            return 1;
        }
        const char* base = strrchr(fpath, '/');
        base = base ? base + 1 : fpath;
        char tag[64];
        snprintf(tag, sizeof(tag), "%.*s", (int)(strcspn(base, ".")), base);
        printf("\n== %s ==\nmethod     px   blurRMSE  edgeRMSE  mass\n", base);
        for (int pi = 0; pi < NPX; ++pi) {
            const int px = k_px[pi];
            // 一张图：每个方法一条（两行文字），左侧 1×，整图 3× 放大。/ One sheet: a strip per method, 3x zoom.
            int sheet_w = 0, strip_h = 0;
            uint8_t* lines[M_COUNT][NTEXT];
            canvas_t refs[M_COUNT][NTEXT];
            err_t sum[M_COUNT] = {{0}};
            for (int m = 0; m < M_COUNT; ++m) {
                int h = 0;
                for (int t = 0; t < NTEXT; ++t) {
                    lines[m][t] = render_line((method_t)m, k_text[t], px, &refs[m][t]);
                    const err_t e = perceptual(lines[m][t], &refs[m][t]);
                    sum[m].all += e.all / NTEXT; sum[m].edge += e.edge / NTEXT; sum[m].mass += e.mass / NTEXT;
                    if (refs[m][t].w > sheet_w) sheet_w = refs[m][t].w;
                    h += refs[m][t].h;
                }
                if (h > strip_h) strip_h = h;
                printf("%-9s %3d   %7.2f   %7.2f   %5.3f\n", k_name[m], px, sum[m].all, sum[m].edge, sum[m].mass);
            }
            // 放大图只截每行前 ~9 个汉字宽，免得太大。/ Crop to about 9 CJK glyphs so the zoom stays small.
            int crop_w = px * (getenv("CROP") ? atoi(getenv("CROP")) : 9) + 8;
            if (crop_w > sheet_w) crop_w = sheet_w;
            const int sep = 3;
            const int W = crop_w, H = M_COUNT * (strip_h + sep);
            uint8_t* img = malloc((size_t)W * H);
            memset(img, 255, (size_t)W * H);
            for (int m = 0; m < M_COUNT; ++m) {
                int y0 = m * (strip_h + sep);
                for (int t = 0; t < NTEXT; ++t) {
                    const canvas_t* r = &refs[m][t];
                    for (int y = 0; y < r->h; y++)
                        for (int x = 0; x < crop_w && x < r->w; x++) img[(size_t)(y0 + y) * W + x] = lines[m][t][(size_t)y * r->w + x];
                    y0 += r->h;
                }
                for (int x = 0; x < W; x++) img[(size_t)((m + 1) * (strip_h + sep) - 2) * W + x] = 160;  // 分隔线 / separator
            }
            char path[512];
            snprintf(path, sizeof(path), "%s/bw_%s_%dpx_x3.png", outdir, tag, px);
            write_png(path, img, W, H, 3);
            free(img);
            for (int m = 0; m < M_COUNT; ++m)
                for (int t = 0; t < NTEXT; ++t) { free(lines[m][t]); free(refs[m][t].c); }
        }
        free(data);
        if (fi >= argc) break;
    }
    printf("\nstrip order (top to bottom):");
    for (int m = 0; m < M_COUNT; ++m) printf(" %s", k_name[m]);
    printf("\n");
    return 0;
}
