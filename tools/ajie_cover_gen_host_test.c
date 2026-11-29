/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 生成封面主机测试：在真实的 4bpp 物理帧缓冲（设备旋转）和真字体上画封面，检查确定性、三种版式都出现、边框与小方块、
 * 长书名/空书名/英文书名不溢出，并把一批封面写成 PGM 供肉眼检查。
 * Generated-cover host test: draws covers on a real 4bpp physical frame buffer (device rotation) with a real font, and
 * checks determinism, that all three layouts occur, the frame and squares, that long / empty / Latin titles do not
 * overflow, and dumps a batch of covers as PGM for eyeballing.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_cover_gen.h"
#include "ajie_i18n.h"
#include "ajie_library.h"
#include "ajie_ui.h"
#include "ajie_prefs.h"
#include "esp_err.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"

static int g_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

/* ---- epdiy 的逐像素路径 / epdiy's per-pixel path ---- */
#define PW 1216
#define PH 684
static enum EpdRotation s_rot = EPD_ROT_INVERTED_PORTRAIT;
int epd_width(void) { return PW; }
int epd_height(void) { return PH; }
enum EpdRotation epd_get_rotation(void) { return s_rot; }
typedef struct { uint16_t x, y; } coord_t;
#define SWAP(a, b) { int t = a; a = b; b = t; }
static coord_t rotate(uint16_t x, uint16_t y) {
    switch (s_rot) {
        case EPD_ROT_LANDSCAPE: break;
        case EPD_ROT_PORTRAIT: SWAP(x, y); x = epd_width() - x - 1; break;
        case EPD_ROT_INVERTED_LANDSCAPE: x = epd_width() - x - 1; y = epd_height() - y - 1; break;
        case EPD_ROT_INVERTED_PORTRAIT: SWAP(x, y); y = epd_height() - y - 1; break;
    }
    return (coord_t){ x, y };
}
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* framebuffer) {
    coord_t c = rotate(x, y);
    x = c.x; y = c.y;
    if (x < 0 || x >= epd_width() || y < 0 || y >= epd_height()) return;
    uint8_t* p = &framebuffer[y * epd_width() / 2 + x / 2];
    if (x % 2) *p = (*p & 0x0F) | (color & 0xF0);
    else *p = (*p & 0xF0) | (color >> 4);
}
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb) {
    for (int i = r.y; i < r.y + r.height; i++)
        for (int k = 0; k < r.width; k++) epd_draw_pixel(r.x + k, i, color, fb);
}

/* ---- 真字体桩 / A real font stub ---- */
static stbtt_fontinfo s_font;
static unsigned char* s_font_data;
static int s_weight = 400;
static void font_load(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    s_font_data = malloc((size_t)n);
    if (fread(s_font_data, 1, (size_t)n, f) != (size_t)n) exit(1);
    fclose(f);
    if (!stbtt_InitFont(&s_font, s_font_data, 0)) { fprintf(stderr, "bad font\n"); exit(1); }
}
static int utf8_decode(const char** p) {
    const unsigned char* s = (const unsigned char*)*p;
    int c = s[0], n = 1;
    if (c >= 0xF0) { c = ((s[0] & 7) << 18) | ((s[1] & 63) << 12) | ((s[2] & 63) << 6) | (s[3] & 63); n = 4; }
    else if (c >= 0xE0) { c = ((s[0] & 15) << 12) | ((s[1] & 63) << 6) | (s[2] & 63); n = 3; }
    else if (c >= 0xC0) { c = ((s[0] & 31) << 6) | (s[1] & 63); n = 2; }
    *p += n;
    return c;
}
int ttf_get_weight(void) { return s_weight; }
void ttf_set_weight(int w) { s_weight = w; }
int ttf_ascender_px(int px) {
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&s_font, &asc, &desc, &gap);
    return (int)lroundf(asc * stbtt_ScaleForPixelHeight(&s_font, (float)px));
}
int ttf_text_width_px(int px, const char* text) {
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    float w = 0;
    for (const char* p = text; *p;) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&s_font, utf8_decode(&p), &adv, &lsb);
        w += adv * sc;
    }
    return (int)lroundf(w);
}
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* text, enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    (void)align;
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    float cx = (float)x;
    const int bold = s_weight >= 600;
    for (const char* p = text; *p;) {
        int cp = utf8_decode(&p), adv, lsb, x0, y0, x1, y1;
        stbtt_GetCodepointHMetrics(&s_font, cp, &adv, &lsb);
        stbtt_GetCodepointBitmapBox(&s_font, cp, sc, sc, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0) {
            unsigned char* bm = calloc((size_t)(gw * gh), 1);
            stbtt_MakeCodepointBitmap(&s_font, bm, gw, gh, gw, sc, sc, cp);
            for (int b = 0; b <= bold; b++)
                for (int j = 0; j < gh; j++)
                    for (int i = 0; i < gw; i++) {
                        int a = bm[j * gw + i];
                        if (a < 40) continue;
                        const int v = bg * 16 + a * (fg * 16 - bg * 16) / 255;
                        epd_draw_pixel((int)cx + x0 + i + b, y + y0 + j, (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v), fb);
                    }
            free(bm);
        }
        cx += adv * sc;
    }
}
int ajie_prefs_tz_offset_min(void) { return 480; }
const char* ajie_prefs_device_name(void) { return "AJie"; }
int ajie_prefs_deco(void) { return 1; }
int ajie_prefs_icon_style(void) { return 0; }
const aj_poem_src_t* ajie_prefs_poem_src(void) { return NULL; }
static pmu_snapshot_t s_pmu = { .status_ok = true, .time_ok = true, .soc_permille = 760, .unix_sec = 1795845900u, .time_synced = 1 };
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
uint32_t esp_random(void) { return 4; }
int64_t esp_timer_get_time(void) { return 0; }

/* ---- 测试 / Tests ---- */

static int black_in(const uint8_t* c, int x, int y, int w, int h) {
    int n = 0;
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) if (c[j * AJ_COVER_W + i] < 96) n++;
    return n;
}

static void check_cover(const char* title, const char* author, int* layouts_seen) {
    static uint8_t a[AJ_COVER_W * AJ_COVER_H], b[AJ_COVER_W * AJ_COVER_H];
    memset(a, 7, sizeof(a));
    CHECK(ajie_cover_generate(title, author, a));
    CHECK(ajie_cover_generate(title, author, b));
    CHECK(!memcmp(a, b, sizeof(a)));  // 确定性 / deterministic
    const uint32_t h = ajie_cover_hash(title && title[0] ? title : "未命名");
    layouts_seen[h % 3]++;
    // 边框：四角的 2 像素内一定是黑的。 / Frame: the corners are black.
    CHECK(a[2 * AJ_COVER_W + 2] < 30);
    CHECK(a[2 * AJ_COVER_W + (AJ_COVER_W - 3)] < 30);
    CHECK(a[(AJ_COVER_H - 3) * AJ_COVER_W + 2] < 30);
    CHECK(a[(AJ_COVER_H - 3) * AJ_COVER_W + (AJ_COVER_W - 3)] < 30);
    // 底部三个小方块：至少有一部分黑像素（实心或空心的边）。 / The three squares: some black pixels there.
    CHECK(black_in(a, AJ_COVER_W / 2 - 24, 226, 48, 10) > 40);
    // 总墨量合理：既不是空白也不是全黑。 / Total ink is sane: neither blank nor solid.
    const int ink = black_in(a, 0, 0, AJ_COVER_W, AJ_COVER_H);
    CHECK(ink > AJ_COVER_W * AJ_COVER_H / 14 && ink < AJ_COVER_W * AJ_COVER_H * 4 / 5);
    // 书名区域有字。 / The title area has glyphs.
    CHECK(black_in(a, 18, 22, AJ_COVER_W - 36, 150) > 40 || (h % 3) == 1);
}

static void dump(const char* dir, const char* name, const uint8_t* px, int w, int h) {
    char p[512];
    snprintf(p, sizeof(p), "%s/%s.pgm", dir, name);
    FILE* f = fopen(p, "wb");
    if (!f) return;
    fprintf(f, "P5\n%d %d\n255\n", w, h);
    fwrite(px, 1, (size_t)w * (size_t)h, f);
    fclose(f);
}

int main(int argc, char** argv) {
    const char* font = argc > 1 ? argv[1] : "main/assets/builtin.ttf";
    const char* outdir = argc > 2 ? argv[2] : NULL;
    font_load(font);
    static const struct { const char* t; const char* a; } books[] = {
        { "明朝那些事儿", "当年明月" }, { "三体", "刘慈欣" }, { "红楼梦", "曹雪芹" }, { "The Pragmatic Programmer", "Hunt & Thomas" },
        { "人间词话", "王国维" }, { "宋词选（集词选、词史、词论于一本的经典宋词选本，博览宋词全貌）", "胡云翼" },
        { "Thinking, Fast and Slow", "Daniel Kahneman" }, { "a", NULL }, { "一", "某" },
        { "生活，是很好玩的（汪曾祺散文精华，一册囊括。读汪曾祺，发现生活之美，做个有趣之人）", "汪曾祺" },
        { "Pride and Prejudice and Other Long Titled Stories of Everyday Life", "Jane Austen" }, { "浮生六记", "沈复" },
        { "", NULL }, { NULL, NULL }, { "ＡＢＣ　全角　空格", "测试" },
    };
    int layouts[3] = { 0, 0, 0 };
    s_weight = 400;
    g_aj_ui_large = 1;  // 封面不受“界面大小”影响，且设置要被恢复 / covers ignore UI size and the setting is restored
    for (size_t i = 0; i < sizeof(books) / sizeof(books[0]); i++) {
        check_cover(books[i].t, books[i].a, layouts);
        CHECK(g_aj_ui_large == 1);
        if (outdir) {
            static uint8_t px[AJ_COVER_W * AJ_COVER_H];
            ajie_cover_generate(books[i].t, books[i].a, px);
            char name[32];
            snprintf(name, sizeof(name), "cover-%02d", (int)i);
            dump(outdir, name, px, AJ_COVER_W, AJ_COVER_H);
        }
    }
    CHECK(layouts[0] > 0 && layouts[1] > 0 && layouts[2] > 0);  // 三种版式都出现 / all layouts occur
    // 空书名和 NULL 一样用“未命名”。 / An empty title and NULL both read "未命名".
    {
        static uint8_t a[AJ_COVER_W * AJ_COVER_H], b[AJ_COVER_W * AJ_COVER_H], c[AJ_COVER_W * AJ_COVER_H];
        ajie_cover_generate("", NULL, a);
        ajie_cover_generate(NULL, NULL, b);
        ajie_cover_generate("未命名", NULL, c);
        CHECK(!memcmp(a, b, sizeof(a)) && !memcmp(a, c, sizeof(a)));
    }
    // 旋转不同也一样（设备在横屏阅读时也可能生成）。 / The same whatever the rotation.
    {
        static uint8_t ref[AJ_COVER_W * AJ_COVER_H], t[AJ_COVER_W * AJ_COVER_H];
        ajie_cover_generate("旋转测试", "作者", ref);
        for (int r = 0; r < 4; r++) {
            s_rot = (enum EpdRotation)r;
            ajie_cover_generate("旋转测试", "作者", t);
            CHECK(!memcmp(ref, t, sizeof(ref)));
        }
    }
    CHECK(ajie_cover_generate("x", "y", NULL) == false);
    if (g_fail) { printf("RESULT: FAIL (%d)\n", g_fail); return 1; }
    printf("RESULT: PASS (%d covers; layouts %d/%d/%d)\n", (int)(sizeof(books) / sizeof(books[0])), layouts[0], layouts[1], layouts[2]);
    return 0;
}
