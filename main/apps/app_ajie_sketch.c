/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 画板：手指在电容屏上画黑白涂鸦。笔迹用跟随 DU 波形（E0470_FOLLOW_WAVEFORM）只刷新笔划经过的小块，
 * 画布是一张 1 位图（PSRAM，约 72 KB），另有一张撤销快照。三档笔粗、橡皮、撤销一笔、清空。
 * “存图”把画布写成 8 位灰度 PNG（固定霍夫曼 + 行程匹配压缩）到 /sdcard/pictures，相册里就能看；
 * 离页时画布原样存到用户目录的 sketch.bin，下次进来接着画。
 *
 * AJie sketch pad: finger-draw black-and-white doodles on the capacitive screen. Strokes are pushed with
 * the follow DU waveform (E0470_FOLLOW_WAVEFORM) over the small box they touched only. The canvas is a
 * 1-bit bitmap in PSRAM (~72 KB) plus one undo snapshot. Three pen widths, eraser, undo-one-stroke, clear.
 * "Save" writes the canvas as an 8-bit gray PNG (fixed Huffman + run matching) to /sdcard/pictures so the
 * album shows it; leaving the page stores the raw canvas as sketch.bin in the user folder to resume later.
 *
 * 冻结：按下在画布里才起笔，抬手结束一笔；render 只画图并记命中区；画布外的点按才是按钮。
 * Frozen: A stroke starts only on a press inside the canvas and ends on lift; render paints and records
 * hit areas only; taps outside the canvas are buttons.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ajie_ui.h"
#include "ajie_userdata.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_heap_caps.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#ifndef AJ_SKETCH_PIC_DIR
#define AJ_SKETCH_PIC_DIR "/sdcard/pictures"
#endif

#define CV_X 24
#define CV_Y (AJ_BODY_TOP + 8)
#define CV_W 636
#define CV_H 896
#define CV_STRIDE ((CV_W + 7) / 8)
#define CV_BYTES (CV_STRIDE * CV_H)
#define BAR_Y (CV_Y + CV_H + 18)
#define BAR_H 84
#define NBTN 5
#define PUSH_MS 30

enum { B_PEN, B_ERASE, B_UNDO, B_CLEAR, B_SAVE };
static const int k_pen_r[3] = { 2, 4, 8 };
static const char* const k_pen_name[3] = { "细笔", "中笔", "粗笔" };
#define ERASER_R 18

static uint8_t *s_cv, *s_undo;  // 1 = 黑 / 1 = black
static bool s_undo_ok, s_dirty_file, s_eraser, s_stroke, s_loaded;
static int s_pen = 1, s_lx, s_ly;
static int s_dx0, s_dy0, s_dx1, s_dy1;  // 待推的脏区（画布坐标，含）/ Pending dirty box (canvas coords, inclusive)
static int64_t s_push_ms;
static EpdRect s_area, s_btn[NBTN];
static const char* s_note;
static char s_note_buf[48];

/* ---- 画布 / Canvas ---- */

static inline bool cv_get(int x, int y) { return s_cv[y * CV_STRIDE + (x >> 3)] & (0x80 >> (x & 7)); }

static void dirty_add(int x0, int y0, int x1, int y1) {
    if (s_dx0 > s_dx1) { s_dx0 = x0; s_dy0 = y0; s_dx1 = x1; s_dy1 = y1; return; }
    if (x0 < s_dx0) s_dx0 = x0;
    if (y0 < s_dy0) s_dy0 = y0;
    if (x1 > s_dx1) s_dx1 = x1;
    if (y1 > s_dy1) s_dy1 = y1;
}

// 方形笔头盖一下：位图与帧缓冲同时改。/ Stamp a square nib: bitmap and framebuffer together.
static void stamp(uint8_t* fb, int cx, int cy, int r, bool ink) {
    int x0 = cx - r, y0 = cy - r, x1 = cx + r, y1 = cy + r;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= CV_W) x1 = CV_W - 1;
    if (y1 >= CV_H) y1 = CV_H - 1;
    if (x0 > x1 || y0 > y1) return;
    for (int y = y0; y <= y1; y++) {
        uint8_t* row = s_cv + y * CV_STRIDE;
        for (int x = x0; x <= x1; x++) {
            if (ink) row[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
            else row[x >> 3] &= (uint8_t)~(0x80 >> (x & 7));
        }
    }
    aj_fill(fb, (EpdRect){ CV_X + x0, CV_Y + y0, x1 - x0 + 1, y1 - y0 + 1 }, ink ? AJ_INK : AJ_WHITE);
    dirty_add(x0, y0, x1, y1);
}

static void line_to(uint8_t* fb, int x0, int y0, int x1, int y1) {
    const int r = s_eraser ? ERASER_R : k_pen_r[s_pen];
    const int dx = abs(x1 - x0), dy = abs(y1 - y0), n = dx > dy ? dx : dy;
    const int step = r > 1 ? r : 1;
    const int k = n / step + 1;
    for (int i = 0; i <= k; i++) stamp(fb, x0 + (x1 - x0) * i / k, y0 + (y1 - y0) * i / k, r, !s_eraser);
}

static void draw_canvas(uint8_t* fb) {
    aj_round_stroke(fb, (EpdRect){ CV_X - 3, CV_Y - 3, CV_W + 6, CV_H + 6 }, 0, 3, AJ_INK);
    if (!s_cv) return;
    // 按行找连续黑段，一段一次 aj_fill。/ Fill each horizontal run of black once.
    for (int y = 0; y < CV_H; y++) {
        const uint8_t* row = s_cv + y * CV_STRIDE;
        int x = 0;
        while (x < CV_W) {
            if (!row[x >> 3] && !(x & 7)) { x += 8; continue; }
            if (!cv_get(x, y)) { x++; continue; }
            int e = x;
            while (e < CV_W && cv_get(e, y)) e++;
            aj_fill(fb, (EpdRect){ CV_X + x, CV_Y + y, e - x, 1 }, AJ_INK);
            x = e;
        }
    }
}

/* ---- 存取 / Storage ---- */

static void file_path(char* out, size_t n) { ajie_user_path(out, n, "sketch.bin"); }

static void cv_load(void) {
    char p[96];
    file_path(p, sizeof(p));
    FILE* f = fopen(p, "rb");
    if (!f) return;
    if (fread(s_cv, 1, CV_BYTES, f) != CV_BYTES) memset(s_cv, 0, CV_BYTES);
    fclose(f);
}

static void cv_store(void) {
    char p[96];
    file_path(p, sizeof(p));
    FILE* f = fopen(p, "wb");
    if (!f) return;
    if (fwrite(s_cv, 1, CV_BYTES, f) == CV_BYTES) s_dirty_file = false;
    fclose(f);
}

/* ---- PNG：8 位灰度，固定霍夫曼 deflate，只找距离 1（同一行）和距离一行（上一行）的重复 ----
 * PNG: 8-bit gray, fixed-Huffman deflate, matching only distance 1 (same row) and one row back. */

#define PNG_ROW (CV_W + 1)
#define PNG_RAW ((uint32_t)PNG_ROW * CV_H)
#define PNG_CHUNK 4096

typedef struct {
    FILE* f;
    uint8_t* buf;
    int n;
    uint32_t bits;
    int nbits;
    bool err;
} png_w_t;

static uint32_t crc32_upd(uint32_t c, const uint8_t* p, size_t n) {
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

static void put_be32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static void png_chunk(png_w_t* w, const char* tag, const uint8_t* data, uint32_t n) {
    uint8_t h[8];
    put_be32(h, n);
    memcpy(h + 4, tag, 4);
    uint32_t crc = crc32_upd(0, h + 4, 4);
    if (n) crc = crc32_upd(crc, data, n);
    uint8_t c[4];
    put_be32(c, crc);
    if (fwrite(h, 1, 8, w->f) != 8 || (n && fwrite(data, 1, n, w->f) != n) || fwrite(c, 1, 4, w->f) != 4) w->err = true;
}

static void put_byte(png_w_t* w, uint8_t b) {
    w->buf[w->n++] = b;
    if (w->n == PNG_CHUNK) { png_chunk(w, "IDAT", w->buf, PNG_CHUNK); w->n = 0; }
}

// deflate 按 LSB 先出位。/ Deflate emits bits LSB first.
static void put_bits(png_w_t* w, uint32_t v, int n) {
    w->bits |= v << w->nbits;
    w->nbits += n;
    while (w->nbits >= 8) { put_byte(w, (uint8_t)w->bits); w->bits >>= 8; w->nbits -= 8; }
}

// 霍夫曼码要 MSB 先出，先反转。/ Huffman codes go MSB first, so reverse them.
static void put_code(png_w_t* w, uint32_t code, int n) {
    uint32_t r = 0;
    for (int i = 0; i < n; i++) r |= ((code >> i) & 1) << (n - 1 - i);
    put_bits(w, r, n);
}

static void put_sym(png_w_t* w, int s) {
    if (s < 144) put_code(w, 0x30 + s, 8);
    else if (s < 256) put_code(w, 0x190 + s - 144, 9);
    else if (s < 280) put_code(w, s - 256, 7);
    else put_code(w, 0xC0 + s - 280, 8);
}

static const uint16_t k_lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t k_lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t k_dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t k_dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static void put_match(png_w_t* w, int len, int dist) {
    int i = 28;
    while (k_lbase[i] > len) i--;
    put_sym(w, 257 + i);
    if (k_lext[i]) put_bits(w, (uint32_t)(len - k_lbase[i]), k_lext[i]);
    int d = 29;
    while (k_dbase[d] > dist) d--;
    put_code(w, (uint32_t)d, 5);
    if (k_dext[d]) put_bits(w, (uint32_t)(dist - k_dbase[d]), k_dext[d]);
}

// 原始流第 i 字节：每行先一个过滤字节 0，再是像素（黑 0、白 255）。/ Raw byte i: filter 0 per row, then pixels.
static uint8_t raw_at(uint32_t i) {
    const uint32_t y = i / PNG_ROW, x = i % PNG_ROW;
    if (!x) return 0;
    return cv_get((int)x - 1, (int)y) ? 0 : 255;
}

static int match_len(uint32_t i, uint32_t dist) {
    if (i < dist) return 0;
    int n = 0;
    while (n < 258 && i + (uint32_t)n < PNG_RAW && raw_at(i + (uint32_t)n) == raw_at(i + (uint32_t)n - dist)) n++;
    return n;
}

static bool png_save(const char* path) {
    png_w_t w = { .f = fopen(path, "wb") };
    if (!w.f) return false;
    w.buf = heap_caps_malloc(PNG_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!w.buf) { fclose(w.f); return false; }
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    if (fwrite(sig, 1, 8, w.f) != 8) w.err = true;
    uint8_t ihdr[13] = { 0 };
    put_be32(ihdr, CV_W);
    put_be32(ihdr + 4, CV_H);
    ihdr[8] = 8;  // 位深 8，灰度，无隔行 / 8-bit, grayscale, no interlace
    png_chunk(&w, "IHDR", ihdr, 13);
    put_byte(&w, 0x78);
    put_byte(&w, 0x01);
    put_bits(&w, 1, 1);  // BFINAL
    put_bits(&w, 1, 2);  // BTYPE = 01 固定霍夫曼 / fixed Huffman
    uint32_t a = 1, b = 0;
    for (uint32_t i = 0; i < PNG_RAW && !w.err;) {
        const int l1 = match_len(i, 1), l2 = match_len(i, PNG_ROW);
        const int len = l1 >= l2 ? l1 : l2;
        const int n = len >= 3 ? len : 1;
        if (len >= 3) put_match(&w, len, l1 >= l2 ? 1 : PNG_ROW);
        else put_sym(&w, raw_at(i));
        for (int k = 0; k < n; k++) {
            a = (a + raw_at(i + (uint32_t)k)) % 65521u;
            b = (b + a) % 65521u;
        }
        i += (uint32_t)n;
    }
    put_sym(&w, 256);
    if (w.nbits) put_bits(&w, 0, 8 - w.nbits);
    const uint32_t adler = (b << 16) | a;
    for (int s = 24; s >= 0; s -= 8) put_byte(&w, (uint8_t)(adler >> s));
    if (w.n) png_chunk(&w, "IDAT", w.buf, (uint32_t)w.n);
    png_chunk(&w, "IEND", NULL, 0);
    free(w.buf);
    const bool ok = !w.err && fclose(w.f) == 0;
    if (!ok) remove(path);
    return ok;
}

static void save_png(void) {
    mkdir(AJ_SKETCH_PIC_DIR, 0775);
    char path[200];
    for (int k = 1; k < 1000; k++) {
        snprintf(path, sizeof(path), AJ_SKETCH_PIC_DIR "/sketch-%03d.png", k);
        struct stat st;
        if (stat(path, &st) == 0) continue;
        if (png_save(path)) {
            snprintf(s_note_buf, sizeof(s_note_buf), "已存到相册 sketch-%03d", k);
            s_note = s_note_buf;
        } else s_note = "存图失败：检查 TF 卡";
        return;
    }
    s_note = "图片太多了";
}

/* ---- 绘制 / Drawing ---- */

static void sk_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "画板", true, NULL);
    draw_canvas(fb);
    const int gap = 10, w = (AJ_W - 2 * AJ_MARGIN - (NBTN - 1) * gap) / NBTN;
    static const char* const k_lbl[NBTN] = { NULL, "橡皮", "撤销", "清空", "存图" };
    for (int i = 0; i < NBTN; i++) {
        s_btn[i] = (EpdRect){ AJ_MARGIN + i * (w + gap), BAR_Y, w, BAR_H };
        const char* l = i == B_PEN ? k_pen_name[s_pen] : k_lbl[i];
        const bool on = (i == B_PEN && !s_eraser) || (i == B_ERASE && s_eraser);
        aj_button(fb, s_btn[i], l, on);
    }
    if (s_note) {
        // 提示条放在画布顶上，不挡工具栏。/ The note sits at the top of the canvas, clear of the toolbar.
        const EpdRect r = { CV_X + 20, CV_Y + 20, CV_W - 40, 80 };
        aj_card_dark(fb, r);
        aj_text_fit_t(fb, r.x + 24, r.y + (r.height - 6 - AJ_PX_SMALL) / 2 - 3, r.width - 60, AJ_PX_SMALL, s_note, true, 15, 0);
    }
}

/* ---- 操作 / Actions ---- */

static bool in_canvas(int x, int y) { return x >= CV_X && x < CV_X + CV_W && y >= CV_Y && y < CV_Y + CV_H; }

static app_redraw_t flush(app_ctx_t* ctx) {
    if (s_dx0 > s_dx1) return APP_REDRAW_NONE;
    s_area = (EpdRect){ CV_X + s_dx0, CV_Y + s_dy0, s_dx1 - s_dx0 + 1, s_dy1 - s_dy0 + 1 };
    s_dx0 = 1;
    s_dx1 = 0;
    s_push_ms = ctx->now_ms;
    return APP_REDRAW_AREA;
}

static app_redraw_t sk_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (!s_cv) {
        if (ev->type == UI_GESTURE_TAP && ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    if (ev->type == UI_GESTURE_PRESS) {
        if (!in_canvas(ev->x0, ev->y0)) return APP_REDRAW_NONE;
        memcpy(s_undo, s_cv, CV_BYTES);
        s_undo_ok = true;
        s_stroke = true;
        s_dirty_file = true;
        s_lx = ev->x0 - CV_X;
        s_ly = ev->y0 - CV_Y;
        const bool had_note = s_note != NULL;
        s_note = NULL;
        line_to(ctx->fb, s_lx, s_ly, s_lx, s_ly);
        if (had_note) return APP_REDRAW_PAGE;
        return flush(ctx);
    }
    // 一笔里的抬手（点按、滑动、取消）只收笔。/ Lift events during a stroke only end it.
    if (s_stroke) {
        if (ev->type == UI_GESTURE_LONG_PRESS) return APP_REDRAW_NONE;  // 按住不动不算收笔 / Holding still is not a lift
        s_stroke = false;
        return flush(ctx);
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    const bool had_note = s_note != NULL;
    s_note = NULL;
    for (int i = 0; i < NBTN; i++) {
        if (!ui_rect_hit(s_btn[i], x, y)) continue;
        switch (i) {
        case B_PEN:
            if (!s_eraser) s_pen = (s_pen + 1) % 3;
            s_eraser = false;
            return APP_REDRAW_PAGE;
        case B_ERASE: s_eraser = !s_eraser; return APP_REDRAW_PAGE;
        case B_UNDO:
            if (!s_undo_ok) { s_note = "没有可撤销的"; return APP_REDRAW_PAGE; }
            memcpy(s_cv, s_undo, CV_BYTES);
            s_undo_ok = false;
            s_dirty_file = true;
            return APP_REDRAW_PAGE;
        case B_CLEAR:
            memcpy(s_undo, s_cv, CV_BYTES);
            s_undo_ok = true;
            memset(s_cv, 0, CV_BYTES);
            s_dirty_file = true;
            return APP_REDRAW_FULL;
        case B_SAVE: save_png(); return APP_REDRAW_PAGE;
        }
    }
    return had_note ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
}

// 手指按着时每轮跟一次，满 PUSH_MS 推一次脏区。/ Follow the finger each tick; push the dirty box every PUSH_MS.
static app_redraw_t sk_tick(app_ctx_t* ctx) {
    if (!s_stroke) return APP_REDRAW_NONE;
    if (!ctx->touch || !ctx->touch->touched) {
        s_stroke = false;
        return flush(ctx);
    }
    int x = (int)ctx->touch->x - CV_X, y = (int)ctx->touch->y - CV_Y;
    if (x < -40 || y < -40 || x > CV_W + 40 || y > CV_H + 40) return flush(ctx);
    if (abs(x - s_lx) + abs(y - s_ly) >= 2) {
        line_to(ctx->fb, s_lx, s_ly, x, y);
        s_lx = x;
        s_ly = y;
    }
    if (ctx->now_ms - s_push_ms < PUSH_MS) return APP_REDRAW_NONE;
    return flush(ctx);
}

static EpdRect sk_area(app_ctx_t* ctx) { (void)ctx; return s_area; }

static bool sk_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_FOLLOW_WAVEFORM, MODE_DU, s_area));
    return true;
}

static void sk_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_stroke = false;
    s_note = NULL;
    s_dx0 = 1;
    s_dx1 = 0;
    if (!s_cv) {
        s_cv = heap_caps_calloc(1, CV_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_undo = heap_caps_calloc(1, CV_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_cv || !s_undo) {
            free(s_cv);
            free(s_undo);
            s_cv = s_undo = NULL;
            s_note = "内存不足";
            return;
        }
    }
    if (!s_loaded) {
        s_loaded = true;
        cv_load();
    }
}

static void sk_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    s_stroke = false;
    if (s_cv && s_dirty_file) cv_store();
}

const app_desc_t app_ajie_sketch = {
    .title = "画板 Sketch",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = false,
    .on_enter = sk_enter,
    .on_exit = sk_exit,
    .render = sk_render,
    .present = sk_present,
    .on_gesture = sk_gesture,
    .on_tick = sk_tick,
    .area_hint = sk_area,
};
