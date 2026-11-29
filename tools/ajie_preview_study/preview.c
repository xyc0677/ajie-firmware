/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 学习工具主机预览：编译诗词、描红、卡片盒、公式速查四个页面与共用模块的真实代码，TF 卡换成主机目录
 * （AJS_DIR / AJW_DIR 由 run.sh 指定，数据来自 build/ajie-data-study），按点按脚本走一遍各页，输出 684x1216 灰度 PGM。
 * 画布、出字与 NVS 桩抄自 tools/ajie_preview_words/preview.c。
 *
 * AJie study tools host preview: compiles the real poems, tracing, flash card and formula pages plus the shared
 * module with the TF card replaced by host directories (AJS_DIR / AJW_DIR set by run.sh, data from
 * build/ajie-data-study); a tap script walks each page and writes 684x1216 PGMs. Canvas, text and NVS stubs are
 * copied from tools/ajie_preview_words/preview.c.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_net.h"
#include "ajie_prefs.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "ajie_words.h"
#include "app.h"
#include "display.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "read_pico_pmu.h"
#include "read_pico_sd.h"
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

// 字体槽的桩：预览只有内置字体。/ Font slot stubs: the preview has only the built-in font.
bool ttf_slot_is_builtin(int slot) { (void)slot; return true; }
bool ttf_slot_ready(int slot) { (void)slot; return true; }
void ttf_scope_begin(ttf_scope_t* scope, int slot) { (void)scope; (void)slot; }
void ttf_scope_end(ttf_scope_t* scope) { (void)scope; }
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

// 联网与 TF 卡信息的桩。/ Network and TF info stubs.
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* info) {
    memset(info, 0, sizeof(*info));
    info->present = info->mounted = true;
    info->free_bytes = 1ull << 30;
    return ESP_OK;
}
aj_net_state_t ajie_session_begin(void) { return AJ_NET_CONNECTING; }
aj_net_state_t ajie_session_poll(void) { return AJ_NET_READY; }
void ajie_session_end(void) {}
esp_err_t ajie_https_download(const char* url, const char* path, uint64_t free_bytes, ajie_dl_progress_t cb, void* user) {
    (void)url; (void)path; (void)free_bytes;
    cb(120 * 1024, 270 * 1024, user);
    return ESP_ERR_INVALID_STATE;
}
void app_transfer_open_wifi_setup(void) {}
const app_desc_t app_transfer = { .title = "传书" };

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

#include "ajie_study.h"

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

static cst836u_touch_t s_touch;
static app_ctx_t s_ctx = { .fb = s_fb, .now_ms = 100000, .touch = &s_touch };
static const app_desc_t* s_app;

static app_redraw_t gesture(ui_gesture_type_t type, int x, int y) {
    ui_gesture_event_t ev = { .type = type, .x0 = (uint16_t)x, .y0 = (uint16_t)y, .x = (uint16_t)x, .y = (uint16_t)y };
    s_ctx.request_app = NULL;
    s_ctx.request_return = false;
    return s_app->on_gesture(&s_ctx, &ev);
}
static app_redraw_t tap(int x, int y) { s_app->render(&s_ctx, s_fb); return gesture(UI_GESTURE_TAP, x, y); }
static void shot(const char* name) { s_app->render(&s_ctx, s_fb); save(name); }
static void use(const app_desc_t* a) { if (s_app && s_app->on_exit) s_app->on_exit(&s_ctx); s_app = a; s_app->on_enter(&s_ctx); }
static void tick(int n) { for (int i = 0; i < n; i++) { s_ctx.now_ms += 500; if (s_app->on_tick) s_app->on_tick(&s_ctx); } }

// 手指描一笔：按下、逐点移动、抬起，每个点跑一轮 tick。/ Trace one stroke: press, move point by point, lift.
static void trace(const int* pts, int n) {
    for (int i = 0; i < n; i++) {
        s_touch.touched = true; s_touch.count = 1; s_touch.x = (uint16_t)pts[2 * i]; s_touch.y = (uint16_t)pts[2 * i + 1];
        s_ctx.now_ms += 10;
        s_app->on_tick(&s_ctx);
    }
    s_touch.touched = false; s_touch.count = 0;
    s_ctx.now_ms += 200;
    s_app->on_tick(&s_ctx);
}

static void self_test(void) {
    // SM-2 与背单词一致：新词认识 → 1 天，再认识 → 6 天。/ SM-2 matches words: Know on a new card is 1 day, again 6 days.
    ajs_rec_t r = { 0 };
    ajs_sm2(&r, 4, 100);
    if (r.ivl != 1 || r.due != 101) { fprintf(stderr, "sm2 1 failed\n"); exit(1); }
    ajs_sm2(&r, 4, 101);
    if (r.ivl != 6 || r.due != 107) { fprintf(stderr, "sm2 2 failed\n"); exit(1); }
    ajs_sm2(&r, 1, 107);
    if (r.ivl != 1 || (r.st & 0x7F)) { fprintf(stderr, "sm2 forgot failed\n"); exit(1); }
    const char* s = "春" "\xF0\xA4\x9E\xA4" "a";
    if (ajs_u8_next(&s) != 0x6625 || ajs_u8_next(&s) != 0x247A4 || ajs_u8_next(&s) != 'a') { fprintf(stderr, "utf8 failed\n"); exit(1); }
    printf("self-test ok\n");
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview font.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    ajie_prefs_init();
    self_test();

    /* 诗词 / Poems */
    use(&app_ajie_poems);
    shot("60-poems-home");
    tap(342, 270);                       // 换选集 / anthologies
    shot("61-poems-anth");
    tap(342, 172 + 3 * 108 + 40);        // 唐诗三百首 / Tang 300
    tap(190, 772 + 30);                  // 浏览全部 / browse
    shot("62-poems-list");
    tap(342, 172 + 112 * 1 + 40);        // 第二首 / second poem
    shot("63-poems-read");
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    tap(342, 650);                       // 开始背诵 / start
    shot("64-poems-recite");
    tap(342, 500);                       // 揭开下一句 / reveal
    tap(342, 500);
    shot("65-poems-recite-2");
    for (int i = 0; i < 40; i++) {
        s_app->render(&s_ctx, s_fb);
        if (gesture(UI_GESTURE_TAP, 560, 1060) == APP_REDRAW_NONE) break;   // 会背 / know
    }
    shot("66-poems-done");
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    tap(500, 772 + 30);                  // 填空测验 / quiz
    shot("67-poems-quiz");
    tap(180, 172 + 520 + 24 + 70);       // 选第一个候选 / first choice
    tap(180, 172 + 520 + 24 + 70);
    shot("68-poems-quiz-done");
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    tap(342, 270);
    tap(342, 172 + 2 * 108 + 40);        // 高中 / senior school
    tap(190, 772 + 30);
    for (int i = 0; i < 2; i++) gesture(UI_GESTURE_SWIPE_U, 300, 600);
    tap(342, 172 + 112 * 3 + 40);        // 长文 / a long piece
    shot("69-poems-read-long");
    gesture(UI_GESTURE_SWIPE_U, 300, 600);
    shot("69b-poems-read-long-p2");
    tap(342 + 80, 1050);                 // 描红 / to tracing

    /* 描红 / Tracing */
    use(&app_ajie_hanzi);
    shot("70-hanzi-write");
    static const int k_s1[] = { 200, 300, 260, 300, 320, 302, 380, 305, 440, 306, 480, 306 };
    static const int k_s2[] = { 340, 230, 341, 300, 342, 380, 342, 460, 340, 540, 338, 600 };
    trace(k_s1, 6);
    trace(k_s2, 6);
    save("71-hanzi-ink");                // 笔迹只在 fb 里，不重画 / Ink lives in fb only; do not re-render
    tap(342 + 90, 180 + 600 + 86 + 50);  // 笔顺 / order
    tick(6);
    shot("72-hanzi-order");
    gesture(UI_GESTURE_SWIPE_R, 300, 1000);
    shot("73-hanzi-pick");
    tap(342, 172 + 76 + 30);             // 常用字一级 / level 1
    tap(70, 380 + 40);
    shot("74-hanzi-write-2");

    /* 卡片盒 / Cards */
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s' && printf '# title: 历史年代\\n秦统一六国\\t\\t公元前 221 年\\n安史之乱\\t\\t755 年起，唐由盛转衰\\t唐玄宗天宝十四载\\n郑和第一次下西洋\\t\\t1405 年（明永乐三年）\\n' > '%s/历史年代.cards.txt'", AJW_UPLOAD_DIR, AJW_UPLOAD_DIR);
    if (system(cmd)) return 1;
    use(&app_ajie_flashcards);
    shot("75-cards-home");
    tap(342, 650);                       // 开始复习 / start
    shot("76-cards-front");
    tap(342, 500);
    shot("77-cards-back");
    s_app->on_exit(&s_ctx);
    s_app = NULL;

    /* 公式 / Formulas */
    use(&app_ajie_formula);
    shot("78-formula-home");
    tap(342, 172 + 60);                  // 数学 / maths
    shot("79-formula-chapters");
    tap(342, 172 + 106 * 2 + 40);        // 三角函数 / trigonometry
    shot("80-formula-entries");
    tap(342, 172 + 106 * 3 + 40);        // 和差角公式 / sum formulas
    shot("81-formula-entry");
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    tap(342, 172 + 170 * 1 + 60);        // 物理 / physics
    gesture(UI_GESTURE_SWIPE_U, 300, 600);
    tap(342, 172 + 40);                  // 第 9 章（电场）/ chapter 9 (electric field)
    tap(342, 172 + 106 * 4 + 40);        // 带电粒子在电场中 / particles in a field
    shot("82-formula-entry-phys");
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    tap(342, 172 + 170 * 2 + 60);        // 化学 / chemistry
    tap(342, 172 + 106 * 3 + 40);        // 电解质溶液 / electrolytes
    tap(342, 172 + 40);
    shot("83-formula-entry-chem");
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    tap(342, 172 + 170 * 3 + 60);        // 搜索 / search
    tap(36 + 2 * 61 + 25, 700 + 40);     // e
    tap(36 + 9 * 61 + 25 + 30, 700 + 102 + 40);  // 第二行 l? / row 2
    shot("84-formula-search");
    s_app->on_exit(&s_ctx);
    return 0;
}
