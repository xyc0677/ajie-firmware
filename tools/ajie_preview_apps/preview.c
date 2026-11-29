/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 小应用主机预览：编译万年历、倒数日、专注计时、数独、2048、五子棋、应用宫格和额外小组件的真实绘制代码，
 * 硬件换成主机假数据（今天 = 2026-11-28 14:05），用内置字体出字，输出 684x1216 灰度 PGM。不验证刷新与触摸时序。
 * 画布与出字代码抄自 tools/ajie_preview/preview.c。
 *
 * AJie small-apps host preview: compiles the real drawing code of the calendar, countdown, focus
 * timer, sudoku, 2048, gomoku, apps grid and extra widgets with host fakes (today = 2026-11-28 14:05),
 * renders text with the built-in font and writes 684x1216 grayscale PGMs. Refresh and touch timing
 * are not exercised. Canvas and text code are copied from tools/ajie_preview/preview.c.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_countdown.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "ajie_widgets_extra.h"
#include "app.h"
#include "display.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define W 684
#define H 1216
static uint8_t s_fb[W * H];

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
    (void)hl; (void)w; (void)m; (void)a; return EPD_DRAW_SUCCESS;
}
void guard_draw_result(EpdiyHighlevelState* hl, enum EpdDrawError r) { (void)hl; (void)r; }
const EpdWaveform E0470_WAVEFORM;

/* ---- 字体 / Font ---- */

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
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* text,
                      enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    (void)align;
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    float cx = (float)x;
    const int bold = 0;  // 真机内置字体是固定字重，预览也不加粗。/ The device font is static; no fake bold.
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
            for (int b = 0; b <= bold; b++)
                for (int j = 0; j < gh; j++)
                    for (int i = 0; i < gw; i++) {
                        int a = bm[j * gw + i];
                        if (a < 40) continue;
                        int X = (int)cx + x0 + i + b, Y = y + y0 + j;
                        if (X < 0 || X >= W || Y < 0 || Y >= H) continue;
                        int v = (bg + a * (fg - bg) / 255) << 4;
                        int old = fb[Y * W + X];
                        fb[Y * W + X] = (uint8_t)(b ? (fg < bg ? (v < old ? v : old) : (v > old ? v : old)) : v);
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
uint32_t esp_random(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_rng; }
int64_t esp_timer_get_time(void) { return 0; }

// 相册与天气由别处实现，这里只要地址。/ Album and weather live elsewhere; only their addresses are needed.
const app_desc_t app_ajie_album = { .title = "相册" };
const app_desc_t app_ajie_weather = { .title = "天气" };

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

static const char* s_dir;

static void save(const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", s_dir, name);
    FILE* f = fopen(path, "wb");
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) {
        uint8_t v = s_fb[i] & 0xF0;
        fputc(v | (v >> 4), f);
    }
    fclose(f);
    printf("wrote %s\n", path);
}

static app_ctx_t s_ctx = { .fb = s_fb, .now_ms = 100000 };

static app_redraw_t gesture(const app_desc_t* app, ui_gesture_type_t type, int x, int y) {
    ui_gesture_event_t ev = { .type = type, .x0 = (uint16_t)x, .y0 = (uint16_t)y, .x = (uint16_t)x, .y = (uint16_t)y };
    s_ctx.request_app = NULL;
    s_ctx.request_return = false;
    return app->on_gesture(&s_ctx, &ev);
}
static void tap(const app_desc_t* app, int x, int y) { gesture(app, UI_GESTURE_TAP, x, y); }
static void shot(const app_desc_t* app, const char* name) { app->render(&s_ctx, s_fb); save(name); }

extern const app_desc_t app_ajie_apps, app_ajie_calendar, app_ajie_countdown, app_ajie_timer, app_ajie_sudoku,
    app_ajie_2048, app_ajie_gomoku;

static void widgets_canvas(const char* name) {
    ui_clear_page(s_fb);
    aj_status_bar(s_fb, true);
    aj_header(s_fb, "额外小组件", false, NULL);
    EpdRect c = { AJ_MARGIN, AJ_BODY_TOP + 10, AJ_W - 2 * AJ_MARGIN, 220 };
    aj_card(s_fb, c);
    aj_text_t(s_fb, c.x + 28, c.y + 20, AJ_PX_TINY, "倒数日", false, AJ_T_HINT, 15);
    aj_w_countdown(s_fb, (EpdRect){ c.x + 28, c.y + 54, c.width - 62, c.height - 70 });
    char line[64];
    aj_w_lunar_line(line, sizeof(line));
    EpdRect l = { AJ_MARGIN, c.y + c.height + 24, AJ_W - 2 * AJ_MARGIN, 100 };
    aj_card(s_fb, l);
    aj_text_t(s_fb, l.x + 28, l.y + 30, AJ_PX_BODY, line, false, AJ_T_INK, 15);
    printf("lunar line: %s\n", line);
    save(name);
}

static void run_all(const char* sfx) {
    char n[64];
#define SHOT(app, name) do { snprintf(n, sizeof(n), "%s%s", name, sfx); shot(app, n); } while (0)
    app_ajie_apps.on_enter(&s_ctx);
    SHOT(&app_ajie_apps, "20-apps");

    app_ajie_calendar.on_enter(&s_ctx);
    SHOT(&app_ajie_calendar, "21-calendar");
    tap(&app_ajie_calendar, 380, 640);  // 选中一天 / select a day
    SHOT(&app_ajie_calendar, "21b-calendar-selected");
    for (int i = 0; i < 9; i++) gesture(&app_ajie_calendar, UI_GESTURE_SWIPE_R, 300, 600);
    SHOT(&app_ajie_calendar, "21c-calendar-2026-02");
    for (int i = 0; i < 2; i++) gesture(&app_ajie_calendar, UI_GESTURE_SWIPE_D, 300, 600);
    gesture(&app_ajie_calendar, UI_GESTURE_SWIPE_L, 300, 600);
    SHOT(&app_ajie_calendar, "21d-calendar-2024-03");

    app_ajie_countdown.on_enter(&s_ctx);
    SHOT(&app_ajie_countdown, "22-countdown");
    tap(&app_ajie_countdown, 590, 540);  // 第二张卡的删除 / delete on the second card
    SHOT(&app_ajie_countdown, "22b-countdown-confirm");
    gesture(&app_ajie_countdown, UI_GESTURE_SWIPE_U, 300, 600);
    SHOT(&app_ajie_countdown, "22c-countdown-page2");

    app_ajie_timer.on_enter(&s_ctx);
    SHOT(&app_ajie_timer, "23-timer");
    tap(&app_ajie_timer, 60, 1080);      // 开始 / start
    s_ctx.now_ms += 7 * 60000 + 3000;
    app_ajie_timer.on_tick(&s_ctx);
    SHOT(&app_ajie_timer, "23b-timer-running");
    tap(&app_ajie_timer, 60, 1080);      // 暂停 / pause
    tap(&app_ajie_timer, 400, 200);      // 倒计时模式 / countdown mode
    SHOT(&app_ajie_timer, "23c-timer-countdown");
    tap(&app_ajie_timer, 60, 200);       // 回番茄钟 / back to pomodoro

    app_ajie_sudoku.on_enter(&s_ctx);
    tap(&app_ajie_sudoku, 75 + 66 * 4, 180 + 66 * 3);
    SHOT(&app_ajie_sudoku, "24-sudoku");
    tap(&app_ajie_sudoku, 600, 1090);    // 提示 / hint
    tap(&app_ajie_sudoku, 75 + 66 * 7, 180 + 66 * 5); tap(&app_ajie_sudoku, 60, 870);  // 另一格填 1 / put 1 in another cell
    tap(&app_ajie_sudoku, 400, 1090);    // 检查 / check
    SHOT(&app_ajie_sudoku, "24b-sudoku-check");

    app_ajie_2048.on_enter(&s_ctx);
    static const ui_gesture_type_t k_sw[4] = { UI_GESTURE_SWIPE_L, UI_GESTURE_SWIPE_D, UI_GESTURE_SWIPE_R, UI_GESTURE_SWIPE_U };
    for (int i = 0; i < 160; i++) gesture(&app_ajie_2048, k_sw[i % 3 == 2 ? (i / 3) % 4 : i % 2], 300, 600);
    SHOT(&app_ajie_2048, "25-2048");

    app_ajie_gomoku.on_enter(&s_ctx);
    static const int k_mv[][2] = { { 7, 7 }, { 8, 7 }, { 6, 8 }, { 8, 8 }, { 5, 9 } };
    for (int i = 0; i < 5; i++) {
        const int x = (AJ_W - 14 * 42) / 2 + k_mv[i][0] * 42, y = AJ_BODY_TOP + 90 + k_mv[i][1] * 42;
        tap(&app_ajie_gomoku, x, y);
        tap(&app_ajie_gomoku, x, y);
    }
    tap(&app_ajie_gomoku, (AJ_W - 14 * 42) / 2 + 9 * 42, AJ_BODY_TOP + 90 + 6 * 42);
    SHOT(&app_ajie_gomoku, "26-gomoku");

    widgets_canvas(sfx[0] ? "27-widgets-simple" : "27-widgets");
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    ajie_prefs_init();
    // 空倒数日与示例数据。/ Empty countdown list, then sample data.
    app_ajie_countdown.on_enter(&s_ctx);
    shot(&app_ajie_countdown, "22e-countdown-empty");
    widgets_canvas("27b-widgets-empty");
    ajie_countdown_from_json("{\"items\":["
        "{\"name\":\"春节\",\"date\":\"2000-01-01\",\"lunar\":true,\"yearly\":true},"
        "{\"name\":\"妈妈生日\",\"date\":\"1965-03-05\",\"lunar\":false,\"yearly\":true},"
        "{\"name\":\"结婚纪念日\",\"date\":\"2019-12-01\",\"lunar\":false,\"yearly\":true},"
        "{\"name\":\"考研\",\"date\":\"2026-12-19\",\"lunar\":false,\"yearly\":false},"
        "{\"name\":\"中秋\",\"date\":\"2026-08-15\",\"lunar\":true,\"yearly\":true},"
        "{\"name\":\"戒烟\",\"date\":\"2025-06-01\",\"lunar\":false,\"yearly\":false},"
        "{\"name\":\"今天这一项的名字特别特别长\",\"date\":\"2026-11-28\",\"lunar\":false,\"yearly\":false},"
        "{\"name\":\"宝宝出生\",\"date\":\"2024-02-29\",\"lunar\":false,\"yearly\":true}]}");
    run_all("");
    ajie_prefs_set_style(1);
    run_all("-simple");
    return 0;
}
