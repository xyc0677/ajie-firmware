/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 小游戏主机环境：画布、内置字体出字、内存 NVS、PMU 假数据与可设种子的随机数，供预览与单元测试共用。
 * 画布与出字代码抄自 tools/ajie_preview_apps/preview.c。
 *
 * Host environment for the AJie games: canvas, built-in font text, in-memory NVS, fake PMU data and a
 * seedable random source, shared by the preview and the unit tests. Canvas and text code are copied
 * from tools/ajie_preview_apps/preview.c.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_ui.h"
#include "app.h"
#include "display.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "host.h"
#include "nvs.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define W 684
#define H 1216
uint8_t host_fb[W * H];
int host_area_pushes;

/* ---- 画布 / Canvas ---- */

void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = color;
}
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb) {
    for (int y = r.y; y < r.y + r.height; y++)
        for (int x = r.x; x < r.x + r.width; x++) epd_draw_pixel(x, y, color, fb);
}
void ui_clear_page(uint8_t* fb) { memset(fb, 0xFF, W * H); }
void ui_clear_rect_fast(uint8_t* fb, EpdRect r) { epd_fill_rect(r, 0xFF, fb); }
bool ui_rect_hit(EpdRect r, uint16_t x, uint16_t y) {
    return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}
void ui_draw_full_image(uint8_t* fb, const uint8_t* img) { (void)img; ui_clear_page(fb); }
void ui_menu_handle_set_enabled(bool enabled) { (void)enabled; }
enum EpdDrawError update_display_area_with(EpdiyHighlevelState* hl, const EpdWaveform* w, enum EpdDrawMode m, EpdRect a) {
    (void)hl; (void)w; (void)m; (void)a;
    host_area_pushes++;
    return EPD_DRAW_SUCCESS;
}
void guard_draw_result(EpdiyHighlevelState* hl, enum EpdDrawError r) { (void)hl; (void)r; }
const EpdWaveform E0470_WAVEFORM;

/* ---- 字体 / Font ---- */

static stbtt_fontinfo s_font;
static unsigned char* s_font_data;
static int s_weight = 400;

void host_font_load(const char* path) {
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
    if (!s_font_data) return px * 8 / 10;
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&s_font, &asc, &desc, &gap);
    return (int)lroundf(asc * stbtt_ScaleForPixelHeight(&s_font, (float)px));
}
int ttf_text_width_px(int px, const char* text) {
    if (!s_font_data) return (int)strlen(text) * px / 2;
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    float w = 0;
    for (const char* p = text; *p;) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&s_font, utf8_decode(&p), &adv, &lsb);
        w += adv * sc;
    }
    return (int)lroundf(w);
}
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* text,
                      enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    (void)align;
    if (!s_font_data) return;
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    float cx = (float)x;
    for (const char* p = text; *p;) {
        int cp = utf8_decode(&p);
        if (!stbtt_FindGlyphIndex(&s_font, cp) && cp > 0x20) fprintf(stderr, "missing glyph U+%04X\n", cp);
        int adv, lsb, x0, y0, x1, y1;
        stbtt_GetCodepointHMetrics(&s_font, cp, &adv, &lsb);
        stbtt_GetCodepointBitmapBox(&s_font, cp, sc, sc, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0) {
            unsigned char* bm = calloc((size_t)(gw * gh), 1);
            stbtt_MakeCodepointBitmap(&s_font, bm, gw, gh, gw, sc, sc, cp);
            for (int j = 0; j < gh; j++)
                for (int i = 0; i < gw; i++) {
                    int a = bm[j * gw + i];
                    if (a < 40) continue;
                    int X = (int)cx + x0 + i, Y = y + y0 + j;
                    if (X < 0 || X >= W || Y < 0 || Y >= H) continue;
                    fb[Y * W + X] = (uint8_t)((bg + a * (fg - bg) / 255) << 4);
                }
            free(bm);
        }
        cx += adv * sc;
    }
}

/* ---- 设备数据 / Device data ---- */

// 2026-11-28 06:05 UTC = 北京时间 14:05。/ 14:05 Beijing time.
static pmu_snapshot_t s_pmu = {
    .status_ok = true, .time_ok = true, .battery_mv = 3987, .soc_permille = 760,
    .charge_state = PMU_CHARGE_NOT_CHARGING, .unix_sec = 1795845900u, .time_synced = 1,
};
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
esp_err_t read_pico_pmu_refresh(void) { return ESP_OK; }
esp_err_t read_pico_pmu_poll(void) { return ESP_OK; }
static uint32_t s_rng = 12345;
void host_rng_seed(uint32_t seed) { s_rng = seed ? seed : 1; }
uint32_t esp_random(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_rng; }
int64_t esp_timer_get_time(void) { return 0; }

/* ---- 内存 NVS / In-memory NVS ---- */

typedef struct { char key[32]; uint8_t data[2048]; size_t n; } nvs_item_t;
static nvs_item_t s_nvs[64];
static const char* s_open_ns[8];
static int s_open_n;

esp_err_t nvs_open(const char* ns, int mode, nvs_handle_t* h) { (void)mode; s_open_ns[s_open_n % 8] = ns; *h = (nvs_handle_t)(s_open_n++ % 8); return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
static nvs_item_t* item(nvs_handle_t h, const char* k, bool create) {
    char key[32];
    snprintf(key, sizeof(key), "%s/%s", s_open_ns[h], k);
    for (int i = 0; i < 64; i++) if (!strcmp(s_nvs[i].key, key)) return &s_nvs[i];
    if (!create) return NULL;
    for (int i = 0; i < 64; i++) if (!s_nvs[i].key[0]) { snprintf(s_nvs[i].key, sizeof(s_nvs[i].key), "%s", key); return &s_nvs[i]; }
    return NULL;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char* k, void* v, size_t* n) {
    nvs_item_t* it = item(h, k, false);
    if (!it) return ESP_ERR_NOT_FOUND;
    if (v) { if (*n < it->n) return ESP_FAIL; memcpy(v, it->data, it->n); }
    *n = it->n;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char* k, const void* v, size_t n) {
    nvs_item_t* it = item(h, k, true);
    if (!it || n > sizeof(it->data)) return ESP_FAIL;
    memcpy(it->data, v, n); it->n = n; return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t h, const char* k, uint8_t* v) { size_t n = 1; return nvs_get_blob(h, k, v, &n); }
esp_err_t nvs_set_u8(nvs_handle_t h, const char* k, uint8_t v) { return nvs_set_blob(h, k, &v, 1); }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_erase_all(nvs_handle_t h) { (void)h; return ESP_OK; }

/* ---- 输出 / Output ---- */

void host_save(const char* dir, const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", dir, name);
    FILE* f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) {
        uint8_t v = host_fb[i] & 0xF0;
        fputc(v | (v >> 4), f);
    }
    fclose(f);
    printf("wrote %s\n", path);
}
