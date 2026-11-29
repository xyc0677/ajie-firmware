/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 系统功能主机预览：编译真实绘制代码（app_ajie_sysx.c、app_ajie_panel.c、ajie_ui.c、ajie_prefs.c），
 * 系统功能核心、USB 传书、Calibre 与设备状态换成主机假数据，输出 684x1216 灰度 PGM。
 * 画布与出字代码抄自 tools/ajie_preview_sys/preview.c。
 *
 * AJie system-extras host preview: compiles the real drawing code with host fakes for the extras core,
 * USB transfer, Calibre and device state; writes 684x1216 grayscale PGMs. Canvas and text code are
 * copied from tools/ajie_preview_sys/preview.c.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_calibre.h"
#include "ajie_common.h"
#include "ajie_prefs.h"
#include "ajie_session.h"
#include "ajie_stats.h"
#include "ajie_sysx.h"
#include "ajie_ui.h"
#include "ajie_usbmsc.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "read_pico_pmu.h"
#include "read_pico_sd.h"
#include "sleep.h"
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

static pmu_snapshot_t s_pmu = {
    .status_ok = true, .time_ok = true, .battery_mv = 3987, .soc_permille = 760,
    .charge_state = PMU_CHARGE_NOT_CHARGING, .unix_sec = 1795845900u, .time_synced = 1,
};
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
esp_err_t read_pico_pmu_refresh(void) { return ESP_OK; }
esp_err_t read_pico_pmu_poll(void) { return ESP_OK; }
bool read_pico_pmu_take_key_short(void) { return false; }
bool read_pico_pmu_take_key_long(void) { return false; }
static uint32_t s_rng = 12345;
uint32_t esp_random(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_rng; }
int64_t esp_timer_get_time(void) { return 0; }
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* info) { memset(info, 0, sizeof(*info)); return ESP_OK; }

typedef struct { char key[32]; uint8_t data[512]; size_t n; } nvs_item_t;
static nvs_item_t s_nvs[64];
esp_err_t nvs_open(const char* ns, int mode, nvs_handle_t* h) { (void)ns; (void)mode; *h = 1; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
static nvs_item_t* item(const char* k, bool create) {
    for (int i = 0; i < 64; i++) if (!strcmp(s_nvs[i].key, k)) return &s_nvs[i];
    if (!create) return NULL;
    for (int i = 0; i < 64; i++) if (!s_nvs[i].key[0]) { snprintf(s_nvs[i].key, sizeof(s_nvs[i].key), "%s", k); return &s_nvs[i]; }
    return NULL;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char* k, void* v, size_t* n) {
    (void)h; nvs_item_t* it = item(k, false); if (!it) return ESP_ERR_NOT_FOUND;
    if (v) { if (*n < it->n) return ESP_FAIL; memcpy(v, it->data, it->n); }
    *n = it->n; return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char* k, const void* v, size_t n) {
    (void)h; nvs_item_t* it = item(k, true); if (!it || n > sizeof(it->data)) return ESP_FAIL;
    memcpy(it->data, v, n); it->n = n; return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t h, const char* k, uint8_t* v) { size_t n = 1; return nvs_get_blob(h, k, v, &n); }
esp_err_t nvs_set_u8(nvs_handle_t h, const char* k, uint8_t v) { return nvs_set_blob(h, k, &v, 1); }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_erase_all(nvs_handle_t h) { (void)h; return ESP_OK; }

/* ---- 系统功能核心假数据 / Extras core fakes ---- */

static uint8_t s_tiles[AJ_TILE_MAX] = { AJ_TILE_FULL, AJ_TILE_LOCK, AJ_TILE_SHELF, AJ_TILE_WEREAD, AJ_TILE_TRANSFER, AJ_TILE_SETTINGS };
static int s_ntiles = 6;
static aj_awake_t s_awake = AJ_AWAKE_CHARGING;
static aj_pickup_t s_pick = AJ_PICKUP_MID;
static aj_nsync_t s_ns = AJ_NSYNC_NIGHT;
static bool s_shot = true;
aj_awake_t ajie_sysx_awake_mode(void) { return s_awake; }
void ajie_sysx_set_awake_mode(aj_awake_t m) { s_awake = m; }
const char* ajie_sysx_awake_name(aj_awake_t m) { static const char* const k[] = { "关", "充电时常亮", "始终常亮" }; return k[m]; }
aj_pickup_t ajie_sysx_pickup_level(void) { return s_pick; }
void ajie_sysx_set_pickup_level(aj_pickup_t l) { s_pick = l; }
const char* ajie_sysx_pickup_name(aj_pickup_t l) { static const char* const k[] = { "高", "中", "低" }; return k[l]; }
bool ajie_sysx_shot_gesture(void) { return s_shot; }
void ajie_sysx_set_shot_gesture(bool on) { s_shot = on; }
aj_nsync_t ajie_sysx_nsync_mode(void) { return s_ns; }
void ajie_sysx_set_nsync_mode(aj_nsync_t m) { s_ns = m; }
const char* ajie_sysx_nsync_name(aj_nsync_t m) { static const char* const k[] = { "关", "夜间充电时", "充电即同步" }; return k[m]; }
int ajie_sysx_tiles(uint8_t out[AJ_TILE_MAX]) { memcpy(out, s_tiles, AJ_TILE_MAX); return s_ntiles; }
void ajie_sysx_set_tiles(const uint8_t* ids, int n) { memset(s_tiles, 0, sizeof(s_tiles)); memcpy(s_tiles, ids, (size_t)n); s_ntiles = n; }
void ajie_sysx_tiles_reset(void) {}
static aj_note_t s_notes[8];
static int s_nn;
void ajie_notify_post(aj_note_kind_t kind, const char* text) {
    memmove(&s_notes[1], &s_notes[0], sizeof(s_notes[0]) * 7);
    s_notes[0] = (aj_note_t){ .kind = (uint8_t)kind, .hour = (uint8_t)(6 + s_nn), .min = (uint8_t)(5 * s_nn) };
    snprintf(s_notes[0].text, sizeof(s_notes[0].text), "%s", text);
    if (s_nn < 8) s_nn++;
}
int ajie_notify_count(void) { return s_nn; }
bool ajie_notify_get(int i, aj_note_t* out) { if (i < 0 || i >= s_nn) return false; *out = s_notes[i]; return true; }
void ajie_notify_remove(int i) { (void)i; }
void ajie_notify_clear(void) { s_nn = 0; }
static int s_unread;
int ajie_notify_unread(void) { return s_unread; }
void ajie_notify_mark_read(void) { s_unread = 0; }
const char* ajie_notify_kind_name(aj_note_kind_t k) { static const char* const n[] = { "消息", "提醒", "更新", "电量", "同步", "截屏", "传书" }; return n[k]; }
void ajie_sysx_request_shot(void) {}
int ajie_sysx_shot_count(void) { return 3; }
bool ajie_sysx_sync_now(void) { return true; }
static bool s_sync_run;
bool ajie_sysx_sync_running(void) { return s_sync_run; }
void ajie_sysx_sync_status(char* out, size_t n) { snprintf(out, n, "03:12 同步完成：订阅已更新 · 进度已上传 · 备份成功"); }

/* ---- USB / Calibre 假数据 / USB and Calibre fakes ---- */

static aj_msc_status_t s_msc;
static bool s_msc_on;
bool ajie_usbmsc_supported(void) { return true; }
bool ajie_usbmsc_active(void) { return s_msc_on; }
esp_err_t ajie_usbmsc_start(void) { s_msc_on = true; s_msc.state = AJ_MSC_CONNECTED; s_msc.capacity = 31914983424ull; return ESP_OK; }
void ajie_usbmsc_stop(void) { s_msc_on = false; }
void ajie_usbmsc_status(aj_msc_status_t* out) { *out = s_msc; }
static aj_cal_status_t s_cal;
bool ajie_calibre_start(void) { return true; }
void ajie_calibre_stop(void) {}
bool ajie_calibre_running(void) { return true; }
void ajie_calibre_status(aj_cal_status_t* out) { *out = s_cal; }
int ajie_calibre_take_new(void) { return 0; }
int ajie_calibre_take_deletes(void) { return 0; }
static aj_net_state_t s_net = AJ_NET_READY;
aj_net_state_t ajie_session_begin(void) { return s_net; }
aj_net_state_t ajie_session_poll(void) { return s_net; }
void ajie_session_end(void) {}
void ajie_library_invalidate(void) {}

/* ---- 其它页面与系统 / Other pages and system ---- */

const app_desc_t app_ajie_shelf = { .title = "书架" }, app_ajie_weread = { .title = "微信读书" },
                 app_ajie_transfer = { .title = "传书" }, app_ajie_settings = { .title = "设置" };
static bool s_kid;
bool ajie_guard_kid_on(void) { return s_kid; }
bool ajie_guard_kid_blocked(const app_desc_t* a) { return s_kid && (a == &app_ajie_weread || a == &app_ajie_transfer || a == &app_ajie_settings); }
char ajie_guard_user_avatar(void) { return 'A'; }
void ajie_guard_open_users(app_ctx_t* ctx) { (void)ctx; }
void ajie_stats_flush(void) {}
void ajie_stats_get(aj_stats_t* st) { memset(st, 0, sizeof(*st)); st->goal_min = 30; st->today_min = 18; st->streak = 6; st->total_min = 5400; }
void ajie_rel_before_power_down(void) {}
void ajie_rel_draw_shutdown(uint8_t* fb) { (void)fb; }
enum EpdDrawError update_display_full(EpdiyHighlevelState* hl) { (void)hl; return EPD_DRAW_SUCCESS; }
esp_err_t app_enter_host_sleep(app_sleep_mode_t m) { (void)m; return ESP_FAIL; }
void esp_restart(void) { exit(0); }
bool app_settings_pickup_wake(void) { return true; }
static char s_toast_buf[96];
void ajie_toast_set(const char* m) { snprintf(s_toast_buf, sizeof(s_toast_buf), "%s", m ? m : ""); }

/* ---- 输出 / Output ---- */

static const char* s_dir;
static void save(const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", s_dir, name);
    FILE* f = fopen(path, "wb");
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) { uint8_t v = s_fb[i] & 0xF0; fputc(v | (v >> 4), f); }
    fclose(f);
    printf("wrote %s\n", path);
}

static app_ctx_t s_ctx = { .fb = s_fb, .now_ms = 100000 };
static void tap(const app_desc_t* app, int x, int y) {
    ui_gesture_event_t ev = { .type = UI_GESTURE_TAP, .x0 = (uint16_t)x, .y0 = (uint16_t)y, .x = (uint16_t)x, .y = (uint16_t)y };
    s_ctx.request_app = NULL;
    app->on_gesture(&s_ctx, &ev);
}
static void swipe_up(const app_desc_t* app) {
    ui_gesture_event_t ev = { .type = UI_GESTURE_SWIPE_U, .x0 = 300, .y0 = 900, .x = 300, .y = 400 };
    app->on_gesture(&s_ctx, &ev);
}
static void shot(const app_desc_t* app, const char* name) { app->render(&s_ctx, s_fb); save(name); }

extern const app_desc_t app_ajie_panel;

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    ajie_prefs_init();

    ajie_notify_post(AJ_NOTE_BATTERY, "电量 20%，请及时充电");
    ajie_notify_post(AJ_NOTE_REMIND, "提醒：给妈妈打电话");
    ajie_notify_post(AJ_NOTE_SYNC, "同步完成：订阅已更新 · 进度已上传 · 备份成功 · 新版本 0.9.1");
    ajie_notify_post(AJ_NOTE_SHOT, "已截屏：screenshots/ajie-20261129-140512.bmp");
    ajie_notify_post(AJ_NOTE_TRANSFER, "Calibre 传来 3 本书");
    s_unread = 2;

    app_ajie_sysx.on_enter(&s_ctx);
    shot(&app_ajie_sysx, "01-sysx-p1");
    swipe_up(&app_ajie_sysx);
    shot(&app_ajie_sysx, "02-sysx-p2");
    app_ajie_tiles.on_enter(&s_ctx);
    shot(&app_ajie_tiles, "03-tiles-default");
    uint8_t ids[] = { AJ_TILE_FULL, AJ_TILE_LOCK, AJ_TILE_SHELF, AJ_TILE_SHOT, AJ_TILE_AWAKE, AJ_TILE_USB, AJ_TILE_CALIBRE, AJ_TILE_NOTIFY, AJ_TILE_POWER };
    ajie_sysx_set_tiles(ids, 9);
    shot(&app_ajie_tiles, "04-tiles-nine");
    app_ajie_panel.on_enter(&s_ctx);
    shot(&app_ajie_panel, "05-panel-nine");
    ajie_sysx_set_tiles(ids, 6);
    shot(&app_ajie_panel, "06-panel-six");
    app_ajie_notify.on_enter(&s_ctx);
    shot(&app_ajie_notify, "07-notify");
    app_ajie_power.on_enter(&s_ctx);
    shot(&app_ajie_power, "08-power");
    app_ajie_usbmsc.on_enter(&s_ctx);
    shot(&app_ajie_usbmsc, "09-usb-intro");
    s_msc_on = true;
    s_msc = (aj_msc_status_t){ .state = AJ_MSC_CONNECTED, .capacity = 31914983424ull };
    app_ajie_usbmsc.on_enter(&s_ctx);
    shot(&app_ajie_usbmsc, "10-usb-active");
    app_ajie_calibre.on_enter(&s_ctx);
    s_cal = (aj_cal_status_t){ .state = AJ_CAL_SEARCHING };
    app_ajie_calibre.on_tick(&s_ctx);
    shot(&app_ajie_calibre, "11-calibre-search");
    s_cal = (aj_cal_status_t){ .state = AJ_CAL_RECEIVING, .server = "ajie-macbook", .library = "我的书库", .book = "三体Ⅱ：黑暗森林",
                               .pct = 62, .received = 2, .this_book = 3, .total_books = 5 };
    s_ctx.now_ms += 1000;
    app_ajie_calibre.on_tick(&s_ctx);
    shot(&app_ajie_calibre, "12-calibre-receiving");
    // 儿童模式在主机上由 ajie_guard.h 的内联桩固定为关，这里不预览。/ Kid mode is fixed off on host by ajie_guard.h stubs.
    (void)s_kid;
    (void)tap;
    return 0;
}
