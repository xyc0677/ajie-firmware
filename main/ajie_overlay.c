/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 透明图片屏保（说明见 ajie_overlay.h）。
 * PNG：8 位、非隔行，灰度 / 灰度+Alpha / 调色板(+tRNS) / RGB(+tRNS) / RGBA。IDAT 一块块喂给解压器（设备上是 ROM 里的
 * tinfl，主机测试用 zlib），一行解完就还原滤波、按“面积平均”缩到目标大小，缩好一行立刻与帧缓冲里的底图按 alpha 混合：
 *   out = bg × (1 − A) + G，G 是预乘灰度的平均、A 是 alpha 的平均（所以半透明边缘不会发黑发白）。
 * 混合结果用自带的 Bayer 4×4 有序抖动落到 16 级（不走 aj_blit_gray：它带灰阶曲线会改掉底图）；底图本来就在 16 级上，A=0 的像素抖动后不变。
 * JPG 没有 alpha：把白色当透明（out = bg × 灰度 / 255），适合白底的线稿和签名。
 *
 * AJie transparent-picture saver (see ajie_overlay.h). PNG: 8-bit, non-interlaced, gray / gray+alpha / palette
 * (+tRNS) / RGB (+tRNS) / RGBA. IDAT is fed piece by piece into the inflater (the ROM tinfl on the device, zlib in
 * the host test); every finished row is unfiltered, area-averaged to the target size and blended with the frame
 * buffer at once: out = bg*(1-A) + G, where G is the mean of the premultiplied gray and A the mean alpha (so soft
 * edges do not go dark or light). An own Bayer 4x4 ordered dither lands the result on 16 levels (not aj_blit_gray: its
 * gray curve would alter the backdrop); the backdrop is already on those levels, so pixels with A=0 come out unchanged. A JPG has no alpha: white counts as transparent
 * (out = bg * gray / 255), good for line art and signatures on white.
 */
#include "ajie_overlay.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "book_image.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"

#if defined(ESP_PLATFORM)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "miniz.h"
#else
#include <zlib.h>
#endif

static const char* TAG = "ajie_overlay";

// 大图解码/混合每隔若干行让出一次 CPU，避免长时间占住主任务让看门狗/其它任务饿死（主机测试里是空操作）。
// Large decodes/blends yield every few rows so the watchdog and other tasks are not starved (a no-op in host tests).
#if defined(ESP_PLATFORM)
#define OV_YIELD(row) do { if ((((unsigned)(row)) & 63u) == 63u) vTaskDelay(1); } while (0)
#else
#define OV_YIELD(row) do { (void)(row); } while (0)
#endif

#define PNG_PIXELS_MAX (4u * 1000u * 1000u)   // 解码像素上限（约 16 MB 解压量，锁屏时多花一两秒）/ pixel cap (about 16 MB inflated, a second or two at lock)
#define JPG_FILE_MAX (1536u * 1024u)
#define RIGHT_BOTTOM_PCT 60                   // 右下角：占屏幕宽高的百分比 / bottom-right: share of the screen
#define RIGHT_BOTTOM_MARGIN 24

static void* mem_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

/* ---- 文件夹 / Folder ---- */

static bool is_pic(const char* n) {
    const char* e = strrchr(n, '.');
    return n[0] != '.' && e && (!strcasecmp(e, ".png") || !strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg"));
}

int ajie_overlay_count(void) {
    DIR* d = opendir(AJ_OVERLAY_DIR);
    if (!d) return 0;
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d))) n += is_pic(e->d_name) && e->d_type != DT_DIR;
    closedir(d);
    return n;
}

bool ajie_overlay_pick(char* path, size_t cap) {
    const int n = ajie_overlay_count();
    if (n <= 0) return false;
    int pick;
    if (ajie_prefs_overlay_pick() == 0) pick = (int)(esp_random() % (uint32_t)n);
    else {
        pick = ajie_prefs_overlay_index() % n;
        ajie_prefs_set_overlay_index((pick + 1) % n);
    }
    DIR* d = opendir(AJ_OVERLAY_DIR);
    if (!d) return false;
    bool found = false;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (!is_pic(e->d_name) || e->d_type == DT_DIR) continue;
        if (pick-- == 0) {
            const int len = snprintf(path, cap, "%s/%s", AJ_OVERLAY_DIR, e->d_name);
            found = len > 0 && (size_t)len < cap;
            break;
        }
    }
    closedir(d);
    return found;
}

/* ---- 帧缓冲读取（逻辑坐标，和 epdiy 的 epd_draw_pixel 同一套旋转）/ Frame-buffer read in logical coordinates ---- */

static inline uint8_t fb_get(const uint8_t* fb, int x, int y) {
    if (x < 0 || y < 0 || x >= AJ_W || y >= AJ_H) return 255;
    int px, py;
    switch (epd_get_rotation()) {
        case EPD_ROT_LANDSCAPE: px = x; py = y; break;
        case EPD_ROT_PORTRAIT: px = epd_width() - y - 1; py = x; break;
        case EPD_ROT_INVERTED_LANDSCAPE: px = epd_width() - x - 1; py = epd_height() - y - 1; break;
        default: px = y; py = epd_height() - x - 1; break;  // 倒置竖屏 / inverted portrait
    }
    if (px < 0 || py < 0 || px >= epd_width() || py >= epd_height()) return 255;
    const uint8_t b = fb[(size_t)py * (size_t)(epd_width() / 2) + (size_t)(px >> 1)];
    return (uint8_t)(((px & 1) ? (b >> 4) : (b & 0x0F)) * 17);
}

// 写一个逻辑像素的 16 级灰阶（与 fb_get 同一套旋转）。/ Write one logical 16-level pixel (same rotation as fb_get).
static inline void fb_put(uint8_t* fb, int x, int y, int level) {
    if (x < 0 || y < 0 || x >= AJ_W || y >= AJ_H) return;
    int px, py;
    switch (epd_get_rotation()) {
        case EPD_ROT_LANDSCAPE: px = x; py = y; break;
        case EPD_ROT_PORTRAIT: px = epd_width() - y - 1; py = x; break;
        case EPD_ROT_INVERTED_LANDSCAPE: px = epd_width() - x - 1; py = epd_height() - y - 1; break;
        default: px = y; py = epd_height() - x - 1; break;
    }
    if (px < 0 || py < 0 || px >= epd_width() || py >= epd_height()) return;
    uint8_t* b = &fb[(size_t)py * (size_t)(epd_width() / 2) + (size_t)(px >> 1)];
    if (px & 1) *b = (uint8_t)((*b & 0x0F) | (level << 4));
    else *b = (uint8_t)((*b & 0xF0) | level);
}

// 一行 8 位灰度落到 16 级：Bayer 4×4 有序抖动，没有灰阶曲线。底图本来就在 16 级上（v = 17×级），
// 所以 A=0、G=0 的像素 level = floor(L + t/16) = L，原样不动。不用 aj_blit_gray：它带灰阶曲线，会把底图也改掉。
// One row of 8-bit gray onto 16 levels: Bayer 4x4 ordered dither, no gray curve. The backdrop is already on 16 levels
// (v = 17 x level), so a pixel with A=0, G=0 gives floor(L + t/16) = L and stays put. aj_blit_gray is not used: its gray
// curve would alter the backdrop too.
static void put_row(uint8_t* fb, int x, int y, int w, const uint8_t* row) {
    static const uint8_t k_bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    for (int i = 0; i < w; i++) {
        int level = (row[i] * 15 * 16 + k_bayer[((y & 3) << 2) | ((x + i) & 3)] * 255) / (255 * 16);
        if (level > 15) level = 15;
        fb_put(fb, x + i, y, level);
    }
}

/* ---- 位置 / Placement ---- */

typedef struct {
    int cx, cy, cw, ch;  ///< 源图里取用的窗口 / source window used
    int dw, dh;          ///< 目标大小 / target size
    int px, py;          ///< 目标左上角 / target top-left
} plan_t;

// 只缩小不放大：比盒子大就按比例缩到盒子里，比盒子小保持原大小。铺满时先把源窗口裁成屏幕的宽高比（居中裁）。
// Shrink only, never enlarge: larger than the box shrinks to it, smaller keeps its size. Fill first crops the source
// window to the screen's aspect (centred).
static bool make_plan(int sw, int sh, int pos, plan_t* p) {
    if (sw < 1 || sh < 1) return false;
    int boxw = AJ_W, boxh = AJ_H;
    if (pos == 1) { boxw = AJ_W * RIGHT_BOTTOM_PCT / 100; boxh = AJ_H * RIGHT_BOTTOM_PCT / 100; }
    p->cx = 0; p->cy = 0; p->cw = sw; p->ch = sh;
    if (pos == 2) {
        if ((int64_t)sw * AJ_H > (int64_t)sh * AJ_W) {
            const int cw = (int)((int64_t)sh * AJ_W / AJ_H);
            if (cw >= 1 && cw < sw) { p->cw = cw; p->cx = (sw - cw) / 2; }
        } else {
            const int ch = (int)((int64_t)sw * AJ_H / AJ_W);
            if (ch >= 1 && ch < sh) { p->ch = ch; p->cy = (sh - ch) / 2; }
        }
    }
    p->dw = p->cw; p->dh = p->ch;
    if (p->dw > boxw) { p->dh = (int)((int64_t)p->dh * boxw / p->dw); p->dw = boxw; }
    if (p->dh > boxh) { p->dw = (int)((int64_t)p->dw * boxh / p->dh); p->dh = boxh; }
    if (p->dw < 1 || p->dh < 1) return false;
    if (pos == 1) {
        p->px = AJ_W - RIGHT_BOTTOM_MARGIN - p->dw;
        p->py = AJ_H - RIGHT_BOTTOM_MARGIN - p->dh;
        if (p->px < 0) p->px = 0;
        if (p->py < 0) p->py = 0;
    } else {
        p->px = (AJ_W - p->dw) / 2;
        p->py = (AJ_H - p->dh) / 2;
    }
    return true;
}

/* ---- 解压器：设备用 ROM tinfl，主机用 zlib / Inflater: ROM tinfl on the device, zlib on the host ---- */

typedef bool (*sink_fn)(void* user, const uint8_t* data, size_t n);

#if defined(ESP_PLATFORM)
typedef struct {
    tinfl_decompressor* d;
    uint8_t* dict;
    size_t ofs;
} infl_t;

static bool infl_open(infl_t* z) {
    memset(z, 0, sizeof(*z));
    z->d = heap_caps_calloc(1, sizeof(tinfl_decompressor), MALLOC_CAP_8BIT);
    z->dict = heap_caps_malloc(TINFL_LZ_DICT_SIZE, MALLOC_CAP_8BIT);
    if (!z->d || !z->dict) return false;
    tinfl_init(z->d);
    return true;
}
static void infl_close(infl_t* z) { free(z->d); free(z->dict); }

// 返回 0 = 要更多输入，1 = 流结束，<0 = 出错或被 sink 叫停。/ 0 = needs more input, 1 = stream end, <0 = error or stopped by the sink.
static int infl_push(infl_t* z, const uint8_t* in, size_t n, sink_fn cb, void* user) {
    size_t off = 0;
    for (;;) {
        size_t in_n = n - off, out_n = TINFL_LZ_DICT_SIZE - z->ofs;
        const tinfl_status st = tinfl_decompress(z->d, in + off, &in_n, z->dict, z->dict + z->ofs, &out_n,
                                                 TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT);
        off += in_n;
        if (out_n && !cb(user, z->dict + z->ofs, out_n)) return -2;
        z->ofs = (z->ofs + out_n) & (TINFL_LZ_DICT_SIZE - 1);
        if (st == TINFL_STATUS_DONE) return 1;
        if ((int)st < 0) return -1;
        if (st == TINFL_STATUS_NEEDS_MORE_INPUT && off >= n) return 0;
        if (in_n == 0 && out_n == 0) return off >= n ? 0 : -1;
    }
}
#else
typedef struct {
    z_stream s;
    uint8_t out[32768];
    bool open;
} infl_t;

static bool infl_open(infl_t* z) {
    memset(z, 0, sizeof(*z));
    z->open = inflateInit(&z->s) == Z_OK;
    return z->open;
}
static void infl_close(infl_t* z) { if (z->open) inflateEnd(&z->s); }

static int infl_push(infl_t* z, const uint8_t* in, size_t n, sink_fn cb, void* user) {
    z->s.next_in = (Bytef*)in;
    z->s.avail_in = (uInt)n;
    do {
        z->s.next_out = z->out;
        z->s.avail_out = sizeof(z->out);
        const int r = inflate(&z->s, Z_NO_FLUSH);
        if (r < 0 && r != Z_BUF_ERROR) return -1;
        const size_t got = sizeof(z->out) - z->s.avail_out;
        if (got && !cb(user, z->out, got)) return -2;
        if (r == Z_STREAM_END) return 1;
    } while (z->s.avail_in > 0 || z->s.avail_out == 0);
    return 0;
}
#endif

/* ---- PNG ---- */

typedef struct {
    uint8_t* fb;
    plan_t pl;
    int w, h, type, chn;
    uint8_t pal[768];
    uint8_t trn[256];
    int pal_n, trn_n;
    uint16_t key[3];
    bool has_key;
    size_t rowbytes, fill;
    uint8_t *line, *cur, *prev, *outrow;
    uint32_t *sum_g, *sum_a;
    uint16_t* colcnt;
    uint16_t* xmap;   ///< 源列 → 目标列（窗口内）/ source column -> target column (inside the window)
    int y, cur_ty, rowcnt;
    bool stop, bad;
} png_t;

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int paeth(int a, int b, int c) {
    const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

// 目标的一行缩好了：与帧缓冲里的底图混合，写回。/ A target row is ready: blend it with the backdrop and write it back.
static void flush_row(png_t* s) {
    if (s->cur_ty < 0 || s->rowcnt <= 0) return;
    const plan_t* p = &s->pl;
    for (int tx = 0; tx < p->dw; tx++) {
        const uint32_t cnt = (uint32_t)s->colcnt[tx] * (uint32_t)s->rowcnt;
        const int a = cnt ? (int)(s->sum_a[tx] / cnt) : 0;
        const int g = cnt ? (int)(s->sum_g[tx] / cnt) : 0;
        const int bg = fb_get(s->fb, p->px + tx, p->py + s->cur_ty);
        int v = (bg * (255 - a) + 127) / 255 + g;
        s->outrow[tx] = (uint8_t)(v > 255 ? 255 : v);
        s->sum_g[tx] = 0;
        s->sum_a[tx] = 0;
    }
    put_row(s->fb, p->px, p->py + s->cur_ty, p->dw, s->outrow);
    s->rowcnt = 0;
}

static void pixel_ga(const png_t* s, const uint8_t* p, int* g, int* a) {
    *a = 255;
    switch (s->type) {
        case 0:
            *g = p[0];
            if (s->has_key && p[0] == s->key[0]) *a = 0;
            break;
        case 4: *g = p[0]; *a = p[1]; break;
        case 3: {
            const int i = p[0];
            if (i < s->pal_n) { const uint8_t* c = s->pal + i * 3; *g = (77 * c[0] + 150 * c[1] + 29 * c[2]) >> 8; }
            else *g = 255;
            if (i < s->trn_n) *a = s->trn[i];
            break;
        }
        case 2:
            *g = (77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8;
            if (s->has_key && p[0] == s->key[0] && p[1] == s->key[1] && p[2] == s->key[2]) *a = 0;
            break;
        default:  // 6
            *g = (77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8;
            *a = p[3];
            break;
    }
}

// 一整行（含滤波字节）到手：还原滤波、必要时累加进目标行。/ A whole scanline (with its filter byte): unfilter, accumulate when inside the window.
static void row_done(png_t* s) {
    const uint8_t f = s->line[0];
    const uint8_t* src = s->line + 1;
    const int bpp = s->chn;
    if (f > 4) { s->bad = true; s->stop = true; return; }
    for (size_t i = 0; i < s->rowbytes; i++) {
        const int a = i >= (size_t)bpp ? s->cur[i - bpp] : 0;
        const int b = s->y > 0 ? s->prev[i] : 0;
        const int c = s->y > 0 && i >= (size_t)bpp ? s->prev[i - bpp] : 0;
        int add = 0;
        switch (f) {
            case 1: add = a; break;
            case 2: add = b; break;
            case 3: add = (a + b) / 2; break;
            case 4: add = paeth(a, b, c); break;
            default: break;
        }
        s->cur[i] = (uint8_t)(src[i] + add);
    }
    const plan_t* p = &s->pl;
    if (s->y >= p->cy && s->y < p->cy + p->ch) {
        const int ty = (int)((int64_t)(s->y - p->cy) * p->dh / p->ch);
        if (ty != s->cur_ty) { flush_row(s); s->cur_ty = ty; }
        for (int x = p->cx; x < p->cx + p->cw; x++) {
            const int tx = s->xmap[x - p->cx];
            int g, a;
            pixel_ga(s, s->cur + (size_t)x * (size_t)bpp, &g, &a);
            s->sum_g[tx] += (uint32_t)((g * a + 127) / 255);
            s->sum_a[tx] += (uint32_t)a;
        }
        s->rowcnt++;
    }
    uint8_t* t = s->prev; s->prev = s->cur; s->cur = t;  // 这一行成为下一行的“上一行” / this row becomes the next row's "previous"
    s->y++;
    OV_YIELD(s->y);
    if (s->y >= p->cy + p->ch || s->y >= s->h) s->stop = true;
}

static bool png_sink(void* user, const uint8_t* data, size_t n) {
    png_t* s = user;
    while (n && !s->stop) {
        size_t take = s->rowbytes + 1 - s->fill;
        if (take > n) take = n;
        memcpy(s->line + s->fill, data, take);
        s->fill += take; data += take; n -= take;
        if (s->fill == s->rowbytes + 1) { row_done(s); s->fill = 0; }
    }
    return !s->bad;
}

static bool png_blend(FILE* f, uint8_t* fb, int pos, EpdRect* area) {
    uint8_t head[33];
    if (fread(head, 1, sizeof(head), f) != sizeof(head) || memcmp(head, "\x89PNG\r\n\x1a\n", 8) || be32(head + 8) != 13 ||
        memcmp(head + 12, "IHDR", 4))
        return false;
    png_t* s = calloc(1, sizeof(*s));
    if (!s) return false;
    bool ok = false;
    infl_t z;
    bool z_open = false;
    uint8_t* inbuf = NULL;
    s->fb = fb;
    s->w = (int)be32(head + 16);
    s->h = (int)be32(head + 20);
    s->type = head[25];
    s->chn = s->type == 0 ? 1 : s->type == 2 ? 3 : s->type == 3 ? 1 : s->type == 4 ? 2 : s->type == 6 ? 4 : 0;
    if (s->w < 1 || s->h < 1 || s->w > 4096 || s->h > 4096 || (uint64_t)s->w * (uint64_t)s->h > PNG_PIXELS_MAX || !s->chn ||
        head[24] != 8 || head[26] || head[27] || head[28]) {  // 只支持 8 位、非隔行 / 8-bit, non-interlaced only
        ESP_LOGW(TAG, "unsupported PNG (%dx%d type %d depth %d interlace %d)", s->w, s->h, s->type, head[24], head[28]);
        goto done;
    }
    if (!make_plan(s->w, s->h, pos, &s->pl)) goto done;
    const plan_t* p = &s->pl;
    s->rowbytes = (size_t)s->w * (size_t)s->chn;
    s->line = mem_alloc(s->rowbytes + 1);
    s->cur = mem_alloc(s->rowbytes);
    s->prev = mem_alloc(s->rowbytes);
    s->outrow = mem_alloc((size_t)p->dw);
    s->sum_g = mem_alloc(sizeof(uint32_t) * (size_t)p->dw);
    s->sum_a = mem_alloc(sizeof(uint32_t) * (size_t)p->dw);
    s->colcnt = mem_alloc(sizeof(uint16_t) * (size_t)p->dw);
    s->xmap = mem_alloc(sizeof(uint16_t) * (size_t)p->cw);
    inbuf = mem_alloc(4096);
    if (!s->line || !s->cur || !s->prev || !s->outrow || !s->sum_g || !s->sum_a || !s->colcnt || !s->xmap || !inbuf) goto done;
    memset(s->prev, 0, s->rowbytes);
    memset(s->sum_g, 0, sizeof(uint32_t) * (size_t)p->dw);
    memset(s->sum_a, 0, sizeof(uint32_t) * (size_t)p->dw);
    memset(s->colcnt, 0, sizeof(uint16_t) * (size_t)p->dw);
    for (int i = 0; i < p->cw; i++) {
        s->xmap[i] = (uint16_t)((int64_t)i * p->dw / p->cw);
        s->colcnt[s->xmap[i]]++;
    }
    s->cur_ty = -1;
    if (!infl_open(&z)) goto done;
    z_open = true;

    for (;;) {  // 逐块读 / read chunk by chunk
        uint8_t ch[8];
        if (fread(ch, 1, 8, f) != 8) break;
        uint32_t len = be32(ch);
        if (!memcmp(ch + 4, "IEND", 4)) break;
        if (!memcmp(ch + 4, "IDAT", 4)) {
            while (len && !s->stop) {
                const size_t take = len > 4096 ? 4096 : len;
                if (fread(inbuf, 1, take, f) != take) { s->bad = true; break; }
                len -= (uint32_t)take;
                const int r = infl_push(&z, inbuf, take, png_sink, s);
                if (r < 0) { s->bad = true; break; }
                if (r == 1) break;
            }
            if (s->stop || s->bad) break;
            if (len) fseek(f, (long)len, SEEK_CUR);
            fseek(f, 4, SEEK_CUR);  // CRC
            continue;
        }
        if (!memcmp(ch + 4, "PLTE", 4) && len <= 768 && len % 3 == 0) {
            if (fread(s->pal, 1, len, f) != len) break;
            s->pal_n = (int)(len / 3);
            fseek(f, 4, SEEK_CUR);
            continue;
        }
        if (!memcmp(ch + 4, "tRNS", 4) && len <= 256) {
            uint8_t t[256];
            if (fread(t, 1, len, f) != len) break;
            if (s->type == 3) { memcpy(s->trn, t, len); s->trn_n = (int)len; }
            else if (s->type == 0 && len >= 2) { s->key[0] = (uint16_t)(t[1]); s->has_key = true; }       // 8 位：取低字节 / 8-bit: low byte
            else if (s->type == 2 && len >= 6) { s->key[0] = t[1]; s->key[1] = t[3]; s->key[2] = t[5]; s->has_key = true; }
            fseek(f, 4, SEEK_CUR);
            continue;
        }
        fseek(f, (long)len + 4, SEEK_CUR);
    }
    if (!s->bad && s->y >= p->cy + p->ch) {
        flush_row(s);
        if (area) *area = (EpdRect){ p->px, p->py, p->dw, p->dh };
        ok = true;
    } else {
        ESP_LOGW(TAG, "PNG decode stopped early: row %d of %d", s->y, p->cy + p->ch);
    }
done:
    if (z_open) infl_close(&z);
    free(inbuf);
    if (s) {
        free(s->line); free(s->cur); free(s->prev); free(s->outrow);
        free(s->sum_g); free(s->sum_a); free(s->colcnt); free(s->xmap);
    }
    free(s);
    return ok;
}

/* ---- JPG：白色当透明，相乘 / JPG: white is transparent, multiply ---- */

static bool jpg_blend(FILE* f, uint8_t* fb, int pos, EpdRect* area) {
    fseek(f, 0, SEEK_END);
    const long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || (size_t)sz > JPG_FILE_MAX) return false;
    uint8_t* data = mem_alloc((size_t)sz);
    if (!data) return false;
    bool ok = false;
    uint8_t* px = NULL;
    uint16_t w = 0, h = 0;
    uint8_t* row = NULL;
    if (fread(data, 1, (size_t)sz, f) != (size_t)sz) goto done;
    if (!book_image_decode_fit(data, (size_t)sz, 648u * 1000u, 648, 1000, &px, &w, &h) || !px) goto done;
    plan_t p;
    if (!make_plan(w, h, pos, &p)) goto done;
    row = mem_alloc((size_t)p.dw);
    if (!row) goto done;
    for (int ty = 0; ty < p.dh; ty++) {
        const int sy = p.cy + (int)((int64_t)ty * p.ch / p.dh);
        for (int tx = 0; tx < p.dw; tx++) {
            const int sx = p.cx + (int)((int64_t)tx * p.cw / p.dw);
            const int bg = fb_get(fb, p.px + tx, p.py + ty);
            row[tx] = (uint8_t)((bg * px[(size_t)sy * w + (size_t)sx] + 127) / 255);
        }
        put_row(fb, p.px, p.py + ty, p.dw, row);
        OV_YIELD(ty);
    }
    if (area) *area = (EpdRect){ p.px, p.py, p.dw, p.dh };
    ok = true;
done:
    free(row);
    free(px);
    free(data);
    return ok;
}

/* ---- 入口 / Entry points ---- */

bool ajie_overlay_blend_file(uint8_t* fb, const char* path, int pos, EpdRect* area) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    uint8_t sig[8] = { 0 };
    const size_t got = fread(sig, 1, sizeof(sig), f);
    fseek(f, 0, SEEK_SET);
    bool ok;
    if (got == sizeof(sig) && !memcmp(sig, "\x89PNG\r\n\x1a\n", 8)) ok = png_blend(f, fb, pos, area);
    else ok = jpg_blend(f, fb, pos, area);
    fclose(f);
    if (!ok) ESP_LOGW(TAG, "overlay failed: %s", path);
    return ok;
}

bool ajie_overlay_draw(uint8_t* fb, EpdRect* area) {
    char path[272];
    if (!ajie_overlay_pick(path, sizeof(path))) return false;
    return ajie_overlay_blend_file(fb, path, ajie_prefs_overlay_pos(), area);
}
