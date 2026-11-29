/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 漫画 / 图片书阅读，见 ajie_reader_comic.h。
 * 每页先按 1.25 倍屏幕大小解一次（JPEG 解码时就降采样），在这张图上找白边，再面积平均缩到屏幕；
 * 放大块回到原图按区域重新解码，清晰度来自原图而不是屏幕图。
 * AJie comic / picture-book reading; see ajie_reader_comic.h. Each page is decoded once at 1.25x the screen (JPEG
 * downsamples while decoding), borders are found on that picture, then it is area-averaged to the screen; zoom tiles
 * decode the source region again, so their detail comes from the original rather than the screen picture.
 */
#include "ajie_reader_comic.h"
#include "display.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_reader_more.h"
#include "ajie_ui.h"
#include "book_comic.h"
#include "book_image.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ui_kit.h"

#define PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
static const char* TAG = "comicview";

typedef struct {
    int page;                 ///< -1 空 / -1 empty
    uint8_t* px;              ///< 屏幕大小的灰度图 / Screen-sized gray picture
    uint16_t w, h;
    unsigned sw, sh;          ///< 原图尺寸 / Source size
    unsigned cx, cy, cw, ch;  ///< 原图里的内容框 / Content box in the source
    const char* err;          ///< 失败原因 / Failure reason
} cm_page_t;

static bool s_open;
static size_t s_page;
static cm_page_t s_cur = {.page = -1}, s_nxt = {.page = -1};
static bool s_zoom;
static int s_tile;            // 0..8，按阅读顺序 / 0..8 in reading order
static uint8_t* s_tile_px;
static uint16_t s_tile_w, s_tile_h;
static char s_err[96];

static void page_free(cm_page_t* p) { free(p->px); *p = (cm_page_t){.page = -1}; }
static void tile_free(void) { free(s_tile_px); s_tile_px = NULL; s_tile_w = s_tile_h = 0; }

/* ---- 图像步骤 / Image steps ---- */
EpdRect aj_cm_content_box(const uint8_t* px, int w, int h) {
    EpdRect all = {0, 0, w, h};
    if (!px || w < 16 || h < 16) return all;
    // 一行/一列里“墨”（< 200）不超过 0.5% 就算空白。/ A row/column is blank with at most 0.5% ink (< 200).
    const int tol_r = w / 200 + 1, tol_c = h / 200 + 1;
    int top = 0, bottom = h - 1, left = 0, right = w - 1;
    for (; top < h * 3 / 10; ++top) {
        int ink = 0;
        for (int x = 0; x < w; ++x) ink += px[(size_t)top * w + x] < 200;
        if (ink > tol_r) break;
    }
    for (; bottom > h * 7 / 10; --bottom) {
        int ink = 0;
        for (int x = 0; x < w; ++x) ink += px[(size_t)bottom * w + x] < 200;
        if (ink > tol_r) break;
    }
    for (; left < w * 3 / 10; ++left) {
        int ink = 0;
        for (int y = top; y <= bottom; ++y) ink += px[(size_t)y * w + left] < 200;
        if (ink > tol_c) break;
    }
    for (; right > w * 7 / 10; --right) {
        int ink = 0;
        for (int y = top; y <= bottom; ++y) ink += px[(size_t)y * w + right] < 200;
        if (ink > tol_c) break;
    }
    // 留 1% 余边；内容太少（不到一半面积）就不裁。/ Keep a 1% margin; too little content (under half the area) means no crop.
    const int mx = w / 100, my = h / 100;
    left = left > mx ? left - mx : 0;
    top = top > my ? top - my : 0;
    right = right + mx < w ? right + mx : w - 1;
    bottom = bottom + my < h ? bottom + my : h - 1;
    EpdRect box = {left, top, right - left + 1, bottom - top + 1};
    if ((int64_t)box.width * box.height * 2 < (int64_t)w * h) return all;
    return box;
}
void aj_cm_resample(const uint8_t* src, int sw, EpdRect box, uint8_t* dst, int dw, int dh) {
    for (int y = 0; y < dh; ++y) {
        int y0 = box.y + (int)((int64_t)y * box.height / dh), y1 = box.y + (int)((int64_t)(y + 1) * box.height / dh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; ++x) {
            int x0 = box.x + (int)((int64_t)x * box.width / dw), x1 = box.x + (int)((int64_t)(x + 1) * box.width / dw);
            if (x1 <= x0) x1 = x0 + 1;
            uint32_t sum = 0, n = 0;
            for (int yy = y0; yy < y1; ++yy) {
                const uint8_t* row = src + (size_t)yy * sw;
                for (int xx = x0; xx < x1; ++xx) sum += row[xx];
                n += (uint32_t)(x1 - x0);
            }
            dst[(size_t)y * dw + x] = (uint8_t)(sum / n);
        }
    }
}
void aj_cm_blit_dither(uint8_t* fb, EpdRect area, const uint8_t* px, int w, int h) {
    if (!fb || !px || w <= 0 || h <= 0) return;
    int16_t* err = heap_caps_calloc((size_t)(w + 2) * 2, sizeof(int16_t), PSRAM);
    if (!err) return;
    int16_t *cur = err + 1, *nxt = err + (w + 2) + 1;
    const int x0 = area.x + (area.width - w) / 2, y0 = area.y + (area.height - h) / 2;
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = px + (size_t)y * w;
        for (int x = 0; x < w; ++x) {
            int v = aj_img_map(row[x]) + cur[x];
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            int q = (v * 15 + 127) / 255;
            int e = v - q * 17;
            cur[x + 1] += (int16_t)(e * 7 / 16);
            nxt[x - 1] += (int16_t)(e * 3 / 16);
            nxt[x] += (int16_t)(e * 5 / 16);
            nxt[x + 1] += (int16_t)(e / 16);
            if (q < 15) epd_draw_pixel(x0 + x, y0 + y, (uint8_t)(q << 4), fb);
        }
        int16_t* t = cur; cur = nxt; nxt = t;
        memset(nxt - 1, 0, sizeof(int16_t) * (size_t)(w + 2));
    }
    free(err);
}

/* ---- 解码 / Decoding ---- */
static const char* bytes_error(esp_err_t err) {
    return err == ESP_ERR_NOT_SUPPORTED ? "本页不是 JPEG 图片，暂不支持" : err == ESP_ERR_NO_MEM ? "内存不足，请返回后重试" :
           err == ESP_ERR_INVALID_SIZE ? "图片太大（单页限 8 MB）" : "图片读取失败，请检查文件";
}
static bool decode_page(size_t i, cm_page_t* out) {
    page_free(out);
    out->page = (int)i;
    int64_t t0 = esp_timer_get_time();
    (void)t0;
    uint8_t* data = NULL;
    size_t len = 0;
    esp_err_t err = book_comic_page_bytes(i, &data, &len);
    if (err != ESP_OK) { out->err = bytes_error(err); return false; }
    unsigned sw = 0, sh = 0;
    uint8_t* a = NULL;
    uint16_t aw = 0, ah = 0;
    if (!book_image_size(data, len, &sw, &sh) ||
        !book_image_decode_region(data, len, 0, 0, 0, 0, AJ_W * 5 / 4, AJ_H * 5 / 4, &a, &aw, &ah)) {
        free(data);
        out->err = "图片损坏或格式暂不支持";
        return false;
    }
    free(data);
    EpdRect box = aj_more_comic_crop() ? aj_cm_content_box(a, aw, ah) : (EpdRect){0, 0, aw, ah};
    // 内容框等比放进屏幕。/ Fit the content box into the screen.
    int pw = AJ_W, ph = (int)((int64_t)box.height * AJ_W / box.width);
    if (ph > AJ_H) { ph = AJ_H; pw = (int)((int64_t)box.width * AJ_H / box.height); }
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    out->px = heap_caps_malloc((size_t)pw * ph, PSRAM);
    if (!out->px) { free(a); out->err = "内存不足，请返回后重试"; return false; }
    aj_cm_resample(a, aw, box, out->px, pw, ph);
    free(a);
    out->w = (uint16_t)pw; out->h = (uint16_t)ph;
    out->sw = sw; out->sh = sh;
    out->cx = (unsigned)((uint64_t)box.x * sw / aw); out->cy = (unsigned)((uint64_t)box.y * sh / ah);
    out->cw = (unsigned)((uint64_t)box.width * sw / aw); out->ch = (unsigned)((uint64_t)box.height * sh / ah);
    if (!out->cw || out->cx + out->cw > sw) { out->cx = 0; out->cw = sw; }
    if (!out->ch || out->cy + out->ch > sh) { out->cy = 0; out->ch = sh; }
    ESP_LOGI(TAG, "page %u src=%ux%u box=%d,%d %dx%d screen=%dx%d %lld ms", (unsigned)i, sw, sh, box.x, box.y, box.width,
             box.height, pw, ph, (long long)((esp_timer_get_time() - t0) / 1000));
    return true;
}
// 第 t 块（阅读顺序）在原图里的区域：半页大小，3×3 位置相邻重叠一半。/ Tile t's source region: half a page at 3x3
// positions overlapping by half.
static void tile_region(int t, unsigned* x, unsigned* y, unsigned* w, unsigned* h) {
    int row = t / 3, col = t % 3;
    if (aj_more_comic_rtl()) col = 2 - col;
    *w = s_cur.cw / 2; *h = s_cur.ch / 2;
    *x = s_cur.cx + (unsigned)col * s_cur.cw / 4;
    *y = s_cur.cy + (unsigned)row * s_cur.ch / 4;
}
static bool decode_tile(void) {
    tile_free();
    if (s_cur.page < 0 || !s_cur.px) return false;
    uint8_t* data = NULL;
    size_t len = 0;
    if (book_comic_page_bytes((size_t)s_cur.page, &data, &len) != ESP_OK) return false;
    unsigned x, y, w, h;
    tile_region(s_tile, &x, &y, &w, &h);
    bool ok = book_image_decode_region(data, len, x, y, w, h, AJ_W, AJ_H, &s_tile_px, &s_tile_w, &s_tile_h);
    free(data);
    return ok;
}

/* ---- 公开接口 / Public API ---- */
bool aj_cm_open(const char* path, size_t start) {
    aj_cm_close();
    s_err[0] = 0;
    if (book_comic_open(path) != ESP_OK) { snprintf(s_err, sizeof(s_err), "%s", book_comic_error()); return false; }
    s_open = true;
    s_page = start < book_comic_pages() ? start : 0;
    decode_page(s_page, &s_cur);
    return true;
}
void aj_cm_close(void) {
    page_free(&s_cur); page_free(&s_nxt); tile_free();
    s_zoom = false; s_tile = 0;
    if (s_open) book_comic_close();
    s_open = false;
}
bool aj_cm_active(void) { return s_open; }
const char* aj_cm_error(void) { return s_err; }
size_t aj_cm_page(void) { return s_page; }
size_t aj_cm_pages(void) { return s_open ? book_comic_pages() : 0; }
int aj_cm_pct(void) {
    size_t n = aj_cm_pages();
    return n ? (s_page + 1 >= n ? 100 : (int)(s_page * 100 / n)) : 0;
}
bool aj_cm_rtl(void) { return aj_more_comic_rtl(); }
bool aj_cm_zoomed(void) { return s_zoom; }

void aj_cm_draw(uint8_t* fb) {
    ui_clear_page(fb);
    const EpdRect screen = {0, 0, AJ_W, AJ_H};
    if (s_zoom && s_tile_px) {
        display_note_image_page(1000);
        aj_cm_blit_dither(fb, screen, s_tile_px, s_tile_w, s_tile_h);
        // 右上角 3×3 小图标出当前块。/ A 3x3 map at the top right marks the current tile.
        EpdRect m = {AJ_W - 16 - 66, 16, 66, 90};
        aj_fill(fb, m, AJ_WHITE);
        aj_fill(fb, (EpdRect){m.x, m.y, m.width, 2}, AJ_INK);
        aj_fill(fb, (EpdRect){m.x, m.y + m.height - 2, m.width, 2}, AJ_INK);
        aj_fill(fb, (EpdRect){m.x, m.y, 2, m.height}, AJ_INK);
        aj_fill(fb, (EpdRect){m.x + m.width - 2, m.y, 2, m.height}, AJ_INK);
        int row = s_tile / 3, col = s_tile % 3;
        if (aj_more_comic_rtl()) col = 2 - col;
        aj_fill(fb, (EpdRect){m.x + 6 + col * 14, m.y + 6 + row * 20, 26, 38}, AJ_INK);
        return;
    }
    if (s_cur.px) { display_note_image_page(1000); aj_cm_blit_dither(fb, screen, s_cur.px, s_cur.w, s_cur.h); return; }
    char line[48];
    snprintf(line, sizeof(line), "第 %u 页", (unsigned)s_page + 1);
    aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 60, AJ_PX_H2, line, true, AJ_T_INK, 15);
    aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 + 10, AJ_PX_SMALL, s_cur.err ? s_cur.err : "图片不可用", false, AJ_T_INK, 15);
}
static bool show_page(size_t page) {
    tile_free();
    s_zoom = false;
    s_tile = 0;
    if (s_nxt.page == (int)page) {
        // 预解码过：直接换上。/ Predecoded: swap it in.
        page_free(&s_cur);
        s_cur = s_nxt;
        s_nxt = (cm_page_t){.page = -1};
    } else decode_page(page, &s_cur);
    s_page = page;
    return s_cur.px != NULL;
}
int aj_cm_step(int dir) {
    if (!s_open) return 0;
    if (s_zoom) {
        int t = s_tile + dir;
        if (t >= 0 && t < 9) { s_tile = t; return decode_tile() ? 1 : -1; }
        // 走出最后一块进下一页（出放大），走回第一块之前进上一页。/ Past the last tile goes to the next page (zoom off).
    }
    if (dir > 0 && s_page + 1 >= book_comic_pages()) return 0;
    if (dir < 0 && s_page == 0) { if (s_zoom) { s_zoom = false; tile_free(); return 1; } return 0; }
    return show_page(s_page + (dir > 0 ? 1 : (size_t)-1)) ? 1 : -1;
}
bool aj_cm_goto(size_t page) {
    if (!s_open || page >= book_comic_pages()) return false;
    show_page(page);
    return true;
}
bool aj_cm_zoom_toggle(void) {
    if (s_zoom) { s_zoom = false; tile_free(); return false; }
    if (!s_cur.px) return false;
    s_zoom = true;
    s_tile = 0;
    if (!decode_tile()) { s_zoom = false; return false; }
    return true;
}
bool aj_cm_idle(void) {
    if (!s_open || s_zoom || s_page + 1 >= book_comic_pages() || s_nxt.page == (int)s_page + 1) return false;
    decode_page(s_page + 1, &s_nxt);
    return true;
}
void aj_cm_reload(void) {
    page_free(&s_nxt);
    tile_free();
    s_zoom = false;
    if (s_open) decode_page(s_page, &s_cur);
}

/* ---- 菜单 / Menu ---- */
#define CM_ROW_H 92
#define CM_CARD ((EpdRect){24, 170, AJ_W - 48, 150 + AJ_CM_M_COUNT * CM_ROW_H + 24})
static EpdRect menu_row(int i) {
    EpdRect c = CM_CARD;
    return (EpdRect){c.x + 32, c.y + 150 + i * CM_ROW_H, c.width - 64 - (aj_style() == 0 ? 6 : 0), CM_ROW_H - 14};
}
void aj_cm_draw_menu(uint8_t* fb, const char* title) {
    EpdRect c = CM_CARD;
    aj_card(fb, c);
    aj_text_fit_t(fb, c.x + 32, c.y + 30, c.width - 64, AJ_PX_H2, title && title[0] ? title : "图片书", true, AJ_T_INK, 15);
    char line[64];
    snprintf(line, sizeof(line), "第 %u / %u 页 · %s", (unsigned)s_page + 1, (unsigned)aj_cm_pages(),
             book_comic_kind() == BOOK_COMIC_PDF ? "PDF" : book_comic_kind() == BOOK_COMIC_CBZ ? "CBZ" : "图片目录");
    aj_text_t(fb, c.x + 32, c.y + 92, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    const char* labels[AJ_CM_M_COUNT] = {
        aj_more_comic_rtl() ? "阅读方向：右→左（日漫）" : "阅读方向：左→右",
        aj_more_comic_crop() ? "自动裁白边：开" : "自动裁白边：关",
        "后退 10 页", "前进 10 页", "锁定触摸（长按中键解锁）", "回书架", "继续阅读",
    };
    for (int i = 0; i < AJ_CM_M_COUNT; ++i) aj_button(fb, menu_row(i), labels[i], i == AJ_CM_M_CLOSE);
}
int aj_cm_menu_hit(int x, int y) {
    for (int i = 0; i < AJ_CM_M_COUNT; ++i) {
        EpdRect r = menu_row(i);
        if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) return i;
    }
    EpdRect c = CM_CARD;
    return x >= c.x && x < c.x + c.width && y >= c.y && y < c.y + c.height ? -1 : -2;
}
