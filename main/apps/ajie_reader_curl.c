/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 仿真翻页帧合成，说明见头文件。
 * AJie page curl frame composer; see the header.
 *
 * 几何（虚拟坐标，总当作从右往左卷；上一页方向左右镜像）：进度 q∈[0,1]，折痕基线 X = W·(1-q)
 * （真书翻页时折痕走角的一半路程），被拖的角多卷 A·t²，A = 0.26W·sin(πq)，t 是到该角对边的行距比例；
 * 卷起部分像圆柱一样被压扁，可见宽度 k·(W-fold)，k=0.58。所以每行三段：[0,edge) 旧页，[edge,fold) 白背面，
 * [fold,W) 新页。fold、edge 对行单调，所以每一列（原生一行）也正好三段连续，按段 memcpy。
 * Geometry (virtual coords, always curling right to left; the previous-page direction mirrors x): progress q in
 * [0,1], fold baseline X = W*(1-q) (on a real book the fold travels half as far as the corner), the dragged corner
 * curls A*t^2 more with A = 0.26W*sin(pi*q), t being the row's fraction away from the opposite corner; the curled
 * part flattens like a cylinder to a visible width k*(W-fold), k = 0.58. So each row has three spans: [0,edge) old
 * page, [edge,fold) white back, [fold,W) new page. fold and edge are monotonic over rows, so each column (one native
 * row) also has exactly three contiguous spans, copied with memcpy.
 */
#include "ajie_reader_curl.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef AJIE_HOST_PREVIEW
#include "esp_heap_caps.h"
#define CURL_ALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#else
#define CURL_ALLOC(n) malloc(n)
#endif

#define W AJ_CURL_W
#define H AJ_CURL_H
#define RB (H / 2)          // 原生一行字节数 / Bytes per native row
#define CURL_K 0.58f        // 卷起部分的可见比例 / Visible fraction of the curled part
#define CURL_A 0.26f        // 拖角额外卷曲（屏宽比例）/ Extra curl at the dragged corner (fraction of width)
#define SHADE_FLAP 40       // 背面靠折痕的阴影带宽上限 / Max shade band on the back next to the fold
#define SHADE_NEW 30        // 新页上的投影带宽上限 / Max cast shadow on the new page
#define SHADE_OLD 12        // 卷边投在旧页上的阴影带宽 / Cast shadow of the curl edge on the old page
#define EDGE_PX 2           // 卷边黑弧线宽 / Black arc width on the curl edge

// 4x4 Bayer 阈值（0..15）：密度 d（0..16）时 bayer < d 的点涂黑。/ 4x4 Bayer thresholds: at density d (0..16)
// the dots with bayer < d go black.
static const uint8_t k_bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

bool aj_curl_begin(aj_curl_t* c, int dir, bool peel_bottom) {
    memset(c, 0, sizeof(*c));
    c->fold = CURL_ALLOC(2 * H * sizeof(int16_t));
    if (!c->fold) return false;
    c->edge = c->fold + H;
    c->dir = dir >= 0 ? 1 : -1;
    c->peel_bottom = peel_bottom;
    c->lo = W; c->hi = 0;
    return true;
}

void aj_curl_end(aj_curl_t* c) {
    free(c->fold);
    memset(c, 0, sizeof(*c));
}

int aj_curl_ease(int i, int n) {
    if (n <= 0 || i >= n) return AJ_CURL_ONE;
    if (i <= 0) return 0;
    const float t = (float)i / (float)n;
    // 一半线性一半正弦缓出：首帧约 0.16，末段放慢落定。/ Half linear, half sine ease-out: about 0.16 on the first
    // frame, slowing down to land.
    const float q = 0.45f * t + 0.55f * sinf(1.5707963f * t);
    return (int)(q * AJ_CURL_ONE + 0.5f);
}

// 虚拟列 v → 原生行号。/ Virtual column v to the native row.
static inline int native_row(const aj_curl_t* c, int v) { return c->dir > 0 ? W - 1 - v : v; }
// 虚拟列 v → 逻辑列 x。/ Virtual column v to the logical column x.
static inline int logical_x(const aj_curl_t* c, int v) { return c->dir > 0 ? v : W - 1 - v; }

// 行内半字节段 [y0,y1) 从 src 拷到 dst（同一行）。/ Copy the nibble span [y0,y1) of one row from src to dst.
static void span_copy(uint8_t* dst, const uint8_t* src, int y0, int y1) {
    if (y0 < 0) y0 = 0;
    if (y1 > H) y1 = H;
    if (y1 <= y0) return;
    if (y0 & 1) { dst[y0 >> 1] = (uint8_t)((dst[y0 >> 1] & 0x0F) | (src[y0 >> 1] & 0xF0)); ++y0; }
    if (y1 & 1) { const int b = (y1 - 1) >> 1; dst[b] = (uint8_t)((dst[b] & 0xF0) | (src[b] & 0x0F)); --y1; }
    if (y1 > y0) memcpy(dst + (y0 >> 1), src + (y0 >> 1), (size_t)(y1 - y0) >> 1);
}
static void span_white(uint8_t* dst, int y0, int y1) {
    if (y0 < 0) y0 = 0;
    if (y1 > H) y1 = H;
    if (y1 <= y0) return;
    if (y0 & 1) { dst[y0 >> 1] |= 0xF0; ++y0; }
    if (y1 & 1) { dst[(y1 - 1) >> 1] |= 0x0F; --y1; }
    if (y1 > y0) memset(dst + (y0 >> 1), 0xFF, (size_t)(y1 - y0) >> 1);
}
// 把 (虚拟列 v, 行 y) 涂黑。/ Paint (virtual column v, row y) black.
static inline void dot(const aj_curl_t* c, uint8_t* fb, int v, int y) {
    if (v < 0 || v >= W) return;
    uint8_t* b = fb + (size_t)native_row(c, v) * RB + (y >> 1);
    *b &= (y & 1) ? 0x0F : 0xF0;
}
// 密度 d（0..16）的点阵在 (v,y) 上是否落黑；用逻辑坐标取 Bayer，左右镜像时点阵不跟着翻。
// Whether the density-d (0..16) pattern is black at (v,y); Bayer is indexed by logical coordinates.
static inline bool shade_on(const aj_curl_t* c, int v, int y, int d) {
    return d > 0 && k_bayer[y & 3][logical_x(c, v) & 3] < d;
}

// 按进度算每行折痕与卷边。s 是“到不卷那个角”的行序：卷下角时 s=y。/ Fold and edge per row for progress q. s
// counts rows away from the unpeeled corner: s = y when peeling the bottom.
static void geometry(aj_curl_t* c, int q) {
    const float p = (float)q / AJ_CURL_ONE;
    const float base = W * (1.0f - p);
    const float a = CURL_A * W * sinf(3.1415927f * p);
    for (int s = 0; s < H; ++s) {
        const float t = (float)s / (H - 1);
        float f = base - a * t * t;
        if (f > W) f = W;
        float e = f - CURL_K * (W - f);
        c->fold[s] = (int16_t)(f < -W ? -W : f);
        c->edge[s] = (int16_t)(e < -2 * W ? -2 * W : e);
    }
}
// 第一个 tab[s] <= v 的 s（tab 随 s 单调不增）。/ First s with tab[s] <= v (tab is non-increasing in s).
static int first_le(const int16_t* tab, int v) {
    int lo = 0, hi = H;
    while (lo < hi) {
        const int mid = (lo + hi) >> 1;
        if (tab[mid] <= v) hi = mid; else lo = mid + 1;
    }
    return lo;
}

void aj_curl_frame(aj_curl_t* c, int q, uint8_t* fb, const uint8_t* old, const uint8_t* newp, int* x0, int* x1) {
    if (q < 0) q = 0;
    if (q > AJ_CURL_ONE) q = AJ_CURL_ONE;
    geometry(c, q);
    // 本帧动到的虚拟列：从最左的阴影到最右的新页投影。/ Virtual columns this frame touches: from the leftmost
    // shadow to the rightmost cast shadow on the new page.
    int lo = W, hi = 0;
    for (int s = 0; s < H; ++s) {
        const int f = c->fold[s], e = c->edge[s];
        const int width = f - e;
        const int sn = width > 0 ? (6 + width / 8 < SHADE_NEW ? 6 + width / 8 : SHADE_NEW) : 0;
        const int l = (e > 0 ? e : f > 0 ? 0 : f) - SHADE_OLD - EDGE_PX;
        if (l < lo) lo = l;
        if (f + sn > hi) hi = f + sn;
    }
    if (q >= AJ_CURL_ONE) { lo = 0; hi = 0; }  // 末帧：整页是新页 / Last frame: the whole page is new
    if (lo < 0) lo = 0;
    if (hi > W) hi = W;
    // 推的范围 = 上一帧与本帧的并集；上一帧在 hi 右边已经是新页。末帧要覆盖上一帧动过的全部列。
    // Push span = union of the previous and this frame; right of hi the previous frame was already the new page.
    int plo = lo < c->lo ? lo : c->lo, phi = hi > c->hi ? hi : c->hi;
    if (q >= AJ_CURL_ONE) { plo = 0; phi = c->q > 0 ? c->hi : W; }
    if (q > 0 && c->q == 0 && q < AJ_CURL_ONE) phi = W;  // 首帧：右边整段都要换成新页 / First frame: the right side turns new
    if (plo < 0) plo = 0;
    if (phi > W) phi = W;
    // 列合成：每列三段连续。/ Column compose: three contiguous spans per column.
    for (int v = plo; v < phi; ++v) {
        const size_t off = (size_t)native_row(c, v) * RB;
        uint8_t* d = fb + off;
        if (q >= AJ_CURL_ONE) { memcpy(d, newp + off, RB); continue; }
        const int se = first_le(c->edge, v), sf = first_le(c->fold, v);  // se <= sf
        int o0, o1, w0, w1, n0, n1;  // 旧页、白背面、新页的 y 段 / y spans of old, back and new
        if (c->peel_bottom) { o0 = 0; o1 = se; w0 = se; w1 = sf; n0 = sf; n1 = H; }
        else { o0 = H - se; o1 = H; w0 = H - sf; w1 = H - se; n0 = 0; n1 = H - sf; }
        span_copy(d, old + off, o0, o1);
        span_white(d, w0, w1);
        span_copy(d, newp + off, n0, n1);
    }
    // 逐行装饰：背面圆柱阴影、卷边黑弧、新页投影、旧页投影。/ Per-row decoration: cylinder shade on the back,
    // the black arc on the edge, the cast shadow on the new page and on the old page.
    if (q < AJ_CURL_ONE) {
        int prev_e = 0x7fff;
        for (int s = 0; s < H; ++s) {
            const int y = c->peel_bottom ? s : H - 1 - s;
            const int f = c->fold[s], e = c->edge[s], width = f - e;
            if (width <= 0) { prev_e = 0x7fff; continue; }
            // 背面：靠折痕最暗（约 45%），向外按平方渐隐。/ Back: darkest (about 45%) at the fold, fading quadratically.
            const int sf = width / 3 < SHADE_FLAP ? width / 3 : SHADE_FLAP;
            for (int k = 1; k <= sf; ++k) {
                const int v = f - k;
                if (v < 0 || v < e) break;
                const int r = sf - k + 1;  // 离外端的距离 / Distance from the band's outer end
                if (shade_on(c, v, y, 7 * r * r / (sf * sf))) dot(c, fb, v, y);
            }
            // 新页：折痕外一条投影，最暗约 50%。/ New page: a cast shadow past the fold, about 50% at its darkest.
            const int sn = 6 + width / 8 < SHADE_NEW ? 6 + width / 8 : SHADE_NEW;
            for (int k = 0; k < sn; ++k) {
                const int v = f + k;
                if (v >= W) break;
                const int r = sn - k;
                if (shade_on(c, v, y, 8 * r * r / (sn * sn))) dot(c, fb, v, y);
            }
            // 折痕本身一像素实线，让页界清楚。/ A one-pixel line on the fold itself keeps the page boundary crisp.
            if (f > 0 && f < W) dot(c, fb, f, y);
            if (e >= 0) {
                // 卷边黑弧：和上一行的卷边连起来，弯得急时不断线。/ Black arc on the edge, joined to the previous
                // row's edge so a steep curve never breaks.
                for (int v = e - EDGE_PX; v < e; ++v) dot(c, fb, v, y);
                if (prev_e != 0x7fff && abs(prev_e - e) > 1) {
                    const int a = (prev_e < e ? prev_e : e) - 1, b = prev_e > e ? prev_e : e;
                    for (int v = a; v < b; ++v) dot(c, fb, v, y);
                }
                // 旧页：卷边外一条稀疏投影（约 25% 渐隐）。/ Old page: a sparse shadow outside the edge (about 25%, fading).
                for (int k = 1; k <= SHADE_OLD; ++k) {
                    const int v = e - EDGE_PX - k;
                    if (v < 0) break;
                    const int r = SHADE_OLD - k + 1;
                    if (shade_on(c, v, y, 4 * r / SHADE_OLD)) dot(c, fb, v, y);
                }
                prev_e = e;
            } else prev_e = 0x7fff;
        }
    }
    c->lo = q >= AJ_CURL_ONE ? W : lo;
    c->hi = q >= AJ_CURL_ONE ? 0 : hi;
    c->q = q;
    // 虚拟列段 → 逻辑列段。/ Virtual span to the logical span.
    if (phi <= plo) { *x0 = *x1 = 0; return; }
    if (c->dir > 0) { *x0 = plo; *x1 = phi; }
    else { *x0 = W - phi; *x1 = W - plo; }
}

void aj_slide_frame(aj_curl_t* c, int q, uint8_t* fb, const uint8_t* old, const uint8_t* newp, int* x0, int* x1) {
    if (q < 0) q = 0;
    if (q > AJ_CURL_ONE) q = AJ_CURL_ONE;
    if (q == c->q) { *x0 = *x1 = 0; return; }
    // 虚拟列 v < W-shift 取旧页的 v+shift 列，其余取新页的 v-(W-shift) 列（虚拟坐标总当作向左滑）。
    // Virtual column v < W-shift takes old column v+shift, the rest takes new column v-(W-shift) (virtual coords slide left).
    const int shift = (int)((long)W * q / AJ_CURL_ONE);
    for (int v = 0; v < W; ++v) {
        const size_t d = (size_t)native_row(c, v) * RB;
        if (v < W - shift) memcpy(fb + d, old + (size_t)native_row(c, v + shift) * RB, RB);
        else memcpy(fb + d, newp + (size_t)native_row(c, v - (W - shift)) * RB, RB);
    }
    c->q = q;
    *x0 = 0; *x1 = W;
}

/* ---- AJie 低重影“换页”样式 / AJie low-ghosting page-change styles ----
 * 思路（见 docs/READER-FONTS-ANIM.md）：专利与社区资料里的墨水屏低闪烁换页，都是“按条带/按行逐段替换”，每段只做纯黑白的快速刷新，
 * 而不是整屏灰阶；这里每帧只做 memcpy / 位掩码拼接，不画任何东西。逻辑列 x 对应原生行 W-1-x，行内字节 y>>1。
 * Idea: low-flicker page changes in patents and community notes replace the page strip by strip / line by line with fast
 * binary pushes instead of a gray full-screen refresh; each frame here is only memcpy / bit-mask splicing. Logical
 * column x is native row W-1-x, bytes within the row are y>>1. */
static inline uint8_t* nrow(uint8_t* base, int x) { return base + (size_t)(W - 1 - x) * RB; }
static inline const uint8_t* nrowc(const uint8_t* base, int x) { return base + (size_t)(W - 1 - x) * RB; }

void aj_wipe_frame(aj_curl_t* c, aj_wipe_t kind, int q, uint8_t* fb, const uint8_t* old, const uint8_t* newp, int* x0, int* x1) {
    if (q < 0) q = 0;
    if (q > AJ_CURL_ONE) q = AJ_CURL_ONE;
    if (q == c->q) { *x0 = *x1 = 0; return; }
    const bool fwd = c->dir > 0;
    switch (kind) {
    case AJ_WIPE_BLIND: {
        // 18 条竖条带（宽 38 列），条带内沿翻页方向逐步露出新页。/ 18 strips of 38 columns; inside a strip the new page appears along the turn direction.
        const int sw = 38;
        for (int x = 0; x < W; ++x) {
            const int in = x % sw;
            const int edge = (int)((long)sw * q / AJ_CURL_ONE);  // 条带内已换成新页的列数 / Columns of the strip already new
            const bool is_new = fwd ? in < edge : (sw - 1 - in) < edge;
            memcpy(nrow(fb, x), is_new ? nrowc(newp, x) : nrowc(old, x), RB);
        }
        break;
    }
    case AJ_WIPE_CENTER: {
        const int half = (int)((long)(W / 2 + 1) * q / AJ_CURL_ONE);
        for (int x = 0; x < W; ++x) {
            const int d = x < W / 2 ? W / 2 - 1 - x : x - W / 2;
            memcpy(nrow(fb, x), d < half ? nrowc(newp, x) : nrowc(old, x), RB);
        }
        break;
    }
    case AJ_WIPE_LINE: {
        // y 方向：下一页自上而下擦出，上一页自下而上；分界取偶数像素，保证字节对齐。
        // Along y: the next page is wiped in from the top, the previous from the bottom; the boundary is an even pixel so bytes align.
        const int cut = ((int)((long)H * q / AJ_CURL_ONE)) & ~1;
        for (int x = 0; x < W; ++x) {
            uint8_t* d = nrow(fb, x);
            const uint8_t* o = nrowc(old, x);
            const uint8_t* n = nrowc(newp, x);
            if (fwd) { memcpy(d, n, cut / 2); memcpy(d + cut / 2, o + cut / 2, RB - cut / 2); }
            else { memcpy(d, o, RB - cut / 2); memcpy(d + RB - cut / 2, n + RB - cut / 2, cut / 2); }
        }
        break;
    }
    case AJ_WIPE_FADE: {
        // 4x4 Bayer：密度 dens（0..16）时，bayer < dens 的点取新页，其余留旧页。一行里每 4 像素（2 字节）循环，
        // 所以对每个逻辑列只需 4 个 16 位掩码之一，按 32 位字拼接。
        // 4x4 Bayer: at density dens (0..16) the dots with bayer < dens take the new page, the rest keep the old one. A row repeats every
        // 4 pixels (2 bytes), so each logical column needs one 16-bit mask, spliced a 32-bit word at a time.
        const int dens = (int)((long)16 * q / AJ_CURL_ONE);
        for (int x = 0; x < W; ++x) {
            uint32_t m = 0;  // 这一列 4 个像素（y&3 = 0..3）→ 2 字节掩码，半字节在字节内：偶 y 低半字节？与 dot() 一致：y 奇 = 高半字节
            for (int yy = 0; yy < 4; ++yy) {
                if (k_bayer[yy][x & 3] < dens) m |= (uint32_t)0xF << (((yy & 1) ? 4 : 0) + 8 * (yy >> 1));
            }
            const uint32_t mask = m | (m << 16);
            uint32_t* d = (uint32_t*)nrow(fb, x);
            const uint32_t* o = (const uint32_t*)nrowc(old, x);
            const uint32_t* n = (const uint32_t*)nrowc(newp, x);
            for (int i = 0; i < RB / 4; ++i) d[i] = (o[i] & ~mask) | (n[i] & mask);
        }
        break;
    }
    case AJ_WIPE_PUSH: {
        // 上推：新页从下面升上来，shift 个像素；上一页反向。/ Push up: the new page rises from below by shift pixels; previous reverses.
        const int shift = ((int)((long)H * q / AJ_CURL_ONE)) & ~1;
        const int sb = shift / 2;
        for (int x = 0; x < W; ++x) {
            uint8_t* d = nrow(fb, x);
            const uint8_t* o = nrowc(old, x);
            const uint8_t* n = nrowc(newp, x);
            if (fwd) { memcpy(d, o + sb, RB - sb); memcpy(d + RB - sb, n, sb); }
            else { memcpy(d, n + RB - sb, sb); memcpy(d + sb, o, RB - sb); }
        }
        break;
    }
    default: *x0 = *x1 = 0; return;
    }
    c->q = q;
    *x0 = 0;
    *x1 = W;
}
