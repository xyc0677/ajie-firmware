/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 统计页主机预览：编译真实的统计首页、书籍统计、热力图、阅读日、更多统计、阅读档案、成就页和解锁弹窗，
 * 塞入一年的模拟阅读、逐书记录和会话日志，两种界面风格各出一套 684x1216 灰度 PGM（有 Pillow 再转 PNG）。
 * 由 tools/ajie_preview 复制而来；不验证刷新、触摸和文件读写。
 *
 * AJie stats host preview: compiles the real stats home, book stats, heatmap, reading day, more stats,
 * profile, achievements and the unlock popup, seeds a year of sample reading, book records and a
 * session log, and writes 684x1216 grayscale PGMs for both UI styles (PNG too with Pillow). Copied
 * from tools/ajie_preview; refresh, touch and file I/O are not exercised.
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
#include "ajie_common.h"
#include "ajie_library.h"
#include "ajie_shelves.h"
#include "ajie_highlights.h"
#include "ajie_reliability.h"
#include "book_image.h"

// 统计模块直接包含，好塞入模拟数据。/ Include stats directly to seed sample data.
#include "ajie_stats.c"
#include "ajie_achievements.c"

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
const app_desc_t app_ajie_timer = { .title = "番茄钟" };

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
bool book_image_decode(const uint8_t* d, size_t l, size_t b, uint8_t** p, uint16_t* w, uint16_t* h) {
    (void)d; (void)l; (void)b; *p = NULL; *w = *h = 0; return false;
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

// 书摘、护栏、触摸扩边的替身。/ Stand-ins for highlights, the NVS guard and padded hit tests.
static aj_hl_t s_hl[2] = {
    { .ch = 3, .pct = 18, .chap = "第二章", .text = "人是为活着本身而活着的，而不是为了活着之外的任何事物所活着。", .note = "" },
    { .ch = 5, .pct = 37, .chap = "第四章", .text = "生活是属于每个人自己的感受，不属于任何别人的看法。", .note = "记一下" },
};
const char* ajie_hl_dir(void) { return "/tmp"; }
bool ajie_hl_load(const char* p, uint32_t sz, const char* t) { (void)p; (void)sz; (void)t; return true; }
void ajie_hl_unload(void) {}
int ajie_hl_count(void) { return 2; }
const aj_hl_t* ajie_hl_at(int i) { return i >= 0 && i < 2 ? &s_hl[i] : NULL; }
void ajie_rel_nvs_guard(void) {}
void book_image_set_autolevel(int on) { (void)on; }
bool ui_rect_hit_pad(EpdRect r, uint16_t x, uint16_t y) { return ui_rect_hit((EpdRect){ r.x - 8, r.y - 8, r.width + 16, r.height + 16 }, x, y); }

// 年度报告用到的分类与截图替身。/ Shelf and screenshot stand-ins for the year report.
int ajie_shelves_of(const aj_book_t* b) { return b && (b->path[strlen(b->path) - 6] % 2) ? 0 : 1; }
bool ajie_shelves_name(int i, char* out, size_t cap) { snprintf(out, cap, "%s", i == 0 ? "文学小说" : "历史传记"); return true; }
esp_err_t aj_rx_screenshot(const uint8_t* fb, char* out_name, size_t n) { (void)fb; snprintf(out_name, n, "ajie-20261130-100000.bmp"); return ESP_OK; }

/* ---- 输出 / Output ---- */

static void save(const char* dir, const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", dir, name);
    FILE* f = fopen(path, "wb");
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) {
        uint8_t v = s_fb[i] & 0xF0;
        fputc(v | (v >> 4), f);
    }
    fclose(f);
    printf("wrote %s\n", path);
}


extern const app_desc_t app_ajie_year, app_ajie_stats, app_ajie_stats_book, app_ajie_heatmap, app_ajie_day, app_ajie_stats_more,
    app_ajie_profile, app_ajie_achievements;

static void add_book(int lib, const char* title, int total_min, int sessions, int start, int pct, int first_ago, int last_ago, int32_t t) {
    aj_book_stat_t* b = &s_bk[s_bk_n++];
    memset(b, 0, sizeof(*b));
    char path[64];
    if (lib >= 0) snprintf(path, sizeof(path), "/sdcard/books/%d.epub", lib);
    else snprintf(path, sizeof(path), "/sdcard/other/%s.txt", title);
    b->hash = ajie_stats_path_hash(path);
    b->total_sec = (uint32_t)total_min * 60;
    b->sessions = (uint16_t)sessions;
    b->last_session_sec = sessions ? b->total_sec / sessions : 0;
    b->start_pct = (uint8_t)start;
    b->last_pct = (uint8_t)pct;
    b->finished = pct >= 100;
    b->first_day = t - first_ago;
    b->last_day = t - last_ago;
    snprintf(b->title, sizeof(b->title), "%s", title);
}

static void add_session(int32_t day, int book, int minutes) {
    aj_session_t e = { day, s_bk[book].hash, (uint32_t)minutes * 60, minutes >= 2 ? 1u : 0u };
    s_ring[s_ring_head] = e;
    s_ring_head = (s_ring_head + 1) % ST_RING;
    if (s_ring_n < ST_RING) s_ring_n++;
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    app_ctx_t ctx = { .fb = s_fb };
    ajie_library_scan();
    ajie_stats_init();
    const int32_t t = today();
    // 一年的模拟阅读：最近 12 天每天 30 分钟以上。/ A year of sample reading; the last 12 days are 30+ minutes.
    s_b.last_day = t;
    unsigned seed = 11;
    uint32_t total = 0;
    for (int k = 0; k < 360; k++) {
        seed = seed * 1103515245u + 12345u;
        int r = (seed >> 16) % 100;
        int m = r < 30 ? 0 : r < 45 ? 8 : r < 62 ? 22 : r < 85 ? 42 : 75;
        if (k < 12) m = 32 + (k * 7) % 40;
        if (k == 2) m = 96;
        s_b.min[(t - k) % AJ_STATS_DAYS] = (uint16_t)m;
        total += (uint32_t)m;
    }
    s_b.total_sec = total * 60;
    s_b.pages = 15873;
    s_b.finished_n = 4;
    s_b.best_streak = 23;
    s_x.goal_min = 30;
    s_x.sessions = 214;
    s_x.max_session_sec = 96 * 60;
    s_x.books_started = 12;
    s_x.goal_days = 168;
    s_x.best_goal_streak = 19;
    add_book(0, "活着", 312, 14, 0, 37, 40, 0, t);
    add_book(1, "百年孤独", 655, 31, 0, 64, 120, 0, t);
    add_book(-1, "三体：地球往事", 420, 18, 0, 100, 90, 3, t);
    add_book(2, "人类简史：从动物到上帝", 95, 5, 2, 12, 60, 1, t);
    add_book(5, "小王子", 130, 6, 0, 100, 200, 30, t);
    add_book(3, "红楼梦", 48, 3, 0, 5, 15, 6, t);
    add_book(-1, "置身事内：中国政府与经济发展", 210, 9, 10, 46, 75, 9, t);
    add_book(-1, "长安的荔枝", 160, 7, 0, 100, 140, 40, t);
    add_book(10, "飞鸟集", 35, 2, 0, 21, 80, 50, t);
    add_book(-1, "Pride and Prejudice", 25, 1, 0, 8, 100, 70, t);
    add_book(-1, "撒哈拉的故事", 88, 4, 0, 100, 160, 90, t);
    add_book(7, "沉默的大多数", 15, 1, 0, 3, 150, 120, t);
    s_bk_synced = true;
    // 最近 7 天的会话。/ Sessions in the last 7 days.
    const int plan[7][4] = { { 0, 22, 1, 18 }, { 1, 40, 3, 8 }, { 1, 25, 0, 30 }, { 2, 35, 4, 9 }, { 0, 12, 1, 28 }, { 1, 50, 6, 5 }, { 0, 33, 2, 1 } };
    for (int k = 6; k >= 0; k--) {
        add_session(t - k, plan[k][0], plan[k][1]);
        add_session(t - k, plan[k][2], plan[k][3]);
    }
    add_session(t, 3, 14);
    add_session(t, 0, 6);
    ajie_achievements_init();
    // 首次初始化不弹窗；造一个弹窗看样式。/ First init does not pop up; fake one to see the card.
    s_x.sessions = 214;

    ui_gesture_event_t up = { .type = UI_GESTURE_SWIPE_U };
    ui_gesture_event_t tap = { .type = UI_GESTURE_TAP };
    for (int style = 0; style < 2; style++) {
        char n[64];
        const char* sp = style == 0 ? "blk" : "smp";
#define SAVE(name) do { snprintf(n, sizeof(n), "%s-%s", sp, name); save(argv[2], n); } while (0)
        app_ajie_stats.on_enter(&ctx);
        app_ajie_stats.render(&ctx, s_fb); SAVE("20-stats");
        app_ajie_stats.on_gesture(&ctx, &up);
        app_ajie_stats.render(&ctx, s_fb); SAVE("20b-stats-books");
        ajie_stats_set_focus_book(s_bk[0].hash);
        app_ajie_stats_book.on_enter(&ctx);
        app_ajie_stats_book.render(&ctx, s_fb); SAVE("21-book");
        ajie_stats_set_focus_book(s_bk[2].hash);
        app_ajie_stats_book.render(&ctx, s_fb); SAVE("21b-book-finished");
        ajie_stats_set_focus_book(s_bk[6].hash);
        app_ajie_stats_book.render(&ctx, s_fb); SAVE("21c-book-nolib");
        app_ajie_year.on_enter(&ctx);
        app_ajie_year.render(&ctx, s_fb); SAVE("29-year");
        s_pmu.time_synced = 0;
        app_ajie_year.on_enter(&ctx);
        app_ajie_year.render(&ctx, s_fb); SAVE("29b-year-undated");
        s_pmu.time_synced = 1;
        // 书摘页的“阅读曲线”入口。/ The "reading curve" entry on the highlights tab.
        { ui_gesture_event_t tp = { .type = UI_GESTURE_TAP, .x0 = 60, .y0 = AJ_BODY_TOP + 40 };
          app_ajie_stats.on_enter(&ctx);
          tp.x0 = AJ_W - 90; tp.y0 = AJ_BODY_TOP + 10 + 32; app_ajie_stats.on_gesture(&ctx, &tp);
          app_ajie_stats.render(&ctx, s_fb); SAVE("20c-stats-notes"); 
          tp.x0 = 100; tp.y0 = AJ_BODY_TOP + 10 + 32; app_ajie_stats.on_gesture(&ctx, &tp); }
        app_ajie_heatmap.on_enter(&ctx);
        app_ajie_heatmap.render(&ctx, s_fb); SAVE("22-heatmap");
        ui_gesture_event_t right = { .type = UI_GESTURE_SWIPE_R };
        app_ajie_heatmap.on_gesture(&ctx, &right);
        app_ajie_heatmap.render(&ctx, s_fb); SAVE("22b-heatmap-prev");
        ajie_stats_set_focus_day(t);
        app_ajie_day.on_enter(&ctx);
        app_ajie_day.render(&ctx, s_fb); SAVE("23-day");
        ajie_stats_set_focus_day(t - 40);
        app_ajie_day.on_enter(&ctx);
        app_ajie_day.render(&ctx, s_fb); SAVE("23b-day-nolog");
        app_ajie_stats_more.on_enter(&ctx);
        app_ajie_stats_more.render(&ctx, s_fb); SAVE("24-more");
        app_ajie_profile.on_enter(&ctx);
        app_ajie_profile.render(&ctx, s_fb); SAVE("25-profile");
        app_ajie_profile.on_gesture(&ctx, &up);
        app_ajie_profile.render(&ctx, s_fb); SAVE("25b-profile-details");
        app_ajie_achievements.on_enter(&ctx);
        app_ajie_achievements.render(&ctx, s_fb); SAVE("26-achievements");
        tap.x0 = AJ_W - 100; tap.y0 = AJ_BODY_TOP + 40;
        app_ajie_achievements.on_gesture(&ctx, &tap);
        app_ajie_achievements.render(&ctx, s_fb); SAVE("26b-achievements-done");
        app_ajie_achievements.on_gesture(&ctx, &up);
        app_ajie_achievements.render(&ctx, s_fb); SAVE("26c-achievements-done-p2");
        // 弹窗：伪造三项新解锁 + 1。/ Popup: fake three new unlocks plus one.
        s_pending = (1ull << 6) | (1ull << 12) | (1ull << 38) | (1ull << 53);
        ajie_achievement_popup_take();
        app_ajie_stats.on_enter(&ctx);
        app_ajie_stats.render(&ctx, s_fb);
        ajie_achievement_popup_draw(s_fb); SAVE("27-popup");
        s_pending = 1ull << 5;
        ajie_achievement_popup_take();
        app_ajie_stats.render(&ctx, s_fb);
        ajie_achievement_popup_draw(s_fb); SAVE("27b-popup-one");
        ajie_achievement_popup_dismiss();
        // 未对时。/ Undated.
        s_pmu.time_synced = 0;
        app_ajie_stats.render(&ctx, s_fb); SAVE("28-stats-undated");
        app_ajie_heatmap.render(&ctx, s_fb); SAVE("28b-heatmap-undated");
        s_pmu.time_synced = 1;
        ajie_prefs_cycle_style();
    }
    return 0;
}
