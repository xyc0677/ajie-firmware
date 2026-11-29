/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：借鉴阅读演示的逐码点折行，建立 PSRAM 页表并绘制章节。
 * English: Adapt the reading demo's codepoint wrapping into PSRAM chapter pagination.
 *
 * 冻结：原文由调用方持有；字体测量和绘制必须由调用方串行化。
 * 为尽早进入阅读，支持分批分页；未加载图片绘制可点击占位及已读重复提示，不在绘图时读取资源或解码。
 * Frozen: Caller owns source text and serializes all font measurement and drawing.
 * Incremental pagination enables early reading; unloaded images show clickable placeholders and visited-chapter repeat hints; never read or decode resources while drawing.
 *
 * AJie 修订（设计要求）：排版样式（行距、段间距、首行缩进）可调；已知尺寸的插图按比例占位（宽不超版心、
 * 高不超一页，大图单独成页），绘制时交给调用方注册的画图回调，本模块仍不读资源、不解码；
 * 行缓冲按单行上限分配，不再复制整章。
 * AJie revision (user request): adjustable style (line pitch, paragraph gap, first-line indent); illustrations
 * with known sizes get proportional boxes (no wider than the body, no taller than a page, big ones on their own
 * page) and are painted through a caller-registered drawer, so this module still never reads or decodes
 * resources; the line buffer is sized for one line instead of copying the whole chapter.
 * AJie 修订（开书提速）：插图原图尺寸改为排版排到该块时经调用方注册的尺寸回调探测一次，开章不再逐图读文件。
 * AJie revision (faster opening): an illustration's source size is probed once, through a caller-registered sizer,
 * when pagination reaches that block, so loading a chapter no longer reads every image.
 * AJie 修订（用户真机反馈“下方留白太多”）：排满的页把行数取整剩下的高度均摊到行间（Kindle 式纵向对齐），
 * 末行贴版心下沿；大图前面剩的地方够大（≥ 版心 45% 且 ≥ 图高一半）就缩进本页，不再让章节名独占一页。
 * AJie revision (device feedback "too much space at the bottom"): full pages spread the leftover from whole-line
 * rounding across the row gaps (Kindle-style vertical justification) so the last row sits on the body's bottom edge;
 * a big image shrinks into the rest of the page when that is at least 45% of the body and half the image, so a
 * chapter title no longer sits alone on its page.
 * AJie 修订（阅读二期）：竖排（从右往左）——排版在“流向坐标”里进行（竖排时把版心转置，行=字列），绘制再转回屏幕；
 * 汉字直立，，。、移到右上，括号/破折号/省略号与拉丁字母数字旋转 90°（临时切 epdiy 旋转画；字体没有竖排字形也行）。
 * 横排可在段落末行下方附一行小字生词释义（回调提供），释义与末行一起成块翻页，不拆开。
 * AJie revision (reading phase 2): vertical text, right to left - pagination runs in "flow" coordinates (the body is
 * transposed, a line becomes a column) and drawing maps back; CJK stays upright, ，。、 move to the top right, brackets,
 * dashes, ellipses and Latin letters/digits are rotated 90 degrees (drawn by briefly switching the epdiy rotation, so
 * fonts without vertical forms work). Horizontal text can carry a small gloss line under a paragraph's last line
 * (from a callback); the gloss moves with that line as one unit and is never split.
 */
#include "book_layout.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "ttf_font.h"
#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_timer.h"
#define LAYOUT_PROF 1
#endif

// 竖排里旋转的字靠临时切 epdiy 旋转来画；主机预览没有旋转时只画直立。
// Rotated glyphs in vertical text are drawn by briefly switching the epdiy rotation; host previews without it draw upright.
#if !defined(AJIE_HOST_PREVIEW) || defined(AJ_PREVIEW_ROTATION)
#define BOOK_CAN_ROTATE 1
#else
#define BOOK_CAN_ROTATE 0
#endif

#define PAGE_MAX 4096u
#define PSRAM_CAPS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
// 单行最多字节；更长的行（零宽字符等）提前折行。/ Max bytes per line; longer runs (zero-width marks) wrap early.
#define LINE_CAP 2048u
// 一行里最多合并的软换行数。/ Most soft newlines merged into one line.
#define LINE_SKIPS 6

static const char* s_text;
static size_t s_len;
static size_t* s_pages;
// 每页的纵向对齐信息：高 16 位为均摊高度，低 16 位为行数；0 表示不对齐（章末页、图页）。
// Per-page vertical justification: high 16 bits spread height, low 16 bits row count; 0 means none (last page, image pages).
static uint32_t* s_fill;
static int s_rows;                 // 正在排的页已放行数 / Rows placed on the page being filled
// 孤行寡行控制：记住本页最后放的一行，换页时必要时把它挪到下一页。/ Widow-orphan control: remember the last row placed
// on the page so a page break may move it to the next page.
typedef struct { size_t start; int64_t used_before; int gap; bool first, pe, heading, plain; } row_rec_t;
static row_rec_t s_hist[3];        // 本页最后三行：[0] 最后一行 / The page's last three rows: [0] is the last
static bool s_prev_pe;             // 上一行是段落末行（或全书开头）/ The previous row ended a paragraph (or the book start)
static int s_last_gap;             // 该页末行后的段距 / Gap after that page's last row
static size_t s_count;
static size_t s_capacity;
static char* s_line;
static int16_t* s_xs;              // AJie：本行各字起点（按字节下标）/ AJie: x start of each glyph, by byte index
static EpdRect s_rect;
// 流向坐标的版心：横排等于 s_rect；竖排宽高互换（宽=字列长，高=可排的总宽）。
// Body in flow coordinates: equal to s_rect when horizontal; transposed when vertical (width = column length).
static EpdRect s_flow;
static bool s_vert;
static int s_px;
static size_t s_scan;
static int64_t s_used;
static bool s_complete;

static const blk_t* s_blocks;
static size_t s_block_count;

// 下一次建版用的样式与当前版面的样式。/ Style for the next build and the style of the current layout.
static book_layout_style_t s_next_style = BOOK_LAYOUT_STYLE_DEFAULT;
static book_layout_style_t s_style = BOOK_LAYOUT_STYLE_DEFAULT;
static book_layout_image_fn s_drawer;
static void* s_drawer_user;
static book_layout_size_fn s_sizer;
static void* s_sizer_user;
static book_layout_gloss_fn s_gloss_fn;
static void* s_gloss_user;
#define GLOSS_CAP 400u
#define GLOSS_ROWS 3
static char* s_gloss;              // 当前行的释义文字（PSRAM）/ Gloss text of the current line (PSRAM)

void book_layout_set_style(const book_layout_style_t* style) {
    book_layout_style_t def = BOOK_LAYOUT_STYLE_DEFAULT;
    s_next_style = style ? *style : def;
    if (s_next_style.line_pct < 100) s_next_style.line_pct = 100;
    if (s_next_style.line_pct > 250) s_next_style.line_pct = 250;
    if (s_next_style.para_pct > 100) s_next_style.para_pct = 100;
    if (s_next_style.track < -2) s_next_style.track = -2;
    if (s_next_style.track > 4) s_next_style.track = 4;
    if (s_next_style.indent_em > 4) s_next_style.indent_em = 4;
}
void book_layout_set_image_drawer(book_layout_image_fn fn, void* user) { s_drawer = fn; s_drawer_user = user; }
void book_layout_set_image_sizer(book_layout_size_fn fn, void* user) { s_sizer = fn; s_sizer_user = user; }
void book_layout_set_gloss(book_layout_gloss_fn fn, void* user) { s_gloss_fn = fn; s_gloss_user = user; }
bool book_layout_vertical(void) { return s_vert; }

// 块表是有序字节区间，二分查找当前行样式。/ Blocks are ordered byte ranges; binary-search the line style.
static const blk_t* block_at(size_t off) {
    if (!s_block_count) return NULL;
    size_t lo = 0, hi = s_block_count;
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (s_blocks[mid].offset <= off) lo = mid;
        else hi = mid;
    }
    return &s_blocks[lo];
}
static int line_pitch(int px) { return (int)((int64_t)px * s_style.line_pct / 100); }
// 插图等比适配正文区域，不放大；整块换页，不切断图片。
// Fit illustrations proportionally without upscaling; move whole images across page boundaries.
static void image_size(const blk_t* block, int* width, int* height) {
    // 竖排在流向坐标里量：图的高是流向宽。/ Vertical measures in flow coordinates: the image height is the flow width.
    *width = s_vert ? block->image_height : block->image_width;
    *height = s_vert ? block->image_width : block->image_height;
    if (*width > s_flow.width) { *height = (int)((int64_t)*height * s_flow.width / *width); *width = s_flow.width; }
    if (*height > s_flow.height) { *width = (int)((int64_t)*width * s_flow.height / *height); *height = s_flow.height; }
    if (*width < 1) *width = 1;
    if (*height < 1) *height = 1;
}
// 未解码但尺寸已知的插图（EPUB 读过头部）。/ Undecoded illustration with a known size (EPUB read its header).
static bool has_box(const blk_t* block) {
    return block && !block->image && block->image_src && block->image_width && block->image_height;
}
static int box_min(void) { return 2 * s_px < s_flow.height ? 2 * s_px : s_flow.height; }
static int row_height(const blk_t* block, int px) {
    if (block && block->image) { int width, height; image_size(block, &width, &height); return height; }
    if (has_box(block)) {
        int width, height; image_size(block, &width, &height);
        // 至少两行高，解码失败时占位框里放得下提示。/ At least two lines tall so the fallback label fits.
        return height < box_min() ? box_min() : height;
    }
    if (block && block->image_src) return box_min();
    return line_pitch(px);
}
// 大图（超过版心高度 55%）单独成页。/ Big images (over 55% of the body height) get a page of their own.
static bool big_image(const blk_t* block, int height) {
    return block && (block->image || has_box(block)) && height * 100 > s_flow.height * 55;
}
static int para_gap(int line_height, bool heading) {
    if (heading) return line_height / 2;
    return (int)((int64_t)line_height * s_style.para_pct / 100);
}
static bool is_picture(const blk_t* block) { return block && (block->image || block->image_src); }
static int fit_remaining(const blk_t* block, int height, int64_t used);
// 大图前面剩的地方够大就缩进本页：剩余 ≥ 版心 45% 且 ≥ 图高一半（未解码、尺寸已知的图才能缩）。
// A big image shrinks into the rest of the page when that is at least 45% of the body and half the image
// (only undecoded images with a known size can be scaled).
static int shrink_big(const blk_t* block, int height, int64_t used) {
    if (!has_box(block) || used <= 0) return 0;
    int64_t left = s_flow.height - used;
    if (left * 100 < (int64_t)s_flow.height * 45 || left * 2 < height || left < box_min()) return 0;
    return left < height ? (int)left : height;
}
// 一行在本页的实际高度和是否独占一页；排版和逐行遍历共用，保证两边一致。
// A row's height on this page and whether it takes a page alone; shared by pagination and the row walk.
static int place_height(const blk_t* block, int height, int64_t used, bool* big) {
    *big = big_image(block, height);
    if (*big) {
        int fit = shrink_big(block, height, used);
        if (!fit) return height;
        *big = false;
        return fit;
    }
    return fit_remaining(block, height, used);
}
// 页尾剩下的地方够插图三分之二高，就把这幅图缩小放进来，免得留大片空白。
// If the space left on the page is at least two thirds of the image, shrink it to fit rather than leave a big gap.
static int fit_remaining(const blk_t* block, int height, int64_t used) {
    if (!has_box(block) || used <= 0 || used + height <= s_flow.height) return height;
    int64_t left = s_flow.height - used;
    if (left * 3 >= (int64_t)height * 2 && left >= box_min()) return (int)left;
    return height;
}
static EpdRect placeholder_rect(EpdRect body, int top, int height) {
    int pad = body.width > 24 && height > 16 ? 8 : 0;
    return (EpdRect){body.x + pad, body.y + top + pad / 2, body.width - 2 * pad, height - pad};
}
static void draw_placeholder(uint8_t* fb, const blk_t* block, EpdRect rect) {
    for (int x = rect.x; x < rect.x + rect.width; ++x) {
        epd_draw_pixel(x, rect.y, 0, fb); epd_draw_pixel(x, rect.y + rect.height - 1, 0, fb);
    }
    for (int y = rect.y; y < rect.y + rect.height; ++y) {
        epd_draw_pixel(rect.x, y, 0, fb); epd_draw_pixel(rect.x + rect.width - 1, y, 0, fb);
    }
    int px = s_px < 32 ? s_px : 32;
    bool repeat = block->image_repeated && !block->image_title;
    const char* label = block->image_title ? "标题图 · 点击查看" : repeat ? "重复图片 · 点击查看" : "点击查看图片";
    if (ttf_text_width_px(px, label) > rect.width - 16) return;
    int lines = repeat ? 2 : 1;
    int top = rect.y + (rect.height - lines * (px + 4)) / 2;
    ttf_draw_text_px(fb, rect.x + rect.width / 2, top + ttf_ascender_px(px), px,
                     label, EPD_DRAW_ALIGN_CENTER, 0, 15);
    if (repeat) {
        char origin[64]; snprintf(origin, sizeof(origin), "已读最早：第 %u 节", (unsigned)block->image_first_chapter + 1);
        int small = px < 24 ? px : 24;
        if (ttf_text_width_px(small, origin) <= rect.width - 16)
            ttf_draw_text_px(fb, rect.x + rect.width / 2, top + px + 4 + ttf_ascender_px(small), small,
                             origin, EPD_DRAW_ALIGN_CENTER, 0, 15);
    }
}
// 拒绝截断、过长编码、代理项和嵌入零字节。/ Reject truncation, overlong encodings, surrogates and embedded NUL.
static size_t codepoint_size(const char* text, size_t remaining) {
    if (!remaining) return 0;
    const unsigned char* p = (const unsigned char*)text;
    if (p[0] > 0 && p[0] < 0x80) return 1;
    size_t n = p[0] >= 0xc2 && p[0] <= 0xdf ? 2 :
               p[0] >= 0xe0 && p[0] <= 0xef ? 3 :
               p[0] >= 0xf0 && p[0] <= 0xf4 ? 4 : 0;
    if (!n || n > remaining) return 0;
    for (size_t i = 1; i < n; i++) if ((p[i] & 0xc0) != 0x80) return 0;
    if ((p[0] == 0xe0 && p[1] < 0xa0) || (p[0] == 0xed && p[1] >= 0xa0) ||
        (p[0] == 0xf0 && p[1] < 0x90) || (p[0] == 0xf4 && p[1] >= 0x90)) return 0;
    return n;
}
// 段首空白：半角空格、制表、不换行空格、全角空格。/ Paragraph-leading blanks: space, tab, NBSP, ideographic space.
static size_t lead_blank(const char* text, size_t remaining) {
    const unsigned char* p = (const unsigned char*)text;
    if (remaining >= 1 && (p[0] == ' ' || p[0] == '\t')) return 1;
    if (remaining >= 2 && p[0] == 0xc2 && p[1] == 0xa0) return 2;
    if (remaining >= 3 && p[0] == 0xe3 && p[1] == 0x80 && p[2] == 0x80) return 3;
    return 0;
}

void book_layout_free(void) {
    free(s_gloss);
    s_gloss = NULL;
    s_vert = false;
    free(s_pages);
    free(s_fill);
    free(s_line);
    free(s_xs);
    s_xs = NULL;
    s_pages = NULL;
    s_fill = NULL;
    s_rows = s_last_gap = 0;
    s_prev_pe = true;
    memset(s_hist, 0, sizeof(s_hist));
    s_line = NULL;
    s_text = NULL;
    s_count = s_capacity = s_len = 0;
    s_px = 0;
    s_scan = 0;
    s_used = 0;
    s_complete = false;
    s_blocks = NULL;
    s_block_count = 0;
}

static bool append_page(size_t off) {
    if (s_count == PAGE_MAX) return false;
    if (s_count == s_capacity) {
        // 一次留足（PAGE_MAX 页，约 48 KB PSRAM）：后台排版线程追加页时主线程可能在读页表，不能 realloc 挪走。
        // Reserve everything at once (PAGE_MAX pages, ~48 KB PSRAM): the background layout task appends while the main task may read the table, so it must never be moved by a realloc.
        size_t cap = PAGE_MAX;
        size_t* pages = heap_caps_realloc(s_pages, cap * sizeof(*pages), PSRAM_CAPS);
        if (!pages) return false;
        s_pages = pages;
        uint32_t* fill = heap_caps_realloc(s_fill, cap * sizeof(*fill), PSRAM_CAPS);
        if (!fill) return false;
        s_fill = fill;
        s_capacity = cap;
    }
    s_fill[s_count] = 0;
    s_pages[s_count] = off;
    __sync_synchronize();  // 先写内容再公布页数 / Publish the count only after the entry is written
    s_count++;
    return true;
}
// 收起正在排的页：剩下不到两行高就均摊到行间，多了（插图挤走）就不动。
// Close the page being filled: spread a leftover under two line pitches across rows; more (an image pushed out) is left.
static void close_page(void) {
    int64_t extra = s_flow.height - (s_used - s_last_gap);
    if (s_count && s_rows >= 2 && extra > 0 && extra <= 2 * line_pitch(s_px) && extra < 0xFFFF)
        s_fill[s_count - 1] = (uint32_t)extra << 16 | (uint32_t)(s_rows < 0xFFFF ? s_rows : 0xFFFF);
    s_rows = 0;
    s_last_gap = 0;
}

typedef struct {
    size_t next;          ///< 下一行起点 / Start of the next line
    bool paragraph_end;   ///< 行尾是段落边界 / Line ends a paragraph
    bool heading;         ///< 标题行 / Heading line
    int px;               ///< 行字号 / Line font size
    int indent;           ///< 首行缩进像素 / First-line indent in pixels
    size_t start;         ///< 本行文字（s_line）在原文里的起点 / Source offset where s_line begins
    int gloss_rows;       ///< AJie：段末行下方的释义行数（文字在 s_gloss）/ AJie: gloss rows under a paragraph end (text in s_gloss)
    int gloss_px;         ///< 释义字号 / Gloss size
    uint16_t gloss_brk[GLOSS_ROWS + 1]; ///< 释义各行在 s_gloss 里的起点 / Row starts inside s_gloss
    int16_t just;         ///< AJie：两端对齐要分摊的总像素 / Total pixels to spread for justification
    uint16_t nopp;        ///< 可分摊的字间缝数 / Number of gaps the extra is spread over
    uint8_t nskip;        ///< AJie：被合并掉的软换行个数 / Soft newlines merged away on this line
    uint16_t skip_pos[LINE_SKIPS]; ///< 在 s_line 里的位置（字节）/ Position inside s_line (bytes)
    uint8_t skip_len[LINE_SKIPS];  ///< 原文里占的字节数 / Source bytes it occupies
} line_t;

// 插图后留三分之一行空，和正文隔开。/ A third of a line after an illustration separates it from text.
static int row_gap(const blk_t* block, const line_t* ln, int height) {
    if (is_picture(block)) return line_pitch(s_px) / 3;
    return ln->paragraph_end ? para_gap(height, ln->heading) : 0;
}
static uint32_t glyph_cp(const char* g) {
    const unsigned char* p = (const unsigned char*)g;
    if (p[0] < 0x80) return p[0];
    if (p[0] < 0xe0) return (uint32_t)(p[0] & 31) << 6 | (p[1] & 63);
    if (p[0] < 0xf0) return (uint32_t)(p[0] & 15) << 12 | (uint32_t)(p[1] & 63) << 6 | (p[2] & 63);
    return (uint32_t)(p[0] & 7) << 18 | (uint32_t)(p[1] & 63) << 12 | (uint32_t)(p[2] & 63) << 6 | (p[3] & 63);
}
// 不能放行首的标点（避头）：放不下时把上一个字一起带到下一行。/ Marks that must not start a line (kinsoku head).
static bool cp_no_start(uint32_t c) {
    switch (c) {
        case 0xff0c: case 0x3002: case 0x3001: case 0xff1b: case 0xff1a: case 0xff1f: case 0xff01: case 0x201d: case 0x2019:
        case 0xff09: case 0x300b: case 0x300d: case 0x300f: case 0x3011: case 0x2026: case 0x2014: case 0xb7: case 0x3009:
        case 0x3015: case 0xff5d: case ',': case '.': case ';': case ':': case '?': case '!': case ')': case ']': case '%':
            return true;
        default: return false;
    }
}
// 不能放行尾的标点（避尾）：开括号、开引号。/ Marks that must not end a line (kinsoku tail): opening brackets and quotes.
static bool cp_no_end(uint32_t c) {
    switch (c) {
        case 0xff08: case 0x300a: case 0x300c: case 0x300e: case 0x3010: case 0x201c: case 0x2018: case 0x3008: case 0x3014:
        case 0xff5b: case '(': case '[':
            return true;
        default: return false;
    }
}
// 悬挂：行尾的这些标点可以挂出版心。/ Hanging: these closing marks may hang past the body edge.
static bool cp_hangable(uint32_t c) {
    switch (c) {
        case 0xff0c: case 0x3002: case 0x3001: case 0xff1b: case 0xff1a: case 0xff1f: case 0xff01: case 0x201d: case 0x2019:
        case 0xff09: case 0x300b: case 0x300d: case 0x300f: case 0x3011: case ',': case '.': case ';': case ':':
            return true;
        default: return false;
    }
}
// 中日韩表意文字与假名（中西文间距用）。/ CJK ideographs and kana (for CJK-Latin spacing).
static bool cp_cjk(uint32_t c) { return (c >= 0x3040 && c <= 0x30ff) || (c >= 0x3400 && c <= 0x9fff) || (c >= 0xf900 && c <= 0xfaff); }
// 字类：0 其他 1 汉字假名 2 拉丁字母数字。/ Glyph class: 0 other, 1 CJK, 2 Latin letter or digit.
static int glyph_cls(const char* g, size_t n) {
    if (n == 1) { const unsigned char c = (unsigned char)g[0]; return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) ? 2 : 0; }
    return cp_cjk(glyph_cp(g)) ? 1 : 0;
}
// 中西文间距：汉字与拉丁字母数字之间留字号的 1/5。/ CJK-Latin gap: a fifth of the size.
static int cls_gap(int prev, int cur, int px) { return (prev == 1 && cur == 2) || (prev == 2 && cur == 1) ? (px / 5 < 2 ? 2 : px / 5) : 0; }
/* ---- AJie 竖排字形分类 / AJie vertical glyph classes ---- */
// 0 直立，1 句读移到右上，2 旋转 90°。/ 0 upright, 1 stops moved to the top right, 2 rotated 90 degrees.
enum { V_UPRIGHT = 0, V_SHIFT, V_ROTATE };
static int vclass(uint32_t c) {
    if (c == 0x3001 || c == 0x3002 || c == 0xff0c || c == 0xff0e || c == 0xff61 || c == 0xff64) return V_SHIFT;
    if (c < 0x2e80) {
        // 拉丁、希腊、西里尔、符号与标点（含破折号、省略号、弯引号）都转。/ Latin, Greek, Cyrillic, symbols and
        // punctuation (dashes, ellipses, curly quotes) all rotate.
        return V_ROTATE;
    }
    if ((c >= 0x3008 && c <= 0x3011) || (c >= 0x3014 && c <= 0x301f) || c == 0x30fc || c == 0x2015 ||
        c == 0xff08 || c == 0xff09 || c == 0xff1a || c == 0xff1b || c == 0xff3b || c == 0xff3d ||
        (c >= 0xff5b && c <= 0xff60) || c == 0xff0d || c == 0xfe4f) return V_ROTATE;
    return V_UPRIGHT;
}
// 字在行（竖排为列）里的推进量：横排取字宽；竖排旋转字取字宽，其余一律一个字身。
// A glyph's advance along the line (column when vertical): its width horizontally; vertically rotated glyphs use
// their width and everything else one em.
#ifdef LAYOUT_PROF
static int64_t s_prof_adv_us;
static uint32_t s_prof_adv_n;
#endif
static int glyph_adv(int px, const char* g) {
#ifdef LAYOUT_PROF
    const int64_t t0 = esp_timer_get_time();
#endif
    int r;
    if (!s_vert) r = ttf_text_width_px(px, g);
    else r = vclass(glyph_cp(g)) == V_ROTATE ? ttf_text_width_px(px, g) : px;
#ifdef LAYOUT_PROF
    s_prof_adv_us += esp_timer_get_time() - t0;
    ++s_prof_adv_n;
#endif
    return r;
}

/* ---- AJie 生词释义行 / AJie gloss rows ---- */
static int gloss_pitch(int gpx) { return gpx * 135 / 100; }
static int gloss_height(const line_t* ln) {
    return ln->gloss_rows ? ln->gloss_rows * gloss_pitch(ln->gloss_px) + ln->gloss_px / 2 : 0;
}
// 段末行：向回找段首，请回调写释义，按版心宽折成至多 GLOSS_ROWS 行。/ Paragraph end: find the paragraph start, ask the
// callback, wrap into at most GLOSS_ROWS rows of the body width.
static void make_gloss(line_t* ln, size_t para_end) {
    ln->gloss_rows = 0;
    if (s_vert || !s_style.gloss || !s_gloss_fn || !s_gloss || ln->heading) return;
    size_t lo = ln->start;
    while (lo > 0 && s_text[lo - 1] != '\n' && s_text[lo - 1] != '\r') --lo;
    size_t n = s_gloss_fn(s_text, lo, para_end, s_gloss, GLOSS_CAP, s_gloss_user);
    if (!n || n >= GLOSS_CAP) return;
    s_gloss[n] = 0;
    ln->gloss_px = s_px * 3 / 5 < 20 ? 20 : s_px * 3 / 5;
    size_t at = 0;
    int rows = 0;
    while (at < n && rows < GLOSS_ROWS) {
        ln->gloss_brk[rows++] = (uint16_t)at;
        int64_t w = 0;
        size_t brk = at;
        while (at < n) {
            size_t step = codepoint_size(s_gloss + at, n - at);
            if (!step) { n = at; break; }
            char g[5];
            memcpy(g, s_gloss + at, step);
            g[step] = 0;
            w += ttf_text_width_px(ln->gloss_px, g);
            if (w > s_flow.width && at > brk) break;
            at += step;
        }
    }
    ln->gloss_brk[rows] = (uint16_t)(at < n ? at : n);
    s_gloss[ln->gloss_brk[rows]] = 0;
    ln->gloss_rows = rows;
}

// 折行时保留原文字节位置；CRLF 算一个段落边界。/ Preserve source offsets while wrapping; CRLF is one paragraph boundary.
static bool take_line_in_slot(size_t off, line_t* ln);

// 英文/数字按词折行：单词内部的字符（字母、数字、撇号、连字符前）不拆开。
// Latin words wrap whole: letters, digits and apostrophes inside a word stay together.
static bool word_glyph(const char* g, size_t n) {
    if (n == 1) {
        const unsigned char c = (unsigned char)g[0];
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '\'' || c == '-';
    }
    // 拉丁扩展字母（é、ü 等，U+00C0–U+024F）和右单引号 ’。/ Latin-1/Extended letters and the right single quote.
    if (n == 2) {
        const unsigned cp = ((unsigned)(g[0] & 0x1F) << 6) | (unsigned)(g[1] & 0x3F);
        return cp >= 0xC0 && cp <= 0x24F && cp != 0xD7 && cp != 0xF7;
    }
    return n == 3 && (unsigned char)g[0] == 0xE2 && (unsigned char)g[1] == 0x80 && (unsigned char)g[2] == 0x99;
}
// 正文用阅读字体：整行在阅读槽里量，逐字测宽只做递归加锁。/ Body text uses the reading font; a whole line is measured in that slot.
static bool take_line(size_t off, line_t* ln) {
    ttf_scope_t scope;
    ttf_scope_begin(&scope, TTF_SLOT_READ);
    bool ok = take_line_in_slot(off, ln);
    ttf_scope_end(&scope);
    return ok;
}
/* ---- AJie TXT 自动排版 / AJie TXT auto-format ----
 * 只在 TXT（没有块表）且打开“自动排版”时生效，且不改原文：软换行（硬折行留下的换行）在折行时当作不存在，
 * 空行连串被段落末尾吞掉。判断只看文本局部，所以排版、绘制和命中使用同一个结果。
 * Applies only to TXT (no block table) with auto-format on, and never rewrites the text: a soft newline (left over from
 * hard wrapping) is treated as absent while wrapping, and runs of blank lines are absorbed by the paragraph end. The
 * decision looks only at nearby text, so pagination, drawing and hit tests agree. */
static bool autofmt_on(void) { return s_style.autofmt && !s_block_count; }
static bool is_nl(char c) { return c == '\n' || c == '\r'; }
static size_t nl_len(size_t pos) { return s_text[pos] == '\r' && pos + 1 < s_len && s_text[pos + 1] == '\n' ? 2 : 1; }
// 行末是句末标点（句号、问叹号、引号收尾、省略号、冒号分号）：这一行大概率是段落末行。
// The line ends with sentence-ending punctuation: probably the last line of a paragraph.
static bool terminal_cp(uint32_t c) {
    switch (c) {
        case 0x3002: case 0xff01: case 0xff1f: case 0x2026: case 0x201d: case 0x2019: case 0x300d: case 0x300f: case 0xff09:
        case 0x2014: case 0xff1b: case 0xff1a: case 0x3011: case 0x300b: case '.': case '!': case '?': case ':': case ';':
        case '"': case ')':
            return true;
        default: return false;
    }
}
// 标题样的行（第X章…、序章等）不和上下行合并。/ Heading-like lines (第X章, 序章...) never merge with neighbors.
static bool looks_heading(const char* t, size_t n) {
    size_t i = 0;
    while (i < n && (t[i] == ' ' || t[i] == '\t')) ++i;
    if (n - i >= 3 && !memcmp(t + i, "第", 3)) {
        i += 3;
        for (int k = 0; k < 8 && i + 3 <= n; ++k) {
            const unsigned char c = (unsigned char)t[i];
            if (c >= '0' && c <= '9') { ++i; continue; }
            if (i + 3 > n) return false;
            static const char* const kN = "零一二三四五六七八九十百千万两";
            char tok[4] = { t[i], t[i + 1], t[i + 2], 0 };
            if (strstr(kN, tok)) { i += 3; continue; }
            return strstr("章节卷回集部篇", tok) != NULL;
        }
        return false;
    }
    static const char* const k[] = { "序章", "楔子", "引子", "前言", "后记", "尾声", "番外", "终章", "附录", "序言", "Chapter", "CHAPTER" };
    for (size_t j = 0; j < sizeof(k) / sizeof(k[0]); ++j) { const size_t l = strlen(k[j]); if (n - i >= l && !memcmp(t + i, k[j], l)) return true; }
    return false;
}
// 位置 pos 的换行（\r、\n 或 \r\n 的开头）是不是软换行。/ Is the newline starting at pos a soft one?
static bool soft_nl(size_t pos) {
    if (!autofmt_on() || pos >= s_len || !is_nl(s_text[pos])) return false;
    const size_t next = pos + nl_len(pos);
    if (next >= s_len || is_nl(s_text[next]) || lead_blank(s_text + next, s_len - next)) return false;  // 末尾 / 空行 / 缩进段 / EOF, blank, indented
    size_t e = next;
    {   // 下一行的起头是标题就不合并。/ The next line starting a heading is not merged.
        size_t le = e;
        while (le < s_len && le - e < 40 && !is_nl(s_text[le])) ++le;
        if (looks_heading(s_text + e, le - e)) return false;
    }
    // 回扫本行（原文一行）：数字数，取最后一个字。/ Scan this source line back: count glyphs, take the last one.
    size_t ls = pos;
    while (ls > 0 && !is_nl(s_text[ls - 1])) --ls;
    if (pos - ls < 12) return false;   // 太短像标题或对白，不合并 / too short: a title or a line of dialogue
    size_t le = ls;
    int glyphs = 0;
    while (le < pos && glyphs < 400) { const size_t n = codepoint_size(s_text + le, pos - le); if (!n) return false; le += n; ++glyphs; }
    if (glyphs < 10) return false;
    if (looks_heading(s_text + ls, pos - ls < 40 ? pos - ls : 40)) return false;
    size_t last = pos;
    while (last > ls && ((unsigned char)s_text[last - 1] & 0xc0) == 0x80) --last;
    if (last > ls) --last;
    if (last >= pos) return false;
    char g[5] = {0};
    const size_t gn = codepoint_size(s_text + last, pos - last);
    if (!gn || gn > 4) return false;
    memcpy(g, s_text + last, gn);
    return !terminal_cp(glyph_cp(g));
}
// 是否一段的第一行：前一个字节是换行，且那个换行不是软换行。/ Is `off` a paragraph start: preceded by a newline that is not soft.
static bool para_start_at(size_t off) {
    if (off == 0) return true;
    if (!is_nl(s_text[off - 1])) return false;
    size_t pos = off - 1;
    if (s_text[pos] == '\n' && pos > 0 && s_text[pos - 1] == '\r') --pos;
    return !soft_nl(pos);
}
// 段末换行之后连续的空行（只有空白）一并吞掉，返回新的下一行起点。/ Absorb blank-only lines after a paragraph end.
static size_t absorb_blank_lines(size_t next, size_t limit) {
    if (!autofmt_on()) return next;
    for (;;) {
        size_t p = next, n;
        while (p < limit && (n = lead_blank(s_text + p, limit - p))) p += n;
        if (p < limit && is_nl(s_text[p])) { next = p + nl_len(p); continue; }
        return next;
    }
}
// 本行第 at 字节在原文里的偏移：加上被合并掉的软换行字节。/ Source offset of byte `at` of the line: add the merged-away newline bytes.
static size_t src_off(const line_t* ln, size_t at) {
    size_t off = ln->start + at;
    for (int i = 0; i < ln->nskip; ++i) if (ln->skip_pos[i] <= at) off += ln->skip_len[i];
    return off;
}
// 两个相邻字之间能不能被两端对齐加宽。/ May justification widen the gap between two adjacent glyphs?
static bool opp_between(const char* gi, size_t ni, const char* gj, size_t nj) {
    if (word_glyph(gi, ni) && word_glyph(gj, nj)) return false;
    if (cp_no_start(glyph_cp(gj)) || cp_no_end(glyph_cp(gi))) return false;
    return true;
}
// 本行各字的起点（按字节下标写进 s_xs，s_xs[len] 是行尾）：缩进 + 逐字取整的字宽 + 字距 + 中西文间距 + 两端对齐分摊。
// 排版量宽、绘制、命中和划线都用它，所以位置完全一致。
// Start x of each glyph (by byte index in s_xs; s_xs[len] is the line end): indent + rounded glyph widths + tracking +
// CJK-Latin gaps + justification. Pagination, drawing, hit tests and marks all use it, so positions agree.
static void line_xs(const line_t* ln) {
    const size_t n = strlen(s_line);
    const int trk = s_vert ? 0 : s_style.track, px = ln->px;
    int x = ln->indent, opp_k = 0, prev_cls = 0;
    size_t pat = 0, pn = 0;
    for (size_t at = 0; at < n;) {
        size_t step = codepoint_size(s_line + at, n - at);
        if (!step) break;
        char g[5];
        memcpy(g, s_line + at, step);
        g[step] = 0;
        const int cls = glyph_cls(g, step);
        if (!s_vert && s_style.autospace) x += cls_gap(prev_cls, cls, px);
        if (pn && ln->nopp && ln->just && opp_between(s_line + pat, pn, g, step)) {
            ++opp_k;
            x += ln->just * opp_k / ln->nopp - ln->just * (opp_k - 1) / ln->nopp;
        }
        s_xs[at] = (int16_t)x;
        x += glyph_adv(px, g) + trk;
        prev_cls = cls; pat = at; pn = step;
        at += step;
    }
    s_xs[n] = (int16_t)x;
}
static bool take_line_in_slot(size_t off, line_t* ln) {
    const blk_t* block = block_at(off);
    ln->heading = block && block->heading;
    ln->px = s_px + (ln->heading ? 8 : 0);
    ln->indent = 0;
    ln->gloss_rows = 0;
    ln->just = 0;
    ln->nopp = 0;
    ln->nskip = 0;
    size_t limit = block ? block->offset + block->len : s_len;
    size_t end = off, used = 0;
    ln->start = off;
    int64_t width = 0;
    s_line[0] = 0;
    ln->paragraph_end = false;
    if (block && (block->image || block->image_src)) {
        ln->heading = false;
        ln->next = limit + (limit < s_len && s_text[limit] == '\n');
        return ln->next > off;
    }
    // 段首按样式处理缩进：保留原样，或去掉原有空白后统一缩进 N 字/顶格。
    // Paragraph starts follow the style: keep as is, or strip existing blanks and indent N ems / start flush.
    bool para_start = para_start_at(off);
    const int trk = s_vert ? 0 : s_style.track;
    const bool autosp = !s_vert && s_style.autospace;
    if (para_start && s_style.indent != BOOK_INDENT_KEEP) {
        size_t n;
        while (end < limit && (n = lead_blank(s_text + end, limit - end))) end += n;
        // 自动排版下，标题样的行（第X章…）顶格不缩进。/ With auto-format, heading-like lines (第X章...) stay flush.
        const bool title_like = autofmt_on() && looks_heading(s_text + end, limit - end < 40 ? limit - end : 40);
        if (s_style.indent == BOOK_INDENT_ON && !ln->heading && !title_like) {
            const int em = s_style.indent_em ? s_style.indent_em - 1 : 2;
            ln->indent = em * ln->px;
        }
        width = ln->indent;
    }
    ln->start = end;
    // 最近几个字的“放进之前”状态，避头尾要把它们退回下一行。/ State before each of the last few glyphs, for pushing them down.
    size_t h_end[4], h_used[4];
    int64_t h_w[4];
    bool h_open[4];
    int hn = 0;
    size_t brk_end = 0, brk_used = 0;  // 最近一个可断行位置 / Last place a line may break
    int64_t brk_width = 0;
    bool prev_word = false, prev_hyphen = false;
    int prev_cls = 0;
    bool soft_stop = false;
    const int hang_px = s_style.hang ? (ln->px / 2 < 24 ? ln->px / 2 : 24) : 0;
rescan:
    while (end < limit && s_text[end] != '\r' && s_text[end] != '\n') {
        size_t n = codepoint_size(s_text + end, s_len - end);
        if (!n) return false;
        if (used + n >= LINE_CAP) break;
        // 字体逐字取整后累加 advance；单字测量避免反复扫描整行前缀。
        // Font advances are rounded per glyph and summed; measure each glyph once instead of every prefix.
        char glyph[5];
        memcpy(glyph, s_text + end, n);
        glyph[n] = 0;
        // 折行后新行开头的英文空格不画。/ Skip ASCII spaces at the start of a wrapped (non-paragraph) line.
        if (!used && !para_start && n == 1 && glyph[0] == ' ') {
            end += 1;
            ln->start = end;
            continue;
        }
        const bool cur_word = word_glyph(glyph, n);
        const int cur_cls = glyph_cls(glyph, n);
        // 两个词内字符之间不能断（连字符后可以断）。/ No break between two word glyphs (except after a hyphen).
        if (used && (!(prev_word && cur_word) || prev_hyphen)) { brk_end = end; brk_used = used; brk_width = width; }
        int64_t candidate = width + glyph_adv(ln->px, glyph) + trk + (autosp && used ? cls_gap(prev_cls, cur_cls, ln->px) : 0);
        if (candidate < 0) return false;
        if (candidate > s_flow.width && !(hang_px && used && cp_hangable(glyph_cp(glyph)) && candidate - s_flow.width <= hang_px)) {
            if (!used) {
                // 缩进挤掉了第一个字就不缩进。/ Drop the indent if it pushes out the first glyph.
                if (ln->indent) { ln->indent = 0; width = 0; continue; }
                return false;
            }
            // 正好断在单词中间：退回到这个词开头（整词比一行还长时照旧按字断）。
            // Breaking inside a word: back up to its start (a word longer than the line still breaks by glyph).
            if (cur_word && prev_word && !prev_hyphen && brk_used) {
                end = brk_end; used = brk_used; width = brk_width; s_line[used] = 0;
                break;
            }
            // 避头尾：行首不能是句读/收括号，行尾不能是开括号；行里至少留一个字时把上一字（最多两个）挪下去。
            // Kinsoku: a line may not start with closing marks nor end with an opener; push up to two glyphs down while one remains.
            if (!s_style.no_kinsoku) {
                bool push = cp_no_start(glyph_cp(glyph)) || (hn && h_open[hn - 1]);
                for (int guard = 0; push && hn > 0 && h_used[hn - 1] > 0 && guard < 2; ++guard) {
                    --hn;
                    end = h_end[hn]; used = h_used[hn]; width = h_w[hn]; s_line[used] = 0;
                    push = hn && h_open[hn - 1];
                }
            }
            break;
        }
        if (hn == 4) { for (int k = 0; k < 3; ++k) { h_end[k] = h_end[k + 1]; h_used[k] = h_used[k + 1]; h_w[k] = h_w[k + 1]; h_open[k] = h_open[k + 1]; } hn = 3; }
        h_end[hn] = end; h_used[hn] = used; h_w[hn] = width; h_open[hn] = cp_no_end(glyph_cp(glyph));
        ++hn;
        prev_word = cur_word;
        prev_hyphen = n == 1 && glyph[0] == '-';
        prev_cls = cur_cls;
        width = candidate;
        memcpy(s_line + used, glyph, n);
        used += n;
        s_line[used] = 0;
        end += n;
    }
    // 软换行：硬折行留下的换行不换段，接着往下排。汉字直接连上；西文用一个空格接（原文的 \n 就当那个空格，\r 记作跳过）。
    // Soft newline: a hard-wrap leftover does not end the paragraph, keep going. CJK joins directly; Latin joins with a space
    // (the source \n stands for it, a preceding \r is recorded as skipped).
    if (end < limit && is_nl(s_text[end]) && soft_nl(end) && ln->nskip < LINE_SKIPS - 1 && used + 4 < LINE_CAP) {
        const size_t nl = nl_len(end);
        const size_t nxt = end + nl;
        const bool latin_join = used > 0 && word_glyph(s_line + used - 1, 1) && nxt < limit && word_glyph(s_text + nxt, 1);
        if (latin_join) {
            if (nl == 2) { ln->skip_pos[ln->nskip] = (uint16_t)used; ln->skip_len[ln->nskip++] = 1; }
            if (width + glyph_adv(ln->px, " ") + trk <= s_flow.width) {
                s_line[used++] = ' ';
                s_line[used] = 0;
                width += glyph_adv(ln->px, " ") + trk;
                prev_word = false; prev_hyphen = false; prev_cls = 0;
                brk_end = nxt; brk_used = used; brk_width = width;
                hn = 0;
                end = nxt;
                goto rescan;
            }
            if (nl == 2) --ln->nskip;
            soft_stop = true;   // 这里放不下空格：换行，下一行从这个换行符起 / the space does not fit: wrap here, the next line starts at this newline
        } else {
            ln->skip_pos[ln->nskip] = (uint16_t)used;
            ln->skip_len[ln->nskip++] = (uint8_t)nl;
            end = nxt;
            goto rescan;
        }
    }
    ln->next = end;
    if (!soft_stop && end < s_len && (s_text[end] == '\r' || s_text[end] == '\n')) {
        ln->next = end + 1;
        if (s_text[end] == '\r' && ln->next < s_len && s_text[ln->next] == '\n') ln->next++;
        ln->paragraph_end = true;
        ln->next = absorb_blank_lines(ln->next, limit);
    }
    // 两端对齐：只对折行而成的行（不是段末行）、横排、非标题；加宽不超过每缝字号的 1/3，否则保持原样。
    // Justification: only wrapped (non-final) horizontal non-heading lines; each gap may widen by at most a third of the size.
    if (s_style.justify && !s_vert && !ln->heading && !ln->paragraph_end && end < limit && s_line[0] && width < s_flow.width) {
        const int extra = (int)(s_flow.width - width);
        int opp = 0;
        const size_t len = strlen(s_line);
        size_t pat = 0, pn = 0;
        for (size_t at = 0; at < len;) {
            size_t step = codepoint_size(s_line + at, len - at);
            if (!step) break;
            if (pn && opp_between(s_line + pat, pn, s_line + at, step)) ++opp;
            pat = at; pn = step; at += step;
        }
        if (opp > 0 && extra <= opp * ln->px / 3) { ln->just = (int16_t)extra; ln->nopp = (uint16_t)opp; }
    }
    if (ln->paragraph_end || ln->next >= limit) make_gloss(ln, end);
    return ln->next > off;
}

bool book_layout_build(const char* utf8, size_t len, EpdRect rect, int px) {
    return book_layout_build_blocks(utf8, len, NULL, 0, rect, px);
}

bool book_layout_build_blocks(const char* utf8, size_t len, const blk_t* blocks, size_t count, EpdRect rect, int px) {
    return book_layout_begin_blocks(utf8, len, blocks, count, rect, px) && book_layout_extend(PAGE_MAX);
}

bool book_layout_begin_blocks(const char* utf8, size_t len, const blk_t* blocks, size_t count, EpdRect rect, int px) {
    book_layout_free();
    s_style = s_next_style;
    if ((!utf8 && len) || len == SIZE_MAX || px <= 0 || px > INT_MAX / 3 ||
        rect.width <= 0 || rect.height <= 0 || rect.x < 0 || rect.y < 0 ||
        rect.x > INT_MAX - rect.width || rect.y > INT_MAX - rect.height) return false;
    int line_height = line_pitch(px);
    if (line_height > rect.height) return false;
    for (size_t off = 0; off < len;) {
        size_t n = codepoint_size(utf8 + off, len - off);
        if (!n) return false;
        off += n;
    }
    if (count) {
        if (!blocks || count > HTML_TEXT_MAX_BLOCKS) return false;
        size_t expected = 0;
        for (size_t i = 0; i < count; ++i) {
            const blk_t* b = &blocks[i];
            if (b->image && (!b->image_width || !b->image_height)) return false;
            if (b->offset != expected || b->offset >= len || !b->len || b->len > len - b->offset ||
                ((unsigned char)utf8[b->offset] & 0xc0) == 0x80) return false;
            size_t end = b->offset + b->len;
            if (i + 1 < count) {
                if (end >= len || utf8[end] != '\n') return false;
                expected = end + 1;
            } else if (end != len) return false;
        }
    }
    s_blocks = blocks;
    s_block_count = count;
    s_text = utf8;
    s_len = len;
    s_px = px;
    s_rect = rect;
    s_vert = s_style.vertical != 0;
    s_flow = s_vert ? (EpdRect){rect.x, rect.y, rect.height, rect.width} : rect;
    if (s_vert && line_height > rect.width) goto fail;
    s_line = heap_caps_malloc((len < LINE_CAP ? len : LINE_CAP) + 1, PSRAM_CAPS);
    s_xs = heap_caps_malloc(((len < LINE_CAP ? len : LINE_CAP) + 2) * sizeof(int16_t), PSRAM_CAPS);
    if (!s_vert && s_style.gloss && s_gloss_fn) s_gloss = heap_caps_malloc(GLOSS_CAP + 1, PSRAM_CAPS);
    if (!s_line || !s_xs || !append_page(0)) goto fail;
    return book_layout_extend(2);
fail:
    book_layout_free();
    return false;
}

// bg=true：后台线程调用。遇到还没探测的插图（要读图头，只能主线程做）或释义行（词典不线程安全）就停下返回 0；出错不释放排版，
// 返回 -1，由主线程的同步路径再试并按老办法处理。
// bg=true: called by the background task. It stops with 0 at an unprobed illustration (the header read is main-task only)
// or with gloss rows (the dictionary is not thread safe); on an error it keeps the layout and returns -1 so the main
// task's synchronous path retries and handles it the old way.
static int extend_impl(size_t pages, bool bg) {
    if (!s_count) return bg ? 0 : false;
    if (!pages || s_complete) return 1;
    if (bg && !s_vert && s_style.gloss && s_gloss_fn) return 0;
#ifdef LAYOUT_PROF
    const int64_t prof_t0 = esp_timer_get_time();
    s_prof_adv_us = 0; s_prof_adv_n = 0;
    uint32_t prof_lines = 0;
    const size_t prof_p0 = book_layout_page_count();
#endif
    size_t target = pages > PAGE_MAX - book_layout_page_count() ? PAGE_MAX : book_layout_page_count() + pages;
    while (s_scan < s_len) {
        line_t ln;
        if (!take_line(s_scan, &ln)) goto fail;
        const blk_t* block = block_at(s_scan);
        // 排到还没探测过的插图时才读图头；块表由调用方分配，回调可写尺寸。
        // Probe an unprobed illustration only when reached; the caller allocated the blocks, so the sizer may write sizes.
        if (s_sizer && block && block->image_src && !block->image && !block->image_probed) {
            if (bg) return 0;  // 读图头只能在主线程做 / Reading the image header is main-task only
            s_sizer((blk_t*)block, s_sizer_user);
        }
#ifdef LAYOUT_PROF
        ++prof_lines;
#endif
        int line_height = row_height(block, ln.px) + gloss_height(&ln);
        if (line_height > s_flow.height) goto fail;
        bool big;
        line_height = place_height(block, line_height, s_used, &big);
        if (s_used + line_height > s_flow.height || (big && s_used > 0)) {
            // 孤行寡行：①下一行是多行段的末行（单独去下一页 = 寡行）②本页最后一行是段首（单独留在页尾 = 孤行）
            // ③本页最后一行是标题（标题不落页尾）。满足就把本页最后一行挪到下一页（最多挪两行），页上至少留两行。
            // Widow-orphan: (1) the next row is the last line of a multi-line paragraph (alone on the next page = widow),
            // (2) the page's last row starts a paragraph that continues (alone at the foot = orphan), (3) the last row is
            // a heading (no heading at the foot). Then move the page's last row to the next page (at most two rows), keeping two rows.
            if (!s_style.no_widow && !big && !is_picture(block)) {
                int moved = 0;
                while (moved < 2 && s_rows >= 3 && s_hist[0].plain) {
                    const bool widow = moved == 0 && (ln.paragraph_end || ln.next >= s_len) && !s_prev_pe;
                    const bool orphan = s_hist[0].first && !s_hist[0].pe;
                    if (!(widow || orphan || s_hist[0].heading)) break;
                    s_scan = s_hist[0].start;
                    s_used = s_hist[0].used_before;
                    --s_rows;
                    s_last_gap = s_hist[1].gap;
                    s_prev_pe = s_hist[0].first;
                    s_hist[0] = s_hist[1];
                    s_hist[1] = s_hist[2];
                    memset(&s_hist[2], 0, sizeof(s_hist[2]));
                    ++moved;
                }
                if (moved) {
                    close_page();
                    if (!append_page(s_scan)) goto fail;
                    s_used = 0;
                    if (book_layout_page_count() >= target) return 1;
                    continue;  // 从被挪的那一行重新排起 / Lay out again from the moved row
                }
            }
            close_page();
            if (!append_page(s_scan)) goto fail;
            s_used = 0;
            if (book_layout_page_count() >= target) {
#ifdef LAYOUT_PROF
                ESP_LOGI("layout", "%s extend +%u pages lines=%u adv_calls=%u adv=%lld us total=%lld us just=%d kin=%d track=%d auto=%d",
                         bg ? "bg" : "sync", (unsigned)(book_layout_page_count() - prof_p0), (unsigned)prof_lines, (unsigned)s_prof_adv_n,
                         (long long)s_prof_adv_us, (long long)(esp_timer_get_time() - prof_t0), (int)s_style.justify,
                         (int)!s_style.no_kinsoku, (int)s_style.track, (int)s_style.autospace);
#endif
                return 1;
            }
            // 换页后按空页重新定高（大图在空页上不缩）。/ Re-place on the empty page (a big image does not shrink there).
            line_height = place_height(block, row_height(block, ln.px) + gloss_height(&ln), 0, &big);
        }
        const int64_t used_before = s_used;
        const bool first_row = s_prev_pe;
        s_used += line_height;
        ++s_rows;
        if (big) { s_used = s_flow.height; s_last_gap = 0; }  // 大图后另起一页 / Start a new page after a big image
        else { s_last_gap = row_gap(block, &ln, line_height); s_used += s_last_gap; }
        s_hist[2] = s_rows > 2 ? s_hist[1] : (row_rec_t){0};
        s_hist[1] = s_rows > 1 ? s_hist[0] : (row_rec_t){0};
        s_hist[0] = (row_rec_t){ .start = s_scan, .used_before = used_before, .gap = s_last_gap, .first = first_row,
                                 .pe = ln.paragraph_end, .heading = ln.heading, .plain = !big && !is_picture(block) };
        s_prev_pe = ln.paragraph_end || big || is_picture(block);
        s_scan = ln.next;
    }
    __sync_synchronize();
    s_complete = true;
    return 1;
fail:
    if (bg) return -1;
    book_layout_free();
    return 0;
}

bool book_layout_extend(size_t pages) { return extend_impl(pages, false) > 0; }
int book_layout_extend_bg(size_t pages) { return extend_impl(pages, true); }

size_t book_layout_page_count(void) { return s_count ? s_count - !s_complete : 0; }
bool book_layout_complete(void) { return s_complete; }

size_t book_layout_page_start_offset(size_t page) {
    return page < s_count ? s_pages[page] : s_len;
}

size_t book_layout_page_for_offset(size_t off) {
    size_t lo = 0, hi = book_layout_page_count();
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (s_pages[mid] <= off) lo = mid;
        else hi = mid;
    }
    return lo;
}

/* ---- 逐行遍历一页 / Walk the rows of one page ---- */

typedef struct {
    const blk_t* block;  ///< 所属块 / Owning block
    line_t ln;           ///< 行信息（s_line 是本行文字）/ Line info (s_line holds its text)
    int top, height;     ///< 相对版心的行顶与行高 / Row top and height relative to the body
} row_t;
typedef bool (*row_fn)(const row_t* row, void* user);

static bool page_valid(size_t page, EpdRect rect) {
    return page < book_layout_page_count() && rect.width == s_rect.width && rect.height == s_rect.height &&
           rect.x >= 0 && rect.y >= 0 && rect.x <= INT_MAX - rect.width && rect.y <= INT_MAX - rect.height;
}
// 返回 false 表示回调要求停止。/ False when the visitor asked to stop.
static bool walk_page(size_t page, row_fn fn, void* user) {
    size_t off = s_pages[page];
    size_t end = page + 1 < s_count ? s_pages[page + 1] : s_len;
    int64_t used = 0;
    // 纵向对齐：第 i 行下移 extra*i/(n-1)，末行贴底。/ Justification: row i moves down extra*i/(n-1); the last row sits on the bottom.
    const int extra = (int)(s_fill[page] >> 16), rows = (int)(s_fill[page] & 0xFFFF);
    int index = 0;
    while (off < end) {
        row_t row;
        if (!take_line(off, &row.ln)) return true;
        row.block = block_at(off);
        bool big;
        row.height = place_height(row.block, row_height(row.block, row.ln.px) + gloss_height(&row.ln), used, &big);
        if (used + row.height > s_flow.height) return true;
        int shift = rows >= 2 && index < rows ? extra * index / (rows - 1) : 0;
        ++index;
        // 独占一页的大图上下居中。/ A big image alone on its page is centered vertically.
        row.top = big && used == 0 ? (s_flow.height - row.height) / 2 : (int)used + shift;
        if (!fn(&row, user)) return false;
        used += row.height;
        if (big) used = s_flow.height;
        else used += row_gap(row.block, &row.ln, row.height);
        off = row.ln.next;
    }
    return true;
}

// 一行在屏上的整块：横排是横条；竖排是一列（从右往左数第 top 像素起）。/ A row's box on screen: a band when
// horizontal; a column when vertical (counted from the right edge).
static EpdRect row_box(EpdRect rect, int top, int height) {
    if (!s_vert) return (EpdRect){rect.x, rect.y + top, rect.width, height};
    return (EpdRect){rect.x + rect.width - top - height, rect.y, height, rect.height};
}
// 屏幕坐标转流向坐标（竖排：沿列向下为 x，从右边往左为 y）。/ Screen to flow coordinates (vertical: down the column is x,
// leftward from the right edge is y).
static void to_flow(EpdRect rect, int* x, int* y) {
    if (!s_vert) return;
    int fx = rect.x + (*y - rect.y), fy = rect.y + (rect.x + rect.width - 1 - *x);
    *x = fx; *y = fy;
}
static EpdRect flow_rect(EpdRect rect) { return s_vert ? (EpdRect){rect.x, rect.y, rect.height, rect.width} : rect; }

#if BOOK_CAN_ROTATE
// 在当前坐标系里把一个字顺时针转 90° 画在 (xc 列中心, ytop 起)。/ Draw one glyph rotated 90 degrees clockwise,
// centered on column xc starting at ytop, in the current coordinate system.
static void draw_rotated(uint8_t* fb, int xc, int ytop, int px, const char* g) {
    const enum EpdRotation r0 = epd_get_rotation();
    const int w = epd_rotated_display_width();
    epd_set_rotation((enum EpdRotation)(((int)r0 + 1) & 3));
    const int baseline = w - 1 - xc + ttf_ascender_px(px) - px / 2;
    ttf_draw_text_px(fb, ytop, baseline, px, g, EPD_DRAW_ALIGN_LEFT, 0, 15);
    epd_set_rotation(r0);
}
#endif
// 竖排一列：逐字直立 / 移位 / 旋转。/ One vertical column: each glyph upright, shifted or rotated.
static void draw_column(uint8_t* fb, EpdRect rect, const row_t* row) {
    const int px = row->ln.px, asc = ttf_ascender_px(px);
    const int xc = rect.x + rect.width - row->top - px / 2 - (line_pitch(px) - px) / 4;
    int y = rect.y + row->ln.indent;
    const size_t n = strlen(s_line);
    for (size_t at = 0; at < n;) {
        size_t step = codepoint_size(s_line + at, n - at);
        if (!step) break;
        char g[5];
        memcpy(g, s_line + at, step);
        g[step] = 0;
        const int cls = vclass(glyph_cp(g)), adv = glyph_adv(px, g);
        if (cls == V_ROTATE) {
#if BOOK_CAN_ROTATE
            draw_rotated(fb, xc, y, px, g);
#else
            ttf_draw_text_px(fb, xc - adv / 2, y + asc, px, g, EPD_DRAW_ALIGN_LEFT, 0, 15);
#endif
        } else {
            const int w = ttf_text_width_px(px, g);
            const int dx = cls == V_SHIFT ? px / 2 : 0, dy = cls == V_SHIFT ? -px / 2 : 0;
            ttf_draw_text_px(fb, xc - w / 2 + dx, y + asc + dy, px, g, EPD_DRAW_ALIGN_LEFT, 0, 15);
        }
        y += adv;
        at += step;
    }
}

typedef struct { uint8_t* fb; EpdRect rect; } draw_ctx_t;
static bool draw_row(const row_t* row, void* user) {
    draw_ctx_t* d = user;
    const blk_t* block = row->block;
    EpdRect rect = d->rect;
    if (s_vert && block && (block->image || block->image_src)) {
        // 竖排插图：整列里等比放下。/ Vertical illustration: fitted into the whole column.
        EpdRect box = row_box(rect, row->top, row->height);
        bool drawn = block->image_src && !block->image && s_drawer &&
                     s_drawer(d->fb, (size_t)(block - s_blocks), box, s_drawer_user);
        if (!drawn) {
            EpdRect ph = {box.x + 4, box.y + 8, box.width - 8, box.height - 16};
            draw_placeholder(d->fb, block, ph);
        }
        return true;
    }
    if (s_vert) { if (s_line[0]) draw_column(d->fb, rect, row); return true; }
    if (block && block->image) {
        int image_width, image_height;
        image_size(block, &image_width, &image_height);
        int left = rect.x + (rect.width - image_width) / 2;
        for (int y = 0; y < image_height; ++y) for (int x = 0; x < image_width; ++x) {
            size_t src = (size_t)((int64_t)y * block->image_height / image_height) * block->image_width +
                         (size_t)((int64_t)x * block->image_width / image_width);
            epd_draw_pixel(left + x, rect.y + row->top + y, block->image[src], d->fb);
        }
    } else if (block && block->image_src) {
        EpdRect box = {rect.x, rect.y + row->top, rect.width, row->height};
        bool drawn = s_drawer && s_drawer(d->fb, (size_t)(block - s_blocks), box, s_drawer_user);
        if (!drawn) draw_placeholder(d->fb, block, placeholder_rect(rect, row->top, row->height));
    } else if (s_line[0]) {
        const int base = rect.y + row->top + ttf_ascender_px(row->ln.px);
        if (s_style.track || row->ln.just || s_style.autospace) {
            // 字距、自动间距或两端对齐：逐字按排版算好的位置画。/ Tracking, auto-spacing or justification: draw glyph by glyph at the computed x.
            line_xs(&row->ln);
            const size_t n = strlen(s_line);
            for (size_t at = 0; at < n;) {
                size_t step = codepoint_size(s_line + at, n - at);
                if (!step) break;
                char g[5];
                memcpy(g, s_line + at, step);
                g[step] = 0;
                if (!(step == 1 && g[0] == ' ')) ttf_draw_text_px(d->fb, rect.x + s_xs[at], base, row->ln.px, g, EPD_DRAW_ALIGN_LEFT, 0, 15);
                at += step;
            }
        } else {
            ttf_draw_text_px(d->fb, rect.x + row->ln.indent, base, row->ln.px, s_line, EPD_DRAW_ALIGN_LEFT, 0, 15);
        }
    }
    // 释义：段末行下方小字，左边一道细竖线标出是附注。/ Gloss: small text under the paragraph's last line, with a
    // thin bar on the left marking it as a note.
    if (row->ln.gloss_rows) {
        const int gpx = row->ln.gloss_px, pitch = gloss_pitch(gpx);
        int gy = rect.y + row->top + line_pitch(row->ln.px);
        epd_fill_rect((EpdRect){rect.x, gy + 2, 3, row->ln.gloss_rows * pitch - 4}, 0, d->fb);
        for (int r = 0; r < row->ln.gloss_rows; ++r) {
            char line[GLOSS_CAP + 1];
            size_t a = row->ln.gloss_brk[r], b = row->ln.gloss_brk[r + 1];
            if (b <= a) break;
            memcpy(line, s_gloss + a, b - a);
            line[b - a] = 0;
            ttf_draw_text_px(d->fb, rect.x + 12, gy + r * pitch + ttf_ascender_px(gpx), gpx, line, EPD_DRAW_ALIGN_LEFT, 0, 15);
        }
    }
    return true;
}
void book_layout_draw_page(uint8_t* fb, size_t page, EpdRect rect, int px) {
    if (!fb || px != s_px || !page_valid(page, rect)) return;
    draw_ctx_t d = {fb, rect};
    // 正文和插图占位字都用阅读字体。/ Body text and image placeholder labels use the reading font.
    ttf_scope_t scope;
    ttf_scope_begin(&scope, TTF_SLOT_READ);
    walk_page(page, draw_row, &d);
    ttf_scope_end(&scope);
}

typedef struct { EpdRect rect; int x, y; EpdRect* hit; size_t found; } hit_ctx_t;
static bool hit_row(const row_t* row, void* user) {
    hit_ctx_t* h = user;
    const blk_t* block = row->block;
    if (block && block->image_src && !block->image) {
        EpdRect area = s_vert ? row_box(h->rect, row->top, row->height) : placeholder_rect(h->rect, row->top, row->height);
        if (h->x >= area.x && h->x < area.x + area.width && h->y >= area.y && h->y < area.y + area.height) {
            if (h->hit) *h->hit = area;
            h->found = (size_t)(block - s_blocks);
            return false;
        }
    }
    return true;
}
size_t book_layout_image_at(size_t page, EpdRect rect, int x, int y, EpdRect* hit) {
    if (!page_valid(page, rect) || x < rect.x || y < rect.y || x >= rect.x + rect.width || y >= rect.y + rect.height)
        return SIZE_MAX;
    hit_ctx_t h = {rect, x, y, hit, SIZE_MAX};  // 竖排在 hit_row 里按屏幕整列比 / Vertical compares whole screen columns in hit_row
    walk_page(page, hit_row, &h);
    return h.found;
}

typedef struct { size_t* out; size_t max, n; } list_ctx_t;
static bool list_row(const row_t* row, void* user) {
    list_ctx_t* l = user;
    if (row->block && row->block->image_src && !row->block->image) {
        if (l->n < l->max) l->out[l->n] = (size_t)(row->block - s_blocks);
        ++l->n;
    }
    return true;
}
size_t book_layout_page_images(size_t page, size_t* out, size_t max) {
    if (page >= book_layout_page_count()) return 0;
    list_ctx_t l = {out, max, 0};
    walk_page(page, list_row, &l);
    return l.n;
}

/* ---- AJie：选词、划线与搜索高亮 / AJie: word selection, highlights and search marks ----
 * 与绘制同一套逐行遍历，字宽按排版时的逐字取整累加，所以命中和下划线落在画出来的字上。
 * Same row walk as drawing, with per-glyph rounded advances as in pagination, so hits and underlines land on the
 * drawn glyphs. */

typedef struct {
    EpdRect rect;
    int x, y;
    size_t found;
    int best_dist;
} text_hit_t;
static bool text_hit_row(const row_t* row, void* user) {
    text_hit_t* h = user;
    if (is_picture(row->block) || !s_line[0]) return true;
    const int top = h->rect.y + row->top, bottom = top + row->height;
    int dist = h->y < top ? top - h->y : h->y >= bottom ? h->y - bottom + 1 : 0;
    if (dist > row->height || dist >= h->best_dist) return true;
    h->best_dist = dist;
    line_xs(&row->ln);
    size_t at = 0, n = strlen(s_line), last = 0;
    while (at < n) {
        size_t step = codepoint_size(s_line + at, n - at);
        if (!step) break;
        last = at;
        if (h->x < h->rect.x + s_xs[at + step]) break;
        at += step;
    }
    h->found = src_off(&row->ln, at < n ? at : last);
    return dist != 0;
}
size_t book_layout_text_at(size_t page, EpdRect rect, int x, int y) {
    if (!page_valid(page, rect)) return SIZE_MAX;
    to_flow(rect, &x, &y);
    text_hit_t h = {flow_rect(rect), x, y, SIZE_MAX, INT_MAX};
    ttf_scope_t scope;
    ttf_scope_begin(&scope, TTF_SLOT_READ);
    walk_page(page, text_hit_row, &h);
    ttf_scope_end(&scope);
    return h.found;
}

typedef struct {
    EpdRect rect;
    size_t lo, hi;
    book_layout_span_fn fn;
    void* user;
    EpdRect real;   ///< 屏幕版心（竖排换算用）/ Screen body (for the vertical mapping)
} span_ctx_t;
static bool span_row(const row_t* row, void* user) {
    span_ctx_t* c = user;
    if (is_picture(row->block) || !s_line[0]) return true;
    const size_t n = strlen(s_line), start = row->ln.start;
    if (start >= c->hi) return false;
    if (src_off(&row->ln, n) <= c->lo) return true;
    line_xs(&row->ln);
    int x0 = -1, x1 = -1;
    for (size_t at = 0; at < n;) {
        size_t step = codepoint_size(s_line + at, n - at);
        if (!step) break;
        size_t off = src_off(&row->ln, at);
        if (off >= c->lo && off < c->hi) {
            if (x0 < 0) x0 = c->rect.x + s_xs[at];
            x1 = c->rect.x + s_xs[at + step];
        }
        at += step;
    }
    if (x0 >= 0 && x1 > x0) {
        const int top = c->rect.y + row->top;
        const int baseline = top + ttf_ascender_px(row->ln.px);
        int h = row->ln.px + row->ln.px / 4;
        if (h > row->height) h = row->height;
        if (s_vert) {
            // 流向矩形转回屏幕上的一段字列。/ Map the flow span back to a run of the column on screen.
            // 与 draw_column 同一列中心。/ Same column center as draw_column.
            const EpdRect real = c->real;
            const int px = row->ln.px, pitch = line_pitch(px);
            const int left = real.x + real.width - row->top - px - (pitch - px) / 4 - px / 16;
            c->fn((EpdRect){left, real.y + (x0 - c->rect.x), px + px / 8, x1 - x0}, BOOK_SPAN_VERTICAL, px, c->user);
        } else c->fn((EpdRect){x0, top, x1 - x0, h}, baseline, row->ln.px, c->user);
    }
    return true;
}
void book_layout_text_spans(size_t page, EpdRect rect, size_t lo, size_t hi, book_layout_span_fn fn, void* user) {
    if (!fn || lo >= hi || !page_valid(page, rect)) return;
    span_ctx_t c = {flow_rect(rect), lo, hi, fn, user, rect};
    ttf_scope_t scope;
    ttf_scope_begin(&scope, TTF_SLOT_READ);
    walk_page(page, span_row, &c);
    ttf_scope_end(&scope);
}
