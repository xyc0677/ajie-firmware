/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 仿真翻页主机预览：编译真实的 ajie_reader_curl.c，用两张真实排版页（PGM）按面板原生 4bpp 布局合成每一帧，
 * 拼成序列图；同时模拟“上一帧 → 本帧”只 DU 变化列，统计每帧推送列数与合成耗时；再输出抗锯齿字与二值字的放大对比。
 * AJie page-curl host preview: compiles the real ajie_reader_curl.c, composes every frame from two real laid-out
 * pages (PGM) in the panel's native 4bpp layout and tiles them into a sequence image; it also models DU-ing only
 * the changed columns per frame (pushed column count and compose time) and writes a zoomed antialiased-vs-binary
 * text comparison.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ajie_reader_curl.h"

#define W AJ_CURL_W
#define H AJ_CURL_H
#define RB (H / 2)
#define FB (W * RB)

static uint8_t* load_pgm(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    int w, h, m;
    if (fscanf(f, "P5 %d %d %d", &w, &h, &m) != 3 || w != W || h != H) { fprintf(stderr, "bad pgm %s\n", path); exit(1); }
    fgetc(f);
    uint8_t* px = malloc(W * H);
    if (fread(px, 1, W * H, f) != (size_t)(W * H)) { fprintf(stderr, "short pgm %s\n", path); exit(1); }
    fclose(f);
    return px;
}
// 逻辑 (x,y) → 原生：行 W-1-x，列 y；偶数列在低半字节（epdiy）。/ Logical to native: row W-1-x, column y; even
// columns in the low nibble (epdiy).
static void to_native(const uint8_t* px, uint8_t* fb, int thr) {
    memset(fb, 0xFF, FB);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            int n = (px[y * W + x] + 8) / 17;
            if (thr >= 0) n = n >= thr ? 15 : 0;
            uint8_t* b = fb + (size_t)(W - 1 - x) * RB + y / 2;
            if (y & 1) *b = (uint8_t)((*b & 0x0F) | n << 4); else *b = (uint8_t)((*b & 0xF0) | n);
        }
}
static int nib(const uint8_t* fb, int x, int y) {
    const uint8_t b = fb[(size_t)(W - 1 - x) * RB + y / 2];
    return (y & 1) ? b >> 4 : b & 15;
}
static void save_pgm(const char* path, const uint8_t* img, int w, int h) {
    FILE* f = fopen(path, "wb");
    fprintf(f, "P5\n%d %d\n255\n", w, h);
    fwrite(img, 1, (size_t)w * h, f);
    fclose(f);
    printf("wrote %s\n", path);
}

// 序列图：每格半尺寸（2x2 取平均），格间 8 px 灰缝，格下方画推送列范围条。
// Sequence sheet: half-size tiles (2x2 average), 8 px gaps, with the pushed column span drawn as a bar below each tile.
#define TW (W / 2)
#define TH (H / 2)
#define GAP 8
#define BAR 10
static void tile(uint8_t* sheet, int sw, int col, int row, const uint8_t* fb, int x0, int x1) {
    const int ox = GAP + col * (TW + GAP), oy = GAP + row * (TH + BAR + GAP);
    for (int y = 0; y < TH; ++y)
        for (int x = 0; x < TW; ++x) {
            int s = nib(fb, 2 * x, 2 * y) + nib(fb, 2 * x + 1, 2 * y) + nib(fb, 2 * x, 2 * y + 1) + nib(fb, 2 * x + 1, 2 * y + 1);
            sheet[(oy + y) * sw + ox + x] = (uint8_t)(s * 255 / 60);
        }
    for (int y = TH + 2; y < TH + BAR - 2; ++y)
        for (int x = 0; x < TW; ++x) sheet[(oy + y) * sw + ox + x] = (2 * x >= x0 && 2 * x < x1) ? 0 : 230;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

// 跑一段动画：qs 是每帧进度，写一张 cols 列的序列图。/ Run one animation (qs per frame) into a sheet with cols columns.
static void run(const char* out, int dir, bool bottom, const int* qs, int n, const uint8_t* old, const uint8_t* newb, int cols) {
    const int rows = (n + 1 + cols - 1) / cols;
    const int sw = GAP + cols * (TW + GAP), sh = GAP + rows * (TH + BAR + GAP);
    uint8_t* sheet = malloc((size_t)sw * sh);
    memset(sheet, 128, (size_t)sw * sh);
    uint8_t* fb = malloc(FB);
    memcpy(fb, old, FB);
    tile(sheet, sw, 0, 0, fb, 0, 0);
    aj_curl_t c;
    if (!aj_curl_begin(&c, dir, bottom)) exit(1);
    long pushed = 0;
    printf("%s dir=%d bottom=%d\n", out, dir, bottom);
    for (int i = 0; i < n; ++i) {
        int x0, x1;
        double t0 = now_ms();
        aj_curl_frame(&c, qs[i], fb, old, newb, &x0, &x1);
        double t1 = now_ms();
        pushed += x1 > x0 ? x1 - x0 : 0;
        printf("  frame %d q=%4d push cols [%3d,%3d) = %3d  compose %.2f ms\n", i + 1, qs[i], x0, x1, x1 - x0, t1 - t0);
        tile(sheet, sw, (i + 1) % cols, (i + 1) / cols, fb, x0, x1);
        if (i == 2) {
            // 第 3 帧原尺寸存一张，看点阵与弧线细节。/ Save frame 3 at full size to inspect dots and arcs.
            uint8_t* img = malloc(W * H);
            for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) img[y * W + x] = (uint8_t)(nib(fb, x, y) * 17);
            char p3[600];
            snprintf(p3, sizeof(p3), "%.*s-f3.pgm", (int)strlen(out) - 4, out);
            save_pgm(p3, img, W, H);
            free(img);
        }
    }
    // 末帧必须正好是新页。/ The last frame must equal the new page exactly.
    if (qs[n - 1] >= AJ_CURL_ONE && memcmp(fb, newb, FB)) { fprintf(stderr, "FAIL last frame != new page\n"); exit(1); }
    printf("  total pushed cols %ld (%.1f screens)\n", pushed, pushed / (double)W);
    aj_curl_end(&c);
    save_pgm(out, sheet, sw, sh);
    free(sheet); free(fb);
}

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s old.pgm new.pgm outdir\n", argv[0]); return 2; }
    uint8_t* po = load_pgm(argv[1]);
    uint8_t* pn = load_pgm(argv[2]);
    uint8_t *old = malloc(FB), *oldb = malloc(FB), *newb = malloc(FB);
    to_native(po, old, -1);
    to_native(po, oldb, 8);
    to_native(pn, newb, 8);
    char path[512];
    // 点按自动播放：7 帧动画 + 落定帧。/ Tap auto-play: 7 animation frames plus the landing frame.
    enum { N = 8 };
    int qs[N];
    for (int i = 0; i < N; ++i) qs[i] = aj_curl_ease(i + 1, N);
    snprintf(path, sizeof(path), "%s/curl-next.pgm", argv[3]);
    run(path, 1, true, qs, N, oldb, newb, 3);
    snprintf(path, sizeof(path), "%s/curl-prev.pgm", argv[3]);
    run(path, -1, true, qs, N, newb, oldb, 3);
    // 跟手：从上角拖，到一半松手后自动补完。/ Follow: drag from the top corner, release halfway and auto-complete.
    const int drag[] = {80, 180, 300, 420, 520, 700, 880, AJ_CURL_ONE};
    snprintf(path, sizeof(path), "%s/curl-drag-top.pgm", argv[3]);
    run(path, 1, false, drag, 8, oldb, newb, 3);
    // 取消：拖到 40% 再退回。/ Cancel: drag to 40% and back.
    const int cancel[] = {150, 300, 400, 260, 120, 0};
    snprintf(path, sizeof(path), "%s/curl-cancel.pgm", argv[3]);
    run(path, 1, true, cancel, 6, oldb, newb, 3);
    {
        uint8_t* fb = malloc(FB);
        memcpy(fb, oldb, FB);
        aj_curl_t c; aj_curl_begin(&c, 1, true);
        int x0, x1;
        for (int i = 0; i < 6; ++i) aj_curl_frame(&c, cancel[i], fb, oldb, newb, &x0, &x1);
        if (memcmp(fb, oldb, FB)) { fprintf(stderr, "FAIL cancel at q=0 != old page\n"); return 1; }
        printf("cancel back to q=0 restores the old page: ok\n");
        aj_curl_end(&c); free(fb);
    }
    // 抗锯齿 vs 二值（阈值 8、10）放大 3 倍对比，取正文左上一块。/ Antialiased vs binary (thresholds 8, 10), 3x zoom.
    {
        const int cx = 40, cy = 150, cw = 200, ch = 150, z = 3, n = 3;
        const int sw = n * (cw * z + GAP) + GAP, sh = ch * z + 2 * GAP;
        uint8_t* sheet = malloc((size_t)sw * sh);
        memset(sheet, 128, (size_t)sw * sh);
        const int thr[3] = {-1, 8, 10};
        for (int k = 0; k < n; ++k)
            for (int y = 0; y < ch * z; ++y)
                for (int x = 0; x < cw * z; ++x) {
                    int v = (po[(cy + y / z) * W + cx + x / z] + 8) / 17;
                    if (thr[k] >= 0) v = v >= thr[k] ? 15 : 0;
                    sheet[(GAP + y) * sw + GAP + k * (cw * z + GAP) + x] = (uint8_t)(v * 17);
                }
        snprintf(path, sizeof(path), "%s/text-aa-vs-binary.pgm", argv[3]);
        save_pgm(path, sheet, sw, sh);
        free(sheet);
        uint8_t* full = malloc(W * H);
        for (int k = 1; k < 3; ++k) {
            for (int i = 0; i < W * H; ++i) full[i] = (po[i] + 8) / 17 >= thr[k] ? 255 : 0;
            snprintf(path, sizeof(path), "%s/page-binary-thr%d.pgm", argv[3], thr[k]);
            save_pgm(path, full, W, H);
        }
        free(full);
    }
    free(po); free(pn); free(old); free(oldb); free(newb);
    return 0;
}
