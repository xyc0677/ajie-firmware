/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 生活工具主机预览：相框、习惯打卡、秒表、计数器、记账本、单位换算、乐谱。画布、字体、PMU 与 NVS 假件抄自
 * tools/ajie_preview_apps/preview.c；TF 卡换成主机目录（AJ_SD_ROOT），联网、浅睡、CBZ 打桩。
 * AJie life-tools host preview: photo frame, habits, stopwatch, counter, ledger, converter and scores. Canvas,
 * font, PMU and NVS fakes are copied from tools/ajie_preview_apps/preview.c; the TF card is a host folder
 * (AJ_SD_ROOT); networking, light sleep and CBZ are stubbed.
 *
 * 以下为原预览的说明 / Original preview notes:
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

#include "ajie_prefs.h"
#include "ajie_ui.h"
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
static int64_t s_fake_us;
int64_t esp_timer_get_time(void) { return s_fake_us; }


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


/* ---- 生活工具的假件 / Fakes for the life tools ---- */

#include <sys/stat.h>
#include "ajie_feeds.h"
#include "ajie_habits.h"
#include "ajie_httpx.h"
#include "ajie_ledger.h"
#include "ajie_life.h"
#include "ajie_net.h"
#include "ajie_session.h"
#include "ajie_sync_cfg.h"
#include "read_pico_sd.h"
#include "sleep.h"
#include "zip_reader.h"

int image_fail_after = -1;  // book_image 主机桩的失败注入：不注入 / No failure injection in the book_image host stub
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* info) { memset(info, 0, sizeof(*info)); info->mounted = true; return ESP_OK; }
void ajie_toast_draw(uint8_t* fb, const char* msg) {
    const int h = 84, y = AJ_H - h - 150;
    const int w = aj_text_w(AJ_PX_SMALL, msg, true) + 60;
    aj_fill(fb, (EpdRect){ (AJ_W - w) / 2, y, w, h }, AJ_INK);
    aj_text_center_t(fb, AJ_W / 2, y + (h - AJ_PX_SMALL) / 2 - 3, AJ_PX_SMALL, msg, true, 15, 0);
}
aj_net_state_t ajie_session_begin(void) { return AJ_NET_CONNECTING; }
aj_net_state_t ajie_session_poll(void) { return AJ_NET_CONNECTING; }
void ajie_session_end(void) {}
esp_err_t ajie_https_get(const char* url, char** body, size_t* len, size_t max) { (void)url; (void)body; (void)len; (void)max; return ESP_FAIL; }
esp_err_t ajie_feed_list_images(const char* url, aj_feed_t* out) { (void)url; out->count = 0; return ESP_FAIL; }
esp_err_t ajx_request(const ajx_req_t* q, ajx_resp_t* r) { (void)q; memset(r, 0, sizeof(*r)); return ESP_FAIL; }
void ajx_resp_free(ajx_resp_t* r) { (void)r; }
bool ajie_sync_cfg_get(aj_src_t src, aj_src_cfg_t* out) { (void)src; memset(out, 0, sizeof(*out)); return false; }
void ajie_sync_cfg_label(aj_src_t src, char* out, size_t cap) { (void)src; snprintf(out, cap, "未设置"); }
void app_light_sleep_set_timer(int64_t ms) { (void)ms; }
app_wake_source_t app_light_sleep_wait(sc7a20h_handle_t acc) { (void)acc; return APP_WAKE_TIMER; }
void read_pico_pmu_drain_events(void) {}
void rails_idle_check(int64_t now_ms) { (void)now_ms; }
esp_err_t zip_open(const char* path, zip_reader_t** out) { (void)path; *out = NULL; return ESP_FAIL; }
void zip_close(zip_reader_t* r) { (void)r; }
int zip_find(const zip_reader_t* r, const char* n) { (void)r; (void)n; return -1; }
size_t zip_entry_count(const zip_reader_t* r) { (void)r; return 0; }
const char* zip_entry_name(const zip_reader_t* r, int i) { (void)r; (void)i; return NULL; }
size_t zip_entry_size(const zip_reader_t* r, int i) { (void)r; (void)i; return 0; }
esp_err_t zip_extract(zip_reader_t* r, int i, void* d, size_t c) { (void)r; (void)i; (void)d; (void)c; return ESP_FAIL; }

extern const app_desc_t app_ajie_frame, app_ajie_habits, app_ajie_stopwatch, app_ajie_counter, app_ajie_ledger,
    app_ajie_convert, app_ajie_score;

static void slot_canvas(const char* name) {
    // 首页组件槽位大小同 app_ajie_home.c：SLOT_Y = 614，SLOT_H = 350。/ Home slot geometry as in app_ajie_home.c.
    ui_clear_page(s_fb);
    aj_status_bar(s_fb, true);
    aj_header(s_fb, "首页组件：习惯", false, NULL);
    EpdRect r = { AJ_MARGIN, 614, AJ_W - 2 * AJ_MARGIN, 350 };
    aj_card(s_fb, r);
    aj_w_habits(s_fb, (EpdRect){ r.x + 28, r.y + 26, r.width - 62, r.height - 56 });
    save(name);
}

static void run_all(const char* sfx) {
    char n[64];
#define SHOT(app, name) do { snprintf(n, sizeof(n), "%s%s", name, sfx); shot(app, n); } while (0)
    // 习惯 / Habits
    app_ajie_habits.on_enter(&s_ctx);
    SHOT(&app_ajie_habits, "40-habits");
    tap(&app_ajie_habits, 300, 230);       // 第一行名字 → 详情 / first row name → detail
    SHOT(&app_ajie_habits, "40b-habits-detail");
    tap(&app_ajie_habits, 20, 100);        // 返回 / back
    tap(&app_ajie_habits, 300, AJ_H - 70); // 编辑 / edit
    SHOT(&app_ajie_habits, "40c-habits-edit");
    tap(&app_ajie_habits, 20, 100);
    slot_canvas(sfx[0] ? "40d-home-habits-simple" : "40d-home-habits");

    // 秒表 / Stopwatch
    app_ajie_stopwatch.on_enter(&s_ctx);
    SHOT(&app_ajie_stopwatch, "41-stopwatch");
    tap(&app_ajie_stopwatch, 500, 500);    // 开始 / start
    s_fake_us += 65430000; tap(&app_ajie_stopwatch, 150, 500);  // 计次 / lap
    s_fake_us += 58210000; tap(&app_ajie_stopwatch, 150, 500);
    s_fake_us += 71990000; tap(&app_ajie_stopwatch, 150, 500);
    s_fake_us += 12345000;
    SHOT(&app_ajie_stopwatch, "41b-stopwatch-running");
    tap(&app_ajie_stopwatch, 500, 500);    // 暂停 / pause
    SHOT(&app_ajie_stopwatch, "41c-stopwatch-paused");
    tap(&app_ajie_stopwatch, 150, 500);    // 复位 / reset

    // 计数器 / Counter
    app_ajie_counter.on_enter(&s_ctx);
    app_ajie_counter.render(&s_ctx, s_fb);  // 先画一次，记下命中区 / Paint once to record hit areas
    for (int i = 0; i < 27; i++) tap(&app_ajie_counter, 340, 800);
    tap(&app_ajie_counter, 140, 210);      // “+” 新一组 / add a counter
    app_ajie_counter.render(&s_ctx, s_fb);
    for (int i = 0; i < 3; i++) tap(&app_ajie_counter, 340, 800);
    SHOT(&app_ajie_counter, "42-counter");
    app_ajie_counter.on_exit(&s_ctx);

    // 记账 / Ledger
    app_ajie_ledger.on_enter(&s_ctx);
    SHOT(&app_ajie_ledger, "43-ledger");
    tap(&app_ajie_ledger, 500, AJ_H - 70); // 记一笔 / add
    tap(&app_ajie_ledger, 160, 420);       // 交通 / transport
    SHOT(&app_ajie_ledger, "43b-ledger-add");
    tap(&app_ajie_ledger, 20, 100);
    tap(&app_ajie_ledger, 150, AJ_H - 70); // 全部记录 / all
    app_ajie_ledger.render(&s_ctx, s_fb);
    tap(&app_ajie_ledger, 300, 300);       // 选中第一笔 / pick the first entry
    SHOT(&app_ajie_ledger, "43c-ledger-list");
    tap(&app_ajie_ledger, 20, 100);

    // 换算 / Converter
    app_ajie_convert.on_enter(&s_ctx);
    SHOT(&app_ajie_convert, "44-convert");
    tap(&app_ajie_convert, 100, 400);      // 长度：选上面单位 / pick the "from" unit
    SHOT(&app_ajie_convert, "44b-convert-pick");
    tap(&app_ajie_convert, 100, 400);
    tap(&app_ajie_convert, 600, 280);      // 汇率 / rates
    SHOT(&app_ajie_convert, "44c-convert-fx");
    tap(&app_ajie_convert, 210, 200);      // 温度 / temperature
    SHOT(&app_ajie_convert, "44d-convert-temp");
    tap(&app_ajie_convert, 100, 200);      // 回长度 / back to length

    // 相框 / Frame
    app_ajie_frame.on_enter(&s_ctx);
    SHOT(&app_ajie_frame, "45-frame");
    tap(&app_ajie_frame, 300, 210);        // 文件夹 / folder
    SHOT(&app_ajie_frame, "45b-frame-folders");
    tap(&app_ajie_frame, 20, 100);
    tap(&app_ajie_frame, 300, 900);        // 开始播放 / start
    SHOT(&app_ajie_frame, "45c-frame-show");
    tap(&app_ajie_frame, 340, 600);        // 呼出信息条 / bar
    SHOT(&app_ajie_frame, "45d-frame-bar");
    tap(&app_ajie_frame, 80, AJ_H - 100);  // 回设置 / back to settings
    ui_clear_page(s_fb);
    if (ajie_frame_saver_draw(s_fb)) save(sfx[0] ? "45e-frame-saver-simple" : "45e-frame-saver");

    // 乐谱 / Scores
    app_ajie_score.on_enter(&s_ctx);
    SHOT(&app_ajie_score, "46-score");
    tap(&app_ajie_score, 300, AJ_BODY_TOP + 40);
    SHOT(&app_ajie_score, "46b-score-view");
    tap(&app_ajie_score, 600, 600);        // 下一页 / next
    tap(&app_ajie_score, 340, 600);        // 信息条 / bar
    SHOT(&app_ajie_score, "46c-score-bar");
    app_ajie_score.on_exit(&s_ctx);
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    ajie_prefs_init();
    // 示例数据：习惯打卡与账目。/ Sample data: habit checks and ledger entries.
    int today = 0;
    aj_life_today(&today);
    // 习惯历史由 run.sh 写进 habits.json，这里再点几下今天。/ History comes from run.sh's habits.json; tap today a few times.
    for (int i = 0; i < 5; i++) ajie_habits_tap(0, 1);
    ajie_habits_tap(1, 1);
    ajie_ledger_ready();
    if (ajie_ledger_count() == 0) {
        static const struct { int ago, cents, cat; const char* note; } k[] = {
            { 0, 3250, 0, "午饭 牛肉面" }, { 0, 600, 1, "地铁" }, { 1, 12900, 2, "冬季手套" }, { 2, 4580, 0, "" },
            { 3, 2999, 7, "电子书" }, { 5, 18800, 3, "超市采购" }, { 8, 5000, 8, "话费" }, { 11, 9900, 4, "电影两张" },
            { 15, 650, 1, "" }, { 20, 2100, 0, "早餐" },
        };
        for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) ajie_ledger_add(today - k[i].ago, k[i].cents, k[i].cat, k[i].note);
    }
    run_all("");
    ajie_prefs_set_style(1);
    run_all("-simple");
    return 0;
}
