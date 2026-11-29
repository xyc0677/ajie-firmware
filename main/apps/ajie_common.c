/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 页面共用部分。见 ajie_common.h。/ Shared AJie page helpers. See ajie_common.h.
 */
#include "ajie_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_heap_caps.h"

aj_cover_state_t ajie_draw_cover(uint8_t* fb, EpdRect r, int index) {
    const aj_book_t* b = ajie_library_at(index);
    if (!b) return AJ_COVER_NONE;
    uint8_t* px = heap_caps_malloc(AJ_COVER_W * AJ_COVER_H, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    aj_cover_state_t st = px ? ajie_cover_get(index, px) : AJ_COVER_NONE;
    if (st == AJ_COVER_IMAGE) {
        if (r.width == AJ_COVER_W && r.height == AJ_COVER_H) {
            aj_blit_gray(fb, r.x, r.y, r.width, r.height, px, AJ_COVER_W);
        } else {
            // 按目标尺寸做块平均缩放。/ Box-average scale to the target size.
            uint8_t* s = heap_caps_malloc((size_t)r.width * r.height, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (s) {
                for (int y = 0; y < r.height; y++) {
                    int y0 = y * AJ_COVER_H / r.height, y1 = (y + 1) * AJ_COVER_H / r.height;
                    if (y1 <= y0) y1 = y0 + 1;
                    for (int x = 0; x < r.width; x++) {
                        int x0 = x * AJ_COVER_W / r.width, x1 = (x + 1) * AJ_COVER_W / r.width;
                        if (x1 <= x0) x1 = x0 + 1;
                        unsigned sum = 0, n = 0;
                        for (int yy = y0; yy < y1 && yy < AJ_COVER_H; yy++)
                            for (int xx = x0; xx < x1 && xx < AJ_COVER_W; xx++) { sum += px[yy * AJ_COVER_W + xx]; n++; }
                        s[y * r.width + x] = n ? (uint8_t)(sum / n) : 255;
                    }
                }
                aj_blit_gray(fb, r.x, r.y, r.width, r.height, s, r.width);
                free(s);
            }
        }
        // 细边框，白底封面也有边界。/ A thin edge so white covers keep a boundary.
        aj_fill(fb, (EpdRect){ r.x, r.y, r.width, 1 }, AJ_LINE);
        aj_fill(fb, (EpdRect){ r.x, r.y + r.height - 1, r.width, 1 }, AJ_LINE);
        aj_fill(fb, (EpdRect){ r.x, r.y, 1, r.height }, AJ_LINE);
        aj_fill(fb, (EpdRect){ r.x + r.width - 1, r.y, 1, r.height }, AJ_LINE);
    } else if (st == AJ_COVER_NONE) {
        aj_generated_cover(fb, r, b->title, b->author);
    } else {
        aj_round_fill(fb, r, 8, AJ_LINE);
    }
    free(px);
    return st;
}

// 开书动画：一条细纸边带浅阴影从右往左扫过，身后变成白纸，像翻开一页；不做大面积黑块。
// Opening animation: a thin page edge with a soft shadow sweeps right to left, leaving white paper
// behind like turning a page; no large black areas.
static void push_du(app_ctx_t* ctx, EpdRect r) {
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_DU, r));
}

static void open_animation(app_ctx_t* ctx, EpdRect from) {
    (void)from;
    if (!ctx->hl || !ctx->fb) return;
    const int steps = 2;  // 每步是一次整高 DU 推屏（约 0.23 s，与面积无关），2 步够用 / each step is a full-height DU push (~0.23 s, area-independent); 2 is enough
    int prev = AJ_W;
    for (int k = 1; k <= steps; k++) {
        int edge = AJ_W - AJ_W * k / steps;
        // 新翻过的一段变白，纸边是 3px 黑线，旁边 8px 中灰阴影。/ The newly turned strip goes white; edge 3px black, 8px gray shadow.
        aj_fill(ctx->fb, (EpdRect){ edge, 0, prev - edge, AJ_H }, AJ_WHITE);
        if (edge > 0) {
            aj_fill(ctx->fb, (EpdRect){ edge, 0, 3, AJ_H }, AJ_INK);
            aj_fill(ctx->fb, (EpdRect){ edge + 3, 0, 8, AJ_H }, AJ_LINE);
        }
        // 刷从纸边到上一步纸边（含旧阴影）的条带。/ Push the strip from this edge through the previous edge and its shadow.
        int x = edge > 0 ? edge : 0;
        int x1 = prev + 11 > AJ_W ? AJ_W : prev + 11;
        push_du(ctx, (EpdRect){ x, 0, x1 - x, AJ_H });
        prev = edge;
    }
}

void ajie_open_book_from(app_ctx_t* ctx, const aj_book_t* book, EpdRect from) {
    if (!book) return;
    if (ajie_prefs_open_anim()) open_animation(ctx, from);
    app_book_open_direct(book->path);
    ctx->request_app = &app_book;
}

static int s_seek_pct = -1;

void ajie_open_book_at(app_ctx_t* ctx, const aj_book_t* book, EpdRect from, int pct) {
    s_seek_pct = pct < 0 ? -1 : pct > 100 ? 100 : pct;
    ajie_open_book_from(ctx, book, from);
}

int ajie_open_seek_take(void) {
    const int v = s_seek_pct;
    s_seek_pct = -1;
    return v;
}

void ajie_open_book(app_ctx_t* ctx, const aj_book_t* book) {
    ajie_open_book_from(ctx, book, (EpdRect){ AJ_W / 2 - 90, AJ_H / 2 - 126, 180, 252 });
}

static char s_toast[96];

void ajie_toast_set(const char* msg) {
    snprintf(s_toast, sizeof(s_toast), "%s", msg ? msg : "");
}

bool ajie_toast_take(char* out, int n) {
    if (!s_toast[0]) return false;
    snprintf(out, (size_t)n, "%s", s_toast);
    s_toast[0] = 0;
    return true;
}

void ajie_toast_draw(uint8_t* fb, const char* msg) {
    if (!msg || !msg[0]) return;
    EpdRect r = { AJ_MARGIN, AJ_H - 150, AJ_W - 2 * AJ_MARGIN, 84 };
    aj_card_dark(fb, r);
    aj_text_fit_t(fb, r.x + 28, r.y + (r.height - AJ_PX_SMALL) / 2 - 6, r.width - 70, AJ_PX_SMALL, msg, true, 15, 0);
}
