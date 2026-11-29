/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 信息屏主机预览：编译日程、行情、状态卡片、TRMNL 四个应用和首页日程组件的真实绘制代码，联网与设置换成
 * 主机假数据（今天 = 2026-11-28 14:05，北京时间），数据用真实解析器从样例 ICS / JSON / PNG 生成，输出 684x1216
 * 灰度 PGM。画布、出字与内存 NVS 抄自 tools/ajie_preview_apps/preview.c。不验证联网、刷新与触摸时序。
 *
 * AJie info-screen host preview: compiles the real drawing code of the agenda, market, status-card and
 * TRMNL apps plus the home agenda widget with host fakes for networking and settings (today =
 * 2026-11-28 14:05 Beijing time). Data comes from the real parsers fed with sample ICS / JSON / PNG and
 * 684x1216 grayscale PGMs are written. Canvas, text and in-memory NVS are copied from
 * tools/ajie_preview_apps/preview.c. Networking, refresh and touch timing are not exercised.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_agenda.h"
#include "ajie_ics.h"
#include "ajie_info_cfg.h"
#include "ajie_info_data.h"
#include "ajie_info_net.h"
#include "ajie_info_ui.h"
#include "ajie_market.h"
#include "ajie_prefs.h"
#include "ajie_trmnl.h"
#include "ajie_trmnl_img.h"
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

/* ---- 联网与设置假实现 / Fake networking and settings ---- */

static ajn_state_t s_net = AJN_IDLE;
static const char* s_net_url = "";
void ajn_begin(aj_info_job_t j) { (void)j; s_net = AJN_IDLE; }
void ajn_begin_setup(aj_info_job_t j) { (void)j; s_net = AJN_SETUP; s_net_url = "http://192.168.1.23"; }
void ajn_run_now(void) {}
const char* ajn_url(void) { return s_net_url; }
bool ajn_tick(void) { return false; }
ajn_state_t ajn_state(void) { return s_net; }
bool ajn_busy(void) { return s_net == AJN_CONNECT || s_net == AJN_FETCH; }
void ajn_end(void) {}
const char* ajn_status(void) {
    switch (s_net) {
        case AJN_CONNECT: return "正在连接 Wi-Fi…";
        case AJN_FETCH: return "正在更新…";
        case AJN_FAIL: return "更新失败，稍后再试";
        case AJN_SETUP: return "用手机打开下面的地址填写设置";
        default: return NULL;
    }
}
static bool s_cfg_on = true;
void aj_info_cfg_str(const char* key, char* out, size_t cap) {
    const char* v = "";
    if (s_cfg_on && !strcmp(key, "tr_url")) v = "https://trmnl.app";
    snprintf(out, cap, "%s", v);
}
int aj_info_cfg_int(const char* key, int def) { (void)key; return def; }
int aj_info_cal_hours(void) { return 6; }
int aj_info_market_min(void) { return 30; }
int aj_info_cards_min(void) { return 30; }
bool aj_info_cal_configured(void) { return s_cfg_on; }
bool aj_info_market_configured(void) { return s_cfg_on; }
bool aj_info_cards_configured(void) { return s_cfg_on; }
bool aj_info_trmnl_configured(void) { return s_cfg_on; }
void ajx_host(const char* url, char* out, size_t cap) {
    const char* p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t n = strcspn(p, "/");
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = 0;
}

static uint8_t* s_tr_frame;
static char s_tr_msg[96];
const uint8_t* ajie_trmnl_frame(void) { return s_tr_frame; }
bool ajie_trmnl_take_new(void) { return false; }
void ajie_trmnl_load_cache(void) {}
void ajie_trmnl_release(void) {}
int ajie_trmnl_refresh_s(void) { return 900; }
const char* ajie_trmnl_msg(void) { return s_tr_msg; }
void ajie_trmnl_device_id(char* out, size_t cap) { snprintf(out, cap, "AA:BB:CC:DD:EE:FF"); }
uint32_t ajie_trmnl_updated(void) { return 1795845600u; }

// 首页和应用宫格以外的页面地址。/ Addresses of pages used for navigation only.
const app_desc_t app_ajie_home = { .title = "首页" };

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

static void gesture(const app_desc_t* app, ui_gesture_type_t type, int x, int y) {
    ui_gesture_event_t ev = { .type = type, .x0 = (uint16_t)x, .y0 = (uint16_t)y, .x = (uint16_t)x, .y = (uint16_t)y };
    s_ctx.request_app = NULL;
    s_ctx.request_return = false;
    app->on_gesture(&s_ctx, &ev);
}
static void tap(const app_desc_t* app, int x, int y) { gesture(app, UI_GESTURE_TAP, x, y); }
static void shot(const app_desc_t* app, const char* name) { app->render(&s_ctx, s_fb); save(name); }

extern const app_desc_t app_ajie_agenda, app_ajie_market, app_ajie_status, app_ajie_trmnl;

static char* slurp(const char* path, long* len) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) exit(1);
    b[n] = 0;
    fclose(f);
    if (len) *len = n;
    return b;
}

// 样例日历：本周几场会、全天出差、每周跑步、月底还款，加一个节假日订阅。/ Sample calendar plus a holiday feed.
static const char* k_ics =
    "BEGIN:VCALENDAR\r\n"
    "BEGIN:VEVENT\r\nUID:p1\r\nDTSTART;TZID=Asia/Shanghai:20261128T093000\r\nDTEND;TZID=Asia/Shanghai:20261128T103000\r\nSUMMARY:周会：信息屏评审\r\nLOCATION:3 楼小会议室\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p2\r\nDTSTART;TZID=Asia/Shanghai:20261128T150000\r\nDTEND;TZID=Asia/Shanghai:20261128T160000\r\nSUMMARY:和设计对一下首页组件\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p3\r\nDTSTART;TZID=Asia/Shanghai:20261128T190000\r\nDTEND;TZID=Asia/Shanghai:20261128T203000\r\nSUMMARY:羽毛球\r\nLOCATION:体育馆 6 号场\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p4\r\nDTSTART;VALUE=DATE:20261130\r\nDTEND;VALUE=DATE:20261202\r\nSUMMARY:上海出差\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p5\r\nDTSTART;TZID=Asia/Shanghai:20261102T070000\r\nDURATION:PT40M\r\nRRULE:FREQ=WEEKLY;BYDAY=MO,WE,FR\r\nSUMMARY:晨跑 5 公里\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p6\r\nDTSTART;VALUE=DATE:20260115\r\nRRULE:FREQ=MONTHLY;BYMONTHDAY=-1\r\nSUMMARY:信用卡还款\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p7\r\nDTSTART:20261129T020000Z\r\nDTEND:20261129T040000Z\r\nSUMMARY:带爸妈去体检\r\nLOCATION:市一医院\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p8\r\nDTSTART;TZID=America/New_York:20261201T090000\r\nDTEND;TZID=America/New_York:20261201T100000\r\nSUMMARY:NY team sync\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p9\r\nDTSTART;TZID=Asia/Shanghai:20261203T140000\r\nDTEND;TZID=Asia/Shanghai:20261203T153000\r\nSUMMARY:牙医复诊\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p10\r\nDTSTART;VALUE=DATE:19900105\r\nRRULE:FREQ=YEARLY\r\nSUMMARY:小林生日\r\nEND:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:p11\r\nDTSTART;TZID=Asia/Shanghai:20261117T200000\r\nRRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=TU\r\nDURATION:PT1H\r\nSUMMARY:读书会\r\nEND:VEVENT\r\n"
    "END:VCALENDAR\r\n";

static void make_agenda(const char* holidays) {
    aj_ics_out_t o = { .cap = AJ_AGENDA_CAP, .dev_off_min = 480,
                       .win_lo = (aj_ics_days(2026, 11, 1) - 7) * 86400LL, .win_hi = (aj_ics_days(2026, 11, 28) + 70) * 86400LL };
    o.ev = malloc(sizeof(aj_ics_event_t) * AJ_AGENDA_CAP);
    aj_ics_parser_t* p = aj_ics_new(&o);
    aj_ics_feed(p, k_ics, (int)strlen(k_ics));
    aj_ics_finish(p);
    aj_ics_free(p);
    if (holidays) {
        long n;
        char* h = slurp(holidays, &n);
        o.cal = 1;
        p = aj_ics_new(&o);
        aj_ics_feed(p, h, (int)n);
        aj_ics_finish(p);
        aj_ics_free(p);
        free(h);
    }
    aj_ics_sort(o.ev, o.n);
    printf("agenda: %d instances\n", o.n);
    ajie_agenda_replace(o.ev, o.n, o.overflow, 1795845900u - 600);
}

static void make_market(const char* dir, int count) {
    aj_quote_t q[AJ_QUOTE_MAX];
    memset(q, 0, sizeof(q));
    char path[512];
    snprintf(path, sizeof(path), "%s/yahoo_aapl.json", dir);
    char* s = slurp(path, NULL);
    aj_market_parse_yahoo(s, &q[0]); snprintf(q[0].sym, sizeof(q[0].sym), "AAPL");
    free(s);
    snprintf(path, sizeof(path), "%s/frankfurter_usdcny.json", dir);
    s = slurp(path, NULL);
    aj_market_parse_frankfurter(s, "CNY", &q[1]); snprintf(q[1].sym, sizeof(q[1].sym), "USD/CNY"); snprintf(q[1].name, sizeof(q[1].name), "USD/CNY");
    free(s);
    snprintf(path, sizeof(path), "%s/coingecko.json", dir);
    s = slurp(path, NULL);
    aj_market_parse_coingecko(s, "bitcoin", &q[2]); snprintf(q[2].sym, sizeof(q[2].sym), "BTC"); snprintf(q[2].cur, sizeof(q[2].cur), "USD");
    aj_market_parse_coingecko(s, "ethereum", &q[3]); snprintf(q[3].sym, sizeof(q[3].sym), "ETH"); snprintf(q[3].cur, sizeof(q[3].cur), "USD");
    free(s);
    snprintf(path, sizeof(path), "%s/twelvedata_aapl.json", dir);
    s = slurp(path, NULL);
    for (int i = 4; i < 8; i++) {
        aj_market_parse_twelve(s, &q[i]);
        static const char* const names[] = { "S&P 500", "贵州茅台", "恒生指数", "纳斯达克" };
        static const char* const syms[] = { "^GSPC", "600519.SS", "^HSI", "^IXIC" };
        snprintf(q[i].name, sizeof(q[i].name), "%s", names[i - 4]);
        snprintf(q[i].sym, sizeof(q[i].sym), "%s", syms[i - 4]);
        q[i].price *= 3.1 + i;
        q[i].chg_pct = (float)(i % 2 ? -1.27 : 0.42);
    }
    q[7].ok = 0;
    free(s);
    ajie_market_replace(q, count, 1795845900u - 300);
}

static void make_cards(void) {
    aj_cards_t c;
    memset(&c, 0, sizeof(c));
    c.gh_on = c.gh_ok = c.gh_token = 1;
    c.gh_notif = 12; c.gh_pr = 3; c.gh_review = 2; c.gh_issue = 5;
    snprintf(c.gh_user, sizeof(c.gh_user), "ajie");
    c.cj[0] = (aj_json_card_t){ 1, 1, "快递在途", "3", "件" };
    c.cj[1] = (aj_json_card_t){ 1, 1, "18 路公交", "6", "分钟" };
    c.cj[2] = (aj_json_card_t){ 1, 0, "服务器负载", "0.72", "" };
    c.updated = 1795845900u - 1200;
    ajie_cards_replace(&c);
}

static void make_trmnl(const char* dir) {
    char path[512];
    long n;
    snprintf(path, sizeof(path), "%s/trmnl_sample.png", dir);
    uint8_t* d = (uint8_t*)slurp(path, &n);
    uint8_t* g = NULL;
    int w, h;
    if (aj_img_decode(d, (size_t)n, &g, &w, &h) == 0) {
        aj_img_fit_t f;
        aj_img_plan(w, h, AJ_W, AJ_H, AJ_IMG_ROTATE_AUTO, &f);
        s_tr_frame = malloc((size_t)AJ_W * AJ_H);
        aj_img_render(g, w, h, &f, s_tr_frame, AJ_W, AJ_H);
        free(g);
        printf("trmnl sample %dx%d -> %dx%d at %d,%d rotate %d\n", w, h, f.dw, f.dh, f.dx, f.dy, f.rotate);
    } else fprintf(stderr, "trmnl sample decode failed\n");
    free(d);
}

static void home_widget(const char* name) {
    ui_clear_page(s_fb);
    aj_status_bar(s_fb, true);
    aj_header(s_fb, "首页日程组件", false, NULL);
    // 与首页组件槽同尺寸：x=36 宽 612，高约 330。/ Same size as the home slot.
    EpdRect r = { AJ_MARGIN, 300, AJ_W - 2 * AJ_MARGIN, 330 };
    aj_card(s_fb, r);
    aj_w_agenda(s_fb, (EpdRect){ r.x + 28, r.y + 26, r.width - 62, r.height - 56 });
    save(name);
}

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: preview builtin.ttf outdir fixtures [holidays.ics]\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    const char* fx = argv[3];
    ajie_prefs_init();
    // 空状态：没有任何设置。/ Empty states: nothing configured.
    s_cfg_on = false;
    app_ajie_agenda.on_enter(&s_ctx);
    shot(&app_ajie_agenda, "40-agenda-empty");
    app_ajie_market.on_enter(&s_ctx);
    shot(&app_ajie_market, "41-market-empty");
    app_ajie_status.on_enter(&s_ctx);
    shot(&app_ajie_status, "42-cards-empty");
    app_ajie_trmnl.on_enter(&s_ctx);
    shot(&app_ajie_trmnl, "43-trmnl-setup");
    home_widget("44-home-agenda-empty");
    s_cfg_on = true;
    s_net = AJN_IDLE;
    s_net_url = "";

    make_agenda(argc > 4 ? argv[4] : NULL);
    app_ajie_agenda.on_enter(&s_ctx);
    shot(&app_ajie_agenda, "40a-agenda-list");
    tap(&app_ajie_agenda, 340, AJ_BODY_TOP + 40);   // 周 / week tab
    shot(&app_ajie_agenda, "40b-agenda-week");
    tap(&app_ajie_agenda, 560, AJ_BODY_TOP + 40);   // 月 / month tab
    shot(&app_ajie_agenda, "40c-agenda-month");
    tap(&app_ajie_agenda, 36 + 87 * 2 + 40, AJ_BODY_TOP + 96 + 58 + 40 + 88 * 4 + 40);  // 选 12/2 / pick a day
    shot(&app_ajie_agenda, "40d-agenda-month-selected");
    gesture(&app_ajie_agenda, UI_GESTURE_SWIPE_L, 300, 600);
    shot(&app_ajie_agenda, "40e-agenda-month-next");
    home_widget("44a-home-agenda");

    make_market(fx, 4);
    app_ajie_market.on_enter(&s_ctx);
    shot(&app_ajie_market, "41a-market-4");
    make_market(fx, 8);
    shot(&app_ajie_market, "41b-market-8");

    make_cards();
    app_ajie_status.on_enter(&s_ctx);
    shot(&app_ajie_status, "42a-cards");

    make_trmnl(fx);
    app_ajie_trmnl.on_enter(&s_ctx);
    shot(&app_ajie_trmnl, "43a-trmnl-image");
    tap(&app_ajie_trmnl, 300, 600);
    shot(&app_ajie_trmnl, "43b-trmnl-overlay");
    return 0;
}
