/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie “订阅”页主机预览：编译 app_ajie_subs.c 的真实绘制代码，订阅后台、联网、微信读书换成假数据，
 * 输出各画面 PGM。画布、出字、PMU 与 NVS 假实现抄自 tools/ajie_preview_apps/preview.c。
 *
 * AJie "Subscriptions" page host preview: compiles the real drawing code of app_ajie_subs.c with fake
 * feed worker, networking and WeRead data and writes each screen as PGM. Canvas, text, PMU and NVS fakes come
 * are copied from tools/ajie_preview_apps/preview.c.
 */
/* ---- 以下画布、出字与设备假数据抄自 tools/ajie_preview_apps/preview.c / Copied from tools/ajie_preview_apps/preview.c ---- */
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
// 真机每次点按后主循环都会重画（命中区随之更新），预览也一样。/ The loop repaints after every tap (refreshing hit areas); so does the preview.
static void tap(const app_desc_t* app, int x, int y) { gesture(app, UI_GESTURE_TAP, x, y); app->render(&s_ctx, s_fb); }
static void shot(const app_desc_t* app, const char* name) { app->render(&s_ctx, s_fb); save(name); }
/* ---- 抄录结束 / End of copy ---- */

#include "ajie_common.h"
#include "ajie_session.h"
#include "ajie_subs.h"
#include "ajie_wrnotes.h"
#include "ui_wifi_qr.h"
#include "weread.h"

/* ---- 假订阅后台 / Fake feed worker ---- */

static aj_subs_status_t s_fake = { .last_day = 20261127 };
static bool s_fake_auto = true;
static aj_daily_t s_daily;

void ajie_subs_init(void) {}
bool ajie_subs_load(aj_subs_cfg_t* c) {
    memset(c, 0, sizeof(*c));
    c->keep = 7;
    c->auto_update = s_fake_auto;
    static const struct { const char* n; const char* u; int max; bool full, img; } k[] = {
        { "维基百科·特色条目", "https://zh.wikipedia.org/w/api.php?action=featuredfeed&feed=featured&feedformat=atom", 5, true, true },
        { "古登堡计划·新书", "https://www.gutenberg.org/cache/epub/feeds/today.rss", 10, false, false },
        { "阮一峰的网络日志", "https://www.ruanyifeng.com/blog/atom.xml", 10, false, false },
    };
    for (int i = 0; i < 3; i++) {
        snprintf(c->feeds[i].name, sizeof(c->feeds[i].name), "%s", k[i].n);
        snprintf(c->feeds[i].url, sizeof(c->feeds[i].url), "%s", k[i].u);
        c->feeds[i].max = (uint8_t)k[i].max;
        c->feeds[i].full = k[i].full;
        c->feeds[i].img = k[i].img;
    }
    c->count = 3;
    return true;
}
esp_err_t ajie_subs_save(const aj_subs_cfg_t* c) { (void)c; return ESP_OK; }
int ajie_subs_feed_count(void) { return 3; }
bool ajie_subs_auto(void) { return s_fake_auto; }
void ajie_subs_set_auto(bool on) { s_fake_auto = on; }
esp_err_t ajie_subs_start(int jobs) {
    s_fake.running = true;
    s_fake.job = jobs;
    s_fake.done = 1;
    s_fake.total = 3;
    s_fake.articles = 6;
    s_fake.books = 1;
    snprintf(s_fake.msg, sizeof(s_fake.msg), "古登堡计划·新书：The Adventures of Sherlock Holmes");
    return ESP_OK;
}
void ajie_subs_cancel(void) {}
void ajie_subs_cancel_wait(int ms) { (void)ms; }
bool ajie_subs_busy(void) { return s_fake.running; }
void ajie_subs_status(aj_subs_status_t* out) { *out = s_fake; }
bool ajie_subs_due(void) { return false; }
int ajie_later_pending(void) { return 2; }
bool ajie_subs_take_changed(void) { return false; }
const aj_daily_t* ajie_daily_get(void) { return &s_daily; }

/* ---- 假联网与微信读书 / Fake network and WeRead ---- */

static aj_net_state_t s_net_state;
aj_net_state_t ajie_session_begin(void) { return s_net_state = AJ_NET_CONNECTING; }
aj_net_state_t ajie_session_poll(void) { return s_net_state = AJ_NET_READY; }
void ajie_session_end(void) { s_net_state = AJ_NET_OFF; }
void read_pico_transfer_get_status(read_pico_transfer_status_t* out) {
    memset(out, 0, sizeof(*out));
    snprintf(out->url, sizeof(out->url), "http://192.168.1.23");
    out->network_ready = true;
}
esp_err_t read_pico_transfer_get_saved_wifi(char ssid[33], bool* configured) {
    snprintf(ssid, 33, "Home-WiFi");
    *configured = true;
    return ESP_OK;
}
bool weread_logged_in(void) { return true; }
void ajx_host(const char* url, char* out, size_t cap) {
    const char* p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t n = strcspn(p, "/?#");
    snprintf(out, cap, "%.*s", (int)n, p);
}

static const char* const k_notes[] = { "人类简史", "百年孤独", "置身事内", "额尔古纳河右岸" };
int ajie_wrnotes_list(char (*names)[AJ_WRNOTES_NAME], int cap) {
    int n = 0;
    for (; n < 4 && n < cap; n++) snprintf(names[n], AJ_WRNOTES_NAME, "%s", k_notes[n]);
    return n;
}
bool ajie_wrnotes_read(const char* name, char** text, size_t* len) {
    (void)name;
    const char* md =
        "# 百年孤独\n\n作者：加西亚·马尔克斯  \n来自微信读书 · 共 5 条\n\n## 第一章\n\n"
        "> 多年以后，面对行刑队，奥雷里亚诺·布恩迪亚上校将会回想起父亲带他去见识冰块的那个遥远的下午。\n\n"
        "想法：开头一句就把过去、现在和将来叠在一起。\n\n"
        "> 世界新生伊始，许多事物还没有名字，提到的时候尚需用手指指点点。\n\n## 第三章\n\n"
        "> 生命中曾经有过的所有灿烂，终究都需要用寂寞来偿还。\n\n## 书评\n\n一本需要慢慢读、反复读的书。\n";
    *text = strdup(md);
    if (len) *len = strlen(md);
    return true;
}

/* ---- 其他页面与小组件 / Other pages and widgets ---- */

const app_desc_t app_book = { .title = "阅读" };
const app_desc_t app_transfer = { .title = "传书" };
const app_desc_t app_ajie_weread = { .title = "微信读书" };
void app_book_open_direct(const char* path) { (void)path; }
void app_transfer_open_wifi_setup(void) {}
void book_store_notify_changed(void) {}
bool ui_wifi_qr_prepare_url(const char* url) { (void)url; return true; }
void ui_wifi_qr_clear(void) {}
void ui_wifi_qr_draw(uint8_t* fb, EpdRect a) {
    // 预览用假二维码：伪随机方块加三个定位角。/ A fake QR for the preview: pseudo-random modules and three finders.
    const int m = 29, s = a.width / (m + 8), ox = a.x + (a.width - m * s) / 2, oy = a.y + (a.height - m * s) / 2;
    uint32_t r = 7;
    for (int y = 0; y < m; y++)
        for (int x = 0; x < m; x++) {
            r = r * 1103515245u + 12345u;
            bool on = (r >> 16) & 1;
            bool fx = (x < 7 || x >= m - 7) && y < 7, fy = x < 7 && y >= m - 7;
            if (fx || fy) {
                int cx = x < 7 ? x : x - (m - 7), cy = y < 7 ? y : y - (m - 7);
                on = cx == 0 || cx == 6 || cy == 0 || cy == 6 || (cx >= 2 && cx <= 4 && cy >= 2 && cy <= 4);
            }
            if (on) epd_fill_rect((EpdRect){ ox + x * s, oy + y * s, s, s }, 0, fb);
        }
}
void aj_w_poem(uint8_t* fb, EpdRect r, uint8_t bg) {
    (void)bg;
    aj_text_wrap_t(fb, r.x, r.y, r.width, AJ_PX_BODY, AJ_PX_BODY + 14, "春眠不觉晓，处处闻啼鸟。夜来风雨声，花落知多少。", 3, false, AJ_T_INK, 15);
    aj_text_right_t(fb, r.x + r.width, r.y + 110, AJ_PX_TINY, "孟浩然《春晓》", false, AJ_T_INK, 15);
}

extern const app_desc_t app_ajie_subs;

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    ajie_prefs_init();
    const app_desc_t* a = &app_ajie_subs;
    a->on_enter(&s_ctx);
    shot(a, "s01-home");
    tap(a, 300, AJ_BODY_TOP + 28 + 188 + 50 + 48);  // 订阅源 / feeds
    shot(a, "s02-feeds");
    tap(a, 40, 100);
    tap(a, 300, AJ_BODY_TOP + 28 + 188 + 50 + 96 + 48);  // 稍后读 / read later
    shot(a, "s03-later");
    tap(a, 40, 100);
    tap(a, 300, AJ_BODY_TOP + 28 + 188 + 50 + 96 * 2 + 48);  // 笔记 / notes
    shot(a, "s04-notes");
    tap(a, 300, AJ_BODY_TOP + 130 + 96 + 48);  // 第二本 / second book
    shot(a, "s05-note");
    tap(a, 40, 100);
    tap(a, 40, 100);
    tap(a, 300, AJ_BODY_TOP + 28 + 188 + 50 + 96 * 3 + 48);  // 每日一篇（空）/ daily (empty)
    shot(a, "s06-daily-empty");
    tap(a, 40, 100);
    s_daily = (aj_daily_t){ .valid = true, .day = 20261128, .title = "敦煌莫高窟：一千年的壁画与人", .source = "维基百科·特色条目",
        .excerpt = "莫高窟，俗称千佛洞，坐落在河西走廊西端的敦煌。它始建于十六国的前秦时期，历经十六国、北朝、隋、唐、五代、"
                   "西夏、元等历代的兴建，形成巨大的规模，有洞窟 735 个，壁画 4.5 万平方米、泥质彩塑 2415 尊，是世界上现存规模最大、"
                   "内容最丰富的佛教艺术地。" };
    tap(a, 300, AJ_BODY_TOP + 28 + 188 + 50 + 96 * 3 + 48);
    shot(a, "s07-daily");
    tap(a, 40, 100);
    tap(a, 300, AJ_BODY_TOP + 28 + 188 + 50 * 2 + 96 * 4 + 48);  // 扫码 / QR
    a->on_tick(&s_ctx);
    shot(a, "s08-qr");
    tap(a, 40, 100);
    tap(a, 300, AJ_BODY_TOP + 28 + 40);  // 立即更新 / update now
    a->on_tick(&s_ctx);
    shot(a, "s09-running");
    s_fake.running = false;
    s_fake.err = ESP_OK;
    a->on_tick(&s_ctx);
    shot(a, "s10-done");
    // 首页组件 / Home widget
    ui_clear_page(s_fb);
    aj_status_bar(s_fb, true);
    EpdRect r = { AJ_MARGIN, 500, AJ_W - 2 * AJ_MARGIN, 330 };
    aj_card(s_fb, r);
    ajie_subs_draw_daily_widget(s_fb, (EpdRect){ r.x + 28, r.y + 26, r.width - 62, r.height - 56 });
    save("s11-home-widget");
    a->on_exit(&s_ctx);
    return 0;
}
