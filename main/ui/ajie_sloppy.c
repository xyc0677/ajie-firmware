/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 手写大数字实现。移植自 CrossMux lib/SloppyDigits（MIT，Copyright (c) 2025 Dave Allie、
 * 2026 FreeInk、2026 EEGO A4 Template Firmware contributors、2025 CrossPoint Reader organization）：
 * 字形表、随机数、抖动与排版规则照搬，绘制改成 AJie 的 framebuffer 方笔。
 *
 * AJie hand-drawn digits. Ported from CrossMux lib/SloppyDigits (MIT, Copyright (c) 2025 Dave Allie,
 * 2026 FreeInk, 2026 EEGO A4 Template Firmware contributors, 2025 CrossPoint Reader organization):
 * glyph tables, PRNG, jitter and layout rules are kept; drawing uses a square pen on the AJie framebuffer.
 *
 * CrossMux 的 MIT 许可全文（本文件、ajie_almanac_face.c 与 ajie_lunar.c 的宜忌表共用）：
 * CrossMux MIT license text (shared by this file, ajie_almanac_face.c and the yi/ji tables in ajie_lunar.c):
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
 *   associated documentation files (the "Software"), to deal in the Software without restriction,
 *   including without limitation the rights to use, copy, modify, merge, publish, distribute,
 *   sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
 *   furnished to do so, subject to the following conditions:
 *   The above copyright notice and this permission notice shall be included in all copies or
 *   substantial portions of the Software.
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT
 *   NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 *   NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
 *   DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT
 *   OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
#include "ajie_sloppy.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>

#include "ajie_ui.h"

#define DIGIT_W 100
#define DIGIT_H 160
#define SAMPLES 20

typedef struct { uint8_t cubic; int16_t p[6]; } cmd_t;
typedef struct { const cmd_t* cmds; uint8_t n; } glyph_t;

#define M(X, Y) { 0, { (X), (Y), 0, 0, 0, 0 } }
#define C(A, B, D, E, F, G) { 1, { (A), (B), (D), (E), (F), (G) } }
#define G(a) { a, (uint8_t)(sizeof(a) / sizeof(a[0])) }

// 几何 / Geometric
static const cmd_t g0[] = { M(50, 10), C(75, 10, 95, 40, 95, 80), C(95, 120, 75, 150, 50, 150), C(25, 150, 5, 120, 5, 80), C(5, 40, 25, 10, 50, 10) };
static const cmd_t g1[] = { M(25, 40), C(33, 30, 42, 20, 50, 10), C(50, 55, 50, 105, 50, 150), M(25, 150), C(40, 150, 60, 150, 80, 150) };
static const cmd_t g2[] = { M(10, 40), C(10, 10, 90, 5, 90, 45), C(90, 80, 10, 105, 10, 150), C(35, 150, 65, 150, 90, 150) };
static const cmd_t g3[] = { M(10, 30), C(25, 5, 90, 10, 90, 55), C(90, 78, 60, 85, 45, 85), M(45, 85), C(60, 85, 95, 92, 95, 120), C(95, 155, 25, 165, 10, 135) };
static const cmd_t g4[] = { M(70, 10), C(70, 55, 70, 105, 70, 150), M(70, 10), C(50, 40, 30, 70, 10, 100), C(35, 100, 65, 100, 90, 100) };
static const cmd_t g5[] = { M(85, 10), C(60, 10, 30, 10, 10, 12), C(10, 32, 10, 55, 10, 75), C(35, 65, 90, 68, 90, 110), C(90, 152, 30, 162, 8, 138) };
static const cmd_t g6[] = { M(80, 15), C(55, 5, 18, 30, 10, 80), C(5, 122, 10, 158, 50, 152), C(92, 152, 95, 92, 50, 88), C(22, 88, 10, 102, 10, 122) };
static const cmd_t g7[] = { M(10, 22), C(35, 18, 65, 18, 90, 15), C(72, 55, 50, 105, 30, 150) };
static const cmd_t g8[] = { M(50, 10), C(22, 10, 15, 78, 50, 82), C(85, 78, 78, 10, 50, 10), M(50, 82), C(15, 82, 5, 152, 50, 152), C(95, 152, 85, 82, 50, 82) };
static const cmd_t g9[] = { M(50, 10), C(22, 10, 5, 30, 5, 55), C(5, 80, 25, 92, 50, 92), C(75, 92, 95, 80, 95, 55), C(95, 30, 78, 10, 50, 10), M(95, 55), C(95, 100, 92, 132, 55, 152) };
static const cmd_t g1p[] = { M(50, 10), C(50, 55, 50, 105, 50, 150) };

// 草书 / Script
static const cmd_t s0[] = { M(55, 8), C(82, 8, 96, 42, 92, 82), C(88, 122, 72, 154, 45, 152), C(18, 150, 8, 116, 12, 76), C(16, 38, 28, 10, 55, 8) };
static const cmd_t s1[] = { M(22, 48), C(32, 38, 44, 24, 58, 10), C(56, 58, 54, 105, 50, 152) };
static const cmd_t s2[] = { M(12, 38), C(8, 8, 78, 0, 92, 32), C(98, 60, 62, 78, 40, 100), C(22, 118, 10, 132, 6, 150), C(32, 148, 62, 148, 94, 148) };
static const cmd_t s3[] = { M(10, 28), C(28, 6, 82, 4, 92, 38), C(98, 62, 60, 80, 40, 82), M(40, 82), C(70, 82, 98, 100, 92, 128), C(82, 162, 22, 162, 4, 132) };
static const cmd_t s4[] = { M(76, 12), C(74, 56, 74, 104, 72, 152), M(76, 12), C(60, 30, 40, 56, 22, 80), C(16, 90, 10, 100, 4, 108), C(32, 106, 62, 106, 94, 106) };
static const cmd_t s5[] = { M(88, 10), C(60, 6, 30, 6, 8, 14), C(10, 34, 12, 56, 16, 76), C(40, 64, 94, 70, 88, 110), C(80, 152, 24, 162, 2, 132) };
static const cmd_t s6[] = { M(84, 14), C(60, 0, 16, 28, 6, 78), C(-2, 124, 10, 162, 52, 152), C(94, 144, 98, 92, 50, 84), C(22, 80, 8, 100, 10, 124) };
static const cmd_t s7[] = { M(6, 18), C(30, 28, 78, 6, 94, 20), C(76, 50, 56, 100, 38, 152) };
static const cmd_t s8[] = { M(50, 8), C(20, 4, 12, 70, 50, 80), C(88, 70, 80, 4, 50, 8), M(50, 80), C(10, 84, -4, 154, 50, 154), C(104, 154, 90, 84, 50, 80) };
static const cmd_t s9[] = { M(54, 8), C(22, 6, 4, 28, 8, 56), C(12, 82, 38, 92, 56, 90), C(78, 88, 94, 72, 92, 48), C(88, 26, 76, 8, 54, 8), M(92, 48), C(94, 96, 86, 134, 48, 154) };
static const cmd_t s1p[] = { M(58, 10), C(56, 58, 54, 105, 50, 152) };

// 马克笔 / Marker
static const cmd_t m0[] = { M(52, 6), C(88, 8, 102, 50, 94, 86), C(88, 130, 72, 158, 44, 154), C(12, 150, -2, 110, 8, 70), C(18, 30, 28, 4, 52, 6) };
static const cmd_t m1[] = { M(22, 50), C(36, 32, 50, 16, 62, 8), C(60, 56, 58, 105, 56, 152), M(16, 150), C(40, 152, 62, 152, 88, 150) };
static const cmd_t m2[] = { M(8, 40), C(4, 4, 86, -4, 96, 36), C(102, 64, 56, 80, 34, 102), C(16, 120, 6, 134, 4, 152), C(32, 150, 62, 150, 96, 152) };
static const cmd_t m3[] = { M(10, 28), C(28, 4, 82, 0, 96, 38), C(104, 64, 62, 82, 38, 82), M(38, 82), C(72, 80, 104, 100, 94, 132), C(82, 168, 16, 168, 0, 132) };
static const cmd_t m4[] = { M(78, 8), C(76, 56, 74, 104, 72, 156), M(78, 8), C(58, 32, 38, 60, 18, 86), C(12, 94, 6, 102, 0, 110), C(30, 110, 62, 110, 98, 110) };
static const cmd_t m5[] = { M(92, 8), C(62, 4, 28, 4, 4, 14), C(6, 36, 10, 58, 14, 80), C(40, 64, 104, 70, 94, 116), C(82, 162, 16, 168, -4, 134) };
static const cmd_t m6[] = { M(86, 12), C(60, -4, 12, 28, 4, 80), C(-6, 130, 12, 168, 54, 156), C(102, 144, 104, 86, 50, 80), C(20, 78, 4, 100, 10, 128) };
static const cmd_t m7[] = { M(2, 16), C(28, 32, 80, 4, 98, 22), C(76, 52, 54, 104, 34, 156) };
static const cmd_t m8[] = { M(50, 6), C(16, 0, 8, 72, 50, 82), C(92, 72, 86, 0, 50, 6), M(50, 82), C(6, 84, -8, 158, 50, 158), C(108, 156, 94, 84, 50, 82) };
static const cmd_t m9[] = { M(56, 6), C(20, 4, -2, 30, 4, 58), C(10, 86, 40, 96, 60, 92), C(86, 88, 104, 70, 98, 44), C(92, 22, 80, 6, 56, 6), M(98, 44), C(102, 100, 90, 138, 44, 158) };
static const cmd_t m1p[] = { M(62, 8), C(60, 56, 58, 105, 56, 152) };

static const glyph_t k_glyphs[AJ_SLOPPY_COUNT][11] = {
    { G(g0), G(g1), G(g2), G(g3), G(g4), G(g5), G(g6), G(g7), G(g8), G(g9), G(g1p) },
    { G(s0), G(s1), G(s2), G(s3), G(s4), G(s5), G(s6), G(s7), G(s8), G(s9), G(s1p) },
    { G(m0), G(m1), G(m2), G(m3), G(m4), G(m5), G(m6), G(m7), G(m8), G(m9), G(m1p) },
};

#undef M
#undef C
#undef G

/* ---- 随机数 / PRNG (xorshift32) ---- */

typedef struct { uint32_t s; } rng_t;

static uint32_t rng_next(rng_t* r) {
    uint32_t x = r->s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    r->s = x;
    return x;
}
static float rng_float(rng_t* r, float lo, float hi) { return lo + (rng_next(r) / (float)0xFFFFFFFFu) * (hi - lo); }
static int rng_int(rng_t* r, int lo, int hi) { return hi <= lo ? lo : lo + (int)(rng_next(r) % (uint32_t)(hi - lo + 1)); }
static bool rng_chance(rng_t* r, float p) { return rng_float(r, 0.0f, 1.0f) < p; }
static int8_t rng_byte(rng_t* r) {
    int v = (int)(rng_next(r) & 0xFF) - 128;
    return (int8_t)(v < -127 ? -127 : v);
}

void aj_sloppy_roll_style(uint32_t seed, aj_sloppy_style_t* out) {
    rng_t r = { seed ? seed : 0xDEADBEEFu };
    out->alphabet = (uint8_t)rng_int(&r, 0, AJ_SLOPPY_COUNT - 1);
    out->wobble = rng_float(&r, 2.0f, 14.0f);
    // CrossMux 在 480 宽屏上取 2..7 像素；这里屏宽 684，按约 1.5 倍放大再加 2 像素。
    // CrossMux uses 2..7 px on a 480-wide panel; this 684-wide panel scales it by about 1.5 plus 2 px.
    out->stroke = (uint8_t)(rng_int(&r, 2, 7) * 3 / 2 + 2);
    out->slant_deg = rng_chance(&r, 0.40f) ? 0.0f : rng_float(&r, 6.0f, 18.0f) * (rng_chance(&r, 0.5f) ? -1.0f : 1.0f);
    out->rotate_max = rng_float(&r, 0.0f, 12.0f);
    out->gap = (uint8_t)rng_int(&r, 10, 30);
    out->one_plain = rng_chance(&r, 0.5f);
}

void aj_sloppy_prepare(uint32_t seed, const aj_sloppy_style_t* style, aj_sloppy_seeds_t* out) {
    rng_t r = { (seed ^ 0xA5A5A5A5u) ? (seed ^ 0xA5A5A5A5u) : 0xDEADBEEFu };
    const glyph_t* gl = k_glyphs[style->alphabet % AJ_SLOPPY_COUNT];
    for (int d = 0; d < 10; d++) {
        uint8_t n = 0;
        for (uint8_t i = 0; i < gl[d].n && n < AJ_SLOPPY_POINTS; i++) {
            const int pts = gl[d].cmds[i].cubic ? 3 : 1;
            for (int j = 0; j < pts && n < AJ_SLOPPY_POINTS; j++, n++) {
                out->glyph[d][n][0] = rng_byte(&r);
                out->glyph[d][n][1] = rng_byte(&r);
            }
        }
        out->count[d] = n;
    }
    for (int i = 0; i < AJ_SLOPPY_POSITIONS; i++)
        for (int k = 0; k < 3; k++) out->pos[i][k] = rng_byte(&r);
}

/* ---- 绘制 / Drawing ---- */

typedef struct { float scale, x0, y0, slant, cs, sn, sx, sy; } xf_t;

static void xform(float lx, float ly, const xf_t* t, int* ox, int* oy) {
    const float cx = DIGIT_W * 0.5f, cy = DIGIT_H * 0.5f;
    float x = lx + t->slant * (cy - ly) - cx, y = ly - cy;
    x *= t->sx;
    y *= t->sy;
    const float rx = t->cs * x - t->sn * y + cx, ry = t->sn * x + t->cs * y + cy;
    *ox = (int)lroundf(rx * t->scale + t->x0);
    *oy = (int)lroundf(ry * t->scale + t->y0);
}

// 方笔线段：沿长轴逐像素盖 w×w 方块，屏外由 epd_draw_pixel 裁掉。
// Square-pen segment: stamp a w x w square per step along the major axis; epd_draw_pixel clips off-screen pixels.
static void seg(uint8_t* fb, int x0, int y0, int x1, int y1, int w, uint8_t ink) {
    const int dx = x1 - x0, dy = y1 - y0;
    int steps = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
    if (steps < 1) steps = 1;
    for (int i = 0; i <= steps; i++) {
        aj_fill(fb, (EpdRect){ x0 + dx * i / steps - w / 2, y0 + dy * i / steps - w / 2, w, w }, ink);
    }
}

static float cubic(float t, float a, float b, float c, float d) {
    const float u = 1.0f - t;
    return u * u * u * a + 3.0f * u * u * t * b + 3.0f * u * t * t * c + t * t * t * d;
}

static void draw_glyph(uint8_t* fb, const glyph_t* g, const int8_t (*seeds)[2], uint8_t nseed, float wob, int w,
                       const xf_t* t, uint8_t ink) {
    float cx = 0, cy = 0;
    uint8_t si = 0;
    for (uint8_t i = 0; i < g->n; i++) {
        const cmd_t* c = &g->cmds[i];
        float p[8];
        const int pts = c->cubic ? 3 : 1;
        for (int k = 0; k < pts; k++) {
            float jx = 0, jy = 0;
            if (si < nseed) { jx = seeds[si][0] / 127.0f * wob; jy = seeds[si][1] / 127.0f * wob; si++; }
            p[2 + 2 * k] = c->p[2 * k] + jx;
            p[3 + 2 * k] = c->p[2 * k + 1] + jy;
        }
        if (!c->cubic) { cx = p[2]; cy = p[3]; continue; }
        p[0] = cx;
        p[1] = cy;
        int px, py;
        xform(p[0], p[1], t, &px, &py);
        for (int k = 1; k <= SAMPLES; k++) {
            const float u = (float)k / SAMPLES;
            int sx, sy;
            xform(cubic(u, p[0], p[2], p[4], p[6]), cubic(u, p[1], p[3], p[5], p[7]), t, &sx, &sy);
            seg(fb, px, py, sx, sy, w, ink);
            px = sx;
            py = sy;
        }
        cx = p[6];
        cy = p[7];
    }
}

void aj_sloppy_draw(uint8_t* fb, const aj_sloppy_style_t* st, const aj_sloppy_seeds_t* seeds, const char* text,
                    EpdRect r, uint8_t ink) {
    if (!text || r.width <= 0 || r.height <= 0) return;
    enum { ROWS = 4, PER_ROW = 10 };
    uint8_t dig[ROWS][PER_ROW];
    int per[ROWS] = { 0 }, row = 0;
    for (const char* p = text; *p; p++) {
        if (*p == '\n') { if (per[row] > 0 && row + 1 < ROWS) row++; continue; }
        if (*p >= '0' && *p <= '9' && per[row] < PER_ROW) dig[row][per[row]++] = (uint8_t)(*p - '0');
    }
    const int rows = row + (per[row] > 0 ? 1 : 0);
    if (!rows) return;
    // 版式与 CrossMux 一致：行距 0.18 字高，四周留 8%，等比放大到装得下。
    // Layout as in CrossMux: row gap 0.18 digit heights, 8% padding, uniform scale to fit.
    const float row_gap = DIGIT_H * 0.18f;
    float max_w = 0;
    for (int i = 0; i < rows; i++) {
        const float w = per[i] * (float)DIGIT_W + (per[i] - 1) * (float)st->gap;
        if (w > max_w) max_w = w;
    }
    const float total_h = rows * (float)DIGIT_H + (rows - 1) * row_gap;
    const float fx = r.width * 0.92f / max_w, fy = r.height * 0.92f / total_h;
    const float scale = fx < fy ? fx : fy;
    const float oy = r.y + (r.height - total_h * scale) * 0.5f;
    const float slant = tanf(st->slant_deg * 3.14159265f / 180.0f);
    const glyph_t* gl = k_glyphs[st->alphabet % AJ_SLOPPY_COUNT];
    int pos = 0;
    for (int i = 0; i < rows; i++) {
        const float row_w = per[i] * (float)DIGIT_W + (per[i] - 1) * (float)st->gap;
        const float ox = r.x + (r.width - row_w * scale) * 0.5f;
        float cur = 0;
        for (int k = 0; k < per[i]; k++, pos++) {
            const int8_t* ps = seeds->pos[pos < AJ_SLOPPY_POSITIONS ? pos : AJ_SLOPPY_POSITIONS - 1];
            const float rot = ps[0] / 127.0f * st->rotate_max * 3.14159265f / 180.0f;
            const xf_t t = {
                .scale = scale, .x0 = ox + cur * scale, .y0 = oy + i * (DIGIT_H + row_gap) * scale, .slant = slant,
                .cs = cosf(rot), .sn = sinf(rot), .sx = 1.0f + ps[1] / 127.0f * 0.08f, .sy = 1.0f + ps[2] / 127.0f * 0.08f,
            };
            const uint8_t d = dig[i][k];
            const glyph_t* g = (d == 1 && st->one_plain) ? &gl[10] : &gl[d];
            draw_glyph(fb, g, (const int8_t (*)[2])seeds->glyph[d], seeds->count[d], st->wobble, st->stroke, &t, ink);
            cur += DIGIT_W + st->gap;
        }
    }
}
