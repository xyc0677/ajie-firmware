/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 界面原语（第二版）的实现。见 ajie_ui.h。
 * Implementation of the AJie UI primitives (v2). See ajie_ui.h.
 */
#include "ajie_ui.h"
#include "ajie_i18n.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ajie_prefs.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"


const char* const aj_wday_names[7] = { "日", "一", "二", "三", "四", "五", "六" };

void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* framebuffer);

/* ---- 直写帧缓冲 / Direct framebuffer writes ----
 * 设备上（以及 tools/ajie_ui_fast_host_test 定义 AJ_FB_DIRECT 时）绕开 epd_draw_pixel：
 * 逻辑坐标按当前旋转一次性换算成物理坐标，矩形按物理行写 4bpp（中间整字节 memset，首尾半字节单独写）。
 * 结果必须与 epdiy 的 epd_draw_pixel / epd_fill_rect 逐字节相同：偶数物理列在低半字节、奇数列在高半字节，
 * 只取灰度的高 4 位，越界按旋转后的逻辑尺寸裁掉。主机预览不定义它，仍走逐像素桩。
 * On the device (and in tools/ajie_ui_fast_host_test, which defines AJ_FB_DIRECT) bypass epd_draw_pixel:
 * map logical coordinates to physical ones once per call for the current rotation and write 4bpp by physical
 * row (memset whole bytes, patch the end nibbles). Output must match epdiy's epd_draw_pixel / epd_fill_rect
 * byte for byte: even physical columns in the low nibble, odd in the high nibble, only the high 4 bits of the
 * gray, clipped to the rotated logical size. Host previews leave it undefined and keep the per-pixel stubs. */
#if defined(ESP_PLATFORM) || defined(AJ_FB_DIRECT)
#define AJ_FAST 1
#else
#define AJ_FAST 0
#endif

#if AJ_FAST
// 逻辑→物理的仿射映射：px = ax*x + bx*y + cx，py = ay*x + by*y + cy（系数取 -1/0/1）。
// Logical-to-physical affine map: px = ax*x + bx*y + cx, py = ay*x + by*y + cy (coefficients in -1/0/1).
typedef struct {
    uint8_t* fb;
    int stride;    ///< 每物理行字节数 / bytes per physical row
    int pw, ph;    ///< 物理尺寸 / physical size
    int lw, lh;    ///< 旋转后的逻辑尺寸 / rotated logical size
    int rot;
    int ax, bx, cx, ay, by, cy;
} aj_map_t;

static inline void map_init(aj_map_t* m, uint8_t* fb) {
    m->fb = fb;
    m->pw = epd_width();
    m->ph = epd_height();
    m->stride = m->pw / 2;
    m->rot = (int)epd_get_rotation();
    switch (m->rot) {
        case EPD_ROT_PORTRAIT:  // px = pw-1-y, py = x
            m->lw = m->ph; m->lh = m->pw;
            m->ax = 0; m->bx = -1; m->cx = m->pw - 1; m->ay = 1; m->by = 0; m->cy = 0;
            break;
        case EPD_ROT_INVERTED_LANDSCAPE:  // px = pw-1-x, py = ph-1-y
            m->lw = m->pw; m->lh = m->ph;
            m->ax = -1; m->bx = 0; m->cx = m->pw - 1; m->ay = 0; m->by = -1; m->cy = m->ph - 1;
            break;
        case EPD_ROT_INVERTED_PORTRAIT:  // px = y, py = ph-1-x
            m->lw = m->ph; m->lh = m->pw;
            m->ax = 0; m->bx = 1; m->cx = 0; m->ay = -1; m->by = 0; m->cy = m->ph - 1;
            break;
        case EPD_ROT_LANDSCAPE:
        default:
            m->lw = m->pw; m->lh = m->ph;
            m->ax = 1; m->bx = 0; m->cx = 0; m->ay = 0; m->by = 1; m->cy = 0;
            break;
    }
}

// 写一个逻辑像素（调用方已裁剪）。/ Write one logical pixel (caller has clipped).
static inline void map_put(const aj_map_t* m, int x, int y, uint8_t gray) {
    const int px = m->ax * x + m->bx * y + m->cx;
    const int py = m->ay * x + m->by * y + m->cy;
    uint8_t* p = m->fb + py * m->stride + (px >> 1);
    if (px & 1) *p = (uint8_t)((*p & 0x0F) | (gray & 0xF0));
    else *p = (uint8_t)((*p & 0xF0) | (gray >> 4));
}

// 物理矩形 [px0,px1)×[py0,py1) 填一个灰度。/ Fill the physical rectangle [px0,px1)×[py0,py1).
static void phys_fill(const aj_map_t* m, int px0, int px1, int py0, int py1, uint8_t gray) {
    const uint8_t hi = (uint8_t)(gray & 0xF0), lo = (uint8_t)(gray >> 4), both = (uint8_t)(hi | lo);
    const bool head = px0 & 1;
    const int a = head ? px0 + 1 : px0;
    const bool tail = a < px1 && (px1 & 1);
    const int b = tail ? px1 - 1 : px1;
    const size_t span = a < b ? (size_t)((b - a) >> 1) : 0;
    uint8_t* row = m->fb + py0 * m->stride;
    for (int y = py0; y < py1; y++, row += m->stride) {
        if (head) row[px0 >> 1] = (uint8_t)((row[px0 >> 1] & 0x0F) | hi);
        if (span) memset(row + (a >> 1), both, span);
        if (tail) row[b >> 1] = (uint8_t)((row[b >> 1] & 0xF0) | lo);
    }
}

// 逻辑矩形裁剪到旋转后的屏幕，换成物理矩形再填。/ Clip a logical rect to the rotated screen, then fill physically.
static void fast_fill(uint8_t* fb, EpdRect r, uint8_t gray) {
    aj_map_t m;
    map_init(&m, fb);
    int x0 = r.x < 0 ? 0 : r.x, y0 = r.y < 0 ? 0 : r.y;
    int x1 = r.x + r.width, y1 = r.y + r.height;
    if (x1 > m.lw) x1 = m.lw;
    if (y1 > m.lh) y1 = m.lh;
    if (x0 >= x1 || y0 >= y1) return;
    switch (m.rot) {
        case EPD_ROT_PORTRAIT: phys_fill(&m, m.pw - y1, m.pw - y0, x0, x1, gray); break;
        case EPD_ROT_INVERTED_LANDSCAPE: phys_fill(&m, m.pw - x1, m.pw - x0, m.ph - y1, m.ph - y0, gray); break;
        case EPD_ROT_INVERTED_PORTRAIT: phys_fill(&m, y0, y1, m.ph - x1, m.ph - x0, gray); break;
        default: phys_fill(&m, x0, x1, y0, y1, gray); break;
    }
}
#else
static inline void px_set(uint8_t* fb, int x, int y, uint8_t gray) {
    if (x < 0 || y < 0 || x >= AJ_W || y >= AJ_H) return;
    epd_draw_pixel(x, y, gray, fb);
}
#endif

/* ---- 文字 / Text ---- */

// 界面大字号：20~40 px 的字放大 1.25 倍（最多 48），标题和大数字不动；纵向保持原来的视觉中心。
// Large UI: text of 20..40 px grows 1.25x (cap 48); headings and big numbers stay; the vertical center is kept.
static int scale_px(int px) {
    if (!g_aj_ui_large || px < 20 || px > 40) return px;
    const int e = px * 5 / 4;
    return e > 48 ? 48 : e;
}

static void draw(uint8_t* fb, int x, int y_top, int px, const char* s, bool bold, int tone, int bg) {
    s = aj_tr(s);  // 中文下只读一个全局 / in Chinese this only reads a global
    if (s == NULL || s[0] == 0) return;
    const int px0 = px;
    px = scale_px(px);
    y_top -= (px - px0) / 2;
    const int old = ttf_get_weight();
    if (bold) ttf_set_weight(700);
    ttf_draw_text_px(fb, x, y_top + ttf_ascender_px(px), px, s, EPD_DRAW_ALIGN_LEFT, (uint8_t)tone, (uint8_t)bg);
    if (bold) ttf_set_weight(old);
}

void aj_text_t(uint8_t* fb, int x, int y_top, int px, const char* s, bool bold, int tone, int bg) {
    draw(fb, x, y_top, px, s, bold, tone, bg);
}

void aj_text(uint8_t* fb, int x, int y_top, int px, const char* s, bool bold, bool inv) {
    draw(fb, x, y_top, px, s, bold, inv ? 15 : 0, inv ? 0 : 15);
}

int aj_text_w(int px, const char* s, bool bold) {
    if (s == NULL) return 0;
    s = aj_tr(s);
    px = scale_px(px);
    const int old = ttf_get_weight();
    if (bold) ttf_set_weight(700);
    const int w = ttf_text_width_px(px, s);
    if (bold) ttf_set_weight(old);
    return w;
}

int aj_fit_px(const char* s, int px, int min_px, int maxw, bool bold) {
    while (px > min_px && aj_text_w(px, s, bold) > maxw) px -= 2;
    return px < min_px ? min_px : px;
}

void aj_text_center(uint8_t* fb, int cx, int y_top, int px, const char* s, bool bold, bool inv) {
    aj_text(fb, cx - aj_text_w(px, s, bold) / 2, y_top, px, s, bold, inv);
}

void aj_text_right(uint8_t* fb, int xr, int y_top, int px, const char* s, bool bold, bool inv) {
    aj_text(fb, xr - aj_text_w(px, s, bold), y_top, px, s, bold, inv);
}

void aj_text_center_t(uint8_t* fb, int cx, int y_top, int px, const char* s, bool bold, int tone, int bg) {
    draw(fb, cx - aj_text_w(px, s, bold) / 2, y_top, px, s, bold, tone, bg);
}

void aj_text_right_t(uint8_t* fb, int xr, int y_top, int px, const char* s, bool bold, int tone, int bg) {
    draw(fb, xr - aj_text_w(px, s, bold), y_top, px, s, bold, tone, bg);
}

static int utf8_len(unsigned char c) {
    if (c < 0x80) return 1;
    if (c < 0xE0) return 2;
    if (c < 0xF0) return 3;
    return 4;
}

static void ellipsize(char* line, size_t* n, int width, int px, bool bold) {
    while (*n > 0 && aj_text_w(px, line, bold) + aj_text_w(px, "…", bold) > width) {
        do { (*n)--; } while (*n > 0 && (((unsigned char)line[*n]) & 0xC0) == 0x80);
        line[*n] = 0;
    }
    strcat(line, "…");
}

int aj_text_wrap_t(uint8_t* fb, int x, int y_top, int width, int px, int line_h,
                   const char* s, int max_lines, bool bold, int tone, int bg) {
    char line[260];
    s = aj_tr(s);
    if (g_aj_ui_large && px >= 20 && px <= 40) line_h = line_h * 5 / 4;
    int y = y_top;
    int lines = 0;
    const char* p = s;
    while (p && *p && lines < max_lines) {
        size_t n = 0, last_space = 0;
        const char* q = p;
        while (*q && *q != '\n') {
            int l = utf8_len((unsigned char)*q);
            if (n + (size_t)l + 4 >= sizeof(line)) break;
            memcpy(line + n, q, (size_t)l);
            line[n + l] = 0;
            if (aj_text_w(px, line, bold) > width && n > 0) { line[n] = 0; break; }
            if (*q == ' ') last_space = n;
            n += (size_t)l;
            q += l;
        }
        if (*q && *q != '\n' && last_space > 0 && ((unsigned char)*q) < 0x80 && *q != ' ') {
            q = p + last_space + 1;
            n = last_space;
        }
        line[n] = 0;
        if (lines == max_lines - 1 && *q && *q != '\n') ellipsize(line, &n, width, px, bold);
        draw(fb, x, y, px, line, bold, tone, bg);
        y += line_h;
        lines++;
        p = q;
        while (*p == ' ') p++;
        if (*p == '\n') p++;
        if (n == 0 && *p) p += utf8_len((unsigned char)*p);
    }
    return y;
}

int aj_text_wrap(uint8_t* fb, int x, int y_top, int width, int px, int line_h,
                 const char* s, int max_lines, bool bold) {
    return aj_text_wrap_t(fb, x, y_top, width, px, line_h, s, max_lines, bold, AJ_T_INK, 15);
}

void aj_text_fit_t(uint8_t* fb, int x, int y_top, int width, int px, const char* s, bool bold, int tone, int bg) {
    aj_text_wrap_t(fb, x, y_top, width, px, px, s, 1, bold, tone, bg);
}

/* ---- 形状 / Shapes ---- */

void aj_fill(uint8_t* fb, EpdRect r, uint8_t gray) {
    if (r.width <= 0 || r.height <= 0) return;
#if AJ_FAST
    fast_fill(fb, r, gray);
#else
    epd_fill_rect(r, gray, fb);
#endif
}

// 分隔线一律黑色实线 2 px（墨水屏上灰细线看不清也发脏），gray 参数保留只为兼容旧调用。
// Separators are always solid black 2 px (gray hairlines vanish and look dirty on e-ink); `gray` stays for old callers.
void aj_hline(uint8_t* fb, int x, int y, int w, uint8_t gray) {
    (void)gray;
    aj_fill(fb, (EpdRect){ x, y, w, 2 }, AJ_INK);
}

// 第 row 行（相对矩形顶部）的左右内缩量。/ Horizontal inset of row `row` measured from the rectangle top.
static int corner_inset(int row, int h, int radius) {
    int d = -1;
    if (row < radius) d = radius - row;
    else if (row >= h - radius) d = row - (h - radius) + 1;
    if (d < 0) return 0;
    float dy = (float)d - 0.5f;
    float dx = (float)radius - sqrtf((float)(radius * radius) - dy * dy);
    return (int)lroundf(dx < 0 ? 0 : dx);
}

// 逐行算出的横向区间里，相邻行完全相同就并成一个矩形再填（直边部分一次填完）；像素与逐行填一致。
// Merge consecutive rows whose spans are identical into one rectangle (straight edges fill in one go);
// the pixels equal a row-by-row fill.
typedef struct {
    int y0, rows;   ///< 当前合并块的起始行与行数 / start row and row count of the pending block
    int a0, a1;     ///< 第一段 [a0,a1) / first span
    int b0, b1;     ///< 第二段 [b0,b1)，b1<=b0 表示没有 / second span; none when b1 <= b0
} aj_runs_t;

static void runs_flush(uint8_t* fb, aj_runs_t* s, uint8_t gray) {
    if (s->rows <= 0) return;
    aj_fill(fb, (EpdRect){ s->a0, s->y0, s->a1 - s->a0, s->rows }, gray);
    if (s->b1 > s->b0) aj_fill(fb, (EpdRect){ s->b0, s->y0, s->b1 - s->b0, s->rows }, gray);
    s->rows = 0;
}

static void runs_add(uint8_t* fb, aj_runs_t* s, int y, int a0, int a1, int b0, int b1, uint8_t gray) {
    if (s->rows > 0 && s->y0 + s->rows == y && s->a0 == a0 && s->a1 == a1 && s->b0 == b0 && s->b1 == b1) {
        s->rows++;
        return;
    }
    runs_flush(fb, s, gray);
    *s = (aj_runs_t){ y, 1, a0, a1, b0, b1 };
}

void aj_round_fill(uint8_t* fb, EpdRect r, int radius, uint8_t gray) {
    if (radius * 2 > r.height) radius = r.height / 2;
    if (radius * 2 > r.width) radius = r.width / 2;
    aj_runs_t runs = { 0 };
    for (int row = 0; row < r.height; row++) {
        int in = corner_inset(row, r.height, radius);
        runs_add(fb, &runs, r.y + row, r.x + in, r.x + r.width - in, 0, 0, gray);
    }
    runs_flush(fb, &runs, gray);
}

void aj_round_stroke(uint8_t* fb, EpdRect r, int radius, int width, uint8_t gray) {
    if (radius * 2 > r.height) radius = r.height / 2;
    EpdRect in = { r.x + width, r.y + width, r.width - 2 * width, r.height - 2 * width };
    int ir = radius - width > 0 ? radius - width : 0;
    aj_runs_t runs = { 0 };
    for (int row = 0; row < r.height; row++) {
        int o = corner_inset(row, r.height, radius);
        int x0 = r.x + o, x1 = r.x + r.width - o;
        int y = r.y + row;
        if (y < in.y || y >= in.y + in.height) {
            runs_add(fb, &runs, y, x0, x1, 0, 0, gray);
            continue;
        }
        int i = corner_inset(y - in.y, in.height, ir);
        int ix0 = in.x + i, ix1 = in.x + in.width - i;
        runs_add(fb, &runs, y, x0, ix0, ix1, x1, gray);
    }
    runs_flush(fb, &runs, gray);
}

void aj_progress(uint8_t* fb, EpdRect r, int pct, uint8_t track) {
    (void)track;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    // 墨水屏上浅灰轨道看不见：画细框轨道 + 黑色已读部分。/ Light tracks vanish on e-ink: outline track plus black fill.
    const bool blocks = aj_style() == 0;
    const int rad = blocks ? 0 : r.height / 2;
    if (r.height >= 8) aj_round_stroke(fb, r, rad, 2, AJ_INK);
    else aj_fill(fb, (EpdRect){ r.x, r.y + r.height / 2, r.width, 2 }, AJ_INK);
    int w = r.width * pct / 100;
    if (w > 0 && w < r.height) w = r.height;
    if (w > 0) aj_round_fill(fb, (EpdRect){ r.x, r.y, w, r.height }, rad, AJ_INK);
}

/* ---- 装饰 / Ornaments ---- */

void aj_hatch(uint8_t* fb, EpdRect r, int step, int w) {
    // 45° 斜纹，只用纯黑。/ 45-degree hatching in pure black.
#if AJ_FAST
    // 先裁剪，再按行递推相位，省掉每像素的取模和函数调用。/ Clip first, then step the phase per row: no per-pixel modulo or call.
    if (step <= 0 || r.width <= 0 || r.height <= 0) return;
    aj_map_t m;
    map_init(&m, fb);
    const int i0 = r.x < 0 ? -r.x : 0, j0 = r.y < 0 ? -r.y : 0;
    const int i1 = r.x + r.width > m.lw ? m.lw - r.x : r.width;
    const int j1 = r.y + r.height > m.lh ? m.lh - r.y : r.height;
    for (int y = j0; y < j1; y++) {
        int ph = (i0 + y) % step;
        for (int x = i0; x < i1; x++) {
            if (ph < w) map_put(&m, r.x + x, r.y + y, AJ_INK);
            if (++ph == step) ph = 0;
        }
    }
#else
    for (int y = 0; y < r.height; y++) {
        for (int x = 0; x < r.width; x++) {
            if ((x + y) % step < w) aj_fill(fb, (EpdRect){ r.x + x, r.y + y, 1, 1 }, AJ_INK);
        }
    }
#endif
}

void aj_squares(uint8_t* fb, int xr, int cy, int n, int size, uint8_t ink) {
    // 右对齐的一排小方块（标题条尾巴）。/ A right-aligned run of small squares (title-bar tail).
    if (ajie_prefs_deco() == 0) return; else if (ajie_prefs_deco() == 2) n += 2;  // AJie 主题：装饰密度 / AJie theme: ornament density
    for (int i = 0; i < n; i++) aj_fill(fb, (EpdRect){ xr - (i + 1) * size * 2 + size, cy - size / 2, size, size }, ink);
}

void aj_rule_deco(uint8_t* fb, int x, int y, int w) {
    // 分隔装饰：粗线 + 右端斜纹块 + 左端实心方块。/ Divider ornament: rule, hatched block at right, solid square at left.
    if (ajie_prefs_deco() == 0) { aj_fill(fb, (EpdRect){ x, y, w, 3 }, AJ_INK); return; }  // AJie 主题：简洁只留粗线 / plain: rule only
    if (ajie_prefs_deco() == 2) aj_fill(fb, (EpdRect){ x + 20, y + 8, w - 128, 2 }, AJ_INK);  // AJie 主题：丰富加一道细线 / rich: extra hairline
    aj_fill(fb, (EpdRect){ x, y, w, 3 }, AJ_INK);
    aj_fill(fb, (EpdRect){ x, y - 9, 12, 12 }, AJ_INK);
    EpdRect h = { x + w - 104, y - 15, 104, 15 };
    aj_fill(fb, h, AJ_WHITE);
    aj_hatch(fb, h, 8, 3);
    aj_round_stroke(fb, h, 0, 2, AJ_INK);
}

void aj_corner_marks(uint8_t* fb, EpdRect r, int len, int w) {
    // 四角对位标记，像印刷裁切线。/ Corner crop marks, like print registration.
    if (ajie_prefs_deco() == 0) return;  // AJie 主题：简洁不画角标 / AJie theme: no corner marks when plain
    const int x1 = r.x + r.width, y1 = r.y + r.height;
    aj_fill(fb, (EpdRect){ r.x, r.y, len, w }, AJ_INK);      aj_fill(fb, (EpdRect){ r.x, r.y, w, len }, AJ_INK);
    aj_fill(fb, (EpdRect){ x1 - len, r.y, len, w }, AJ_INK); aj_fill(fb, (EpdRect){ x1 - w, r.y, w, len }, AJ_INK);
    aj_fill(fb, (EpdRect){ r.x, y1 - w, len, w }, AJ_INK);   aj_fill(fb, (EpdRect){ r.x, y1 - len, w, len }, AJ_INK);
    aj_fill(fb, (EpdRect){ x1 - len, y1 - w, len, w }, AJ_INK); aj_fill(fb, (EpdRect){ x1 - w, y1 - len, w, len }, AJ_INK);
}

void aj_dots(uint8_t* fb, int cx, int y, int count, int active) {
    if (count <= 1) return;
    const int gap = 22;
    int x = cx - (count - 1) * gap / 2;
    for (int i = 0; i < count && i < 30; i++, x += gap) {
        // 方块风格：选中为实心长条，其余为空心小方块。/ Blocks: a solid bar for the current page, hollow squares otherwise.
        if (i == active) aj_fill(fb, (EpdRect){ x - 12, y - 6, 24, 12 }, AJ_INK);
        else aj_round_stroke(fb, (EpdRect){ x - 6, y - 6, 12, 12 }, 0, 2, AJ_INK);
    }
}

/* ---- 图标与图片 / Icons and images ---- */

void aj_icon(uint8_t* fb, int x, int y, aj_icon_t icon, int size, uint8_t ink, uint8_t bg) {
    if (icon >= AJ_ICON_COUNT) return;
    const uint8_t* data = size >= 64 ? aj_icons_64[icon] : aj_icons_40[icon];
    const int s = size >= 64 ? 64 : 40;
#if AJ_FAST
    // 16 级覆盖率的混色先算成表（与逐像素公式同一整数除法），裁剪一次后直写。
    // Precompute the 16 coverage blends (same integer division as the per-pixel formula), clip once, write directly.
    uint8_t mix[16];
    for (int a = 0; a < 16; a++) mix[a] = (uint8_t)((int)bg + ((int)ink - (int)bg) * a / 15);
    aj_map_t m;
    map_init(&m, fb);
    const int xmax = AJ_W < m.lw ? AJ_W : m.lw, ymax = AJ_H < m.lh ? AJ_H : m.lh;
    const int i0 = x < 0 ? -x : 0, j0 = y < 0 ? -y : 0;
    const int i1 = x + s > xmax ? xmax - x : s, j1 = y + s > ymax ? ymax - y : s;
    for (int j = j0; j < j1; j++) {
        for (int i = i0; i < i1; i++) {
            const int k = j * s + i;
            const int a = (k & 1) ? (data[k >> 1] & 0x0F) : (data[k >> 1] >> 4);
            if (a) map_put(&m, x + i, y + j, mix[a]);
        }
    }
#else
    for (int j = 0; j < s; j++) {
        for (int i = 0; i < s; i++) {
            int k = j * s + i;
            int a = (k & 1) ? (data[k >> 1] & 0x0F) : (data[k >> 1] >> 4);
            if (a == 0) continue;
            int c = (int)bg + ((int)ink - (int)bg) * a / 15;
            px_set(fb, x + i, y + j, (uint8_t)c);
        }
    }
#endif
}

/* ---- AJie 图片灰阶映射与抖动（docs/EINK-EXPERIENCE.md）----
 * 8 位灰度先过一张 256 项 LUT（近似面板灰阶响应，见 docs/EINK-EXPERIENCE.md “灰阶台阶校准”），再用有序阈值矩阵量化到 16 级：
 * 0 = Bayer 4×4（默认）、1 = Bayer 8×8、2 = 64×64 蓝噪声。都是逐像素独立的有序抖动，局部刷新稳定，不做误差扩散。
 * Image gray mapping and dithering. 8-bit gray goes through a 256-entry LUT (approximating the panel's gray response)
 * and is then quantized to 16 levels with an ordered threshold matrix: 0 = Bayer 4x4 (default), 1 = Bayer 8x8,
 * 2 = 64x64 blue noise. All are per-pixel ordered dithers: stable under partial refresh, no error diffusion. */
#include "ajie_bluenoise.h"
// 阈值统一成 0..255（t/N 的小数 ×256）。/ Thresholds normalized to 0..255 (fraction t/N times 256).
static const uint8_t k_th4[16] = { 0, 128, 32, 160, 192, 64, 224, 96, 48, 176, 16, 144, 240, 112, 208, 80 };
static const uint8_t k_bayer8_raw[64] = {
     0, 32,  8, 40,  2, 34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26,
    12, 44,  4, 36, 14, 46,  6, 38, 60, 28, 52, 20, 62, 30, 54, 22,
     3, 35, 11, 43,  1, 33,  9, 41, 51, 19, 59, 27, 49, 17, 57, 25,
    15, 47,  7, 39, 13, 45,  5, 37, 63, 31, 55, 23, 61, 29, 53, 21 };
static uint8_t s_th8[64];
static uint8_t s_dither_mode;
static uint8_t s_gamma_idx = 1;
static uint8_t s_gray_lut[256];
static bool s_gray_lut_ready;
// 灰阶曲线档位：指数 g，v' = 255·(v/255)^g。0 = 1.0（不改）。/ Gray curve steps: exponent g, v' = 255*(v/255)^g. Index 0 = 1.0 (unchanged).
static const float k_gamma[5] = { 1.0f, 1.2f, 1.4f, 0.85f, 1.7f };

static void gray_lut_build(void) {
    for (int i = 0; i < 64; i++) s_th8[i] = (uint8_t)(k_bayer8_raw[i] * 4);
    const float g = k_gamma[s_gamma_idx < 5 ? s_gamma_idx : 1];
    for (int v = 0; v < 256; v++) {
        float y = g == 1.0f ? (float)v : 255.0f * powf((float)v / 255.0f, g);
        s_gray_lut[v] = (uint8_t)(y < 0 ? 0 : y > 255 ? 255 : y + 0.5f);
    }
    s_gray_lut_ready = true;
}
int aj_img_threshold(int x, int y) {
    if (!s_gray_lut_ready) gray_lut_build();
    if (s_dither_mode == 2) return k_aj_bluenoise[(y & (AJ_BLUENOISE_N - 1)) * AJ_BLUENOISE_N + (x & (AJ_BLUENOISE_N - 1))];
    if (s_dither_mode == 1) return s_th8[(y & 7) * 8 + (x & 7)];
    return k_th4[(y & 3) * 4 + (x & 3)];
}
uint8_t aj_img_map(uint8_t v) { if (!s_gray_lut_ready) gray_lut_build(); return s_gray_lut[v]; }
void aj_set_img_dither(int mode) { s_dither_mode = (uint8_t)(mode >= 0 && mode < 3 ? mode : 0); }
int aj_img_dither(void) { return s_dither_mode; }
void aj_set_img_gamma(int idx) { s_gamma_idx = (uint8_t)(idx >= 0 && idx < 5 ? idx : 1); s_gray_lut_ready = false; }
int aj_img_gamma(void) { return s_gamma_idx; }

void aj_blit_gray(uint8_t* fb, int x, int y, int w, int h, const uint8_t* px, int stride) {
    if (!s_gray_lut_ready) gray_lut_build();
    const uint8_t* tab = s_dither_mode == 2 ? k_aj_bluenoise : s_dither_mode == 1 ? s_th8 : k_th4;
    const int mask = s_dither_mode == 2 ? AJ_BLUENOISE_N - 1 : s_dither_mode == 1 ? 7 : 3;
    const int tw = mask + 1;
#if AJ_FAST
    // 裁剪一次后直写。/ Clip once and write directly.
    aj_map_t m;
    map_init(&m, fb);
    const int xmax = AJ_W < m.lw ? AJ_W : m.lw, ymax = AJ_H < m.lh ? AJ_H : m.lh;
    const int i0 = x < 0 ? -x : 0, j0 = y < 0 ? -y : 0;
    const int i1 = x + w > xmax ? xmax - x : w, j1 = y + h > ymax ? ymax - y : h;
    for (int j = j0; j < j1; j++) {
        const uint8_t* src = px + j * stride;
        const uint8_t* trow = &tab[((y + j) & mask) * tw];
        for (int i = i0; i < i1; i++) {
            int level = (s_gray_lut[src[i]] * 3840 + trow[(x + i) & mask] * 255) / 65280;
            if (level > 15) level = 15;
            map_put(&m, x + i, y + j, (uint8_t)(level * 17));
        }
    }
#else
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            int v = s_gray_lut[px[j * stride + i]];
            int t = tab[((y + j) & mask) * tw + ((x + i) & mask)];
            int level = (v * 3840 + t * 255) / 65280;
            if (level > 15) level = 15;
            px_set(fb, x + i, y + j, (uint8_t)(level * 17));
        }
    }
#endif
}

void aj_generated_cover(uint8_t* fb, EpdRect r, const char* title, const char* author) {
    uint32_t h = 2166136261u;
    for (const char* p = title; p && *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    static const uint8_t tones[5] = { 0x30, 0x40, 0x50, 0x60, 0x70 };
    uint8_t tone = tones[h % 5];
    int bg4 = tone >> 4;
    aj_round_fill(fb, r, 8, tone);
    // 书脊一条浅线，像一本书。/ A light spine line, like a book.
    aj_fill(fb, (EpdRect){ r.x + 14, r.y, 3, r.height }, (uint8_t)(tone + 0x30));
    // 按封面宽度定字号：大封面 44、书架 30、小封面 20（小封面不写作者）。
    // Size by cover width: 44 for large, 30 for the shelf, 20 for minis (no author on minis).
    const bool mini = r.width < 150;
    const int pad = mini ? 22 : 30;
    int width = r.width - pad - (mini ? 8 : 18);
    int px = r.width >= 300 ? 44 : mini ? 20 : 30;
    aj_text_wrap_t(fb, r.x + pad, r.y + r.height / 6, width, px, px + (mini ? 8 : 12), title, mini ? 4 : 5, true, 15, bg4);
    if (!mini && author && author[0]) {
        aj_text_fit_t(fb, r.x + pad, r.y + r.height - (px > 30 ? 70 : 48), width, px > 30 ? 28 : 20,
                      author, false, 13, bg4);
    }
}

/* ---- 组件 / Components ---- */

// 闪电：10×18，用逐行色带画，放在电池左边的白底上。/ Lightning bolt, 10x18, drawn as row spans on the white ground left of the battery.
static void draw_bolt(uint8_t* fb, int x, int y) {
    for (int r = 0; r < 18; r++) {
        int xl, xr;
        if (r < 10) { xl = 5 - r / 2; xr = xl + 4; }
        else { xr = 9 - (r - 9) / 2; xl = xr - 4; }
        aj_fill(fb, (EpdRect){ x + xl, y + r, xr - xl + 1, 1 }, AJ_INK);
    }
}

// 电池：正极帽、充满时整格涂满、低电量（≤20%）外框加粗、充电/满电时左边画闪电。
// Battery: positive cap, fully filled when full, a heavier frame at <=20%, a bolt on the left while charging or full.
static void draw_battery(uint8_t* fb, int xr, int cy, int pct, bool charging, bool full) {
    const int w = 44, h = 22;
    const bool low = pct >= 0 && pct <= 20 && !charging && !full;
    EpdRect body = { xr - w - 4, cy - h / 2, w, h };
    aj_round_stroke(fb, body, 5, low ? 3 : 2, AJ_INK);
    aj_fill(fb, (EpdRect){ body.x + w, cy - 5, 4, 10 }, AJ_INK);
    const int inner = w - 8;
    int fw = inner * (pct < 0 ? 0 : pct) / 100;
    if (full || pct >= 100) fw = inner;
    else if (pct > 0 && fw < 2) fw = 2;  // 有电就至少露一点 / at least a sliver when there is charge
    if (fw > 0) aj_fill(fb, (EpdRect){ body.x + 4, body.y + 4, fw, h - 8 }, AJ_INK);
    int tx = body.x - 10;
    if (charging || full) { draw_bolt(fb, body.x - 16, cy - 9); tx = body.x - 22; }
    char t[16];
    if (pct >= 0) snprintf(t, sizeof(t), "%s%d%%", charging && !full ? "充电 " : "", pct);
    else snprintf(t, sizeof(t), "--");
    aj_text_right_t(fb, tx, cy - AJ_PX_TINY / 2 - 2, AJ_PX_TINY, t, false, AJ_T_INK, 15);
}

void aj_status_bar(uint8_t* fb, bool show_time) {
    const int cy = AJ_STATUS_H / 2 + 2;
    if (show_time) {
        int y, mo, d, wd, h, mi;
        char t[AJ_DEVICE_NAME_BYTES];
        snprintf(t, sizeof(t), "%s", ajie_prefs_device_name());
        if (aj_local_time(&y, &mo, &d, &wd, &h, &mi)) snprintf(t, sizeof(t), "%02d:%02d", h, mi);
        aj_text_t(fb, AJ_MARGIN, cy - AJ_PX_TINY / 2 - 2, AJ_PX_TINY, t, true, AJ_T_INK, 15);
    }
    bool chg = false;
    int pct = aj_battery_percent(&chg);
    draw_battery(fb, AJ_W - AJ_MARGIN, cy, pct, chg, aj_battery_full());
}

EpdRect aj_header_back_rect(void) {
    return (EpdRect){ 0, AJ_STATUS_H, 120, AJ_HEADER_H };
}

void aj_header(uint8_t* fb, const char* title, bool back, const char* right) {
    const int y = AJ_STATUS_H + (AJ_HEADER_H - AJ_PX_H1) / 2 - 4;
    int x = AJ_MARGIN;
    if (back) {
        aj_icon(fb, AJ_MARGIN - 10, AJ_STATUS_H + (AJ_HEADER_H - 40) / 2, AJ_ICON_BACK, 40, AJ_INK, AJ_WHITE);
        x = AJ_MARGIN + 50;
    }
    aj_text_t(fb, x, y, AJ_PX_H1, title, true, AJ_T_INK, 15);
    if (aj_style() == 0) aj_rule_deco(fb, AJ_MARGIN, AJ_STATUS_H + AJ_HEADER_H - 8, AJ_W - 2 * AJ_MARGIN);
    else aj_fill(fb, (EpdRect){ x, y + AJ_PX_H1 + 14, 56, 6 }, AJ_INK);  // 简约：标题下短黑条 / Simple: short accent bar
    if (right) aj_text_right_t(fb, AJ_W - AJ_MARGIN, y + AJ_PX_H1 - AJ_PX_SMALL - 2, AJ_PX_SMALL, right, false, AJ_T_SUB, 15);
}

int aj_list_row(uint8_t* fb, int y, aj_icon_t icon, const char* label, const char* value, bool chevron,
                bool last, EpdRect* hit) {
    int x = AJ_MARGIN;
    const int cy = y + AJ_ROW_H / 2;
    if (icon < AJ_ICON_COUNT) {
        aj_icon(fb, x, cy - 20, icon, 40, AJ_INK, AJ_WHITE);
        x += 64;
    }
    aj_text_t(fb, x, cy - AJ_PX_BODY / 2 - 3, AJ_PX_BODY, label, false, AJ_T_INK, 15);
    int xr = AJ_W - AJ_MARGIN;
    if (chevron) {
        aj_icon(fb, xr - 30, cy - 20, AJ_ICON_CHEVRON, 40, AJ_MUTED, AJ_WHITE);
        xr -= 40;
    }
    if (value) aj_text_right_t(fb, xr, cy - AJ_PX_SMALL / 2 - 2, AJ_PX_SMALL, value, false, AJ_T_SUB, 15);
    if (!last) aj_hline(fb, x, y + AJ_ROW_H - 1, AJ_W - AJ_MARGIN - x, AJ_LINE);
    if (hit) *hit = (EpdRect){ 0, y, AJ_W, AJ_ROW_H };
    return y + AJ_ROW_H;
}

int aj_section(uint8_t* fb, int y, const char* text) {
    aj_text_t(fb, AJ_MARGIN, y + 26, AJ_PX_TINY, text, false, AJ_T_HINT, 15);
    return y + 26 + AJ_PX_TINY + 8;
}

void aj_icon_tile(uint8_t* fb, EpdRect r, aj_icon_t icon, const char* label, bool dark) {
    dark = dark != (ajie_prefs_icon_style() == 1);  // AJie 主题：实心图标反过来 / AJie theme: solid icons invert
    if (aj_style() == 1) {
        // 简约：不画卡片，图标套一个细圆环，选中时实心黑圆。/ Simple: no card; a thin ring, solid when selected.
        const int d = 112;
        const int top = r.y + (r.height - d - 16 - AJ_PX_SMALL) / 2;
        EpdRect c = { r.x + (r.width - d) / 2, top, d, d };
        if (dark) aj_round_fill(fb, c, d / 2, AJ_INK);
        else aj_round_stroke(fb, c, d / 2, 2, AJ_INK);
        aj_icon(fb, c.x + (d - 56) / 2, c.y + (d - 56) / 2, icon, 56, dark ? AJ_WHITE : AJ_INK, dark ? AJ_INK : AJ_WHITE);
        aj_text_center_t(fb, r.x + r.width / 2, top + d + 14, AJ_PX_SMALL, label, dark, AJ_T_INK, 15);
        return;
    }
    if (dark) aj_card_dark(fb, r);
    else aj_card(fb, r);
    const int sh = 6;
    const int top = r.y + (r.height - sh - 64 - 18 - AJ_PX_SMALL) / 2;
    aj_icon(fb, r.x + (r.width - sh - 64) / 2, top, icon, 64, dark ? AJ_WHITE : AJ_INK, dark ? AJ_INK : AJ_WHITE);
    aj_text_center_t(fb, r.x + (r.width - sh) / 2, top + 64 + 14, AJ_PX_SMALL, label, false, dark ? 15 : AJ_T_INK, dark ? 0 : 15);
}

/* ---- 主题 / Theme ---- */

// 统一用方块风格（用户 2026-11-28 决定不要简约）。/ Blocks style only (user decision, 2026-11-28).
int aj_style(void) { return 0; }

#define BLOCK_STROKE 3
#define BLOCK_SHADE 6

void aj_card(uint8_t* fb, EpdRect r) {
    if (aj_style() == 0) {
        EpdRect b = { r.x, r.y, r.width - BLOCK_SHADE, r.height - BLOCK_SHADE };
        aj_fill(fb, b, AJ_WHITE);
        aj_round_stroke(fb, b, 0, BLOCK_STROKE, AJ_INK);
        aj_fill(fb, (EpdRect){ b.x + b.width, b.y + BLOCK_SHADE, BLOCK_SHADE, b.height }, AJ_INK);
        aj_fill(fb, (EpdRect){ b.x + BLOCK_SHADE, b.y + b.height, b.width, BLOCK_SHADE }, AJ_INK);
    } else {
        // 简约（编辑排版）：不画外框，只有一道粗顶线和细底线，靠留白分组。
        // Simple (editorial): no frame, a heavy top rule and a hairline base; whitespace does the grouping.
        aj_fill(fb, r, AJ_WHITE);
        aj_fill(fb, (EpdRect){ r.x, r.y, r.width, 4 }, AJ_INK);
        aj_fill(fb, (EpdRect){ r.x, r.y + r.height - 1, r.width, 1 }, AJ_INK);
    }
}

void aj_card_dark(uint8_t* fb, EpdRect r) {
    if (aj_style() == 0) aj_fill(fb, (EpdRect){ r.x, r.y, r.width - BLOCK_SHADE, r.height - BLOCK_SHADE }, AJ_INK);
    else aj_round_fill(fb, r, 8, AJ_INK);
}

int aj_group_title(uint8_t* fb, int x, int y, int w, const char* text) {
    if (aj_style() == 0) {
        const int h = 44;
        aj_fill(fb, (EpdRect){ x, y, w, h }, AJ_INK);
        aj_text_t(fb, x + 16, y + (h - AJ_PX_SMALL) / 2 - 3, AJ_PX_SMALL, text, true, 15, 0);
        aj_squares(fb, x + w - 14, y + h / 2, 3, 8, AJ_WHITE);
        return h + 10;
    }
    // 简约：小标题前一块黑方标，像杂志栏目名。/ Simple: a black square marker, like a magazine section name.
    aj_fill(fb, (EpdRect){ x, y + 10, 12, 12 }, AJ_INK);
    aj_text_t(fb, x + 24, y, AJ_PX_SMALL, text, true, AJ_T_INK, 15);
    return AJ_PX_SMALL + 22;
}

void aj_switch(uint8_t* fb, int xr, int cy, bool on) {
    const bool blocks = aj_style() == 0;
    EpdRect r = { xr - 88, cy - 24, 88, 48 };
    const int rad = blocks ? 0 : 24, krad = blocks ? 0 : 18;
    if (on) aj_round_fill(fb, r, rad, AJ_INK);
    else { aj_round_fill(fb, r, rad, AJ_WHITE); aj_round_stroke(fb, r, rad, 3, AJ_INK); }
    EpdRect k = { on ? r.x + r.width - 42 : r.x + 6, r.y + 6, 36, 36 };
    if (on) aj_round_fill(fb, k, krad, AJ_WHITE);
    else aj_round_fill(fb, k, krad, AJ_INK);
}

void aj_button(uint8_t* fb, EpdRect r, const char* label, bool primary) {
    const bool blocks = aj_style() == 0;
    const int sh = blocks ? BLOCK_SHADE : 0;
    if (primary) {
        if (blocks) {
            aj_fill(fb, (EpdRect){ r.x + sh, r.y + sh, r.width - sh, r.height - sh }, AJ_LINE);
            aj_fill(fb, (EpdRect){ r.x, r.y, r.width - sh, r.height - sh }, AJ_INK);
        } else aj_round_fill(fb, r, 8, AJ_INK);
    } else if (blocks) aj_card(fb, r);
    else { aj_round_fill(fb, r, 8, AJ_WHITE); aj_round_stroke(fb, r, 8, 2, AJ_INK); }
    aj_text_center_t(fb, r.x + (r.width - sh) / 2, r.y + (r.height - sh - AJ_PX_BODY) / 2 - 3, AJ_PX_BODY, label, true,
                     primary ? 15 : AJ_T_INK, primary ? 0 : 15);
}

/* ---- 时间与电量 / Time and battery ---- */

bool aj_local_time(int* year, int* mon, int* day, int* wday, int* hour, int* min) {
    if (!read_pico_pmu_ready()) return false;
    const pmu_snapshot_t* s = read_pico_pmu_get();
    if (!s->time_ok || !s->time_synced || s->unix_sec < 1700000000u) return false;
    // 快照里的时间只在 PMU 刷新时更新，中间用本机计时器往前推。
    // The snapshot time only changes on a PMU refresh; advance it with the local timer in between.
    static uint32_t s_base_unix;
    static int64_t s_base_us;
    const int64_t now_us = esp_timer_get_time();
    if (s->unix_sec != s_base_unix) {
        s_base_unix = s->unix_sec;
        s_base_us = now_us;
    }
    int64_t t = (int64_t)s_base_unix + (now_us - s_base_us) / 1000000 + (int64_t)ajie_prefs_tz_offset_min() * 60;
    int64_t days = t / 86400;
    int64_t rem = t % 86400;
    *hour = (int)(rem / 3600);
    *min = (int)(rem % 3600 / 60);
    *wday = (int)((days + 4) % 7);  // 1970-01-01 是星期四。/ 1970-01-01 was a Thursday.
    // 公历换算（Howard Hinnant 算法）。/ Civil-from-days (Howard Hinnant).
    int64_t z = days + 719468;
    int64_t era = z / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1;
    int64_t m = mp < 10 ? mp + 3 : mp - 9;
    *year = (int)(y + (m <= 2));
    *mon = (int)m;
    *day = (int)d;
    return true;
}

// 电量显示的状态：迟滞与“已充满”判定。soc 在满电充电时常停在 99%，这里用充电状态（已充满/充电器停止）补成 100。
// Battery display state: hysteresis and the "full" decision. The gauge often sticks at 99% when full on the charger, so the
// charge state (full / charger stopped) lifts it to 100.
static int s_disp_pct = -1;
static bool s_disp_full;

static void battery_update(int* pct, bool* charging, bool* full) {
    *pct = -1; *charging = false; *full = false;
    if (!read_pico_pmu_ready()) return;
    const pmu_snapshot_t* s = read_pico_pmu_get();
    if (!s->status_ok) return;
    const int raw = s->soc_permille / 10 > 100 ? 100 : s->soc_permille / 10;
    const bool charging_now = s->charge_state == PMU_CHARGE_CHARGING;
    const bool inferred_full = s->charge_state == PMU_CHARGE_FULL_INFERRED;
    const bool on_power = charging_now || inferred_full || (s->flags & PMU_STATUS_CHARGING_ACTIVE) != 0;
    // 已充满：芯片推断已满；或在位、读数 ≥99.5%；或在位、读数 ≥99% 且充电已停止（涓流结束）。
    // Full: inferred full by the chip; or on power with >=99.5%; or on power with >=99% and charging has stopped.
    const bool full_now = inferred_full || (on_power && s->soc_permille >= 995) ||
                          (on_power && s->soc_permille >= 990 && !charging_now);
    if (full_now) {
        s_disp_pct = 100; s_disp_full = true;
    } else {
        s_disp_full = false;
        if (s_disp_pct < 0) s_disp_pct = raw > 99 ? 99 : raw;
        else if (on_power) {
            // 充电中只升不降（读数小抖动 ≤2 忽略），最高 99，到 100 靠“已充满”。 / Charging: rise only (ignore <=2 jitter), cap at 99.
            if (raw > s_disp_pct) s_disp_pct = raw > 99 ? 99 : raw;
            else if (raw < s_disp_pct - 2) s_disp_pct = raw;
        } else {
            // 放电：只降不升（升 ≤2 忽略）；从 100 起 97 以上都保持 100，避免刚拔线就掉到 99/98。
            // Discharging: fall only (ignore rises <=2); from 100 stay at 100 while the gauge reads >=97 so it does not drop to 99/98 the moment the cable comes out.
            if (s_disp_pct == 100 && raw >= 97) { /* keep 100 */ }
            else if (raw < s_disp_pct) s_disp_pct = raw;
            else if (raw > s_disp_pct + 2) s_disp_pct = raw > 99 ? 99 : raw;
        }
    }
    *pct = s_disp_pct;
    *charging = charging_now && !s_disp_full;
    *full = s_disp_full;
}

int aj_battery_percent(bool* charging) {
    int pct; bool chg, full;
    battery_update(&pct, &chg, &full);
    if (charging) *charging = chg;
    return pct;
}

bool aj_battery_full(void) {
    int pct; bool chg, full;
    battery_update(&pct, &chg, &full);
    return full;
}

int aj_battery_mv(void) {
    if (!read_pico_pmu_ready()) return 0;
    const pmu_snapshot_t* s = read_pico_pmu_get();
    return s->status_ok ? s->battery_mv : 0;
}

/* ---- 诗文 / Poems ---- */

extern const uint8_t poems_txt_start[] asm("_binary_poems_txt_start");
extern const uint8_t poems_txt_end[] asm("_binary_poems_txt_end");

static size_t poems_len(void) {
    return (size_t)((uintptr_t)poems_txt_end - (uintptr_t)poems_txt_start);
}

int aj_poem_count(void) {
    { const aj_poem_src_t* src = ajie_prefs_poem_src(); if (src) return src->count(); }  // AJie 主题：自定义诗句 / custom poems
    const uint8_t* p = poems_txt_start;
    const size_t len = poems_len();
    int n = 0;
    for (size_t i = 0; i < len; i++) {
        if (p[i] == '\n') n++;
    }
    if (len > 0 && p[len - 1] != '\n') n++;
    return n;
}

bool aj_poem_line(int index, char* out, size_t n) {
    { const aj_poem_src_t* src = ajie_prefs_poem_src(); if (src) return src->line(index, out, n); }  // AJie 主题 / AJie theme
    const uint8_t* p = poems_txt_start;
    const size_t len = poems_len();
    size_t at = 0;
    for (int i = 0; i < index && at < len; at++) {
        if (p[at] == '\n') i++;
    }
    size_t k = 0;
    while (at < len && p[at] != '\n' && p[at] != '\r' && k + 1 < n) out[k++] = (char)p[at++];
    out[k] = 0;
    return k > 0;
}

int aj_poem_boot_index(void) {
    static int s_seed = -1;
    const int count = aj_poem_count();
    if (count <= 0) return -1;
    if (s_seed < 0) s_seed = (int)(esp_random() % (uint32_t)count);
    return s_seed;
}

int aj_poem_today(void) {
    int y, mo, d, wd, h, mi;
    const int count = aj_poem_count();
    if (count <= 0) return -1;
    if (aj_local_time(&y, &mo, &d, &wd, &h, &mi)) return (y * 372 + mo * 31 + d) % count;
    return aj_poem_boot_index();
}
