/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 系统页主机预览：多用户、儿童模式、开机密码、主题。编译真实绘制代码（app_ajie_lock.c、app_ajie_users.c、
 * ajie_theme.c、ajie_ui.c、ajie_prefs.c），用户表、密码与书架换成主机假数据，输出 684x1216 灰度 PGM。
 * 画布与出字代码抄自 tools/ajie_preview_apps/preview.c。
 *
 * AJie system-pages host preview: users, kid mode, passcodes and theme. Compiles the real drawing code
 * with host fakes for the user table, passcodes and shelves; writes 684x1216 grayscale PGMs. Canvas and
 * text code are copied from tools/ajie_preview_apps/preview.c.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "display.h"
#include "e0470_epaper_waveform.h"
#include "ajie_common.h"
#include "ajie_lock_pages.h"
#include "ajie_prefs.h"
#include "ajie_secure.h"
#include "ajie_shelves.h"
#include "ajie_theme.h"
#include "ajie_ui.h"
#include "ajie_user.h"
#include "app.h"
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

/* ---- 假数据 / Host fakes ---- */

static aj_user_t s_users[AJ_USER_MAX] = {
    { true, false, 'A', "AJie" }, { true, true, 'X', "小米粒" }, { true, false, 'M', "Mom" }, { false, false, 0, "" },
};
static int s_cur;
int ajie_user_current(void) { return s_cur; }
const aj_user_t* ajie_user_get(int id) { return id >= 0 && id < AJ_USER_MAX && s_users[id].used ? &s_users[id] : NULL; }
int ajie_user_count(void) { int n = 0; for (int i = 0; i < AJ_USER_MAX; i++) n += s_users[i].used; return n; }
bool ajie_user_ext_ready(void) { return true; }
int ajie_user_create(const char* name) { (void)name; return -1; }
bool ajie_user_rename(int id, const char* name) { (void)id; (void)name; return true; }
bool ajie_user_delete(int id) { (void)id; return true; }
bool ajie_user_switch(int id) { s_cur = id; return true; }
static aj_kid_t s_kid = { 1, 1, 30, "picture\nscience" };
void ajie_kid_get(int id, aj_kid_t* out) { (void)id; *out = s_kid; }
bool ajie_kid_set(int id, const aj_kid_t* c) { (void)id; s_kid = *c; return true; }
bool ajie_kid_set_on(int id, bool on) { s_users[id].kid = on; return true; }
bool ajie_kid_active(void) { return s_users[s_cur].kid; }
bool ajie_kid_book_ok(const aj_book_t* b) { (void)b; return true; }
bool ajie_kid_cat_allowed(const aj_kid_t* k, const char* id) {
    const size_t n = strlen(id);
    for (const char* p = k->cats; *p;) {
        const char* e = strchr(p, '\n');
        const size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == n && !strncmp(p, id, n)) return true;
        if (!e) break;
        p = e + 1;
    }
    return false;
}
void ajie_kid_cat_toggle(aj_kid_t* k, const char* id) { (void)k; (void)id; }

static bool s_boot_pin = true, s_parent_pin = true;
bool ajie_pin_is_set(aj_pin_slot_t s) { return s == AJ_PIN_BOOT ? s_boot_pin : s_parent_pin; }
bool ajie_pin_set(aj_pin_slot_t s, const char* p) { (void)s; (void)p; return true; }
void ajie_pin_clear(aj_pin_slot_t s) { (void)s; }
static int s_fails, s_lock_left;
aj_pin_result_t ajie_pin_check(aj_pin_slot_t s, const char* p) { (void)s; (void)p; s_fails++; return AJ_PIN_WRONG; }
int ajie_pin_lock_left_s(void) { return s_lock_left; }
int ajie_pin_fails(void) { return s_fails; }
bool ajie_pin_new_recovery(char* out) { strcpy(out, "40718253"); return true; }
static bool s_has_rec = true;
bool ajie_pin_has_recovery(void) { return s_has_rec; }
aj_pin_result_t ajie_pin_recover(const char* c) { (void)c; return AJ_PIN_WRONG; }

static const char* const k_cat_id[] = { "picture", "science", "novel", "history" };
static const char* const k_cat_name[] = { "绘本", "科普", "小说", "历史" };
int ajie_shelves_count(void) { return 4; }
bool ajie_shelves_id(int i, char* out, size_t cap) { snprintf(out, cap, "%s", k_cat_id[i]); return true; }
bool ajie_shelves_name(int i, char* out, size_t cap) { snprintf(out, cap, "%s", k_cat_name[i]); return true; }
void ajie_shelves_refresh(void) {}
int ajie_library_scan(void) { return 0; }
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* info) { memset(info, 0, sizeof(*info)); return ESP_OK; }

static char s_toast_buf[96];
void ajie_toast_set(const char* m) { snprintf(s_toast_buf, sizeof(s_toast_buf), "%s", m ? m : ""); }
bool ajie_toast_take(char* out, int n) { if (!s_toast_buf[0]) return false; snprintf(out, (size_t)n, "%s", s_toast_buf); s_toast_buf[0] = 0; return true; }
void ajie_toast_draw(uint8_t* fb, const char* msg) {
    if (!msg || !msg[0]) return;
    EpdRect r = { AJ_MARGIN, AJ_H - 150, AJ_W - 2 * AJ_MARGIN, 84 };
    aj_card_dark(fb, r);
    aj_text_fit_t(fb, r.x + 28, r.y + (r.height - AJ_PX_SMALL) / 2 - 6, r.width - 70, AJ_PX_SMALL, msg, true, 15, 0);
}
// 与 ajie_life.c 相同的方块键盘（那份文件依赖太多，这里抄一份）。/ Same key grid as ajie_life.c (copied; that file pulls in too much).
void aj_keypad(uint8_t* fb, EpdRect a, int cols, int rows, const char* const* labels, uint32_t dark, EpdRect* rects) {
    const int gap = 12, kw = (a.width - (cols - 1) * gap) / cols, kh = (a.height - (rows - 1) * gap) / rows;
    for (int i = 0; i < cols * rows; i++) {
        EpdRect k = { a.x + (i % cols) * (kw + gap), a.y + (i / cols) * (kh + gap), kw, kh };
        rects[i] = labels[i][0] ? k : (EpdRect){ 0 };
        if (!labels[i][0]) continue;
        const bool dk = (dark >> i) & 1u;
        aj_button(fb, k, "", dk);
        const int px = strlen(labels[i]) <= 2 ? 52 : AJ_PX_BODY;
        aj_text_center_t(fb, k.x + (kw - 6) / 2, k.y + (kh - 6) / 2 - px / 2 - 4, px, labels[i], true, dk ? 15 : AJ_T_INK, dk ? 0 : 15);
    }
}
int aj_keypad_hit(const EpdRect* rects, const char* const* labels, int n, int x, int y) {
    for (int i = 0; i < n; i++)
        if (labels[i][0] && rects[i].width && x >= rects[i].x && x < rects[i].x + rects[i].width && y >= rects[i].y &&
            y < rects[i].y + rects[i].height) return i;
    return -1;
}
void ajie_guard_unlocked(void) {}
void ajie_guard_parent_ok(void) {}
bool ajie_guard_parent_window(void) { return true; }
void ajie_guard_after(const app_desc_t* p) { (void)p; }
void ajie_guard_rest_extend(int m) { (void)m; }
bool ajie_guard_rest_due(void) { return true; }
void ajie_guard_eyes_done(void) {}
int ajie_guard_used_min(void) { return 31; }
int ajie_guard_limit_min(void) { return 30; }
static const app_desc_t s_home = { .title = "首页" };
const app_desc_t* app_home_page(void) { return &s_home; }

/* ---- 场景 / Scenes ---- */

static app_ctx_t s_ctx = { .fb = s_fb, .now_ms = 100000 };
static void tap(const app_desc_t* app, int x, int y) {
    ui_gesture_event_t ev = { .type = UI_GESTURE_TAP, .x0 = (uint16_t)x, .y0 = (uint16_t)y, .x = (uint16_t)x, .y = (uint16_t)y };
    s_ctx.request_app = NULL;
    s_ctx.request_return = false;
    app->on_gesture(&s_ctx, &ev);
}
static void shot(const app_desc_t* app, const char* name) { app->render(&s_ctx, s_fb); save(name); }

// 主题样张：页头花饰、分组条、卡片、图标块、首页小时钟。/ Theme sample: header ornament, group bar, cards, tiles, small clock.
static void theme_sample(const char* name) {
    ui_clear_page(s_fb);
    aj_status_bar(s_fb, true);
    aj_header(s_fb, "主题样张", true, NULL);
    ajie_theme_draw_small_clock(s_fb, (EpdRect){ AJ_MARGIN, AJ_BODY_TOP + 10, AJ_W - 2 * AJ_MARGIN, 150 });
    int y = AJ_BODY_TOP + 190;
    y += aj_group_title(s_fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN - 6, "分组标题");
    EpdRect c = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 200 };
    aj_card(s_fb, c);
    aj_corner_marks(s_fb, (EpdRect){ c.x + 14, c.y + 14, c.width - 34, c.height - 34 }, 18, 3);
    aj_text_t(s_fb, c.x + 40, c.y + 70, AJ_PX_BODY, "卡片内容（带角标）", false, AJ_T_INK, 15);
    y += 230;
    static const aj_icon_t ic[4] = { AJ_ICON_LIBRARY, AJ_ICON_WEREAD, AJ_ICON_WIDGETS, AJ_ICON_SETTINGS };
    static const char* const lb[4] = { "书架", "微信读书", "应用", "设置" };
    const int w = (AJ_W - 2 * AJ_MARGIN - 60) / 4;
    for (int i = 0; i < 4; i++) aj_icon_tile(s_fb, (EpdRect){ AJ_MARGIN + i * (w + 20), y, w, 168 }, ic[i], lb[i], false);
    aj_rule_deco(s_fb, AJ_MARGIN, y + 230, AJ_W - 2 * AJ_MARGIN);
    save(name);
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    ajie_prefs_init();

    ajie_pinpad_prepare(AJ_PP_UNLOCK, AJ_PIN_BOOT, AJ_ACT_NONE, NULL);
    app_ajie_pinpad.on_enter(&s_ctx);
    for (int i = 0; i < 3; i++) tap(&app_ajie_pinpad, 120, 680);  // 三个“1” / three 1s
    shot(&app_ajie_pinpad, "01-pin-unlock");
    tap(&app_ajie_pinpad, 120, 680); tap(&app_ajie_pinpad, 560, 1010);  // 4 位后确定 → 错 / confirm, wrong
    shot(&app_ajie_pinpad, "02-pin-wrong");
    s_lock_left = 42;
    shot(&app_ajie_pinpad, "03-pin-locked");
    s_lock_left = 0;
    tap(&app_ajie_pinpad, AJ_W / 2, 1110);  // 忘记密码 / forgot
    for (int i = 0; i < 5; i++) tap(&app_ajie_pinpad, 340, 790);
    shot(&app_ajie_pinpad, "04-pin-recover");
    ajie_pinpad_prepare(AJ_PP_SET, AJ_PIN_PARENT, AJ_ACT_NONE, NULL);
    shot(&app_ajie_pinpad, "05-pin-set-parent");
    // 设两次相同密码，第一次设置时给出恢复码。/ Enter the same passcode twice; the first one shows a recovery code.
    s_has_rec = false;
    for (int r = 0; r < 2; r++) { for (int i = 0; i < 4; i++) tap(&app_ajie_pinpad, 120, 680); tap(&app_ajie_pinpad, 560, 1010); }
    shot(&app_ajie_pinpad, "06-pin-recovery-code");
    shot(&app_ajie_rest, "07-kid-rest");
    app_ajie_eyes.on_enter(&s_ctx);
    s_ctx.now_ms += 7000;
    shot(&app_ajie_eyes, "08-kid-eyes");
    shot(&app_ajie_security, "09-security");
    app_ajie_users.on_enter(&s_ctx);
    shot(&app_ajie_users, "10-users");
    tap(&app_ajie_users, 300, AJ_BODY_TOP + 20 + 156 + 60);  // 选中第二个 / select the second
    shot(&app_ajie_users, "11-users-selected");
    ajie_namekb_for(2);
    shot(&app_ajie_namekb, "12-namekb");
    ajie_kid_page_for(1);
    app_ajie_kid.on_enter(&s_ctx);
    shot(&app_ajie_kid, "13-kid");
    for (int d = 0; d < 3; d++)
        for (int ic = 0; ic < 2; ic++) {
            ajie_prefs_set_deco(d);
            ajie_prefs_set_icon_style(ic);
            char n[48];
            snprintf(n, sizeof(n), "20-theme-deco%d-icon%d", d, ic);
            theme_sample(n);
        }
    return 0;
}
