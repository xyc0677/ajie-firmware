/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 主机预览：编译真实的 AJie 绘制代码（首页、书架、设置、面板、微信读书各状态、开机画面、屏保），
 * 硬件、书库和网络换成主机假数据，用内置字体出字，输出 684x1216 灰度 PGM。不验证刷新、触摸和网络。
 *
 * AJie host preview: compiles the real AJie drawing code (home, shelf, settings, panel, WeRead
 * states, splash, screensaver) with host fakes for hardware, library and network, renders text with
 * the built-in font, and writes 684x1216 grayscale PGMs. Refresh, touch and networking are not exercised.
 */
#include "ajie_i18n.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_perf.h"
#include "ajie_prefs.h"
#include "ajie_textinput.h"
#include "ajie_ime.h"
#include "ajie_splash.h"
#include "ajie_ui.h"
#include "ajie_widgets_extra.h"
#include "app.h"
#include "book_progress.h"
#include "display.h"
#include "esp_app_desc.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "read_pico_pmu.h"
#include "read_pico_sd.h"
#include "read_pico_transfer.h"
#include "settings.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ui_wifi_qr.h"
#include "weread.h"

// 直接包含微信读书页，好设置它的内部状态。/ Include the WeRead page directly to set its internal state.
#include "app_ajie_weread.c"
// 统计模块也直接包含，好塞入模拟数据。/ Include stats directly to seed sample data.
#include "ajie_stats.c"

#define W 684
#define H 1216

/* ---- 画布 / Canvas ---- */

#ifdef AJ_PREVIEW_PHYS
// 物理画布：与设备相同的 1216×684 4bpp 帧缓冲、倒置竖屏旋转（run_phys_compare.sh 用它比对绘制原语改动前后）。
// Physical canvas: the device's 1216x684 4bpp framebuffer in inverted portrait (run_phys_compare.sh diffs
// drawing-primitive changes with it).
#define FB_BYTES (1216 / 2 * 684)
static uint8_t s_fb[FB_BYTES];
int epd_width(void) { return 1216; }
int epd_height(void) { return 684; }
enum EpdRotation epd_get_rotation(void) { return EPD_ROT_INVERTED_PORTRAIT; }
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    if (x < 0 || x >= W || y < 0 || y >= H) return;
    const int px = y, py = 684 - 1 - x;
    uint8_t* p = &fb[py * 608 + px / 2];
    if (px % 2) *p = (*p & 0x0F) | (color & 0xF0);
    else *p = (*p & 0xF0) | (color >> 4);
}
static uint8_t logical_px(int x, int y) {
    const int px = y, py = 684 - 1 - x;
    const uint8_t b = s_fb[py * 608 + px / 2];
    return (uint8_t)((px % 2) ? (b & 0xF0) : (uint8_t)(b << 4));
}
void ui_clear_page(uint8_t* fb) { memset(fb, 0xFF, FB_BYTES); }
#else
static uint8_t s_fb[W * H];
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = color;
}
void ui_clear_page(uint8_t* fb) { memset(fb, 0xFF, W * H); }
#endif
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb) {
    for (int y = r.y; y < r.y + r.height; y++)
        for (int x = r.x; x < r.x + r.width; x++) epd_draw_pixel(x, y, color, fb);
}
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

// 假二维码：随机模块，只看版式。/ Fake QR: random modules, layout only.
void ui_wifi_qr_draw(uint8_t* fb, EpdRect a) {
    const int n = 29, m = a.width / (n + 8);
    const int x0 = a.x + (a.width - n * m) / 2, y0 = a.y + (a.height - n * m) / 2;
    unsigned seed = 7;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            seed = seed * 1103515245u + 12345u;
            bool finder = (x < 7 && y < 7) || (x >= n - 7 && y < 7) || (x < 7 && y >= n - 7);
            bool on = finder ? (x % 6 == 0 || y % 6 == 0 || (x % 7 >= 2 && x % 7 <= 4 && y % 7 >= 2 && y % 7 <= 4) ||
                                (x >= n - 7 && ((x - (n - 7)) % 6 == 0 || (x - (n - 7) >= 2 && x - (n - 7) <= 4 && y >= 2 && y <= 4))))
                             : ((seed >> 16) & 1);
            if (on) epd_fill_rect((EpdRect){ x0 + x * m, y0 + y * m, m, m }, 0, fb);
        }
}
bool ui_wifi_qr_prepare_url(const char* url) { (void)url; return true; }
bool ui_wifi_qr_prepare_text(const char* t) { (void)t; return true; }
void ui_wifi_qr_clear(void) {}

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
bool ttf_font_is_builtin(void) { return true; }
int ttf_font_scan(void) { return 2; }
static ttf_font_item_t s_fonts[2] = { { "寒蝉端黑体", "/sdcard/fonts/a.ttf" }, { "霞鹜文楷", "/sdcard/fonts/b.ttf" } };
const ttf_font_item_t* ttf_font_item(int i) { return i >= 0 && i < 2 ? &s_fonts[i] : NULL; }
const char* ttf_font_path(void) { return "builtin"; }
esp_err_t ttf_font_open(const char* p) { (void)p; return ESP_OK; }
esp_err_t ttf_font_open_builtin(void) { return ESP_OK; }
void app_settings_set_font_path(const char* p) { (void)p; }
static const app_desc_t s_selftest = { .title = "自检" };
const app_desc_t* app_selftest_page(void) { return &s_selftest; }
const char* ttf_font_display_name(void) { return "内置"; }
int ttf_use_slot(int slot) { (void)slot; return 0; }
esp_err_t ttf_slot_select(int slot, const char* path) { (void)slot; (void)path; return ESP_OK; }
bool ttf_slot_ready(int slot) { (void)slot; return true; }
bool ttf_slot_is_builtin(int slot) { (void)slot; return true; }
const char* ttf_slot_path(int slot) { (void)slot; return ""; }
const char* ttf_slot_display_name(int slot) { (void)slot; return "内置"; }
const char* ttf_render_mode_name(ttf_render_mode_t m) { static const char* const n[] = { "柔和", "标准", "锐利", "纯黑白" }; return (unsigned)m < 4 ? n[m] : "自定义"; }
void ttf_font_summary(char* out, size_t n) { snprintf(out, n, "阅读 内置 · 系统 内置"); }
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
#ifdef AJ_PREVIEW_PHYS
                        epd_draw_pixel(X, Y, (uint8_t)v, fb);
                        continue;
#endif
                        int old = fb[Y * W + X];
                        fb[Y * W + X] = (uint8_t)(b ? (fg < bg ? (v < old ? v : old) : (v > old ? v : old)) : v);
                    }
            free(bm);
        }
        cx += adv * sc;
    }
}

/* ---- 设备数据 / Device data ---- */

static pmu_snapshot_t s_pmu = {
    .status_ok = true, .time_ok = true, .battery_mv = 3987, .soc_permille = 760,
    .charge_state = PMU_CHARGE_NOT_CHARGING, .unix_sec = 1795845900u, .time_synced = 1,
};
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
esp_err_t read_pico_pmu_refresh(void) { return ESP_OK; }
esp_err_t read_pico_pmu_poll(void) { return ESP_OK; }
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* i) {
    memset(i, 0, sizeof(*i));
    i->present = i->mounted = true;
    i->capacity_bytes = 32ull << 30;
    i->free_bytes = 19ull << 30;
    return ESP_OK;
}
uint32_t esp_random(void) { return 4; }
int64_t esp_timer_get_time(void) { return 0; }
static esp_app_desc_t s_desc = { .version = "0.2.0", .date = "Nov 28 2026" };
const esp_app_desc_t* esp_app_get_description(void) { return &s_desc; }
static app_sleep_mode_t s_sleep_mode = APP_SLEEP_LIGHT;
app_sleep_mode_t app_settings_sleep_mode(void) { return s_sleep_mode; }
void app_settings_set_sleep_mode(app_sleep_mode_t m) { s_sleep_mode = m; }
uint8_t app_settings_book_px(void) { return 44; }
void app_settings_set_book_px(uint8_t px) { (void)px; }
bool app_settings_book_shake(void) { return false; }
void app_settings_set_book_shake(bool on) { (void)on; }
bool app_settings_pickup_wake(void) { return true; }
void app_settings_set_pickup_wake(bool on) { (void)on; }
void weread_logout(void) {}
esp_err_t ajie_https_get(const char* u, char** b, size_t* l, size_t m) { (void)u; (void)l; (void)m; *b = NULL; return ESP_FAIL; }
bool ajie_net_online(void) { return false; }
#include "ajie_session.h"
aj_net_state_t ajie_session_begin(void) { return AJ_NET_OFF; }
aj_net_state_t ajie_session_poll(void) { return AJ_NET_OFF; }
void ajie_session_end(void) {}
const read_pico_transfer_hooks_t* ajie_web_hooks(void) { return NULL; }
const app_desc_t app_ajie_apps = { .title = "应用" };
const app_desc_t app_ajie_album = { .title = "相册" };
const app_desc_t app_ajie_countdown = { .title = "倒数日" };

// 其他页面只要地址。/ Other pages only need an address.
const app_desc_t app_book = { .title = "图书 Books" };
const app_desc_t app_transfer = { .title = "传书 Transfer" };
const app_desc_t app_font_pick = { .title = "字体 Font" };
const app_desc_t app_sd = { .title = "存储卡 Storage" };
const app_desc_t app_home = { .title = "概览 Overview" };
void app_book_open_direct(const char* path) { (void)path; }

// 进度、存储、传书、图片：不会被预览调用到的路径给空实现。/ Paths the preview never reaches get empty bodies.
bool book_progress_load(const char* p, uint32_t s, book_progress_t* o) { (void)p; (void)s; (void)o; return false; }
esp_err_t book_progress_save(const char* p, const book_progress_t* v) { (void)p; (void)v; return ESP_OK; }
esp_err_t book_progress_set_last_path(const char* p) { (void)p; return ESP_OK; }
esp_err_t book_progress_forget(const char* p) { (void)p; return ESP_OK; }
esp_err_t book_store_upload_root(book_store_root_t* o) { snprintf(o->path, sizeof(o->path), "/sdcard/books"); o->is_flash = false; return ESP_OK; }
size_t book_store_file_limit(const book_store_root_t* r) { (void)r; return 0; }
uint64_t book_store_free_bytes(const book_store_root_t* r) { (void)r; return 0; }
void book_store_notify_changed(void) {}
void book_image_set_autolevel(int on) { (void)on; }
int book_image_autolevel(void) { return 1; }
bool book_image_decode(const uint8_t* d, size_t l, size_t b, uint8_t** p, uint16_t* w, uint16_t* h) {
    (void)b; *p = NULL; *w = *h = 0;
    if (!d || l < 4 || memcmp(d, "AJPV", 4)) return false;
    // 预览用的合成照片（屏保“我的图片”）：天空渐变、山、太阳。/ Synthetic photo for the preview: sky, hills, sun.
    const int W0 = 480, H0 = 800;
    uint8_t* o = malloc((size_t)W0 * H0);
    for (int y = 0; y < H0; y++)
        for (int x = 0; x < W0; x++) {
            int v = 230 - y * 60 / H0;
            float hill = 520 + 60 * sinf(x / 70.0f) + 30 * sinf(x / 23.0f);
            if (y > hill) v = 70 + (int)(30 * sinf(x / 9.0f + y / 13.0f));
            if ((x - 330) * (x - 330) + (y - 260) * (y - 260) < 4900) v = 250;
            o[y * W0 + x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    *p = o; *w = W0; *h = H0; return true;
}
esp_err_t read_pico_transfer_start(const read_pico_transfer_cfg_t* c) { (void)c; return ESP_OK; }
void read_pico_transfer_stop(void) {}
void read_pico_transfer_service_poll(void) {}
void read_pico_transfer_get_status(read_pico_transfer_status_t* o) { memset(o, 0, sizeof(*o)); }
esp_err_t read_pico_transfer_get_saved_wifi(char ssid[33], bool* c) { snprintf(ssid, 33, "AJie-Home"); *c = true; return ESP_OK; }
esp_err_t book_epub_info(const char* p, char* t, size_t tc, char* a, size_t ac, uint8_t** c, size_t* cl, size_t lim) {
    (void)p; (void)t; (void)tc; (void)a; (void)ac; (void)lim; if (c) *c = NULL; if (cl) *cl = 0; return ESP_FAIL;
}
esp_err_t weread_init(void) { return ESP_OK; }
bool weread_logged_in(void) { return true; }
const char* weread_user_name(void) { return "阿杰"; }
esp_err_t weread_login_begin(char* u, size_t n) { snprintf(u, n, "https://weread.qq.com/web/confirm?uid=x"); return ESP_OK; }
weread_login_state_t weread_login_poll(int t) { (void)t; return WEREAD_LOGIN_WAITING; }
esp_err_t weread_renew(void) { return ESP_OK; }
esp_err_t weread_shelf(weread_book_t* o, int c, int* n) { (void)o; (void)c; *n = 0; return ESP_OK; }
esp_err_t weread_download(const char* u, uint8_t** d, size_t* l, size_t m) { (void)u; (void)m; *d = NULL; *l = 0; return ESP_FAIL; }
esp_err_t weread_cache_book(const weread_book_t* b, const char* d, char* o, size_t c, weread_progress_cb_t cb, void* u, volatile bool* x) {
    (void)b; (void)d; (void)o; (void)c; (void)cb; (void)u; (void)x; return ESP_FAIL;
}
esp_err_t weread_get_progress(const char* id, int* c, int* p) { (void)id; *c = 0; *p = 0; return ESP_FAIL; }
esp_err_t weread_push_progress(const char* id, int c, int p) { (void)id; (void)c; (void)p; return ESP_FAIL; }
void weread_cache_status(weread_dl_status_t* out) { memset(out, 0, sizeof(*out)); }
int weread_cache_partial(const char* book_id, const char* out_dir) { (void)book_id; (void)out_dir; return 0; }

/* ---- 假书库 / Fake library ---- */

static const struct { const char* t; const char* a; int pct; uint32_t recent; int cover; } k_books[] = {
    { "活着", "余华", 37, 900, 1 },
    { "百年孤独", "加西亚·马尔克斯", 64, 800, 2 },
    { "人类简史：从动物到上帝", "尤瓦尔·赫拉利", 12, 700, 0 },
    { "红楼梦", "曹雪芹", 5, 600, 3 },
    { "围城", "钱锺书", 0, 0, 0 },
    { "小王子", "圣埃克苏佩里", 100, 500, 4 },
    { "平凡的世界", "路遥", 0, 0, 0 },
    { "沉默的大多数", "王小波", 0, 0, 5 },
    { "苏东坡传", "林语堂", 0, 0, 0 },
    { "Pride and Prejudice", "Jane Austen", 0, 0, 0 },
    { "飞鸟集", "泰戈尔", 0, 0, 6 },
};
#define NB ((int)(sizeof(k_books) / sizeof(k_books[0])))
static aj_book_t s_lib[NB];

int ajie_library_scan(void) {
    for (int i = 0; i < NB; i++) {
        memset(&s_lib[i], 0, sizeof(s_lib[i]));
        snprintf(s_lib[i].path, sizeof(s_lib[i].path), "/sdcard/books/%d.epub", i);
        snprintf(s_lib[i].title, sizeof(s_lib[i].title), "%s", k_books[i].t);
        snprintf(s_lib[i].author, sizeof(s_lib[i].author), "%s", k_books[i].a);
        s_lib[i].pct = (uint8_t)k_books[i].pct;
        s_lib[i].recent = k_books[i].recent;
        s_lib[i].has_progress = k_books[i].recent != 0;
        s_lib[i].epub = true;
    }
    return NB;
}
int ajie_library_count(void) { return NB; }
const aj_book_t* ajie_library_at(int i) { return i >= 0 && i < NB ? &s_lib[i] : NULL; }
const aj_book_t* ajie_library_last(void) { return &s_lib[0]; }
const aj_book_t* ajie_library_recent(int n) { return n < 6 && s_lib[n].recent ? &s_lib[n] : NULL; }
int ajie_library_index(const aj_book_t* b) { return b ? (int)(b - s_lib) : -1; }
void ajie_library_sort(void) {}
bool ajie_cover_prepare(int i) { (void)i; return false; }
void ajie_cover_fit(const uint8_t* s, int w, int h, uint8_t* o) { (void)s; (void)w; (void)h; memset(o, 200, AJ_COVER_W * AJ_COVER_H); }

// 合成封面：渐变底 + 几何图形，模拟真实封面的灰阶。/ Synthetic covers: gradients and shapes to mimic real cover tones.
static void synth_cover(int kind, uint8_t* o) {
    for (int y = 0; y < AJ_COVER_H; y++)
        for (int x = 0; x < AJ_COVER_W; x++) {
            int v;
            float fx = x / (float)AJ_COVER_W, fy = y / (float)AJ_COVER_H;
            switch (kind) {
                case 1: v = 235 - (int)(fy * 90); if ((x - 90) * (x - 90) + (y - 110) * (y - 110) < 2500) v = 40; break;
                case 2: v = 60 + (int)(fx * 120); if (y > 150 && y < 170) v = 230; break;
                case 3: v = 200; if (((x / 20) + (y / 20)) % 2) v = 150; if (y > 60 && y < 120) v = 30; break;
                case 4: v = 250 - (int)(sqrtf((fx - 0.5f) * (fx - 0.5f) + (fy - 0.4f) * (fy - 0.4f)) * 300); break;
                case 5: v = 30 + (int)(fy * 60); if (x > 30 && x < 150 && y > 80 && y < 84) v = 240; break;
                default: v = 220 - (int)(fx * fy * 180); break;
            }
            o[y * AJ_COVER_W + x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
}
aj_cover_state_t ajie_cover_get(int i, uint8_t* out) {
    if (i < 0 || i >= NB || !k_books[i].cover) return AJ_COVER_NONE;
    if (out) synth_cover(k_books[i].cover, out);
    return AJ_COVER_IMAGE;
}

/* ---- 输出 / Output ---- */

static void save(const char* dir, const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", dir, name);
    FILE* f = fopen(path, "wb");
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) {
#ifdef AJ_PREVIEW_PHYS
        uint8_t v = logical_px(i % W, i / W);
#else
        uint8_t v = s_fb[i] & 0xF0;
#endif
        fputc(v | (v >> 4), f);
    }
    fclose(f);
#ifdef AJ_PREVIEW_PHYS
    // 原始物理帧缓冲也存一份，逐字节比对。/ Also dump the raw physical framebuffer for byte-exact diffs.
    snprintf(path, sizeof(path), "%s/%s.fb", dir, name);
    f = fopen(path, "wb");
    fwrite(s_fb, 1, sizeof(s_fb), f);
    fclose(f);
#endif
    printf("wrote %s\n", path);
}

extern const app_desc_t app_ajie_home, app_ajie_shelf, app_ajie_settings, app_ajie_panel, app_ajie_fonts, app_ajie_about, app_ajie_stats, app_ajie_widgets;
void ajie_screensaver_draw(uint8_t* fb, const uint8_t* classic);

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    // AJIE_LANG=en / AJIE_LARGE=1：预览英文界面与大字号。/ Preview the English UI and the large UI size.
    { const char* l = getenv("AJIE_LANG"); if (l && !strcmp(l, "en")) ajie_i18n_set_lang(AJ_LANG_EN); }
    if (getenv("AJIE_LARGE")) ajie_i18n_set_ui_large(true);
    // AJIE_DEVNAME：预览自定义设备名称。/ Preview a custom device name.
    { const char* n = getenv("AJIE_DEVNAME"); if (n) ajie_prefs_set_device_name(n); }
    app_ctx_t ctx = { .fb = s_fb };
    ajie_library_scan();
    // 模拟半年的阅读记录。/ Sample half a year of reading.
    ajie_stats_init();
    s_b.last_day = today();
    unsigned seed = 11;
    for (int k = 0; k < 190; k++) {
        seed = seed * 1103515245u + 12345u;
        int r = (seed >> 16) % 100;
        int m = r < 30 ? 0 : r < 50 ? 10 : r < 70 ? 25 : r < 88 ? 50 : 95;
        if (k < 9) m = 20 + k * 6;
        s_b.min[(s_b.last_day - k) % AJ_STATS_DAYS] = (uint16_t)m;
    }
    s_b.total_sec = 6340 * 60; s_b.pages = 15873; s_b.finished_n = 7; s_b.best_streak = 23;

    ajie_splash_draw(s_fb, 2);                        save(argv[2], "00-splash");
    // AJIE_ONLY=brand：只渲染带品牌名的三处（开机画面已画、设置名字卡、关于页），其余页面用到的外部符号不用链接。
    // AJIE_ONLY=brand: render only the three brand spots (splash drawn above, settings name card, About); the other pages'
    // external symbols need not be linked.
    // AJIE_ONLY=ime：只渲染共用输入页（英文、拼音空串、拼音候选、翻页、已输入中文）。
    // AJIE_ONLY=ime: render only the shared input page (English, empty pinyin, candidates, paging, committed Chinese).
    if (getenv("AJIE_ONLY") && !strcmp(getenv("AJIE_ONLY"), "ime")) {
        extern const app_desc_t app_ajie_textinput;
        ajie_prefs_set_ime_zh(false);
        ajie_textinput_open(&ctx, "设备名称", "留空恢复默认名称", "Read", 16, 0, true, NULL);
        app_ajie_textinput.on_enter(&ctx);
        app_ajie_textinput.render(&ctx, s_fb); save(argv[2], "ime-1-english");
        ajie_prefs_set_ime_zh(true);
        ajie_textinput_open(&ctx, "设备名称", "留空恢复默认名称", "小明", 16, 0, true, NULL);
        app_ajie_textinput.render(&ctx, s_fb); save(argv[2], "ime-2-pinyin-empty");
        for (const char* c = "nihao"; *c; c++) ajie_ime_push(*c);
        app_ajie_textinput.render(&ctx, s_fb); save(argv[2], "ime-3-nihao");
        ajie_ime_reset();
        for (const char* c = "shi"; *c; c++) ajie_ime_push(*c);
        app_ajie_textinput.render(&ctx, s_fb); save(argv[2], "ime-4-shi-paging");
        return 0;
    }
    if (getenv("AJIE_ONLY")) {
        app_ajie_settings.on_enter(&ctx);
        app_ajie_settings.render(&ctx, s_fb); save(argv[2], "03-settings");
        app_ajie_about.render(&ctx, s_fb); save(argv[2], "13-about");
        return 0;
    }
    ui_gesture_event_t up = { .type = UI_GESTURE_SWIPE_U };
    for (int style = 0; style < 2; style++) {
        char n[64];
        const char* sp = style == 0 ? "blk" : "smp";
#define SAVE(name) do { snprintf(n, sizeof(n), "%s-%s", sp, name); save(argv[2], n); } while (0)
        app_ajie_home.on_enter(&ctx);
        app_ajie_home.render(&ctx, s_fb); SAVE("01-home");
        ajie_prefs_cycle_clock_style(); ajie_prefs_cycle_home_widget();
        app_ajie_home.render(&ctx, s_fb); SAVE("01b-home");
        ajie_prefs_cycle_clock_style(); ajie_prefs_cycle_home_widget();
        app_ajie_home.render(&ctx, s_fb); SAVE("01c-home");
        ajie_prefs_cycle_clock_style(); ajie_prefs_cycle_home_widget(); ajie_prefs_cycle_home_widget();
        app_ajie_shelf.on_enter(&ctx);
        app_ajie_shelf.render(&ctx, s_fb); SAVE("02-shelf");
        app_ajie_settings.on_enter(&ctx);
        app_ajie_settings.render(&ctx, s_fb); SAVE("03-settings");
        {
            extern const app_desc_t app_ajie_optpick;
            ui_gesture_event_t t = { .type = UI_GESTURE_TAP, .x0 = 300, .y0 = 730, .x = 300, .y = 730 };
            app_ajie_settings.on_gesture(&ctx, &t);
            if (ctx.request_app == &app_ajie_optpick) {
                app_ajie_optpick.on_enter(&ctx);
                app_ajie_optpick.render(&ctx, s_fb); SAVE("03p-pick");
            }
            ctx.request_app = NULL;
        }
        app_ajie_settings.on_gesture(&ctx, &up);
        app_ajie_settings.render(&ctx, s_fb); SAVE("03b-settings");
        app_ajie_settings.on_gesture(&ctx, &up);
        app_ajie_settings.render(&ctx, s_fb); SAVE("03c-settings");
        app_ajie_panel.render(&ctx, s_fb); SAVE("04-panel");
        app_ajie_widgets.on_enter(&ctx);
        app_ajie_widgets.render(&ctx, s_fb); SAVE("14-widgets");
        app_ajie_widgets.on_gesture(&ctx, &up);
        app_ajie_widgets.render(&ctx, s_fb); SAVE("14b-widgets");
        app_ajie_widgets.on_gesture(&ctx, &up);
        app_ajie_widgets.render(&ctx, s_fb); SAVE("14c-widgets");
        app_ajie_widgets.on_gesture(&ctx, &up);
        app_ajie_widgets.render(&ctx, s_fb); SAVE("14d-widgets");
        for (int k = 0; k < 3; k++) { ui_gesture_event_t dn = up; dn.type = UI_GESTURE_SWIPE_D; app_ajie_widgets.on_gesture(&ctx, &dn); }
        // 第三批组件放在首页组件槽里各拍一张。/ One home shot per third-batch slot widget.
        for (int w = AJ_HOME_WORLD; w < AJ_HOME_COUNT; w++) {
            char nm[32];
            ajie_prefs_set_home_widget(w);
            app_ajie_home.render(&ctx, s_fb);
            snprintf(nm, sizeof(nm), "01w%d-home", w - AJ_HOME_WORLD);
            SAVE(nm);
        }
        ajie_prefs_set_home_widget(AJ_HOME_STATS);
        // 有坐标的日出日落（杭州）。/ Sunrise and sunset with coordinates (Hangzhou).
        ui_clear_page(s_fb);
        aj_card(s_fb, (EpdRect){ AJ_MARGIN, 100, AJ_W - 2 * AJ_MARGIN, 330 });
        aj_w_sun_at(s_fb, (EpdRect){ AJ_MARGIN + 28, 124, AJ_W - 2 * AJ_MARGIN - 62, 278 }, 30.27f, 120.15f, "杭州");
        aj_card(s_fb, (EpdRect){ AJ_MARGIN, 460, AJ_W - 2 * AJ_MARGIN, 330 });
        aj_w_sun_at(s_fb, (EpdRect){ AJ_MARGIN + 28, 484, AJ_W - 2 * AJ_MARGIN - 62, 278 }, 78.2f, 15.6f, "朗伊尔城");
        SAVE("18-sun");
        app_ajie_stats.render(&ctx, s_fb); SAVE("16-stats");
        extern const app_desc_t app_ajie_weather;
        app_ajie_weather.render(&ctx, s_fb); SAVE("17-weather-empty");
        ajie_prefs_set_home_widget(AJ_HOME_COUNTDOWN);
        app_ajie_home.render(&ctx, s_fb); SAVE("01d-home-countdown");
        ajie_prefs_set_home_widget(AJ_HOME_STATS);
        app_ajie_fonts.on_enter(&ctx);
        app_ajie_fonts.render(&ctx, s_fb); SAVE("12-fonts");
        app_ajie_about.render(&ctx, s_fb); SAVE("13-about");
        {
            // 性能页：塞几条假记录。/ Performance page with a few fake records.
            extern const app_desc_t app_ajie_perf;
            static const char* const pages[] = { "首页 Home", "书架 Shelf", "设置 Settings", "关于 About" };
            static const char* const modes[] = { "GC16", "GL16", "DU/area", "GL16/area" };
            ajie_perf_clear();
            for (int i = 0; i < 20; i++) {
                ajie_perf_render_begin(pages[i % 4]);
                ajie_perf_render_end();
                ajie_perf_push(modes[(i / 3) % 4], 180000 + i * 13000);
            }
            app_ajie_perf.render(&ctx, s_fb); SAVE("13b-perf");
        }
        app_ajie_weread.on_enter(&ctx);
        s_view = V_NOTICE; app_ajie_weread.render(&ctx, s_fb); SAVE("05-weread-notice");
        s_count = NB;
        for (int i = 0; i < NB; i++) {
            snprintf(s_books[i].title, sizeof(s_books[i].title), "%s", k_books[i].t);
            snprintf(s_books[i].author, sizeof(s_books[i].author), "%s", k_books[i].a);
            s_books[i].progress_pct = k_books[i].pct;
            if (k_books[i].cover) { synth_cover(k_books[i].cover, s_covers + (size_t)i * COVER_BYTES); s_cover_ok[i] = 1; }
        }
        s_view = V_SHELF; app_ajie_weread.render(&ctx, s_fb); SAVE("07-weread-shelf");
        s_sel = 1; snprintf(s_local, sizeof(s_local), "/sdcard/books/x.epub"); s_msg[0] = 0;
        s_view = V_DETAIL; app_ajie_weread.render(&ctx, s_fb); SAVE("09-weread-detail");
        // 每种屏保各画一张（“保留当前页”画在首页上）。/ One shot per screensaver ("keep page" over the home page).
        if (style == 0) {
            char ph[512];
            snprintf(ph, sizeof(ph), "%s/screensaver", argv[2]);
            mkdir(ph, 0755);
            snprintf(ph, sizeof(ph), "%s/screensaver/demo.jpg", argv[2]);
            FILE* pf = fopen(ph, "wb");
            if (pf) { fputs("AJPV", pf); fclose(pf); }
            static const char* const sv_names[] = { "cover", "poem", "photo", "classic", "stats", "resume", "almanac", "calendar", "mosaic" };
            for (int k = 0; k < AJ_SAVER_COUNT && k < (int)(sizeof(sv_names) / sizeof(sv_names[0])); k++) {
                char nm[48];
                ajie_prefs_set_saver((aj_saver_t)k);
                if (k == AJ_SAVER_RESUME) app_ajie_home.render(&ctx, s_fb);
                ajie_screensaver_draw(s_fb, NULL);
                snprintf(nm, sizeof(nm), "11-saver-%s", sv_names[k]);
                SAVE(nm);
            }
        }
        ajie_prefs_set_saver(AJ_SAVER_COVER);
        ajie_prefs_cycle_style();
    }
    return 0;
}

/* ---- 后加的桩（预览不涉及这些页面）/ Late stubs (pages not previewed here) ---- */
#include "ajie_stats.h"
const app_desc_t app_ajie_achievements, app_ajie_heatmap, app_ajie_profile, app_ajie_stats_book, app_ajie_stats_more,
    app_ajie_transfer, app_ajie_fontstore, app_ajie_netdiag;
void app_transfer_open_wifi_setup(void) {}
void aj_st_check(uint8_t* fb, int cx, int cy, int r, bool dark) { (void)fb; (void)cx; (void)cy; (void)r; (void)dark; }
bool aj_st_cover(uint8_t* fb, EpdRect r, uint32_t hash, const char* title) { aj_generated_cover(fb, r, title, ""); (void)hash; return false; }
int aj_st_library_index(uint32_t hash) { (void)hash; return -1; }
void aj_st_metric(uint8_t* fb, EpdRect r, const char* label, const char* value, const char* unit, const char* sub) {
    aj_card(fb, r); aj_text_t(fb, r.x + 20, r.y + 20, AJ_PX_TINY, label, false, 0, 15);
    aj_text_t(fb, r.x + 20, r.y + 60, AJ_PX_H1, value, true, 0, 15); (void)unit; (void)sub;
}
void aj_st_minutes(int minutes, char* value, int n, const char** unit) { snprintf(value, n, "%d", minutes); *unit = "分钟"; }
int ajie_achievements_check(void) { return 0; }
void ajie_achievements_init(void) {}
static bool s_pop = true;
bool ajie_achievements_popup_enabled(void) { return s_pop; }
void ajie_achievements_set_popup_enabled(bool on) { s_pop = on; }
esp_err_t ajie_library_delete(int index) { (void)index; return ESP_OK; }

/* ---- 第三批组件用到的桩 / Stubs for the third-batch widgets ---- */
#include "ajie_achievements.h"
const app_desc_t app_ajie_calendar = { .title = "万年历" };
static const struct { const char* t; const char* d; aj_ach_metric_t m; uint32_t target; } k_ach[] = {
    { "初入书海", "开始读第 1 本书", AJ_ACH_BOOKS_STARTED, 1 },
    { "博览群书", "开始读 20 本书", AJ_ACH_BOOKS_STARTED, 20 },
    { "手不释卷", "累计阅读 120 小时", AJ_ACH_TOTAL_MIN, 7200 },
    { "持之以恒", "连续 30 天达成每日目标", AJ_ACH_GOAL_STREAK, 30 },
};
int ajie_achievements_unlocked_count(void) { return 12; }
bool ajie_achievement_unlocked(int i) { return i == 0; }
const char* ajie_achievement_title(int i) { return k_ach[i % 4].t; }
void ajie_achievement_desc(int i, char* out, int n) { snprintf(out, (size_t)n, "%s", k_ach[i % 4].d); }
aj_ach_metric_t ajie_achievement_metric(int i) { return k_ach[i % 4].m; }
void ajie_achievement_progress(int i, uint32_t* c, uint32_t* t) {
    static const uint32_t cur[4] = { 1, 11, 6340, 9 };
    *c = i < 4 ? cur[i] : 0;
    *t = k_ach[i % 4].target;
}
// 家居页与组件在 tools/ajie_preview_links 里预览，这里只要符号。/ Home page and widget are previewed in tools/ajie_preview_links; symbols only.
const app_desc_t app_ajie_ha = { .title = "家居" };
void aj_w_ha(uint8_t* fb, EpdRect r) { (void)fb; (void)r; }

/* ---- 并行开发中新加页面/模块的桩（预览不画它们）/ Stubs for pages and modules added in parallel (not previewed here) ---- */
void aj_w_agenda(uint8_t* fb, EpdRect r) { (void)fb; (void)r; }
void aj_w_habits(uint8_t* fb, EpdRect r) { (void)fb; (void)r; }
void aj_w_memo(uint8_t* fb, EpdRect r) { (void)fb; (void)r; }
void aj_w_todo(uint8_t* fb, EpdRect r) { (void)fb; (void)r; }
void ajie_subs_draw_daily_widget(uint8_t* fb, EpdRect r) { (void)fb; (void)r; }
bool ajie_frame_saver_draw(uint8_t* fb) { (void)fb; return false; }
bool ajie_dnd_active(void) { return false; }
int ajie_focus_today_count(void) { return 0; }
int ajie_focus_today_min(void) { return 0; }
int ajie_focus_week_min(void) { return 0; }
int ajie_fx_opt_count(int k) { (void)k; return 1; }
void ajie_fx_opt_label(int k, int i, char* out, int n) { (void)k; (void)i; snprintf(out, (size_t)n, "默认"); }
int ajie_fx_opt_current(int k) { (void)k; return 0; }
void ajie_fx_opt_set(int k, int i) { (void)k; (void)i; }
const app_desc_t app_ajie_agenda = { .title = "日程" }, app_ajie_daily = { .title = "每日" },
                 app_ajie_habits = { .title = "习惯" }, app_ajie_memo = { .title = "便签" },
                 app_ajie_timer = { .title = "计时" }, app_ajie_todo = { .title = "待办" };
static bool s_lowbat_saver;
bool ajie_rel_lowbat_saver(void) { return s_lowbat_saver; }
void ajie_rel_set_lowbat_saver(bool on) { s_lowbat_saver = on; }
bool ajie_rel_safe_mode(void) { return false; }
bool ajie_update_available(char* version, size_t n) { (void)version; (void)n; return false; }
const app_desc_t app_ajie_safe = { .title = "安全模式" }, app_ajie_update = { .title = "固件更新" };
aj_net_state_t ajie_session_begin_web(void) { return AJ_NET_OFF; }
bool aj_plan_line(const char* path, int pct, char* buf, size_t n) { (void)path; (void)pct; (void)buf; (void)n; return false; }
bool ajie_rel_home_banner(uint8_t* fb) { (void)fb; return false; }
const app_desc_t* ajie_rel_home_banner_hit(int x, int y) { (void)x; (void)y; return NULL; }
bool ajie_rel_last_crash(char* out, size_t n) { (void)out; (void)n; return false; }

// 透明图片屏保的 JPG 路径用到，预览里没有真图。/ The transparent-picture saver's JPG path; no real pictures in the preview.
bool book_image_decode_fit(const uint8_t* d, size_t l, size_t b, unsigned mw, unsigned mh, uint8_t** p, uint16_t* w, uint16_t* h) {
    (void)d; (void)l; (void)b; (void)mw; (void)mh; *p = NULL; *w = *h = 0; return false;
}
