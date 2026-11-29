/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie TRMNL 图片解码与适配。见 ajie_trmnl_img.h。按 PNG/BMP 规范自己实现，没有抄任何库。
 * AJie TRMNL image decoding and fitting. See ajie_trmnl_img.h. Written from the PNG/BMP specs; no library code copied.
 */
#include "ajie_trmnl_img.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

#ifdef AJ_HOST_ZLIB
#include <zlib.h>
static bool inflate_all(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    uLongf o = (uLongf)cap;
    return uncompress(out, &o, in, (uLong)n) == Z_OK && o == cap;
}
#else
#include "miniz.h"
static bool inflate_all(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    tinfl_decompressor* st = heap_caps_malloc(sizeof(*st), MALLOC_CAP_SPIRAM);
    if (!st) return false;
    tinfl_init(st);
    size_t in_n = n, out_n = cap;
    const tinfl_status s = tinfl_decompress(st, in, &in_n, out, out, &out_n,
                                            TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    free(st);
    return s == TINFL_STATUS_DONE && out_n == cap;
}
#endif

#define MAX_SIDE 4096
#define MAX_PIXELS (4u * 1024 * 1024)

static void* ps(size_t n) { return heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM); }
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[1] << 8 | p[0]); }
static uint8_t luma(int r, int g, int b) { return (uint8_t)((r * 77 + g * 150 + b * 29) >> 8); }
// 透明部分按白底合成。/ Composite alpha over white.
static uint8_t over_white(int v, int a) { return (uint8_t)((v * a + 255 * (255 - a)) / 255); }

/* ---- BMP ---- */

static int decode_bmp(const uint8_t* d, size_t len, uint8_t** gray, int* pw, int* ph) {
    if (len < 54) return -1;
    const uint32_t off = le32(d + 10), dib = le32(d + 14);
    const int32_t w = (int32_t)le32(d + 18), hh = (int32_t)le32(d + 22);
    const int bpp = le16(d + 28);
    const uint32_t comp = le32(d + 30);
    const bool top_down = hh < 0;
    const int h = top_down ? -hh : hh;
    if (w <= 0 || h <= 0 || w > MAX_SIDE || h > MAX_SIDE || (uint32_t)w * (uint32_t)h > MAX_PIXELS) return -2;
    if (!(bpp == 1 || bpp == 4 || bpp == 8 || bpp == 24 || bpp == 32)) return -2;
    if (comp != 0 && !(comp == 3 && bpp == 32)) return -2;
    uint8_t pal[256];
    for (int i = 0; i < 256; i++) pal[i] = (uint8_t)(bpp == 1 ? (i ? 255 : 0) : i);
    if (bpp <= 8) {
        uint32_t used = len >= 50 ? le32(d + 46) : 0;
        if (!used || used > (1u << bpp)) used = 1u << bpp;
        const size_t pp = 14 + (size_t)dib;
        for (uint32_t i = 0; i < used && pp + i * 4 + 3 <= len; i++) {
            const uint8_t* e = d + pp + i * 4;
            pal[i] = luma(e[2], e[1], e[0]);
        }
    }
    const size_t stride = (((size_t)w * (size_t)bpp + 31) / 32) * 4;
    if (off > len || stride * (size_t)h > len - off) return -1;
    uint8_t* out = ps((size_t)w * (size_t)h);
    if (!out) return -3;
    for (int y = 0; y < h; y++) {
        const uint8_t* row = d + off + stride * (size_t)(top_down ? y : h - 1 - y);
        uint8_t* o = out + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            switch (bpp) {
                case 1: o[x] = pal[(row[x >> 3] >> (7 - (x & 7))) & 1]; break;
                case 4: o[x] = pal[(row[x >> 1] >> ((x & 1) ? 0 : 4)) & 15]; break;
                case 8: o[x] = pal[row[x]]; break;
                case 24: o[x] = luma(row[x * 3 + 2], row[x * 3 + 1], row[x * 3]); break;
                default: o[x] = luma(row[x * 4 + 2], row[x * 4 + 1], row[x * 4]); break;
            }
        }
    }
    *gray = out;
    *pw = w;
    *ph = h;
    return 0;
}

/* ---- PNG ---- */

static uint8_t paeth(int a, int b, int c) {
    const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (uint8_t)(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

static int decode_png(const uint8_t* d, size_t len, uint8_t** gray, int* pw, int* ph) {
    if (len < 33 || be32(d + 8) != 13 || memcmp(d + 12, "IHDR", 4)) return -1;
    const uint32_t w = be32(d + 16), h = be32(d + 20);
    const int depth = d[24], type = d[25], interlace = d[28];
    if (!w || !h || w > MAX_SIDE || h > MAX_SIDE || w * h > MAX_PIXELS || interlace) return -2;
    int ch;
    switch (type) {
        case 0: ch = 1; break;
        case 2: ch = 3; break;
        case 3: ch = 1; break;
        case 4: ch = 2; break;
        case 6: ch = 4; break;
        default: return -2;
    }
    if (!(depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) return -2;
    if ((type == 2 || type == 4 || type == 6) && depth < 8) return -2;
    if (type == 3 && depth > 8) return -2;
    // 先数 IDAT 总长，再拼起来。/ Total the IDAT length, then concatenate.
    uint8_t pal[256], palpha[256];
    for (int i = 0; i < 256; i++) { pal[i] = (uint8_t)i; palpha[i] = 255; }
    size_t idat = 0;
    for (size_t at = 8; at + 12 <= len;) {
        const uint32_t n = be32(d + at);
        if (n > len - at - 12) return -1;
        const uint8_t* t = d + at + 4;
        if (!memcmp(t, "IDAT", 4)) idat += n;
        else if (!memcmp(t, "PLTE", 4)) {
            for (uint32_t i = 0; i < n / 3 && i < 256; i++) pal[i] = luma(t[4 + i * 3], t[5 + i * 3], t[6 + i * 3]);
        } else if (!memcmp(t, "tRNS", 4) && type == 3) {
            for (uint32_t i = 0; i < n && i < 256; i++) palpha[i] = t[4 + i];
        } else if (!memcmp(t, "IEND", 4)) break;
        at += 12 + n;
    }
    if (!idat) return -1;
    uint8_t* z = ps(idat);
    if (!z) return -3;
    size_t k = 0;
    for (size_t at = 8; at + 12 <= len;) {
        const uint32_t n = be32(d + at);
        if (!memcmp(d + at + 4, "IDAT", 4)) { memcpy(z + k, d + at + 8, n); k += n; }
        if (!memcmp(d + at + 4, "IEND", 4)) break;
        at += 12 + n;
    }
    const size_t bits = (size_t)ch * (size_t)depth;
    const size_t stride = (w * bits + 7) / 8;
    const size_t bpp = bits >= 8 ? bits / 8 : 1;
    const size_t raw_n = (stride + 1) * h;
    uint8_t* raw = ps(raw_n);
    if (!raw) { free(z); return -3; }
    const bool ok = inflate_all(z, idat, raw, raw_n);
    free(z);
    if (!ok) { free(raw); return -1; }
    uint8_t* out = ps((size_t)w * h);
    if (!out) { free(raw); return -3; }
    const uint8_t* prev = NULL;
    for (uint32_t y = 0; y < h; y++) {
        uint8_t* row = raw + (stride + 1) * y + 1;
        const int f = row[-1];
        for (size_t i = 0; i < stride; i++) {
            const int a = i >= bpp ? row[i - bpp] : 0, b = prev ? prev[i] : 0, c = (prev && i >= bpp) ? prev[i - bpp] : 0;
            int add;
            switch (f) {
                case 0: add = 0; break;
                case 1: add = a; break;
                case 2: add = b; break;
                case 3: add = (a + b) / 2; break;
                case 4: add = paeth(a, b, c); break;
                default: free(raw); free(out); return -1;
            }
            row[i] = (uint8_t)(row[i] + add);
        }
        prev = row;
        uint8_t* o = out + (size_t)y * w;
        const int sb = depth == 16 ? 2 : 1;  // 16 位取高字节 / 16-bit uses the high byte
        for (uint32_t x = 0; x < w; x++) {
            if (depth < 8) {
                const size_t bit = x * (size_t)depth;
                const int v = (row[bit >> 3] >> (8 - depth - (int)(bit & 7))) & ((1 << depth) - 1);
                if (type == 3) o[x] = over_white(pal[v], palpha[v]);
                else o[x] = (uint8_t)(v * 255 / ((1 << depth) - 1));
                continue;
            }
            const uint8_t* p = row + (size_t)x * (size_t)ch * (size_t)sb;
            switch (type) {
                case 0: o[x] = p[0]; break;
                case 3: o[x] = over_white(pal[p[0]], palpha[p[0]]); break;
                case 2: o[x] = luma(p[0], p[sb], p[2 * sb]); break;
                case 4: o[x] = over_white(p[0], p[sb]); break;
                default: o[x] = over_white(luma(p[0], p[sb], p[2 * sb]), p[3 * sb]); break;
            }
        }
    }
    free(raw);
    *gray = out;
    *pw = (int)w;
    *ph = (int)h;
    return 0;
}

int aj_img_decode(const uint8_t* data, size_t len, uint8_t** gray, int* w, int* h) {
    *gray = NULL;
    if (!data || len < 8) return -1;
    if (!memcmp(data, "\x89PNG\r\n\x1a\n", 8)) return decode_png(data, len, gray, w, h);
    if (data[0] == 'B' && data[1] == 'M') return decode_bmp(data, len, gray, w, h);
    return -2;
}

void aj_img_plan(int sw, int sh, int W, int H, aj_img_rot_t mode, aj_img_fit_t* f) {
    memset(f, 0, sizeof(*f));
    f->rotate = mode != AJ_IMG_ROTATE_NONE && sw > sh && W < H;
    f->ccw = mode == AJ_IMG_ROTATE_AUTO_CCW;
    const int rw = f->rotate ? sh : sw, rh = f->rotate ? sw : sh;
    if (rw <= 0 || rh <= 0) return;
    if ((int64_t)W * rh <= (int64_t)H * rw) { f->dw = W; f->dh = (int)((int64_t)W * rh / rw); }
    else { f->dh = H; f->dw = (int)((int64_t)H * rw / rh); }
    f->dx = (W - f->dw) / 2;
    f->dy = (H - f->dh) / 2;
}

static inline uint8_t at(const uint8_t* s, int sw, int sh, const aj_img_fit_t* f, int rx, int ry) {
    int sx = rx, sy = ry;
    if (f->rotate) {
        if (f->ccw) { sx = sw - 1 - ry; sy = rx; }
        else { sx = ry; sy = sh - 1 - rx; }
    }
    return s[(size_t)sy * (size_t)sw + (size_t)sx];
}

void aj_img_render(const uint8_t* src, int sw, int sh, const aj_img_fit_t* f, uint8_t* dst, int W, int H) {
    memset(dst, 0xFF, (size_t)W * (size_t)H);
    if (!f->dw || !f->dh) return;
    const int rw = f->rotate ? sh : sw, rh = f->rotate ? sw : sh;
    const bool shrink = f->dw < rw;
    for (int y = 0; y < f->dh; y++) {
        const int Y = f->dy + y;
        if (Y < 0 || Y >= H) continue;
        const int y0 = (int)((int64_t)y * rh / f->dh);
        int y1 = (int)((int64_t)(y + 1) * rh / f->dh);
        if (y1 <= y0) y1 = y0 + 1;
        uint8_t* o = dst + (size_t)Y * (size_t)W;
        for (int x = 0; x < f->dw; x++) {
            const int X = f->dx + x;
            if (X < 0 || X >= W) continue;
            const int x0 = (int)((int64_t)x * rw / f->dw);
            if (!shrink) { o[X] = at(src, sw, sh, f, x0, y0); continue; }
            int x1 = (int)((int64_t)(x + 1) * rw / f->dw);
            if (x1 <= x0) x1 = x0 + 1;
            int sum = 0, n = 0;
            for (int yy = y0; yy < y1 && yy < rh; yy++)
                for (int xx = x0; xx < x1 && xx < rw; xx++) { sum += at(src, sw, sh, f, xx, yy); n++; }
            o[X] = (uint8_t)(n ? sum / n : 255);
        }
    }
}
