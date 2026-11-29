/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 汉字描红：选字（小学/初中/高中诗词用字、常用字一级/二级，或诗词页送来的一首诗），大田字格里画 1px 黑色虚线
 * 空心字（笔画数据或当前字体的轮廓），手指描写用连续 DU 实时画笔迹，写完一键清空；有笔画数据时“笔顺”逐笔涂黑并标号。
 * 笔画数据 strokes.bin 由 tools/gen_ajie_hanzi.py 从 hanzi-writer-data（Make Me a Hanzi，Arphic Public License）转换，
 * 放 TF 卡 /sdcard/study/hanzi，可在选字页下载。
 *
 * AJie Hanzi tracing: pick a character (school poem characters, common characters level 1/2, or a poem sent from the
 * poems page); a big field grid shows a hollow 1px black dashed outline (from stroke data or the current font), the
 * finger writes with live continuous-DU ink, and one tap clears it; with stroke data "Order" fills the strokes one by
 * one with numbers. strokes.bin is converted by tools/gen_ajie_hanzi.py from hanzi-writer-data (Make Me a Hanzi,
 * Arphic Public License) and lives in /sdcard/study/hanzi; the picker can download it.
 *
 * 冻结：描写区的触摸不当手势；连续 DU 停下后把描写区同步进 back_fb，之后普通刷新照常差分；没有连续 DU 时退回 DU 局刷。
 * Frozen: Touches in the writing box are not gestures; once continuous DU settles the box is synced into back_fb so
 * normal refreshes diff correctly; without continuous DU it falls back to DU area refreshes.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_study.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "continuous_du.h"
#include "esp_log.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

static const char* TAG = "ajie_hanzi";

extern const app_desc_t app_transfer;

#define STROKES_FILE AJS_HANZI_DIR "/strokes.bin"
#define LISTS_FILE AJS_HANZI_DIR "/lists.tsv"
#define LISTS_MAX 8
#define BLOB_MAX 4096
#define FLAT_MAX 2048

typedef enum { V_PICK, V_WRITE, V_NO_WIFI, V_DOWNLOAD } view_t;
enum {
    ID_NONE = 0, ID_PREV, ID_NEXT, ID_CLEAR, ID_ORDER, ID_DL, ID_MAIN, ID_PG_PREV, ID_PG_NEXT,
    ID_TAB0 = 50, ID_CELL0 = 100,
};

typedef struct { char name[40]; const char* chars; int n; } list_t;

static view_t s_view;
static char s_msg[96];

// 选字表 / Lists
static char* s_lists_buf;     ///< PSRAM
static char* s_req;           ///< PSRAM，诗词页送来的字 / Characters from the poems page
static char s_req_title[48];
static list_t s_lists[LISTS_MAX];
static int s_list_n, s_list, s_pick_page;
static int s_idx;             ///< 当前字在表里的序号 / Character index in the list

// 笔画数据 / Stroke data
static uint32_t* s_index;     ///< PSRAM：码位、偏移交替 / PSRAM: code point, offset pairs
static int s_index_n;
static uint8_t* s_blob;       ///< PSRAM
static int s_blob_len;
static int s_cp;
static int s_strokes;         ///< 0 = 没有笔画数据 / 0 = no stroke data
static float* s_fx;           ///< PSRAM，展开的多边形 / PSRAM, flattened polygon
static float* s_fy;
static uint8_t* s_bits;       ///< PSRAM，描红轮廓位图 / PSRAM, outline bitmap

// 描写 / Writing
static bool s_pen, s_ink_dirty;
static int s_lx, s_ly;
static int64_t s_push_ms;
static EpdRect s_area;
static int s_ink_x0, s_ink_y0, s_ink_x1, s_ink_y1;
static int s_demo;            ///< 笔顺演示进行到第几笔，-1 = 没在演示 / Stroke demo progress, -1 = idle
static int64_t s_demo_ms;

#define CARD_Y (AJ_BODY_TOP + 10)
#define BOX 600
#define BOX_X ((AJ_W - BOX) / 2)
#define BOX_Y (CARD_Y + 6)
#define GLYPH 540
#define GLYPH_X (BOX_X + (BOX - GLYPH) / 2)
#define GLYPH_Y (BOX_Y + (BOX - GLYPH) / 2)
#define PEN_R 6
#define GRID_COLS 8
#define GRID_ROWS 8
#define CELL 76
#define GRID_Y 380

static const EpdRect k_box = { BOX_X, BOX_Y, BOX, BOX };

/* ---- 选字表 / Lists ---- */

static void add_list(const char* name, const char* chars) {
    if (s_list_n >= LISTS_MAX) return;
    list_t* l = &s_lists[s_list_n++];
    snprintf(l->name, sizeof(l->name), "%s", name);
    l->chars = chars;
    l->n = ajs_u8_count(chars);
}

static void load_lists(void) {
    s_list_n = 0;
    if (s_req) {
        // 诗词页送来的字：去重，只留汉字。/ From the poems page: unique Hanzi only.
        char* out = ajs_alloc(strlen(s_req) + 1);
        if (out) {
            size_t k = 0;
            const char* p = s_req;
            while (*p) {
                const char* c0 = p;
                const int cp = ajs_u8_next(&p);
                if (!ajs_is_hanzi(cp)) continue;
                char ch[8];
                const int nb = ajs_u8_put(ch, cp);
                out[k] = 0;
                if (strstr(out, ch)) continue;
                memcpy(out + k, c0, (size_t)nb);
                k += (size_t)nb;
            }
            out[k] = 0;
            free(s_req);
            s_req = out;
            add_list(s_req_title[0] ? s_req_title : "这首诗", s_req);
        }
    }
    free(s_lists_buf);
    s_lists_buf = ajs_read_file(LISTS_FILE, 256 * 1024, NULL);
    if (!s_lists_buf) return;
    char* line = s_lists_buf;
    while (*line) {
        char* nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char* tab = strchr(line, '\t');
        if (line[0] != '#' && tab) {
            *tab = 0;
            char* e = tab + 1 + strcspn(tab + 1, "\r");
            *e = 0;
            if (tab[1]) add_list(line, tab + 1);
        }
        if (!nl) break;
        line = nl + 1;
    }
}

static int list_char(const list_t* l, int i) {
    const char* p = l->chars;
    int cp = 0;
    for (int k = 0; k <= i && *p; k++) cp = ajs_u8_next(&p);
    return cp;
}

/* ---- 笔画数据 / Stroke data ---- */

static void load_index(void) {
    free(s_index);
    s_index = NULL;
    s_index_n = 0;
    FILE* f = fopen(STROKES_FILE, "rb");
    if (!f) return;
    uint8_t head[12];
    if (fread(head, 1, 12, f) == 12 && !memcmp(head, "AJHZ", 4) && head[4] == 1) {
        const int n = head[8] | (head[9] << 8) | (head[10] << 16) | (head[11] << 24);
        if (n > 0 && n < 40000) {
            s_index = ajs_alloc((size_t)n * 8);
            if (s_index && fread(s_index, 8, (size_t)n, f) == (size_t)n) s_index_n = n;  // 小端 / little endian
        }
    }
    fclose(f);
    ESP_LOGI(TAG, "stroke index: %d chars", s_index_n);
}

// 读一个字的笔画（二分查找索引）。/ Load one character's strokes (binary search in the index).
static void load_char(int cp) {
    s_cp = cp;
    s_strokes = 0;
    s_blob_len = 0;
    if (!s_index_n || !s_blob) return;
    int lo = 0, hi = s_index_n - 1, at = -1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint32_t c = s_index[mid * 2];
        if (c == (uint32_t)cp) { at = mid; break; }
        if (c < (uint32_t)cp) lo = mid + 1;
        else hi = mid - 1;
    }
    if (at < 0) return;
    FILE* f = fopen(STROKES_FILE, "rb");
    if (!f) return;
    if (fseek(f, (long)s_index[at * 2 + 1], SEEK_SET) == 0) {
        s_blob_len = (int)fread(s_blob, 1, BLOB_MAX, f);
        if (s_blob_len > 0) s_strokes = s_blob[0];
    }
    fclose(f);
}

// 第 k 笔在 blob 里的起点。/ Stroke k's start in the blob.
static const uint8_t* stroke_at(int k) {
    const uint8_t* p = s_blob + 1;
    const uint8_t* end = s_blob + s_blob_len;
    for (int i = 0; i < k && p + 3 <= end; i++) {
        const int n = p[2];
        p += 3 + (n + 7) / 8 + 2 * n;
    }
    return p + 3 <= end ? p : NULL;
}

static float gx(int v) { return GLYPH_X + v * (float)GLYPH / 256.0f; }
static float gy(int v) { return GLYPH_Y + v * (float)GLYPH / 256.0f; }

// 把第 k 笔的轮廓展开成折线（二次曲线 6 段）。返回点数。/ Flatten stroke k's outline (6 segments per quadratic).
static int flatten(int k) {
    const uint8_t* s = stroke_at(k);
    if (!s || !s_fx) return 0;
    const int n = s[2];
    const uint8_t* flags = s + 3;
    const uint8_t* pt = flags + (n + 7) / 8;
    if (pt + 2 * n > s_blob + s_blob_len || n < 2) return 0;
    int m = 0;
    float px = gx(pt[0]), py = gy(pt[1]);
    s_fx[m] = px; s_fy[m] = py; m++;
    for (int i = 1; i < n && m < FLAT_MAX - 8; i++) {
        const bool ctrl = flags[i >> 3] & (1 << (i & 7));
        if (ctrl && i + 1 < n) {
            const float cx = gx(pt[2 * i]), cy = gy(pt[2 * i + 1]);
            const float ex = gx(pt[2 * i + 2]), ey = gy(pt[2 * i + 3]);
            for (int t = 1; t <= 6; t++) {
                const float u = t / 6.0f, a = (1 - u) * (1 - u), b = 2 * u * (1 - u), c = u * u;
                s_fx[m] = a * px + b * cx + c * ex;
                s_fy[m] = a * py + b * cy + c * ey;
                m++;
            }
            px = ex; py = ey;
            i++;
        } else {
            px = gx(pt[2 * i]); py = gy(pt[2 * i + 1]);
            s_fx[m] = px; s_fy[m] = py; m++;
        }
    }
    return m;
}

typedef void (*span_fn)(int y, int x0, int x1);

// 扫描线填充（奇偶规则），每条扫描线最多 64 个交点。/ Scanline fill (even-odd), up to 64 crossings per line.
static void fill_poly(int m, span_fn span) {
    if (m < 3) return;
    float ymin = s_fy[0], ymax = s_fy[0];
    for (int i = 1; i < m; i++) { if (s_fy[i] < ymin) ymin = s_fy[i]; if (s_fy[i] > ymax) ymax = s_fy[i]; }
    for (int y = (int)ymin; y <= (int)ymax + 1; y++) {
        const float sy = y + 0.5f;
        float xs[64];
        int nx = 0;
        for (int i = 0, j = m - 1; i < m; j = i++) {
            const float y0 = s_fy[j], y1 = s_fy[i];
            if ((y0 <= sy && y1 > sy) || (y1 <= sy && y0 > sy)) {
                if (nx < 64) xs[nx++] = s_fx[j] + (sy - y0) * (s_fx[i] - s_fx[j]) / (y1 - y0);
            }
        }
        for (int a = 1; a < nx; a++)
            for (int b = a; b > 0 && xs[b - 1] > xs[b]; b--) { const float t = xs[b]; xs[b] = xs[b - 1]; xs[b - 1] = t; }
        for (int a = 0; a + 1 < nx; a += 2) {
            const int x0 = (int)lroundf(xs[a]), x1 = (int)lroundf(xs[a + 1]);
            if (x1 > x0) span(y, x0, x1);
        }
    }
}

static uint8_t* s_span_fb;
static void span_fb(int y, int x0, int x1) { aj_fill(s_span_fb, (EpdRect){ x0, y, x1 - x0, 1 }, AJ_INK); }
static void span_bits(int y, int x0, int x1) {
    y -= GLYPH_Y;
    if (y < 0 || y >= GLYPH) return;
    for (int x = x0 - GLYPH_X; x < x1 - GLYPH_X; x++)
        if (x >= 0 && x < GLYPH) s_bits[(y * GLYPH + x) >> 3] |= (uint8_t)(1 << ((y * GLYPH + x) & 7));
}

static bool bit_at(int x, int y) {
    if (x < 0 || y < 0 || x >= GLYPH || y >= GLYPH) return false;
    return s_bits[(y * GLYPH + x) >> 3] & (1 << ((y * GLYPH + x) & 7));
}

// 读回 framebuffer 的一个像素是不是黑的（逻辑坐标）。/ Whether a framebuffer pixel is dark (logical coordinates).
static bool fb_dark(const uint8_t* fb, int x, int y) {
#ifdef AJS_HOST
    return fb[y * AJ_W + x] < 0x80;
#else
    int px, py;
    continuous_du_from_logical(x, y, &px, &py);
    const uint8_t b = fb[py * (epd_width() / 2) + px / 2];
    return ((px & 1) ? (b >> 4) : (b & 15)) < 8;
#endif
}

/* ---- 绘制 / Drawing ---- */

// 田字格：粗外框，中线与对角线用虚线。/ Field grid: a thick frame, dashed center lines and diagonals.
static void draw_grid(uint8_t* fb) {
    const EpdRect r = k_box;
    aj_fill(fb, r, AJ_WHITE);
    aj_fill(fb, (EpdRect){ r.x, r.y, r.width, 4 }, AJ_INK);
    aj_fill(fb, (EpdRect){ r.x, r.y + r.height - 4, r.width, 4 }, AJ_INK);
    aj_fill(fb, (EpdRect){ r.x, r.y, 4, r.height }, AJ_INK);
    aj_fill(fb, (EpdRect){ r.x + r.width - 4, r.y, 4, r.height }, AJ_INK);
    ajs_dash_h(fb, r.x + 4, r.y + r.height / 2, r.width - 8, 10);
    ajs_dash_v(fb, r.x + r.width / 2, r.y + 4, r.height - 8, 10);
    // 米字格对角线：每隔 14 像素点一段 4 像素。/ Diagonals: a 4-pixel dash every 14 pixels.
    for (int i = 8; i < r.width - 8; i++) {
        if ((i % 14) >= 4) continue;
        aj_fill(fb, (EpdRect){ r.x + i, r.y + i, 1, 1 }, AJ_INK);
        aj_fill(fb, (EpdRect){ r.x + r.width - 1 - i, r.y + i, 1, 1 }, AJ_INK);
    }
}

// 轮廓位图的边缘画成 1px 虚线（3×3 棋盘格取一半）。/ Draw the bitmap's edge as a 1px dashed line (half of a 3x3 checker).
static void draw_outline(uint8_t* fb) {
    for (int y = 0; y < GLYPH; y++)
        for (int x = 0; x < GLYPH; x++) {
            if (!bit_at(x, y)) continue;
            if (bit_at(x - 1, y) && bit_at(x + 1, y) && bit_at(x, y - 1) && bit_at(x, y + 1)) continue;
            if (((x / 3) + (y / 3)) & 1) continue;
            aj_fill(fb, (EpdRect){ GLYPH_X + x, GLYPH_Y + y, 1, 1 }, AJ_INK);
        }
}

static void build_bits(uint8_t* fb) {
    if (!s_bits) return;
    memset(s_bits, 0, GLYPH * GLYPH / 8);
    if (s_strokes) {
        for (int k = 0; k < s_strokes; k++) fill_poly(flatten(k), span_bits);
        return;
    }
    // 没有笔画数据：用当前字体画实心字再读回来取轮廓。/ No stroke data: draw the glyph with the font and read it back.
    char ch[8];
    ajs_u8_put(ch, s_cp);
    ajs_font_t f;
    ajs_font_begin(&f);
    aj_fill(fb, (EpdRect){ GLYPH_X, GLYPH_Y, GLYPH, GLYPH }, AJ_WHITE);
    aj_text_center_t(fb, AJ_W / 2, GLYPH_Y + 10, GLYPH - 40, ch, false, AJ_T_INK, 15);
    ajs_font_end(&f);
    for (int y = 0; y < GLYPH; y++)
        for (int x = 0; x < GLYPH; x++)
            if (fb_dark(fb, GLYPH_X + x, GLYPH_Y + y)) s_bits[(y * GLYPH + x) >> 3] |= (uint8_t)(1 << ((y * GLYPH + x) & 7));
    aj_fill(fb, (EpdRect){ GLYPH_X, GLYPH_Y, GLYPH, GLYPH }, AJ_WHITE);
}

static void draw_number(uint8_t* fb, int k) {
    const uint8_t* s = stroke_at(k);
    if (!s) return;
    char t[16];
    snprintf(t, sizeof(t), "%d", k + 1);
    const int w = aj_text_w(AJ_PX_TINY, t, true) + 12;
    int x = (int)gx(s[0]) - w / 2, y = (int)gy(s[1]) - 18;
    if (x < BOX_X + 6) x = BOX_X + 6;
    if (y < BOX_Y + 6) y = BOX_Y + 6;
    aj_fill(fb, (EpdRect){ x - 2, y - 2, w + 4, 40 }, AJ_WHITE);
    aj_fill(fb, (EpdRect){ x, y, w, 36 }, AJ_INK);
    aj_text_t(fb, x + 6, y + 4, AJ_PX_TINY, t, true, 15, 0);
}

static void draw_box(uint8_t* fb) {
    draw_grid(fb);
    draw_outline(fb);
}

static void render_write(uint8_t* fb) {
    draw_box(fb);
    if (s_demo >= 0) {
        s_span_fb = fb;
        for (int k = 0; k < s_demo && k < s_strokes; k++) fill_poly(flatten(k), span_fb);
        for (int k = 0; k < s_demo && k < s_strokes; k++) draw_number(fb, k);
    }
    const list_t* l = s_list < s_list_n ? &s_lists[s_list] : NULL;
    char info[96], ch[8];
    ajs_u8_put(ch, s_cp);
    if (s_strokes) snprintf(info, sizeof(info), "%s · 共 %d 画", l ? l->name : "", s_strokes);
    else snprintf(info, sizeof(info), "%s · 无笔顺数据，按字体轮廓", l ? l->name : "");
    aj_text_center_t(fb, AJ_W / 2, BOX_Y + BOX + 22, AJ_PX_SMALL, info, false, AJ_T_INK, 15);
    const int gap = 14, bw = (AJ_W - 2 * AJ_MARGIN - 3 * gap) / 4, y = BOX_Y + BOX + 86;
    ajs_button(fb, (EpdRect){ AJ_MARGIN, y, bw, 110 }, "上一个", false, ID_PREV);
    ajs_button(fb, (EpdRect){ AJ_MARGIN + (bw + gap), y, bw, 110 }, "清空", true, ID_CLEAR);
    ajs_button(fb, (EpdRect){ AJ_MARGIN + 2 * (bw + gap), y, bw, 110 }, s_strokes ? (s_demo >= 0 ? "停止" : "笔顺") : "无笔顺",
               false, s_strokes ? ID_ORDER : ID_NONE);
    ajs_button(fb, (EpdRect){ AJ_MARGIN + 3 * (bw + gap), y, bw, 110 }, "下一个", false, ID_NEXT);
    aj_text_center_t(fb, AJ_W / 2, y + 140, AJ_PX_TINY, "手指在格子里描写 · 右滑返回选字", false, AJ_T_INK, 15);
}

static void render_pick(uint8_t* fb) {
    const int sh = ajs_shade();
    if (!s_list_n) {
        ajs_center_note(fb, 300, AJ_ICON_FONT, "还没有选字表", "下载笔顺数据（约 3.6 MB）后开始描红");
        ajs_button(fb, (EpdRect){ AJ_MARGIN, 600, AJ_W - 2 * AJ_MARGIN, 110 }, "下载笔顺数据", true, ID_DL);
        aj_text_center_t(fb, AJ_W / 2, 740, AJ_PX_TINY, "hanzi-writer-data · Arphic Public License", false, AJ_T_INK, 15);
        if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, 800, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
        return;
    }
    // 表名页签：每行 3 个。/ List tabs, 3 per row.
    const int tw = (AJ_W - 2 * AJ_MARGIN - 2 * 12) / 3, th = 64;
    for (int i = 0; i < s_list_n && i < 6; i++) {
        EpdRect r = { AJ_MARGIN + (i % 3) * (tw + 12), CARD_Y + (i / 3) * (th + 12), tw, th };
        const bool on = i == s_list;
        aj_fill(fb, r, AJ_INK);
        if (!on) aj_fill(fb, (EpdRect){ r.x + 3, r.y + 3, r.width - 6, r.height - 6 }, AJ_WHITE);
        aj_text_center_t(fb, r.x + r.width / 2, r.y + (th - AJ_PX_TINY) / 2 - 3, AJ_PX_TINY, s_lists[i].name, true, on ? 15 : 0, on ? 0 : 15);
        ajs_hit(r, ID_TAB0 + i);
    }
    const list_t* l = &s_lists[s_list];
    const int per = GRID_COLS * GRID_ROWS, pages = (l->n + per - 1) / per;
    if (s_pick_page >= pages) s_pick_page = 0;
    const int gx0 = (AJ_W - GRID_COLS * CELL) / 2;
    ajs_font_t f;
    ajs_font_begin(&f);
    const char* p = l->chars;
    for (int k = 0; k < s_pick_page * per && *p; k++) ajs_u8_next(&p);
    for (int k = 0; k < per && *p; k++) {
        const char* c0 = p;
        ajs_u8_next(&p);
        char ch[8];
        memcpy(ch, c0, (size_t)(p - c0));
        ch[p - c0] = 0;
        EpdRect r = { gx0 + (k % GRID_COLS) * CELL, GRID_Y + (k / GRID_COLS) * CELL, CELL, CELL };
        aj_fill(fb, (EpdRect){ r.x, r.y, r.width, 2 }, AJ_INK);
        aj_fill(fb, (EpdRect){ r.x, r.y, 2, r.height }, AJ_INK);
        if (k % GRID_COLS == GRID_COLS - 1) aj_fill(fb, (EpdRect){ r.x + r.width - 2, r.y, 2, r.height }, AJ_INK);
        if (k / GRID_COLS == GRID_ROWS - 1 || !*p || k == per - 1) aj_fill(fb, (EpdRect){ r.x, r.y + r.height - 2, r.width, 2 }, AJ_INK);
        aj_text_center_t(fb, r.x + CELL / 2, r.y + 12, 48, ch, false, AJ_T_INK, 15);
        ajs_hit(r, ID_CELL0 + k);
    }
    ajs_font_end(&f);
    const int y = GRID_Y + GRID_ROWS * CELL + 22;
    char t[48];
    snprintf(t, sizeof(t), "%d / %d 页 · 共 %d 字", s_pick_page + 1, pages, l->n);
    aj_text_center_t(fb, AJ_W / 2, y + 22, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
    ajs_button(fb, (EpdRect){ AJ_MARGIN, y, 130, 80 }, "<", false, ID_PG_PREV);
    ajs_button(fb, (EpdRect){ AJ_W - AJ_MARGIN - 130, y, 130, 80 }, ">", false, ID_PG_NEXT);
    (void)sh;
    if (!s_index_n) {
        ajs_button(fb, (EpdRect){ AJ_MARGIN, y + 100, AJ_W - 2 * AJ_MARGIN, 84 }, "下载笔顺数据", false, ID_DL);
    }
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, y + 196, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
}

static void hanzi_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    ajs_hits_reset();
    char right[32] = "", title[24] = "描红";
    if (s_view == V_WRITE && s_list < s_list_n) {
        char ch[8];
        ajs_u8_put(ch, s_cp);
        snprintf(title, sizeof(title), "描红 · %s", ch);
        snprintf(right, sizeof(right), "%d / %d", s_idx + 1, s_lists[s_list].n);
    }
    if (s_view == V_NO_WIFI || s_view == V_DOWNLOAD) snprintf(title, sizeof(title), "下载笔顺");
    ajs_font_t f;
    ajs_font_begin(&f);
    aj_header(fb, title, true, right[0] ? right : NULL);
    ajs_font_end(&f);
    switch (s_view) {
        case V_PICK: render_pick(fb); break;
        case V_WRITE: render_write(fb); break;
        case V_NO_WIFI:
            ajs_center_note(fb, AJ_H / 2 - 220, AJ_ICON_WIFI, "还没有连过 Wi-Fi", "先在「传书」里选择网络并输入密码");
            ajs_button(fb, (EpdRect){ AJ_MARGIN, AJ_H / 2 + 60, AJ_W - 2 * AJ_MARGIN, 92 }, "去连接 Wi-Fi", true, ID_MAIN);
            break;
        case V_DOWNLOAD: ajs_dl_render(fb, "笔顺数据", ID_MAIN); break;
    }
}

/* ---- 描写 / Writing ---- */

// 画笔：在 fb 上画实心圆，同时给连续 DU 标压黑相位。/ Pen: a filled disc in fb, marked dark for continuous DU.
static void pen_dot(app_ctx_t* ctx, int x, int y) {
    for (int dy = -PEN_R; dy <= PEN_R; dy++) {
        const int hw = (int)sqrtf((float)(PEN_R * PEN_R - dy * dy));
        int x0 = x - hw, x1 = x + hw, yy = y + dy;
        if (yy < BOX_Y + 4 || yy >= BOX_Y + BOX - 4) continue;
        if (x0 < BOX_X + 4) x0 = BOX_X + 4;
        if (x1 > BOX_X + BOX - 5) x1 = BOX_X + BOX - 5;
        if (x1 >= x0) aj_fill(ctx->fb, (EpdRect){ x0, yy, x1 - x0 + 1, 1 }, AJ_INK);
    }
#ifndef AJS_HOST
    if (ctx->continuous_ready) {
        int px, py;
        continuous_du_from_logical(x, y, &px, &py);
        continuous_du_mark_circle(px, py, PEN_R, continuous_du_dark_phases());
    }
#endif
    if (x - PEN_R < s_ink_x0) s_ink_x0 = x - PEN_R;
    if (y - PEN_R < s_ink_y0) s_ink_y0 = y - PEN_R;
    if (x + PEN_R > s_ink_x1) s_ink_x1 = x + PEN_R;
    if (y + PEN_R > s_ink_y1) s_ink_y1 = y + PEN_R;
    s_ink_dirty = true;
}

static void pen_line(app_ctx_t* ctx, int x0, int y0, int x1, int y1) {
    const int dx = x1 - x0, dy = y1 - y0;
    const int steps = (int)(sqrtf((float)(dx * dx + dy * dy)) / 2) + 1;
    for (int i = 1; i <= steps; i++) pen_dot(ctx, x0 + dx * i / steps, y0 + dy * i / steps);
}

static void ink_reset(void) {
    s_ink_x0 = s_ink_y0 = 100000;
    s_ink_x1 = s_ink_y1 = -1;
    s_ink_dirty = false;
}

// 连续 DU 停下后把描写区写进 back_fb：屏上现在就是 front_fb 的样子。/ Once settled, the panel shows front_fb: sync back_fb.
static void sync_back(app_ctx_t* ctx) {
#ifndef AJS_HOST
    if (!ctx->hl || !ctx->hl->back_fb || !ctx->hl->front_fb) return;
    const EpdRect pr = continuous_du_rect_from_logical(k_box);
    const int stride = epd_width() / 2;
    const int x0 = pr.x / 2, x1 = (pr.x + pr.width + 1) / 2;
    for (int y = pr.y; y < pr.y + pr.height; y++)
        if (y >= 0 && y < epd_height()) memcpy(ctx->hl->back_fb + (size_t)y * stride + x0, ctx->hl->front_fb + (size_t)y * stride + x0, (size_t)(x1 - x0));
#else
    (void)ctx;
#endif
}

static void settle(app_ctx_t* ctx) {
#ifndef AJS_HOST
    if (ctx->continuous_ready && continuous_du_busy()) continuous_du_reset();
#endif
    if (s_ink_dirty || s_pen) sync_back(ctx);
    s_pen = false;
    ink_reset();
}

// 换字时建轮廓位图（fb 当草稿用，随后整页重画）。/ Build the outline bitmap on a new character (fb is scratch; the page is redrawn).
static void open_char(app_ctx_t* ctx, int idx) {
    const list_t* l = &s_lists[s_list];
    if (idx < 0) idx = l->n - 1;
    if (idx >= l->n) idx = 0;
    s_idx = idx;
    s_demo = -1;
    load_char(list_char(l, idx));
    build_bits(ctx->fb);
    s_view = V_WRITE;
}

static bool in_box(int x, int y) {
    return x >= BOX_X + 4 && x < BOX_X + BOX - 4 && y >= BOX_Y + 4 && y < BOX_Y + BOX - 4;
}

static app_redraw_t back(app_ctx_t* ctx) {
    switch (s_view) {
        case V_WRITE: settle(ctx); s_view = V_PICK; return APP_REDRAW_PAGE;
        case V_DOWNLOAD: ajs_dl_cancel(); return APP_REDRAW_PAGE;
        case V_NO_WIFI: s_view = V_PICK; return APP_REDRAW_PAGE;
        default: ctx->request_return = true; return APP_REDRAW_NONE;
    }
}

static app_redraw_t hanzi_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    // 描写区里的触摸是笔迹，不是手势。/ Touches in the writing box are ink, not gestures.
    if (s_view == V_WRITE && in_box(ev->x0, ev->y0)) return APP_REDRAW_NONE;
    if (ev->type == UI_GESTURE_SWIPE_R && s_view != V_DOWNLOAD) return back(ctx);
    if (s_view == V_PICK && (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D || ev->type == UI_GESTURE_SWIPE_L)) {
        if (!s_list_n) return APP_REDRAW_NONE;
        const int per = GRID_COLS * GRID_ROWS, pages = (s_lists[s_list].n + per - 1) / per;
        const int p = s_pick_page + (ev->type == UI_GESTURE_SWIPE_D ? -1 : 1);
        if (p < 0 || p >= pages) return APP_REDRAW_NONE;
        s_pick_page = p;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) return back(ctx);
    const int id = ajs_hit_tap(ev->x0, ev->y0, ev->x, ev->y);
    if (!id) return APP_REDRAW_NONE;
    switch (id) {
        case ID_PREV: case ID_NEXT: settle(ctx); open_char(ctx, s_idx + (id == ID_NEXT ? 1 : -1)); return APP_REDRAW_PAGE;
        case ID_CLEAR: settle(ctx); s_demo = -1; return APP_REDRAW_PAGE;
        case ID_ORDER:
            settle(ctx);
            if (s_demo >= 0) { s_demo = -1; return APP_REDRAW_PAGE; }
            s_demo = 0;
            s_demo_ms = ctx->now_ms;
            return APP_REDRAW_PAGE;
        case ID_PG_PREV: case ID_PG_NEXT: {
            const int per = GRID_COLS * GRID_ROWS, pages = (s_lists[s_list].n + per - 1) / per;
            const int p = s_pick_page + (id == ID_PG_NEXT ? 1 : -1);
            if (p < 0 || p >= pages) return APP_REDRAW_NONE;
            s_pick_page = p;
            return APP_REDRAW_PAGE;
        }
        case ID_DL: {
            static const char* const k_files[] = { "hanzi/strokes.bin", "hanzi/lists.tsv", "hanzi/ARPHICPL.TXT", "hanzi/README.txt" };
            if (ajs_dl_begin(k_files, 4, 3660, s_msg, sizeof(s_msg))) s_view = V_DOWNLOAD;
            return APP_REDRAW_PAGE;
        }
        case ID_MAIN:
            if (s_view == V_NO_WIFI) { app_transfer_open_wifi_setup(); ctx->request_app = &app_transfer; return APP_REDRAW_NONE; }
            if (s_view == V_DOWNLOAD && !ajs_dl_cancelling()) { ajs_dl_cancel(); return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        default: break;
    }
    if (id >= ID_TAB0 && id < ID_TAB0 + s_list_n) {
        if (s_list == id - ID_TAB0) return APP_REDRAW_NONE;
        s_list = id - ID_TAB0;
        s_pick_page = 0;
        return APP_REDRAW_PAGE;
    }
    if (id >= ID_CELL0 && id < ID_CELL0 + GRID_COLS * GRID_ROWS) {
        const int i = s_pick_page * GRID_COLS * GRID_ROWS + id - ID_CELL0;
        if (i < s_lists[s_list].n) { ink_reset(); open_char(ctx, i); }
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t hanzi_tick(app_ctx_t* ctx) {
    if (s_view == V_DOWNLOAD) {
        const ajs_dl_state_t st = ajs_dl_poll(ctx->now_ms);
        if (st == AJS_DL_CONNECTING) return APP_REDRAW_NONE;
        if (st == AJS_DL_RUNNING) return ajs_dl_should_redraw(ctx->now_ms) && !(ctx->touch && ctx->touch->touched) ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
        if (st == AJS_DL_NO_WIFI) { s_view = V_NO_WIFI; return APP_REDRAW_PAGE; }
        snprintf(s_msg, sizeof(s_msg), "%s", ajs_dl_message(st));
        load_index();
        load_lists();
        s_view = V_PICK;
        return APP_REDRAW_FULL;
    }
    if (s_view != V_WRITE) return APP_REDRAW_NONE;
    // 笔顺演示：每 450 毫秒涂一笔，局刷字格。/ Stroke demo: one stroke every 450 ms, refreshing the box only.
    if (s_demo >= 0 && s_demo < s_strokes) {
        if (ctx->now_ms - s_demo_ms < 450) return APP_REDRAW_NONE;
        s_demo_ms = ctx->now_ms;
        s_demo++;
        s_span_fb = ctx->fb;
        fill_poly(flatten(s_demo - 1), span_fb);
        for (int k = 0; k < s_demo; k++) draw_number(ctx->fb, k);
        s_area = k_box;
        return APP_REDRAW_AREA;
    }
    const cst836u_touch_t* t = ctx->touch;
    const bool down = t && t->touched && t->count == 1 && in_box(t->x, t->y) && s_demo < 0;
    if (down) {
        if (!s_pen) { s_pen = true; pen_dot(ctx, t->x, t->y); s_lx = t->x; s_ly = t->y; }
        else if (abs(t->x - s_lx) + abs(t->y - s_ly) >= 2) { pen_line(ctx, s_lx, s_ly, t->x, t->y); s_lx = t->x; s_ly = t->y; }
    } else {
        s_pen = false;
    }
#ifndef AJS_HOST
    if (ctx->continuous_ready) {
        if (continuous_du_busy()) {
            continuous_du_scan(ctx->hl, continuous_du_rect_from_logical(k_box));
        } else if (s_ink_dirty && !down) {
            sync_back(ctx);
            ink_reset();
        }
        return APP_REDRAW_NONE;
    }
#endif
    // 没有连续 DU：攒一会儿笔迹再 DU 局刷。/ No continuous DU: batch the ink, then a DU area refresh.
    if (s_ink_dirty && ctx->now_ms - s_push_ms >= 150) {
        s_push_ms = ctx->now_ms;
        s_area = (EpdRect){ s_ink_x0, s_ink_y0, s_ink_x1 - s_ink_x0 + 1, s_ink_y1 - s_ink_y0 + 1 };
        ink_reset();
        return APP_REDRAW_AREA;
    }
    return APP_REDRAW_NONE;
}

static EpdRect hanzi_area(app_ctx_t* ctx) {
    (void)ctx;
    return s_area;
}

/* ---- 生命周期 / Lifecycle ---- */

static void hanzi_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    ajs_hits_init();
    s_msg[0] = 0;
    s_blob = ajs_alloc(BLOB_MAX);
    s_fx = ajs_alloc(FLAT_MAX * sizeof(float));
    s_fy = ajs_alloc(FLAT_MAX * sizeof(float));
    s_bits = ajs_alloc(GLYPH * GLYPH / 8);
    free(s_req);
    s_req = NULL;
    const bool req = ajs_hanzi_take(s_req_title, sizeof(s_req_title), &s_req);
    load_index();
    load_lists();
    s_list = 0;
    s_pick_page = 0;
    s_demo = -1;
    s_pen = false;
    ink_reset();
    s_view = V_PICK;
    if (req && s_list_n) open_char(ctx, 0);
}

static void hanzi_exit(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(true);
    settle(ctx);
    ajs_dl_stop();
    free(s_blob); free(s_fx); free(s_fy); free(s_bits); free(s_index); free(s_lists_buf); free(s_req);
    s_blob = NULL; s_fx = NULL; s_fy = NULL; s_bits = NULL; s_index = NULL; s_lists_buf = NULL; s_req = NULL;
    s_index_n = s_list_n = 0;
    ajs_hits_free();
}

static void hanzi_media_lost(app_ctx_t* ctx) {
    settle(ctx);
    ajs_dl_stop();
    free(s_index); free(s_lists_buf);
    s_index = NULL; s_lists_buf = NULL;
    s_index_n = 0;
    s_list_n = s_req ? 1 : 0;
    s_list = 0;
    s_view = V_PICK;
    snprintf(s_msg, sizeof(s_msg), "TF 卡不可用");
}

// 实体键：选字页左右翻页；描写页左 = 上一个字，右 = 下一个字，中 = 笔顺演示 / 停止；其余落到全局。
// 电源键（描写页）：单击 = 下一个字，双击 = 上一个字。
// Hardware keys: the picker pages with left/right; writing page: left = previous character, right = next, middle = stroke-order
// demo on/off; the rest falls to global. Power key (writing page): click = next character, double = previous.
static app_redraw_t hanzi_key(app_ctx_t* ctx, int key) {
    if (s_view == V_PICK && (key == UI_KEY_1 || key == UI_KEY_3)) {
        ui_gesture_event_t ev = { .type = key == UI_KEY_1 ? UI_GESTURE_SWIPE_D : UI_GESTURE_SWIPE_U };
        return hanzi_gesture(ctx, &ev);
    }
    if (s_view == V_WRITE) {
        if (key == UI_KEY_1 || key == UI_KEY_3) {
            settle(ctx);
            open_char(ctx, s_idx + (key == UI_KEY_3 ? 1 : -1));
            return APP_REDRAW_PAGE;
        }
        if (key == UI_KEY_2) {
            settle(ctx);
            if (s_demo >= 0) { s_demo = -1; return APP_REDRAW_PAGE; }
            s_demo = 0;
            s_demo_ms = ctx->now_ms;
            return APP_REDRAW_PAGE;
        }
    }
    return APP_REDRAW_NONE;
}
static bool hanzi_pwant(void) { return ajie_prefs_pwr_turn() && s_view == V_WRITE; }
static app_redraw_t hanzi_pclick(app_ctx_t* ctx, int dir) {
    settle(ctx);
    open_char(ctx, s_idx + (dir > 0 ? 1 : -1));
    return APP_REDRAW_PAGE;
}

const app_desc_t app_ajie_hanzi = {
    .nav_keys = true,
    .on_key = hanzi_key,
    .wants_power_clicks = hanzi_pwant,
    .on_power_click = hanzi_pclick,
    .title = "描红 Tracing",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = false,
    .on_enter = hanzi_enter,
    .on_exit = hanzi_exit,
    .on_media_lost = hanzi_media_lost,
    .render = hanzi_render,
    .on_gesture = hanzi_gesture,
    .on_tick = hanzi_tick,
    .area_hint = hanzi_area,
};
