/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 生成封面，说明见 ajie_cover_gen.h。
 * AJie generated covers; see ajie_cover_gen.h.
 */
#include "ajie_cover_gen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_i18n.h"
#include "ajie_library.h"
#include "ajie_ui.h"
#include "epdiy.h"
#include "esp_heap_caps.h"

#define CW AJ_COVER_W
#define CH AJ_COVER_H
#define MAX_LINES 8
#define LINE_BYTES 96

uint32_t ajie_cover_hash(const char* title) {
    uint32_t h = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)(title ? title : ""); *p; ++p) h = (h ^ *p) * 16777619u;
    return h;
}

/* ---- 帧缓冲读回 / Frame buffer read-back ---- */

// 逻辑像素 (x, y) 在当前旋转下的 4bpp 物理帧缓冲里的灰度（0..255）。与 ajie_ui.c 的直写映射相同：偶数物理列在低半字节。
// Gray (0..255) of logical pixel (x, y) in the 4bpp physical frame buffer for the current rotation; same mapping as the
// direct writes in ajie_ui.c: even physical columns sit in the low nibble.
static uint8_t gray_at(const uint8_t* fb, int x, int y) {
    const int pw = epd_width(), ph = epd_height();
    int px, py;
    switch (epd_get_rotation()) {
        case EPD_ROT_PORTRAIT: px = pw - 1 - y; py = x; break;
        case EPD_ROT_INVERTED_LANDSCAPE: px = pw - 1 - x; py = ph - 1 - y; break;
        case EPD_ROT_INVERTED_PORTRAIT: px = y; py = ph - 1 - x; break;
        case EPD_ROT_LANDSCAPE:
        default: px = x; py = y; break;
    }
    const uint8_t b = fb[py * (pw / 2) + (px >> 1)];
    const int v = (px & 1) ? (b >> 4) : (b & 0x0F);
    return (uint8_t)(v * 17);
}

/* ---- 书名排版 / Title layout ---- */

static int utf8_len(unsigned char c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

// 贪心折行：汉字逐字断，英文尽量在空格处断。返回行数；放不下 max_lines 行时 *cut 为 true（最后一行加省略号）。
// Greedy wrapping: break per character for CJK, at spaces for Latin when possible. Returns the line count; *cut is
// true when max_lines is not enough (the last line gets an ellipsis).
static int wrap_lines(const char* s, int px, int width, char lines[][LINE_BYTES], int max_lines, bool* cut) {
    int n = 0;
    char cur[LINE_BYTES] = "";
    size_t len = 0;
    *cut = false;
    const char* p = s;
    while (*p) {
        const int cl = utf8_len((unsigned char)*p);
        if (len == 0 && *p == ' ') { ++p; continue; }  // 行首空格不要 / No leading blanks
        if (len + (size_t)cl >= LINE_BYTES - 4) goto flush;  // 一行写不下更多字节，强制换行 / Hard wrap on the byte limit
        char cand[LINE_BYTES];
        memcpy(cand, cur, len);
        memcpy(cand + len, p, (size_t)cl);
        cand[len + (size_t)cl] = 0;
        if (len == 0 || aj_text_w(px, cand, true) <= width) {
            memcpy(cur, cand, len + (size_t)cl + 1);
            len += (size_t)cl;
            p += cl;
            continue;
        }
    flush:;
        // 英文单词：回到最后一个空格处断开，剩下的词带到下一行。 / A Latin word: break at the last space, carry the rest over.
        char carry[LINE_BYTES] = "";
        const bool latin = (unsigned char)*p < 0x80 && *p != ' ';
        char* sp = latin ? strrchr(cur, ' ') : NULL;
        if (sp && sp != cur) { snprintf(carry, sizeof(carry), "%s", sp + 1); *sp = 0; }
        if (n < max_lines) snprintf(lines[n], LINE_BYTES, "%s", cur);
        ++n;
        snprintf(cur, sizeof(cur), "%s", carry);
        len = strlen(cur);
        if (n >= max_lines + 2) break;
    }
    if (len) { if (n < max_lines) snprintf(lines[n], LINE_BYTES, "%s", cur); ++n; }
    if (n > max_lines) { *cut = true; n = max_lines; }
    return n;
}

// 最后一行加省略号并保证放得下。 / Add an ellipsis to the last line and make sure it fits.
static void ellipsize(char* line, int px, int width) {
    size_t n = strlen(line);
    for (;;) {
        char t[LINE_BYTES + 4];
        snprintf(t, sizeof(t), "%s…", line);
        if (aj_text_w(px, t, true) <= width || n == 0) { snprintf(line, LINE_BYTES, "%s", t); return; }
        do { --n; } while (n > 0 && ((unsigned char)line[n] & 0xC0) == 0x80);
        line[n] = 0;
    }
}

// 在 (x, y, w, h) 里居中画书名：从大字号试起，放得下就用。返回最终字号。
// Draw the title centred in (x, y, w, h): try sizes from large, use the first that fits. Returns the size.
static int draw_title(uint8_t* fb, const char* title, int x, int y, int w, int h, int px_max, int tone, int bg) {
    static const int sizes[] = { 44, 38, 34, 30, 26, 22, 20, 18 };
    char lines[MAX_LINES][LINE_BYTES];
    int px = 18, n = 0;
    bool cut = false;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        if (sizes[i] > px_max) continue;
        px = sizes[i];
        const int line_h = px + 8;
        int maxl = h / line_h;
        if (maxl > MAX_LINES) maxl = MAX_LINES;
        if (maxl < 1) maxl = 1;
        n = wrap_lines(title, px, w, lines, maxl, &cut);
        if (!cut) break;
    }
    if (cut && n > 0) ellipsize(lines[n - 1], px, w);
    const int line_h = px + 8;
    const int y0 = y + (h - n * line_h) / 2;
    for (int i = 0; i < n; ++i) aj_text_center_t(fb, x + w / 2, y0 + i * line_h, px, lines[i], true, tone, bg);
    return px;
}

static void draw_author(uint8_t* fb, const char* author, int cx, int y, int w, int tone, int bg) {
    if (!author || !author[0]) return;
    const int px = aj_fit_px(author, 16, 12, w, false);
    aj_text_center_t(fb, cx, y, px, author, false, tone, bg);
}

/* ---- 装饰 / Decoration ---- */

static void frame(uint8_t* fb, int x, int y, int w, int h, int t) {
    aj_fill(fb, (EpdRect){ x, y, w, t }, AJ_INK);
    aj_fill(fb, (EpdRect){ x, y + h - t, w, t }, AJ_INK);
    aj_fill(fb, (EpdRect){ x, y, t, h }, AJ_INK);
    aj_fill(fb, (EpdRect){ x + w - t, y, t, h }, AJ_INK);
}

// 底部三个小方块，哈希位决定实心或空心。 / Three small squares at the bottom; hash bits pick solid or hollow.
static void squares(uint8_t* fb, int cx, int y, uint32_t h) {
    const int s = 10, gap = 8, x0 = cx - (3 * s + 2 * gap) / 2;
    for (int i = 0; i < 3; ++i) {
        const int x = x0 + i * (s + gap);
        aj_fill(fb, (EpdRect){ x, y, s, s }, AJ_INK);
        if (!((h >> (9 + i)) & 1)) aj_fill(fb, (EpdRect){ x + 2, y + 2, s - 4, s - 4 }, AJ_WHITE);  // 空心 / hollow
    }
}

// 书名第一个字符（UTF-8），放进黑方块里当“首字”。 / The title's first character, shown in a black tile.
static void first_char(const char* title, char* out, size_t cap) {
    const char* p = title;
    while (*p == ' ') ++p;
    const size_t n = *p ? (size_t)utf8_len((unsigned char)*p) : 0;
    if (!n || n + 1 > cap) { out[0] = 0; return; }
    memcpy(out, p, n);
    out[n] = 0;
    if (out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 32);
}

bool ajie_cover_generate(const char* title, const char* author, uint8_t* out) {
    if (!out) return false;
    if (!title || !title[0]) title = "未命名";
    const size_t bytes = (size_t)epd_width() * (size_t)epd_height() / 2;
    uint8_t* fb = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!fb) fb = malloc(bytes);
    if (!fb) return false;
    memset(fb, 0xFF, bytes);
    // 封面要固定大小，不随“界面大小”设置变化。 / Covers keep one size whatever the UI-size setting is.
    const uint8_t large = g_aj_ui_large;
    g_aj_ui_large = 0;

    const uint32_t h = ajie_cover_hash(title);
    const int cx = CW / 2;
    switch (h % 3) {
        case 0: {  // 方框：粗边框，书名居中，细横条，作者 / Frame: heavy border, centred title, a short bar, author
            frame(fb, 0, 0, CW, CH, 6);
            draw_title(fb, title, 18, 22, CW - 36, 150, 44, 0, 15);
            aj_fill(fb, (EpdRect){ cx - 22, 180, 44, 4 }, AJ_INK);
            draw_author(fb, author, cx, 194, CW - 36, 0, 15);
            squares(fb, cx, 226, h);
            break;
        }
        case 1: {  // 反白题头：上半黑底白字 / Inverted header: white title on a black panel
            frame(fb, 0, 0, CW, CH, 6);
            aj_fill(fb, (EpdRect){ 6, 6, CW - 12, 156 }, AJ_INK);
            draw_title(fb, title, 16, 14, CW - 32, 140, 40, 15, 0);
            aj_fill(fb, (EpdRect){ 6, 168, CW - 12, 3 }, AJ_INK);
            draw_author(fb, author, cx, 184, CW - 36, 0, 15);
            squares(fb, cx, 226, h);
            break;
        }
        default: {  // 双线框 + 首字方块 / Double frame with an initial tile
            frame(fb, 0, 0, CW, CH, 4);
            frame(fb, 8, 8, CW - 16, CH - 16, 2);
            aj_fill(fb, (EpdRect){ cx - 28, 22, 56, 56 }, AJ_INK);
            char first[8];
            first_char(title, first, sizeof(first));
            if (first[0]) aj_text_center_t(fb, cx, 28, 40, first, true, 15, 0);
            draw_title(fb, title, 18, 88, CW - 36, 96, 26, 0, 15);
            draw_author(fb, author, cx, 194, CW - 36, 0, 15);
            squares(fb, cx, 226, h);
            break;
        }
    }
    g_aj_ui_large = large;
    for (int y = 0; y < CH; ++y)
        for (int x = 0; x < CW; ++x) out[y * CW + x] = gray_at(fb, x, y);
    free(fb);
    return true;
}
