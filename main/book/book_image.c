/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 * 中文：将常见 EPUB 插图变为适合墨水屏的白底灰度图。
 * English: Convert common EPUB illustrations to white-backed grayscale for the panel.
 * 冻结：只在书源加载阶段串行调用；解码器分配总量有界，不在 render 中解码。
 * Frozen: Serialize calls during source loading; bound total decoder allocation and never decode inside render.
 * AJie 修订：正文插图由阅读页在主任务的绘制回调里调用（仍串行，预渲染线程不调用）。
 * AJie revision: inline illustrations call this from the reader's draw callback on the main task (still serialized; never from the preparation task).
 * AJie 修订（插图提速）：JPEG 直接解成灰度、按目标框选 1/2·1/4·1/8 缩放；让出 CPU 改为按时间（每 50 ms 一次）。
 * AJie revision (faster images): JPEG decodes straight to grayscale and picks 1/2, 1/4 or 1/8 scaling for the target
 * box; yielding the CPU is time based (once per 50 ms).
 */
#include "book_image.h"
#include "esp_heap_caps.h"
#include <stdlib.h>
#include <string.h>
#include "vendor/tjpgd.h"
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

// 长解码定期让出 CPU，免得空闲任务看门狗饿着；按时间而不是按块数，小图不再白等。
// Yield periodically during long decodes so idle watchdogs run; time based rather than per block so small images never wait.
static void maybe_yield(void) {
#ifdef ESP_PLATFORM
    static int64_t last_us;
    int64_t now = esp_timer_get_time();
    if (now - last_us >= 50000) { last_us = now; vTaskDelay(1); }
#endif
}


#define IMAGE_HEAP_MAX (4u * 1024u * 1024u)
#define PSRAM_CAPS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

/* ---- AJie 面积平均缩放与自动色阶（docs/EINK-EXPERIENCE.md P0/P1）----
 * 缩小到目标尺寸时，每个输出像素取它所覆盖的源像素的平均（整数运算），而不是最近邻的单点采样，减少摩尔纹和锯齿；
 * 流式版本按行喂入，JPEG/PNG 都不需要整幅缓冲。放大或尺寸相同的情况仍走原来的最近邻/整行拷贝。
 * AJie area-average scaling and auto levels. When shrinking, every output pixel is the mean of the source pixels it
 * covers (integer arithmetic) instead of a single nearest sample, which reduces moire and jaggies. The streaming
 * version takes source rows in order, so JPEG/PNG need no full-size buffer. Enlarging or equal sizes keep the old paths. */
typedef struct {
    unsigned sw, sh, ow, oh;
    uint8_t* mem;  // xbin | colcnt | acc 一块内存 / one block holding xbin, colcnt, acc
    uint16_t* xbin;
    uint16_t* colcnt;
    uint32_t* acc;
    uint8_t* out;
    int cur_oy;
    unsigned rowcnt;
} boxacc_t;

static bool box_applicable(unsigned sw, unsigned sh, unsigned ow, unsigned oh) {
    return sw && sh && ow && oh && sw >= ow && sh >= oh && (sw != ow || sh != oh) && sw <= 16384;
}
static bool boxacc_init(boxacc_t* b, unsigned sw, unsigned sh, unsigned ow, unsigned oh, uint8_t* out) {
    memset(b, 0, sizeof(*b));
    if (!box_applicable(sw, sh, ow, oh)) return false;
    const size_t o_col = (size_t)sw * 2, o_acc = (o_col + (size_t)ow * 2 + 3) & ~(size_t)3;
    b->mem = heap_caps_malloc(o_acc + (size_t)ow * 4, PSRAM_CAPS);
    if (!b->mem) return false;
    b->sw = sw; b->sh = sh; b->ow = ow; b->oh = oh; b->out = out; b->cur_oy = -1;
    b->xbin = (uint16_t*)b->mem;
    b->colcnt = (uint16_t*)(b->mem + o_col);
    b->acc = (uint32_t*)(b->mem + o_acc);
    memset(b->colcnt, 0, (size_t)ow * 2);
    memset(b->acc, 0, (size_t)ow * 4);
    for (unsigned x = 0; x < sw; ++x) {
        const unsigned bin = (unsigned)((uint64_t)x * ow / sw);
        b->xbin[x] = (uint16_t)bin;
        b->colcnt[bin]++;
    }
    return true;
}
static void boxacc_flush(boxacc_t* b) {
    if (!b->mem || b->cur_oy < 0 || !b->rowcnt) return;
    uint8_t* d = b->out + (size_t)b->cur_oy * b->ow;
    for (unsigned ox = 0; ox < b->ow; ++ox) {
        const uint32_t div = (uint32_t)b->colcnt[ox] * b->rowcnt;
        d[ox] = (uint8_t)((b->acc[ox] + div / 2) / div);
    }
    memset(b->acc, 0, (size_t)b->ow * 4);
    b->rowcnt = 0;
}
static void boxacc_row(boxacc_t* b, unsigned sy, const uint8_t* row) {
    int oy = (int)((uint64_t)sy * b->oh / b->sh);
    if (oy >= (int)b->oh) oy = (int)b->oh - 1;
    if (oy != b->cur_oy) { boxacc_flush(b); b->cur_oy = oy; }
    for (unsigned x = 0; x < b->sw; ++x) b->acc[b->xbin[x]] += row[x];
    b->rowcnt++;
}
static void boxacc_done(boxacc_t* b) {
    boxacc_flush(b);
    free(b->mem);
    b->mem = NULL;
}
// 整幅灰度图（stride 字节一行）缩到 ow×oh：能缩小就面积平均，否则最近邻。/ Whole gray image to ow x oh: box when shrinking, else nearest.
static void box_scale_gray(const uint8_t* src, size_t stride, unsigned sw, unsigned sh, uint8_t* dst, unsigned ow, unsigned oh) {
    boxacc_t b;
    if (boxacc_init(&b, sw, sh, ow, oh, dst)) {
        for (unsigned y = 0; y < sh; ++y) { boxacc_row(&b, y, src + (size_t)y * stride); if (!(y & 31)) maybe_yield(); }
        boxacc_done(&b);
        return;
    }
    for (unsigned y = 0; y < oh; ++y) {
        const uint8_t* row = src + (size_t)((uint64_t)y * sh / oh) * stride;
        for (unsigned x = 0; x < ow; ++x) dst[(size_t)y * ow + x] = row[(uint64_t)x * sw / ow];
    }
}

// 自动色阶：按直方图 0.5% / 99.5% 分位拉伸黑白点；漫画再把 ≥232 的一律推白（去掉扫描底色）。
// 整页解码时算一张 LUT 并记住，同一页的放大块沿用它，块与块之间亮度一致。
// Auto levels: stretch the black/white points to the 0.5% / 99.5% histogram percentiles; comics also push >= 232 to
// white (drops the scan's paper tint). A whole-page decode builds the LUT and remembers it so zoom tiles of the same
// page reuse it and stay consistent.
#define AUTOLEVEL_WHITE 232
static int s_autolevel = 1;
static uint8_t s_page_lut[256];
static bool s_page_lut_valid;
void book_image_set_autolevel(int on) { s_autolevel = on ? 1 : 0; s_page_lut_valid = false; }
int book_image_autolevel(void) { return s_autolevel; }
static bool build_lut(const uint8_t* px, size_t n, bool comic, uint8_t lut[256]) {
    uint32_t hist[256];
    memset(hist, 0, sizeof(hist));
    for (size_t i = 0; i < n; ++i) hist[px[i]]++;
    const uint32_t cut = (uint32_t)(n / 200);
    uint32_t acc = 0;
    int lo = 0, hi = 255;
    for (lo = 0; lo < 255; ++lo) { acc += hist[lo]; if (acc > cut) break; }
    acc = 0;
    for (hi = 255; hi > 0; --hi) { acc += hist[hi]; if (acc > cut) break; }
    if (hi - lo < 32) return false;  // 近乎纯色，不拉伸 / nearly flat, leave it
    const bool full = lo <= 8 && hi >= 247;  // 已经是满量程 / already full range
    if (full && !comic) return false;
    for (int v = 0; v < 256; ++v) {
        int y = full ? v : v <= lo ? 0 : v >= hi ? 255 : (v - lo) * 255 / (hi - lo);
        if (comic && y >= AUTOLEVEL_WHITE) y = 255;
        lut[v] = (uint8_t)y;
    }
    return true;
}
static void autolevel_apply(uint8_t* px, size_t n, bool comic, bool whole) {
    if (!s_autolevel || !px || n < 1024) return;
    uint8_t lut[256];
    const uint8_t* use = NULL;
    if (whole) {
        if (build_lut(px, n, comic, lut)) { use = lut; if (comic) { memcpy(s_page_lut, lut, 256); s_page_lut_valid = true; } }
        else if (comic) s_page_lut_valid = false;
    } else if (comic && s_page_lut_valid) use = s_page_lut;
    if (!use) return;
    for (size_t i = 0; i < n; ++i) px[i] = use[px[i]];
}

typedef union { size_t size; max_align_t align; } allocation_t;
static size_t allocated;

static void* image_alloc(size_t n) {
    if (n > SIZE_MAX - sizeof(allocation_t) || n + sizeof(allocation_t) > IMAGE_HEAP_MAX - allocated) return NULL;
    allocation_t* p = heap_caps_malloc(sizeof(*p) + n, PSRAM_CAPS);
    if (!p) return NULL;
    p->size = n; allocated += n + sizeof(*p);
    return p + 1;
}
static void image_free(void* ptr) {
    if (!ptr) return;
    allocation_t* p = (allocation_t*)ptr - 1;
    allocated -= p->size + sizeof(*p);
    free(p);
}
static void* image_realloc(void* ptr, size_t n) {
    if (!ptr) return image_alloc(n);
    allocation_t* old = (allocation_t*)ptr - 1;
    size_t prior = old->size;
    if (n > SIZE_MAX - sizeof(*old) || n > IMAGE_HEAP_MAX - (allocated - prior)) return NULL;
    allocation_t* p = heap_caps_realloc(old, sizeof(*old) + n, PSRAM_CAPS);
    if (!p) return NULL;
    p->size = n; allocated = allocated - prior + n;
    return p + 1;
}

#define STBI_MALLOC(n) image_alloc(n)
#define STBI_REALLOC(p,n) image_realloc(p,n)
#define STBI_FREE(p) image_free(p)
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 4096
#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"

static uint32_t png_u32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static unsigned png_u16(const uint8_t* p) { return (unsigned)p[0] << 8 | p[1]; }
static uint8_t png_paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (uint8_t)(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

// 一个 PNG 像素转灰度（按透明度合成到白底）；调色板索引越界返回 -1。/ One PNG pixel to gray over white; -1 on a bad palette index.
static int png_px_gray(unsigned type, const uint8_t* p, const uint8_t* palette, size_t palette_n,
                       const uint8_t* trans, size_t trans_n) {
    unsigned gray=0,alpha=255;
    if(type==0 || type==4) {
        gray=p[0];
        if(type==4)alpha=p[1];
        else if(trans && p[0]==png_u16(trans))alpha=0;
    } else if(type==3) {
        unsigned index=p[0];
        if(index>=palette_n)return -1;
        const uint8_t* color=palette+index*3;
        gray=(77u*color[0]+150u*color[1]+29u*color[2])>>8;
        if(index<trans_n)alpha=trans[index];
    } else {
        gray=(77u*p[0]+150u*p[1]+29u*p[2])>>8;
        if(type==6)alpha=p[3];
        else if(trans && p[0]==png_u16(trans) && p[1]==png_u16(trans+2) && p[2]==png_u16(trans+4))alpha=0;
    }
    return (int)((gray*alpha+255u*(255u-alpha)+127u)/255u);
}

// 常见8位非交错PNG在解压缓冲内逐行还原，避免再分配一份完整RGB图。
// Unfilter common 8-bit noninterlaced PNG in place, avoiding a second full RGB image allocation.
static bool png_decode(const uint8_t* data, size_t len, size_t budget, unsigned max_w, unsigned max_h,
                       uint8_t** pixels, uint16_t* width, uint16_t* height) {
    if (len < 33 || memcmp(data,"\x89PNG\r\n\x1a\n",8) || png_u32(data+8)!=13 || memcmp(data+12,"IHDR",4)) return false;
    unsigned w=png_u32(data+16), h=png_u32(data+20), type=data[25];
    unsigned channels=type==0 ? 1 : type==2 ? 3 : type==3 ? 1 : type==4 ? 2 : type==6 ? 4 : 0;
    if (!w || !h || w>4096 || h>4096 || (uint64_t)w*h>1024u*1024u || !channels ||
        data[24]!=8 || data[26] || data[27] || data[28]) return false;
    const uint8_t *palette=NULL,*trans=NULL; size_t palette_n=0,trans_n=0,packed_n=0;
    bool idat=false,ended=false;
    for (size_t at=33;at<len;) {
        if (len-at<12) return false;
        size_t n=png_u32(data+at);
        if (n>len-at-12) return false;
        const uint8_t* tag=data+at+4;
        if (!memcmp(tag,"IDAT",4)) { packed_n+=n; idat=true; }
        else if (!memcmp(tag,"PLTE",4)) {
            if (idat || palette || !n || n%3 || n>768) return false;
            palette=data+at+8;palette_n=n/3;
        } else if (!memcmp(tag,"tRNS",4)) {
            if (idat || trans || (type==0 ? n!=2 : type==2 ? n!=6 : type==3 ? !n || n>256 : true)) return false;
            trans=data+at+8;trans_n=n;
        } else if (!memcmp(tag,"IEND",4)) { if(n)return false; ended=true;break; }
        else if (!(tag[0]&32)) return false;
        at+=n+12;
    }
    if (!ended || !packed_n || (type==3 && (!palette || trans_n>palette_n))) return false;
    unsigned dw=w,dh=h;
    if (dw>max_w) { dh=dh*max_w/dw;dw=max_w; }
    if (dh>max_h) { dw=dw*max_h/dh;dh=max_h; }
    if(!dw)dw=1;
    if(!dh)dh=1;
    if((size_t)dw*dh>budget)return false;
    size_t row_n=(size_t)w*channels, raw_n=(row_n+1)*h;
    uint8_t* packed=image_alloc(packed_n);
    uint8_t* raw=image_alloc(raw_n);
    uint8_t* out=NULL;
    uint8_t* grow=NULL;
    boxacc_t ba_s;
    boxacc_t* box_active_ba=NULL;
    bool ok=false;
    if(!packed || !raw)goto done;
    size_t pos=0;
    for(size_t at=33;at+12<=len;) {
        size_t n=png_u32(data+at);
        if(!memcmp(data+at+4,"IDAT",4)){memcpy(packed+pos,data+at+8,n);pos+=n;}
        if(!memcmp(data+at+4,"IEND",4))break;
        at+=n+12;
    }
    if(stbi_zlib_decode_buffer((char*)raw,(int)raw_n,(const char*)packed,(int)packed_n)!=(int)raw_n)goto done;
    image_free(packed);packed=NULL;
    out=heap_caps_malloc((size_t)dw*dh,PSRAM_CAPS);
    if(!out)goto done;
    unsigned dy=0;
    const bool box=dw!=w||dh!=h;  // 缩小：面积平均 / shrinking: area average
    if(box) {
        grow=image_alloc(w);
        if(!grow || !boxacc_init(&ba_s,w,h,dw,dh,out)) goto done;
        box_active_ba=&ba_s;
    }
    for(unsigned y=0;y<h;++y) {
        uint8_t* row=raw+(row_n+1)*y+1;
        const uint8_t* prev=y ? row-row_n-1 : NULL;
        unsigned filter=row[-1];
        if(filter>4)goto done;
        for(size_t x=0;x<row_n;++x) {
            unsigned a=x>=channels ? row[x-channels] : 0,b=prev ? prev[x] : 0,c=prev && x>=channels ? prev[x-channels] : 0;
            unsigned add=filter==0 ? 0 : filter==1 ? a : filter==2 ? b : filter==3 ? (a+b)/2 : png_paeth(a,b,c);
            row[x]=(uint8_t)(row[x]+add);
        }
        if(box) {
            for(unsigned x=0;x<w;++x) {
                int g=png_px_gray(type,row+(size_t)x*channels,palette,palette_n,trans,trans_n);
                if(g<0)goto done;
                grow[x]=(uint8_t)g;
            }
            boxacc_row(&ba_s,y,grow);
            ++dy;
            if(!(y%16))maybe_yield();
            continue;
        }
        if(dy>=dh || (uint64_t)dy*h/dh!=y)continue;
        for(unsigned x=0;x<dw;++x) {
            int g=png_px_gray(type,row+(size_t)((uint64_t)x*w/dw)*channels,palette,palette_n,trans,trans_n);
            if(g<0)goto done;
            out[(size_t)dy*dw+x]=(uint8_t)g;
        }
        ++dy;
        if(!(y%16))maybe_yield();
    }
    if(box) { boxacc_done(&ba_s); box_active_ba=NULL; dy=dh; }
    if(dy!=dh)goto done;
    *pixels=out;*width=(uint16_t)dw;*height=(uint16_t)dh;out=NULL;ok=true;
done:
    image_free(packed);image_free(raw);image_free(grow);if(box_active_ba)boxacc_done(box_active_ba);free(out);return ok;
}

typedef struct {
    const uint8_t* data;
    size_t len, at;
    uint8_t* out;
    unsigned width, height, scaled_width, scaled_height;
    boxacc_t* ba;    // 面积平均缩小时非空 / non-NULL when shrinking by area average
    uint8_t* band;   // 一条 MCU 行的灰度缓冲（scaled_width × 16）/ one MCU row of gray (scaled_width x 16)
} jpeg_io_t;

static size_t jpeg_read(JDEC* jd, uint8_t* out, size_t count) {
    jpeg_io_t* io = jd->device;
    if (count > io->len - io->at) count = io->len - io->at;
    if (out) memcpy(out, io->data + io->at, count);
    io->at += count;
    return count;
}
// 解码器给的是灰度块（JD_FORMAT 2）；尺寸一致时整行拷贝，否则最近邻映射到输出。
// The decoder hands grayscale blocks (JD_FORMAT 2); copy rows when sizes match, otherwise map nearest-neighbour.
static int jpeg_write(JDEC* jd, void* bitmap, JRECT* r) {
    jpeg_io_t* io = jd->device;
    if (r->right >= io->scaled_width || r->bottom >= io->scaled_height ||
        r->left > r->right || r->top > r->bottom) return 0;
    const uint8_t* gray = bitmap;
    const unsigned bw = (unsigned)(r->right - r->left + 1);
    if (io->ba) {
        // 块拼进一条 MCU 行，这一行最右一块到齐后整行喂给面积平均。/ Blocks assemble into one MCU row; the row feeds the area average once its last block lands.
        const unsigned bh = (unsigned)(r->bottom - r->top + 1);
        if (bh > 16) return 0;
        for (unsigned y = 0; y < bh; ++y)
            memcpy(io->band + (size_t)y * io->scaled_width + r->left, gray + (size_t)y * bw, bw);
        if ((unsigned)r->right + 1 == io->scaled_width)
            for (unsigned y = 0; y < bh; ++y) boxacc_row(io->ba, (unsigned)r->top + y, io->band + (size_t)y * io->scaled_width);
        maybe_yield();
        return 1;
    }
    if (io->scaled_width == io->width && io->scaled_height == io->height) {
        for (unsigned y = r->top; y <= r->bottom; ++y)
            memcpy(io->out + (size_t)y * io->width + r->left, gray + (size_t)(y - r->top) * bw, bw);
    } else {
        unsigned x0 = ((unsigned)r->left * io->width + io->scaled_width - 1) / io->scaled_width;
        unsigned x1 = ((unsigned)(r->right + 1) * io->width + io->scaled_width - 1) / io->scaled_width;
        unsigned y0 = ((unsigned)r->top * io->height + io->scaled_height - 1) / io->scaled_height;
        unsigned y1 = ((unsigned)(r->bottom + 1) * io->height + io->scaled_height - 1) / io->scaled_height;
        for (unsigned y = y0; y < y1; ++y) {
            const uint8_t* row = gray + (size_t)(y * io->scaled_height / io->height - r->top) * bw;
            uint8_t* dst = io->out + (size_t)y * io->width;
            for (unsigned x = x0; x < x1; ++x) dst[x] = row[x * io->scaled_width / io->width - r->left];
        }
    }
    maybe_yield();
    return 1;
}
// strict=true（正文插图）：缩放后不小于目标，不放大；false（全屏预览）沿用至多两倍放大的旧规则。
// strict=true (inline): the scaled size never drops below the target, no enlargement; false (preview) keeps the 2x rule.
static bool jpeg_decode(const uint8_t* data, size_t len, size_t budget, unsigned max_w, unsigned max_h, bool strict,
                        uint8_t** pixels, uint16_t* width, uint16_t* height) {
    const size_t work_n = 16384;
    void* work = heap_caps_malloc(work_n, PSRAM_CAPS);
    if (!work) return false;
    JDEC jd;
    jpeg_io_t io = {.data=data, .len=len};
    boxacc_t ba;
    memset(&ba, 0, sizeof(ba));
    bool ok = false;
    if (jd_prepare(&jd, jpeg_read, work, work_n, &io) != JDR_OK || !jd.width || !jd.height ||
        jd.width > 8192 || jd.height > 8192 || (uint64_t)jd.width * jd.height > 16u * 1024u * 1024u) goto done;
    io.width = jd.width; io.height = jd.height;
    if (io.width > max_w) { io.height = io.height * max_w / io.width; io.width = max_w; }
    if (io.height > max_h) { io.width = io.width * max_h / io.height; io.height = max_h; }
    if (!io.width) io.width = 1;
    if (!io.height) io.height = 1;
    if ((size_t)io.width * io.height > budget) goto done;
    unsigned scale = 0;
    if (strict) {
        while (scale < 3 && ((unsigned)jd.width >> (scale + 1)) >= io.width && ((unsigned)jd.height >> (scale + 1)) >= io.height) ++scale;
    } else {
        // 阅读插图允许至多两倍放大，优先在 JPEG 解码阶段降采样。/ Allow at most 2x enlargement to reduce work during JPEG decoding.
        while (scale < 3 && ((unsigned)jd.width >> (scale + 1)) >= (io.width + 1) / 2 && ((unsigned)jd.height >> (scale + 1)) >= (io.height + 1) / 2) ++scale;
    }
    io.scaled_width = jd.width >> scale; io.scaled_height = jd.height >> scale;
    if (!io.scaled_width || !io.scaled_height) goto done;
    io.out = heap_caps_malloc((size_t)io.width * io.height, PSRAM_CAPS);
    if (!io.out) goto done;
    memset(io.out, 255, (size_t)io.width * io.height);
    // DCT 缩放之后还比目标大：用面积平均收到目标，而不是最近邻抽点。/ Still larger than the target after the DCT scaling: area-average down instead of nearest sampling.
    if (box_applicable(io.scaled_width, io.scaled_height, io.width, io.height)) {
        io.band = heap_caps_malloc((size_t)io.scaled_width * 16, PSRAM_CAPS);
        if (io.band && boxacc_init(&ba, io.scaled_width, io.scaled_height, io.width, io.height, io.out)) io.ba = &ba;
        else { free(io.band); io.band = NULL; }
    }
    ok = jd_decomp(&jd, jpeg_write, (uint8_t)scale) == JDR_OK;
    if (io.ba) boxacc_done(&ba);
    free(io.band);
    if (ok) { *pixels = io.out; *width = (uint16_t)io.width; *height = (uint16_t)io.height; }
    else free(io.out);
done:
    free(work);
    return ok;
}

static bool decode_fit(const uint8_t* data, size_t len, size_t budget, unsigned max_w, unsigned max_h, bool strict,
                       uint8_t** pixels, uint16_t* width, uint16_t* height) {
    if (!pixels || !width || !height) return false;
    *pixels = NULL; *width = *height = 0;
    if (!data || !len || len > 2u * 1024u * 1024u || allocated) return false;
    if (max_w < 1) max_w = 1;
    if (max_h < 1) max_h = 1;
    if (png_decode(data,len,budget,max_w,max_h,pixels,width,height)) return true;
    // 基线 JPEG 优先使用 MCU 分块缩小；小型渐进 JPEG 仍可走有界完整解码。
    // Prefer MCU-scaled baseline JPEG; bounded full decoding still handles small progressive JPEGs.
    if (len >= 2 && data[0] == 0xff && data[1] == 0xd8 && jpeg_decode(data, len, budget, max_w, max_h, strict, pixels, width, height)) return true;
    int w, h, channels;
    if (!stbi_info_from_memory(data, (int)len, &w, &h, &channels) ||
        w <= 0 || h <= 0 || (uint64_t)w * h > 1024u * 1024u) return false;
    int dw = w, dh = h;
    if (dw > (int)max_w) { dh = (int)((int64_t)dh * max_w / dw); dw = (int)max_w; }
    if (dh > (int)max_h) { dw = (int)((int64_t)dw * max_h / dh); dh = (int)max_h; }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    size_t size = (size_t)dw * dh;
    if (size > budget) return false;
    uint8_t* gray = stbi_load_from_memory(data, (int)len, &w, &h, &channels, 2);
    if (!gray) return false;
    uint8_t* out = heap_caps_malloc(size, PSRAM_CAPS);
    if (out) {
        // 先原地把“灰度+透明度”合成成纯灰度（写入下标始终不超前读取下标），再面积平均缩小。
        // Composite gray+alpha to plain gray in place (the write index never passes the read index), then area-average down.
        const size_t total = (size_t)w * h;
        for (size_t i = 0; i < total; ++i) {
            unsigned alpha = gray[2 * i + 1];
            gray[i] = (uint8_t)((gray[2 * i] * alpha + 255u * (255u - alpha) + 127u) / 255u);
        }
        box_scale_gray(gray, (size_t)w, (unsigned)w, (unsigned)h, out, (unsigned)dw, (unsigned)dh);
    }
    stbi_image_free(gray);
    if (!out) return false;
    *pixels = out; *width = (uint16_t)dw; *height = (uint16_t)dh;
    return true;
}

bool book_image_decode(const uint8_t* data, size_t len, size_t budget,
                       uint8_t** pixels, uint16_t* width, uint16_t* height) {
    const bool ok = decode_fit(data, len, budget, 648, 1000, false, pixels, width, height);
    if (ok && *pixels) autolevel_apply(*pixels, (size_t)*width * *height, false, true);
    return ok;
}
bool book_image_decode_fit(const uint8_t* data, size_t len, size_t budget, unsigned max_w, unsigned max_h,
                           uint8_t** pixels, uint16_t* width, uint16_t* height) {
    if (max_w > 648) max_w = 648;
    if (max_h > 1000) max_h = 1000;
    const bool ok = decode_fit(data, len, budget, max_w, max_h, true, pixels, width, height);
    if (ok && *pixels) autolevel_apply(*pixels, (size_t)*width * *height, false, true);
    return ok;
}

/* ---- AJie 漫画 / 图片书 / AJie comics and picture books ----
 * 区域解码：JPEG 由 tjpgd 按块输出，回调只把落在区域里的像素按最近邻映射到输出，整张大图也不需要整幅缓冲。
 * Region decoding: tjpgd emits blocks and the callback maps only pixels inside the region to the output
 * (nearest neighbour), so a big page never needs a full-size buffer. */
#define COMIC_INPUT_MAX (8u * 1024u * 1024u)
typedef struct {
    const uint8_t* data;
    size_t len, at;
    uint8_t* out;
    unsigned ow, oh;          // 输出尺寸 / Output size
    unsigned rx, ry, rw, rh;  // 缩放后坐标里的区域 / Region in scaled coordinates
    boxacc_t* ba;             // 面积平均缩小时非空 / non-NULL when shrinking by area average
    uint8_t* band;            // 区域宽 × 16 行 / region width x 16 rows
} region_io_t;
static size_t region_read(JDEC* jd, uint8_t* out, size_t count) {
    region_io_t* io = jd->device;
    if (count > io->len - io->at) count = io->len - io->at;
    if (out) memcpy(out, io->data + io->at, count);
    io->at += count;
    return count;
}
static int region_write(JDEC* jd, void* bitmap, JRECT* r) {
    region_io_t* io = jd->device;
    const uint8_t* gray = bitmap;
    const unsigned bw = (unsigned)(r->right - r->left + 1);
    if (io->ba) {
        // 把块里落在区域内的部分拼进 MCU 行缓冲；这一行碰到区域右缘时，整行喂给面积平均。
        // Assemble the part of each block inside the region into an MCU-row buffer; feed the rows to the area average once the row reaches the region's right edge.
        const unsigned bh = (unsigned)(r->bottom - r->top + 1);
        const unsigned cx0 = (unsigned)r->left > io->rx ? (unsigned)r->left : io->rx;
        const unsigned cx1 = (unsigned)r->right < io->rx + io->rw - 1 ? (unsigned)r->right : io->rx + io->rw - 1;
        const unsigned cy0 = (unsigned)r->top > io->ry ? (unsigned)r->top : io->ry;
        const unsigned cy1 = (unsigned)r->bottom < io->ry + io->rh - 1 ? (unsigned)r->bottom : io->ry + io->rh - 1;
        if (bh <= 16 && cx0 <= cx1 && cy0 <= cy1) {
            for (unsigned y = cy0; y <= cy1; ++y)
                memcpy(io->band + (size_t)(y - r->top) * io->rw + (cx0 - io->rx),
                       gray + (size_t)(y - r->top) * bw + (cx0 - r->left), cx1 - cx0 + 1);
            if (cx1 == io->rx + io->rw - 1)
                for (unsigned y = cy0; y <= cy1; ++y)
                    boxacc_row(io->ba, y - io->ry, io->band + (size_t)(y - r->top) * io->rw);
        }
        maybe_yield();
        return 1;
    }
    // 输出像素 o 取源 rx + o*rw/ow；求落在本块 [left,right] 的 o 范围。/ Output o samples rx + o*rw/ow; find the o in this block.
    long sx0 = (long)r->left - io->rx, sx1 = (long)r->right + 1 - io->rx;
    long sy0 = (long)r->top - io->ry, sy1 = (long)r->bottom + 1 - io->ry;
    if (sx1 <= 0 || sy1 <= 0 || sx0 >= (long)io->rw || sy0 >= (long)io->rh) { maybe_yield(); return 1; }
    if (sx0 < 0) sx0 = 0;
    if (sy0 < 0) sy0 = 0;
    unsigned ox0 = (unsigned)((sx0 * (long)io->ow + io->rw - 1) / io->rw), ox1 = (unsigned)((sx1 * (long)io->ow + io->rw - 1) / io->rw);
    unsigned oy0 = (unsigned)((sy0 * (long)io->oh + io->rh - 1) / io->rh), oy1 = (unsigned)((sy1 * (long)io->oh + io->rh - 1) / io->rh);
    if (ox1 > io->ow) ox1 = io->ow;
    if (oy1 > io->oh) oy1 = io->oh;
    for (unsigned oy = oy0; oy < oy1; ++oy) {
        unsigned sy = io->ry + (unsigned)((uint64_t)oy * io->rh / io->oh);
        if (sy < (unsigned)r->top || sy > (unsigned)r->bottom) continue;
        const uint8_t* row = gray + (size_t)(sy - r->top) * bw;
        uint8_t* dst = io->out + (size_t)oy * io->ow;
        for (unsigned ox = ox0; ox < ox1; ++ox) {
            unsigned sx = io->rx + (unsigned)((uint64_t)ox * io->rw / io->ow);
            if (sx >= (unsigned)r->left && sx <= (unsigned)r->right) dst[ox] = row[sx - r->left];
        }
    }
    maybe_yield();
    return 1;
}
static void fit_box(unsigned w, unsigned h, unsigned max_w, unsigned max_h, unsigned* ow, unsigned* oh) {
    uint64_t a = (uint64_t)max_w * h, b = (uint64_t)max_h * w;
    if (a <= b) { *ow = max_w; *oh = (unsigned)((uint64_t)h * max_w / w); }
    else { *oh = max_h; *ow = (unsigned)((uint64_t)w * max_h / h); }
    if (!*ow) *ow = 1;
    if (!*oh) *oh = 1;
}
bool book_image_size(const uint8_t* data, size_t len, unsigned* width, unsigned* height) {
    *width = *height = 0;
    if (!data || len < 24 || len > COMIC_INPUT_MAX) return false;
    if (!memcmp(data, "\x89PNG\r\n\x1a\n", 8)) { *width = png_u32(data + 16); *height = png_u32(data + 20); return *width && *height; }
    if (data[0] == 0xff && data[1] == 0xd8) {
        void* work = heap_caps_malloc(16384, PSRAM_CAPS);
        if (!work) return false;
        JDEC jd;
        region_io_t io = {.data = data, .len = len};
        bool ok = jd_prepare(&jd, region_read, work, 16384, &io) == JDR_OK;
        if (ok) { *width = jd.width; *height = jd.height; }
        free(work);
        if (ok) return true;
    }
    int w, h, c;
    if (!stbi_info_from_memory(data, (int)len, &w, &h, &c) || w <= 0 || h <= 0) return false;
    *width = (unsigned)w; *height = (unsigned)h;
    return true;
}
static bool jpeg_region(const uint8_t* data, size_t len, unsigned rx, unsigned ry, unsigned rw, unsigned rh,
                        unsigned max_w, unsigned max_h, uint8_t** pixels, uint16_t* width, uint16_t* height) {
    void* work = heap_caps_malloc(16384, PSRAM_CAPS);
    if (!work) return false;
    JDEC jd;
    region_io_t io = {.data = data, .len = len};
    boxacc_t ba;
    memset(&ba, 0, sizeof(ba));
    bool ok = false;
    if (jd_prepare(&jd, region_read, work, 16384, &io) != JDR_OK || !jd.width || !jd.height ||
        (uint64_t)jd.width * jd.height > 64u * 1024u * 1024u) goto done;
    if (!rw || !rh || rx + rw > jd.width || ry + rh > jd.height) { rx = ry = 0; rw = jd.width; rh = jd.height; }
    unsigned ow, oh;
    fit_box(rw, rh, max_w, max_h, &ow, &oh);
    unsigned scale = 0;
    while (scale < 3 && (rw >> (scale + 1)) >= ow && (rh >> (scale + 1)) >= oh) ++scale;
    io.rx = rx >> scale; io.ry = ry >> scale; io.rw = rw >> scale; io.rh = rh >> scale;
    if (!io.rw || !io.rh) goto done;
    io.ow = ow; io.oh = oh;
    io.out = heap_caps_malloc((size_t)ow * oh, PSRAM_CAPS);
    if (!io.out) goto done;
    memset(io.out, 255, (size_t)ow * oh);
    // 区域（DCT 缩放后）仍比输出大：面积平均收到输出尺寸。/ The region (after DCT scaling) is still larger than the output: area-average it down.
    if (box_applicable(io.rw, io.rh, ow, oh)) {
        io.band = heap_caps_malloc((size_t)io.rw * 16, PSRAM_CAPS);
        if (io.band && boxacc_init(&ba, io.rw, io.rh, ow, oh, io.out)) io.ba = &ba;
        else { free(io.band); io.band = NULL; }
    }
    ok = jd_decomp(&jd, region_write, (uint8_t)scale) == JDR_OK;
    if (io.ba) boxacc_done(&ba);
    free(io.band);
    if (ok) { *pixels = io.out; *width = (uint16_t)ow; *height = (uint16_t)oh; }
    else free(io.out);
done:
    free(work);
    return ok;
}
bool book_image_decode_region(const uint8_t* data, size_t len, unsigned rx, unsigned ry, unsigned rw, unsigned rh,
                              unsigned max_w, unsigned max_h, uint8_t** pixels, uint16_t* width, uint16_t* height) {
    if (!pixels || !width || !height) return false;
    *pixels = NULL; *width = *height = 0;
    if (!data || len < 4 || len > COMIC_INPUT_MAX || allocated || !max_w || !max_h || max_w > 4096 || max_h > 4096) return false;
    const bool whole = !rw || !rh;  // 整页解码：重算自动色阶 LUT；放大块沿用 / whole page: rebuild the auto-level LUT; zoom tiles reuse it
    if (data[0] == 0xff && data[1] == 0xd8 && jpeg_region(data, len, rx, ry, rw, rh, max_w, max_h, pixels, width, height)) {
        autolevel_apply(*pixels, (size_t)*width * *height, true, whole);
        return true;
    }
    // 其余格式：整张按原尺寸（至多 1M 像素）解码再裁切缩放。/ Other formats: decode whole (<= 1M pixels), then crop and scale.
    unsigned sw, sh;
    if (!book_image_size(data, len, &sw, &sh)) return false;
    uint8_t* full = NULL; uint16_t fw = 0, fh = 0;
    if (!decode_fit(data, len, 1024u * 1024u, sw, sh, true, &full, &fw, &fh)) return false;
    // 解出来可能被缩过，区域按比例换算。/ The decode may be scaled; map the region proportionally.
    if (!rw || !rh || rx + rw > sw || ry + rh > sh) { rx = ry = 0; rw = sw; rh = sh; }
    unsigned fx = (unsigned)((uint64_t)rx * fw / sw), fy = (unsigned)((uint64_t)ry * fh / sh);
    unsigned fwr = (unsigned)((uint64_t)rw * fw / sw), fhr = (unsigned)((uint64_t)rh * fh / sh);
    if (!fwr) fwr = 1;
    if (!fhr) fhr = 1;
    unsigned ow, oh;
    fit_box(fwr, fhr, max_w, max_h, &ow, &oh);
    uint8_t* out = heap_caps_malloc((size_t)ow * oh, PSRAM_CAPS);
    if (out) box_scale_gray(full + (size_t)fy * fw + fx, fw, fwr, fhr, out, ow, oh);
    free(full);
    if (!out) return false;
    *pixels = out; *width = (uint16_t)ow; *height = (uint16_t)oh;
    autolevel_apply(out, (size_t)ow * oh, true, whole);
    return true;
}
uint8_t* book_image_inflate(const uint8_t* src, size_t len, size_t max_out, size_t* out_len) {
    *out_len = 0;
    if (!src || !len || len > INT32_MAX || allocated || max_out > IMAGE_HEAP_MAX / 2) return NULL;
    int n = 0;
    char* raw = stbi_zlib_decode_malloc_guesssize((const char*)src, (int)len, (int)(len * 4 < max_out ? len * 4 + 64 : max_out), &n);
    if (!raw) return NULL;
    uint8_t* out = NULL;
    if (n > 0 && (size_t)n <= max_out && (out = heap_caps_malloc((size_t)n + 1, PSRAM_CAPS))) {
        memcpy(out, raw, (size_t)n);
        out[n] = 0;
        *out_len = (size_t)n;
    }
    STBI_FREE(raw);
    return out;
}
