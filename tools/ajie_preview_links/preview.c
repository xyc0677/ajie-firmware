/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 联动与系统主机预览：编译家居（Home Assistant）、多书架分类、备份与恢复页面的真实绘制代码，
 * 家居数据层 ajie_ha.c 与书架分类 ajie_shelves.c 也是真代码（HTTP 换成假的 HA 回应），
 * 用内置字体出字，输出 684x1216 灰度 PGM。不验证刷新、睡眠、触摸时序和真实网络。
 * 画布与出字代码抄自 tools/ajie_preview_apps/preview.c。
 *
 * AJie links-and-system host preview: compiles the real drawing code of the Home (Home Assistant),
 * shelf categories and backup pages, plus the real ajie_ha.c data layer and ajie_shelves.c (HTTP
 * replaced by canned HA replies), renders text with the built-in font and writes 684x1216 PGMs.
 * Refresh, sleep, touch timing and real networking are not exercised. Canvas and text code are
 * copied from tools/ajie_preview_apps/preview.c.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_backup.h"
#include "ajie_common.h"
#include "ajie_ha.h"
#include "ajie_httpx.h"
#include "ajie_prefs.h"
#include "ajie_session.h"
#include "ajie_shelves.h"
#include "ajie_sync_cfg.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "display.h"
#include "esp_random.h"
#include "esp_system.h"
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
void read_pico_pmu_drain_events(void) {}
static uint32_t s_rng = 12345;
uint32_t esp_random(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_rng; }
int64_t esp_timer_get_time(void) { return 0; }
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* info) { memset(info, 0, sizeof(*info)); info->present = info->mounted = true; return ESP_OK; }
void esp_restart(void) {}
void epd_poweroff(void) {}
void app_lock_ignore_for(int64_t ms) { (void)ms; }
void app_light_sleep_set_timer(int64_t ms) { (void)ms; }
app_wake_source_t app_light_sleep_wait(sc7a20h_handle_t acc) { (void)acc; return APP_WAKE_KEY; }
void app_transfer_open_wifi_setup(void) {}
static aj_net_state_t s_net_state = AJ_NET_READY;
aj_net_state_t ajie_session_begin(void) { return s_net_state == AJ_NET_NO_WIFI ? AJ_NET_NO_WIFI : AJ_NET_CONNECTING; }
aj_net_state_t ajie_session_poll(void) { return s_net_state; }
void ajie_session_end(void) {}
const app_desc_t app_ajie_home = { .title = "首页" }, app_ajie_transfer = { .title = "传书" }, app_transfer = { .title = "传书" };

/* ---- 内存 NVS / In-memory NVS ---- */

typedef struct { char key[48]; uint8_t data[4096]; size_t n; } nvs_item_t;
static nvs_item_t s_nvs[48];
static const char* s_open_ns[8];
static int s_open_n;

esp_err_t nvs_open(const char* ns, int mode, nvs_handle_t* h) { (void)mode; s_open_ns[s_open_n % 8] = ns; *h = (nvs_handle_t)(s_open_n++ % 8); return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
static nvs_item_t* item(nvs_handle_t h, const char* k, bool create) {
    char key[48];
    snprintf(key, sizeof(key), "%s/%s", s_open_ns[h], k);
    for (int i = 0; i < 48; i++) if (!strcmp(s_nvs[i].key, key)) return &s_nvs[i];
    if (!create) return NULL;
    for (int i = 0; i < 48; i++) if (!s_nvs[i].key[0]) { snprintf(s_nvs[i].key, sizeof(s_nvs[i].key), "%s", key); return &s_nvs[i]; }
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
esp_err_t nvs_get_str(nvs_handle_t h, const char* k, char* v, size_t* n) { return nvs_get_blob(h, k, v, n); }
esp_err_t nvs_set_str(nvs_handle_t h, const char* k, const char* v) { return nvs_set_blob(h, k, v, strlen(v) + 1); }
esp_err_t nvs_erase_key(nvs_handle_t h, const char* k) { nvs_item_t* it = item(h, k, false); if (it) memset(it, 0, sizeof(*it)); return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_erase_all(nvs_handle_t h) { (void)h; return ESP_OK; }

/* ---- 假 Home Assistant / Fake Home Assistant ---- */

static const char* const k_states[][2] = {
    { "sensor.living_temperature", "{\"state\":\"23.46\",\"attributes\":{\"unit_of_measurement\":\"°C\",\"friendly_name\":\"客厅温度\"}}" },
    { "sensor.living_humidity", "{\"state\":\"56\",\"attributes\":{\"unit_of_measurement\":\"%\"}}" },
    { "switch.desk_lamp", "{\"state\":\"on\",\"attributes\":{\"friendly_name\":\"台灯\"}}" },
    { "light.bedroom", "{\"state\":\"off\",\"attributes\":{}}" },
    { "weather.home", "{\"state\":\"partlycloudy\",\"attributes\":{\"temperature\":12.5,\"humidity\":65,\"temperature_unit\":\"°C\"}}" },
    { "calendar.family", "{\"state\":\"off\",\"attributes\":{\"message\":\"带孩子去打疫苗\",\"start_time\":\"2026-11-30 09:30:00\"}}" },
    { "sensor.power", "{\"state\":\"1234.5\",\"attributes\":{\"unit_of_measurement\":\"W\"}}" },
    { "sensor.pm25", "{\"state\":\"unavailable\",\"attributes\":{}}" },
};

esp_err_t ajx_request(const ajx_req_t* q, ajx_resp_t* r) {
    memset(r, 0, sizeof(*r));
    const char* body = NULL;
    if (strstr(q->url, "get_forecasts"))
        body = "{\"service_response\":{\"weather.home\":{\"forecast\":["
               "{\"datetime\":\"2026-11-29T00:00:00+08:00\",\"condition\":\"rainy\",\"temperature\":11,\"templow\":6},"
               "{\"datetime\":\"2026-11-30T00:00:00+08:00\",\"condition\":\"cloudy\",\"temperature\":9.6,\"templow\":3},"
               "{\"datetime\":\"2026-12-01T00:00:00+08:00\",\"condition\":\"sunny\",\"temperature\":13,\"templow\":2}]}}}";
    else {
        const char* id = strstr(q->url, "/api/states/");
        for (unsigned i = 0; id && i < sizeof(k_states) / sizeof(k_states[0]); i++)
            if (!strcmp(id + 12, k_states[i][0])) body = k_states[i][1];
    }
    r->status = body ? 200 : 404;
    if (body) { r->body = strdup(body); r->len = strlen(body); }
    return ESP_OK;
}
void ajx_resp_free(ajx_resp_t* r) { free(r->body); r->body = NULL; }

/* ---- 假书库 / Fake library ---- */

static const struct { const char* path; const char* t; const char* a; int pct; } k_books[] = {
    { "/sdcard/books/小说/三体.epub", "三体", "刘慈欣", 42 },
    { "/sdcard/books/小说/活着.epub", "活着", "余华", 100 },
    { "/sdcard/books/小说/围城.epub", "围城", "钱锺书", 0 },
    { "/sdcard/books/小说/平凡的世界.txt", "平凡的世界", "路遥", 7 },
    { "/sdcard/books/history/万历十五年.epub", "万历十五年", "黄仁宇", 63 },
    { "/sdcard/books/history/人类简史.epub", "人类简史", "尤瓦尔·赫拉利", 0 },
    { "/sdcard/books/唐诗三百首.epub", "唐诗三百首", "蘅塘退士", 12 },
    { "/sdcard/books/宋词选.epub", "宋词选", "胡云翼", 0 },
    { "/sdcard/books/明朝那些事儿.txt", "明朝那些事儿", "当年明月", 88 },
    { "/sdcard/books/Pride and Prejudice.epub", "Pride and Prejudice", "Jane Austen", 3 },
    { "/flash/books/小王子.epub", "小王子", "圣埃克苏佩里", 55 },
};
#define NB ((int)(sizeof(k_books) / sizeof(k_books[0])))
static aj_book_t s_lib[NB];
int ajie_library_scan(void) {
    for (int i = 0; i < NB; i++) {
        aj_book_t* b = &s_lib[i];
        memset(b, 0, sizeof(*b));
        snprintf(b->path, sizeof(b->path), "%s", k_books[i].path);
        snprintf(b->title, sizeof(b->title), "%s", k_books[i].t);
        snprintf(b->author, sizeof(b->author), "%s", k_books[i].a);
        b->pct = (uint8_t)k_books[i].pct;
        b->has_progress = b->pct > 0;
        b->recent = b->has_progress ? 1795800000u - (uint32_t)i * 86400u : 0;
        b->epub = strstr(b->path, ".epub") != NULL;
        b->size = 1234567u + (uint32_t)i * 99999u;
        b->meta_ready = true;
    }
    return NB;
}
int ajie_library_count(void) { return NB; }
const aj_book_t* ajie_library_at(int i) { return i >= 0 && i < NB ? &s_lib[i] : NULL; }
void ajie_library_sort(void) {}
bool ajie_cover_prepare(int index) { (void)index; return false; }
esp_err_t ajie_library_delete(int index) { (void)index; return ESP_OK; }
aj_cover_state_t ajie_draw_cover(uint8_t* fb, EpdRect r, int index) {
    const aj_book_t* b = ajie_library_at(index);
    aj_generated_cover(fb, r, b ? b->title : "", b ? b->author : "");
    return AJ_COVER_NONE;
}
void ajie_open_book_from(app_ctx_t* ctx, const aj_book_t* book, EpdRect from) { (void)ctx; (void)book; (void)from; }
static char s_toast_msg[96];
bool ajie_toast_take(char* out, int n) { if (!s_toast_msg[0]) return false; snprintf(out, (size_t)n, "%s", s_toast_msg); s_toast_msg[0] = 0; return true; }
void ajie_toast_draw(uint8_t* fb, const char* msg) {
    if (!msg || !msg[0]) return;
    aj_fill(fb, (EpdRect){ 0, AJ_H - 110, AJ_W, 70 }, AJ_INK);
    aj_text_center_t(fb, AJ_W / 2, AJ_H - 92, AJ_PX_SMALL, msg, false, 15, 0);
}

/* ---- 假备份 / Fake backup ---- */

static bool s_secrets;
bool ajie_backup_secrets(void) { return s_secrets; }
void ajie_backup_set_secrets(bool on) { s_secrets = on; }
esp_err_t ajie_backup_to_tf(char* name, size_t cap) { snprintf(name, cap, "ajie-backup-20261128-1405.json"); return ESP_OK; }
int ajie_backup_list_tf(aj_backup_item_t* items, int cap) {
    static const char* const k[][2] = { { "ajie-backup-20261128-1405.json", "2026-11-28 14:05" },
                                         { "ajie-backup-20261120-2210-web.json", "2026-11-20 22:10 网页" },
                                         { "ajie-backup-20261101-0830.json", "2026-11-01 08:30" } };
    int n = 0;
    for (; n < 3 && n < cap; n++) { snprintf(items[n].name, sizeof(items[n].name), "%s", k[n][0]); snprintf(items[n].label, sizeof(items[n].label), "%s", k[n][1]); }
    return n;
}
esp_err_t ajie_backup_read_tf(const char* name, char** out, size_t* len) { (void)name; (void)out; (void)len; return ESP_ERR_NOT_FOUND; }
esp_err_t ajie_backup_to_dav(char* name, size_t cap) { (void)name; (void)cap; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t ajie_backup_list_dav(aj_backup_item_t* items, int cap, int* n) { (void)items; (void)cap; *n = 0; return ESP_OK; }
esp_err_t ajie_backup_read_dav(const char* name, char** out, size_t* len) { (void)name; (void)out; (void)len; return ESP_FAIL; }
esp_err_t ajie_backup_apply(const char* json, size_t len, int* a, int* b) { (void)json; (void)len; *a = 42; *b = 9; return ESP_OK; }
bool ajie_sync_cfg_get(aj_src_t src, aj_src_cfg_t* out) { (void)src; memset(out, 0, sizeof(*out)); snprintf(out->url, sizeof(out->url), "https://dav.jianguoyun.com/dav/"); return true; }
void ajie_sync_cfg_label(aj_src_t src, char* out, size_t cap) { (void)src; snprintf(out, cap, "dav.jianguoyun.com"); }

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

extern const app_desc_t app_ajie_ha, app_ajie_shelf, app_ajie_backup;
void pv_ha_info(void);
void pv_bk_view(int v);

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    ajie_prefs_init();

    /* 家居 / Home */
    app_ajie_ha.on_enter(&s_ctx);
    shot(&app_ajie_ha, "40-ha-unset");
    cJSON* cfg = cJSON_Parse("{\"ha_url\":\"http://homeassistant.local:8123\",\"ha_token\":\"abc.def\",\"ha_min\":15}");
    ajie_ha_settings_apply(cfg);
    cJSON_Delete(cfg);
    ajie_ha_entities_set("{\"items\":["
        "{\"id\":\"sensor.living_temperature\",\"name\":\"客厅温度\",\"kind\":0},"
        "{\"id\":\"sensor.living_humidity\",\"name\":\"客厅湿度\",\"kind\":0},"
        "{\"id\":\"weather.home\",\"name\":\"家里天气\",\"kind\":2},"
        "{\"id\":\"switch.desk_lamp\",\"name\":\"台灯\",\"kind\":1},"
        "{\"id\":\"light.bedroom\",\"name\":\"卧室灯\",\"kind\":1},"
        "{\"id\":\"calendar.family\",\"name\":\"家庭日程\",\"kind\":3},"
        "{\"id\":\"sensor.power\",\"name\":\"总功率\",\"kind\":0},"
        "{\"id\":\"sensor.pm25\",\"name\":\"PM2.5\",\"kind\":0},"
        "{\"id\":\"switch.missing\",\"name\":\"走廊灯\",\"kind\":1}]}");
    int ok = 0;
    esp_err_t err = ajie_ha_fetch_all(&ok, NULL);
    printf("ha fetch: %d ok=%d\n", err, ok);
    app_ajie_ha.on_enter(&s_ctx);
    app_ajie_ha.on_tick(&s_ctx);
    shot(&app_ajie_ha, "41-ha-grid");
    tap(&app_ajie_ha, 200, 760);  // 台灯 → 确认 / desk lamp → confirm
    shot(&app_ajie_ha, "42-ha-confirm");
    tap(&app_ajie_ha, 160, 1000);  // 取消 / cancel
    gesture(&app_ajie_ha, UI_GESTURE_SWIPE_U, 300, 600);
    shot(&app_ajie_ha, "43-ha-page2");
    gesture(&app_ajie_ha, UI_GESTURE_SWIPE_D, 300, 600);
    pv_ha_info();
    shot(&app_ajie_ha, "44-ha-info");
    // 首页组件：画在首页那块卡片的位置。/ Home widget, drawn where the home slot card sits.
    ui_clear_page(s_fb);
    aj_status_bar(s_fb, true);
    EpdRect slot = { AJ_MARGIN, 614, AJ_W - 2 * AJ_MARGIN, 370 };
    aj_card(s_fb, slot);
    aj_w_ha(s_fb, (EpdRect){ slot.x + 28, slot.y + 26, slot.width - 62, slot.height - 56 });
    save("45-ha-widget");

    /* 书架分类 / Shelf categories */
    ajie_library_scan();
    ajie_shelves_refresh();
    int poetry = ajie_shelves_add("Poetry");
    ajie_shelves_set(&s_lib[6], poetry);
    ajie_shelves_set(&s_lib[7], poetry);
    ajie_shelves_set_json("{\"cats\":[{\"id\":\"history\",\"name\":\"历史\"},{\"id\":\"Poetry\",\"name\":\"诗词\"}]}");
    app_ajie_shelf.on_enter(&s_ctx);
    shot(&app_ajie_shelf, "50-shelf-all");
    tap(&app_ajie_shelf, 160, 170);  // 第二个标签 / second tab
    shot(&app_ajie_shelf, "51-shelf-cat");
    gesture(&app_ajie_shelf, UI_GESTURE_LONG_PRESS, 100, 320);
    shot(&app_ajie_shelf, "52-shelf-menu");
    tap(&app_ajie_shelf, 300, 490);  // 设置分类 / set category
    shot(&app_ajie_shelf, "53-shelf-pick");
    tap(&app_ajie_shelf, 300, 300 + 110 + 3 * 84 + 40);  // 新建分类 / new category
    tap(&app_ajie_shelf, 100, 520); tap(&app_ajie_shelf, 300, 620);
    shot(&app_ajie_shelf, "54-shelf-keyboard");
    tap(&app_ajie_shelf, 160, 960);   // 取消 / cancel
    tap(&app_ajie_shelf, 30, 1150);   // 关列表（点外面）/ close the list by tapping outside
    gesture(&app_ajie_shelf, UI_GESTURE_LONG_PRESS, 100, 320);
    tap(&app_ajie_shelf, 300, 300 + 150 + 2 * 104 + 40);  // 详情 / details
    shot(&app_ajie_shelf, "55-shelf-detail");
    tap(&app_ajie_shelf, 300, 900);
    for (int i = 0; i < 6; i++) ajie_shelves_add(i % 2 ? "Science Fiction" : "Kids"), ajie_shelves_add(i == 2 ? "Manga" : i == 4 ? "Biography" : "Travel");
    ajie_shelves_refresh();
    tap(&app_ajie_shelf, 60, 170);  // 全部 / all
    shot(&app_ajie_shelf, "56-shelf-many");

    /* 备份 / Backup */
    app_ajie_backup.on_enter(&s_ctx);
    shot(&app_ajie_backup, "60-backup-home");
    tap(&app_ajie_backup, 300, 162 + 60 + 96 * 4 + 60 + 48);  // 从 TF 卡恢复 / restore from TF
    shot(&app_ajie_backup, "61-backup-list");
    tap(&app_ajie_backup, 300, 162 + 48);
    shot(&app_ajie_backup, "62-backup-confirm");
    pv_bk_view(0);
    shot(&app_ajie_backup, "63-backup-reboot");
    return 0;
}
