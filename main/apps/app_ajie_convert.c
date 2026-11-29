/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 单位换算与汇率：长度、重量、温度、面积、体积、速度、数据大小离线换算（含市制：里、尺、斤、两、亩），
 * 汇率联网更新。数字键盘写法参照计算器；点单位名弹出单位表；“互换”交换上下单位。
 * 汇率：首选 open.er-api.com（ExchangeRate-API 免费开放接口，无需密钥，每日更新，条款要求在显示汇率处注明
 * 来源，可缓存，不可再分发数据），失败时用 api.frankfurter.dev（开源、无需密钥、可商用、建议缓存）。
 * 最近一次汇率存在 NVS，离线可用。系数取自 NIST SP 811 与《中华人民共和国法定计量单位》的市制换算。
 *
 * AJie units and exchange rates: offline length, weight, temperature, area, volume, speed and data size
 * (including Chinese market units), plus online exchange rates. The number pad follows the calculator;
 * tapping a unit name opens the unit table; "swap" swaps the two units. Rates come first from
 * open.er-api.com (ExchangeRate-API's open endpoint: no key, daily updates; its terms ask for attribution
 * where rates are shown, allow caching and forbid redistribution), falling back to api.frankfurter.dev
 * (open source, no key, commercial use allowed, caching encouraged). The latest rates are cached in NVS
 * for offline use. Factors come from NIST SP 811 and China's statutory market-unit conversions.
 *
 * 冻结：render 只画图并记命中区。/ Frozen: render paints and records hit areas only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "ajie_life.h"
#include "ajie_net.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "app.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

typedef struct { const char* name; double f; } unit_t;

static const unit_t k_len[] = { { "米", 1 }, { "千米", 1000 }, { "厘米", 0.01 }, { "毫米", 0.001 }, { "英寸", 0.0254 },
    { "英尺", 0.3048 }, { "码", 0.9144 }, { "英里", 1609.344 }, { "海里", 1852 }, { "里", 500 }, { "尺", 1.0 / 3 }, { "寸", 1.0 / 30 } };
static const unit_t k_mass[] = { { "千克", 1 }, { "克", 0.001 }, { "毫克", 1e-6 }, { "吨", 1000 }, { "斤", 0.5 }, { "两", 0.05 },
    { "磅", 0.45359237 }, { "盎司", 0.028349523125 }, { "克拉", 0.0002 } };
static const unit_t k_temp[] = { { "摄氏度", 0 }, { "华氏度", 1 }, { "开尔文", 2 } };
static const unit_t k_area[] = { { "平方米", 1 }, { "平方千米", 1e6 }, { "公顷", 1e4 }, { "亩", 10000.0 / 15 }, { "平方厘米", 1e-4 },
    { "平方英尺", 0.09290304 }, { "平方英寸", 0.00064516 }, { "英亩", 4046.8564224 }, { "平方英里", 2589988.110336 } };
static const unit_t k_vol[] = { { "升", 1 }, { "毫升", 0.001 }, { "立方米", 1000 }, { "立方厘米", 0.001 }, { "美制加仑", 3.785411784 },
    { "英制加仑", 4.54609 }, { "美制品脱", 0.473176473 }, { "美制液盎司", 0.0295735295625 }, { "美制杯", 0.2365882365 } };
static const unit_t k_speed[] = { { "米/秒", 1 }, { "千米/时", 1 / 3.6 }, { "英里/时", 0.44704 }, { "节", 1852.0 / 3600 },
    { "英尺/秒", 0.3048 }, { "马赫", 340.3 } };
static const unit_t k_data[] = { { "B", 1 }, { "KB", 1024 }, { "MB", 1048576 }, { "GB", 1073741824.0 }, { "TB", 1099511627776.0 },
    { "bit", 0.125 }, { "Kbit", 125 }, { "Mbit", 125000 }, { "Gbit", 125000000 } };
// 汇率：f 为下标，数值来自缓存（每 1 人民币可换多少）。/ Rates: f is an index into the cache (units per 1 CNY).
static const char* const k_ccy[] = { "CNY", "USD", "EUR", "JPY", "HKD", "GBP", "KRW", "TWD", "AUD", "CAD", "SGD", "CHF",
    "THB", "MYR", "MOP", "NZD" };
static const unit_t k_fx[] = { { "人民币", 0 }, { "美元", 1 }, { "欧元", 2 }, { "日元", 3 }, { "港币", 4 }, { "英镑", 5 },
    { "韩元", 6 }, { "新台币", 7 }, { "澳元", 8 }, { "加元", 9 }, { "新加坡元", 10 }, { "瑞士法郎", 11 }, { "泰铢", 12 },
    { "林吉特", 13 }, { "澳门元", 14 }, { "新西兰元", 15 } };
#define FX_N ((int)(sizeof(k_ccy) / sizeof(k_ccy[0])))

typedef struct { const char* name; const unit_t* u; int n; } cat_t;
#define CAT(name, arr) { name, arr, (int)(sizeof(arr) / sizeof(arr[0])) }
static const cat_t k_cats[] = { CAT("长度", k_len), CAT("重量", k_mass), CAT("温度", k_temp), CAT("面积", k_area),
                                CAT("体积", k_vol), CAT("速度", k_speed), CAT("数据", k_data), CAT("汇率", k_fx) };
#define CATS 8
#define C_TEMP 2
#define C_FX 7

typedef struct { uint32_t ver, updated; float r[FX_N]; } fx_blob_t;

static int s_cat, s_from[CATS] = { 0, 0, 0, 0, 0, 0, 2, 1 }, s_to[CATS] = { 1, 4, 1, 3, 4, 1, 3, 0 };
static char s_in[24] = "1";
static int s_pick;  // 0 无，1 选上面单位，2 选下面 / 0 none, 1 picking "from", 2 picking "to"
static EpdRect s_tabs[CATS], s_ufrom, s_uto, s_upd, s_keys[16], s_units[16];
static fx_blob_t s_fx;
static bool s_fx_loaded;
typedef enum { FX_IDLE = 0, FX_CONNECT, FX_FETCH, FX_OK, FX_FAIL, FX_NOWIFI } fx_state_t;
static volatile fx_state_t s_fx_st;
static volatile bool s_fx_busy;
static const char* const k_keys[16] = { "7", "8", "9", "退格", "4", "5", "6", "清零", "1", "2", "3", "±", "0", "00", ".", "互换" };

static void fx_load(void) {
    if (s_fx_loaded) return;
    s_fx_loaded = true;
    size_t n = sizeof(s_fx);
    if (!aj_life_nvs_get("fx", &s_fx, &n) || n != sizeof(s_fx) || s_fx.ver != 1) memset(&s_fx, 0, sizeof(s_fx));
}

static bool fx_valid(void) { return s_fx.updated && s_fx.r[0] > 0; }

// 统一换到基准单位再换出去；温度单独算。/ Convert through the base unit; temperature is special.
static bool convert(double v, double* out) {
    const cat_t* c = &k_cats[s_cat];
    const unit_t* a = &c->u[s_from[s_cat]], *b = &c->u[s_to[s_cat]];
    if (s_cat == C_TEMP) {
        double k = a->f == 0 ? v + 273.15 : a->f == 1 ? (v - 32) * 5 / 9 + 273.15 : v;
        *out = b->f == 0 ? k - 273.15 : b->f == 1 ? (k - 273.15) * 9 / 5 + 32 : k;
        return true;
    }
    if (s_cat == C_FX) {
        const double ra = s_fx.r[(int)a->f], rb = s_fx.r[(int)b->f];
        if (!fx_valid() || !(ra > 0) || !(rb > 0)) return false;
        *out = v / ra * rb;
        return true;
    }
    *out = v * a->f / b->f;
    return true;
}

// 至多 10 位有效数字，太大太小用科学计数。/ Up to 10 significant digits; scientific when huge or tiny.
static void fmt_num(double v, char* out, size_t cap) { snprintf(out, cap, "%.10g", v); }

static void unit_card(uint8_t* fb, EpdRect r, const char* unit, const char* value, bool big, EpdRect* hit) {
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    *hit = (EpdRect){ r.x + 16, r.y + (r.height - sh - 72) / 2, 220, 72 };
    aj_button(fb, *hit, unit, false);
    int px = big ? 72 : 60;
    while (px > 28 && aj_text_w(px, value, true) > r.width - sh - 280) px -= 4;
    aj_text_right_t(fb, r.x + r.width - sh - 24, r.y + (r.height - sh - px) / 2 - 4, px, value, true, AJ_T_INK, 15);
}

static void conv_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    fx_load();
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "单位换算", true, NULL);
    const int tw = (AJ_W - 2 * AJ_MARGIN - 3 * 12) / 4;
    for (int i = 0; i < CATS; i++) {
        s_tabs[i] = (EpdRect){ AJ_MARGIN + (i % 4) * (tw + 12), AJ_BODY_TOP + 6 + (i / 4) * 76, tw, 64 };
        aj_button(fb, s_tabs[i], k_cats[i].name, i == s_cat);
    }
    const cat_t* c = &k_cats[s_cat];
    const int y0 = AJ_BODY_TOP + 6 + 2 * 76 + 10;
    char out[40];
    double r;
    if (!convert(strtod(s_in, NULL), &r)) snprintf(out, sizeof(out), "—");
    else fmt_num(r, out, sizeof(out));
    unit_card(fb, (EpdRect){ AJ_MARGIN, y0, AJ_W - 2 * AJ_MARGIN, 136 }, c->u[s_from[s_cat]].name, s_in[0] ? s_in : "0", true, &s_ufrom);
    unit_card(fb, (EpdRect){ AJ_MARGIN, y0 + 150, AJ_W - 2 * AJ_MARGIN, 136 }, c->u[s_to[s_cat]].name, out, false, &s_uto);
    // 信息行：汇率来源与更新时间，或换算式。/ Info line: rate source and age, or the formula.
    const int iy = y0 + 300;
    s_upd = (EpdRect){ 0 };
    if (s_cat == C_FX) {
        char t[64];
        const char* st = s_fx_st == FX_CONNECT ? "正在连接 Wi-Fi…" : s_fx_st == FX_FETCH ? "正在更新汇率…" :
                         s_fx_st == FX_FAIL ? "更新失败" : s_fx_st == FX_NOWIFI ? "先在「传书」里连接 Wi-Fi" : NULL;
        if (st) snprintf(t, sizeof(t), "%s", st);
        else if (fx_valid()) {
            struct timeval tv;
            gettimeofday(&tv, NULL);
            const long ago = (long)tv.tv_sec - (long)s_fx.updated;
            if (tv.tv_sec > 1700000000 && ago >= 0 && ago < 86400) snprintf(t, sizeof(t), "%ld 小时前更新", ago / 3600);
            else if (tv.tv_sec > 1700000000 && ago >= 0) snprintf(t, sizeof(t), "%ld 天前更新", ago / 86400);
            else snprintf(t, sizeof(t), "已缓存");
        } else snprintf(t, sizeof(t), "还没有汇率");
        aj_text_t(fb, AJ_MARGIN, iy, AJ_PX_TINY, t, true, AJ_T_INK, 15);
        aj_text_t(fb, AJ_MARGIN, iy + 34, AJ_PX_TINY - 4, "汇率来源 exchangerate-api.com", false, AJ_T_INK, 15);
        s_upd = (EpdRect){ AJ_W - AJ_MARGIN - 180, iy - 4, 180, 64 };
        aj_button(fb, s_upd, "更新汇率", s_fx_st != FX_CONNECT && s_fx_st != FX_FETCH);
    } else if (s_cat != C_TEMP) {
        char t[80], f[32];
        double one;
        one = c->u[s_from[s_cat]].f / c->u[s_to[s_cat]].f;
        fmt_num(one, f, sizeof(f));
        snprintf(t, sizeof(t), "1 %s = %s %s", c->u[s_from[s_cat]].name, f, c->u[s_to[s_cat]].name);
        aj_text_t(fb, AJ_MARGIN, iy + 14, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
    }
    const int ky = iy + 76;
    const EpdRect pad = { AJ_MARGIN, ky, AJ_W - 2 * AJ_MARGIN, AJ_H - 24 - ky };
    if (s_pick) {
        // 单位表替代键盘。/ The unit table replaces the keypad.
        aj_group_title(fb, AJ_MARGIN, ky - 4, AJ_W - 2 * AJ_MARGIN, s_pick == 1 ? "选择上面的单位" : "选择下面的单位");
        const int cw = (pad.width - 2 * 12) / 3, cur = s_pick == 1 ? s_from[s_cat] : s_to[s_cat];
        for (int i = 0; i < 16; i++) s_units[i] = (EpdRect){ 0 };
        for (int i = 0; i < c->n && i < 16; i++) {
            s_units[i] = (EpdRect){ pad.x + (i % 3) * (cw + 12), ky + 56 + (i / 3) * 76, cw, 64 };
            aj_button(fb, s_units[i], c->u[i].name, i == cur);
        }
        return;
    }
    aj_keypad(fb, pad, 4, 4, k_keys, 0, s_keys);
}

/* ---- 汇率更新 / Rate update ---- */

static bool parse_rates(const char* body, fx_blob_t* out) {
    cJSON* root = cJSON_Parse(body);
    if (!root) return false;
    cJSON* rates = cJSON_GetObjectItem(root, "rates");
    bool ok = cJSON_IsObject(rates);
    for (int i = 0; ok && i < FX_N; i++) {
        cJSON* v = cJSON_GetObjectItem(rates, k_ccy[i]);
        out->r[i] = i == 0 ? 1.0f : cJSON_IsNumber(v) ? (float)v->valuedouble : 0.0f;
    }
    cJSON_Delete(root);
    return ok && out->r[1] > 0;
}

static void fx_task(void* arg) {
    (void)arg;
    static const char* const urls[] = { "https://open.er-api.com/v6/latest/CNY", "https://api.frankfurter.dev/v1/latest?base=CNY" };
    fx_blob_t b = { .ver = 1 };
    bool ok = false;
    for (int i = 0; i < 2 && !ok; i++) {
        char* body = NULL;
        size_t len = 0;
        if (ajie_https_get(urls[i], &body, &len, 32 * 1024) == ESP_OK && body) ok = parse_rates(body, &b);
        free(body);
    }
    if (ok) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        b.updated = tv.tv_sec > 1700000000 ? (uint32_t)tv.tv_sec : 1;
        // 后备接口不含的币种沿用旧值。/ Keep old values for currencies the fallback lacks.
        for (int i = 0; i < FX_N; i++) if (!(b.r[i] > 0) && s_fx.r[i] > 0) b.r[i] = s_fx.r[i];
        s_fx = b;
        aj_life_nvs_set("fx", &s_fx, sizeof(s_fx));
    }
    s_fx_st = ok ? FX_OK : FX_FAIL;
    s_fx_busy = false;
    vTaskDelete(NULL);
}

static void fx_start(void) {
    const aj_net_state_t n = ajie_session_begin();
    s_fx_st = n == AJ_NET_NO_WIFI ? FX_NOWIFI : n == AJ_NET_FAILED ? FX_FAIL : FX_CONNECT;
}

static app_redraw_t conv_tick(app_ctx_t* ctx) {
    (void)ctx;
    if (s_fx_st == FX_CONNECT) {
        const aj_net_state_t n = ajie_session_poll();
        if (n == AJ_NET_FAILED) { s_fx_st = FX_FAIL; ajie_session_end(); return APP_REDRAW_PAGE; }
        if (n != AJ_NET_READY) return APP_REDRAW_NONE;
        s_fx_busy = true;
        s_fx_st = FX_FETCH;
        if (xTaskCreate(fx_task, "ajie_fx", 8192, NULL, 3, NULL) != pdPASS) { s_fx_busy = false; s_fx_st = FX_FAIL; }
        return APP_REDRAW_PAGE;
    }
    if ((s_fx_st == FX_OK || s_fx_st == FX_FAIL) && !s_fx_busy && ajie_session_poll() != AJ_NET_OFF) {
        ajie_session_end();
        if (s_fx_st == FX_OK) s_fx_st = FX_IDLE;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static void conv_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_pick = 0;
    if (s_fx_st != FX_CONNECT && s_fx_st != FX_FETCH) s_fx_st = FX_IDLE;
    fx_load();
}

static void conv_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    for (int i = 0; i < 250 && s_fx_busy; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_fx_st == FX_CONNECT || s_fx_st == FX_FETCH || s_fx_st == FX_OK || s_fx_st == FX_FAIL) ajie_session_end();
    s_fx_st = FX_IDLE;
}

static app_redraw_t conv_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) {
        if (s_pick) { s_pick = 0; return APP_REDRAW_PAGE; }
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    for (int i = 0; i < CATS; i++) if (ui_rect_hit(s_tabs[i], x, y)) { s_cat = i; s_pick = 0; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_ufrom, x, y)) { s_pick = s_pick == 1 ? 0 : 1; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_uto, x, y)) { s_pick = s_pick == 2 ? 0 : 2; return APP_REDRAW_PAGE; }
    if (s_upd.width && ui_rect_hit(s_upd, x, y)) {
        if (s_fx_st != FX_CONNECT && s_fx_st != FX_FETCH) fx_start();
        return APP_REDRAW_PAGE;
    }
    if (s_pick) {
        for (int i = 0; i < k_cats[s_cat].n && i < 16; i++)
            if (ui_rect_hit(s_units[i], x, y)) {
                if (s_pick == 1) s_from[s_cat] = i;
                else s_to[s_cat] = i;
                s_pick = 0;
                return APP_REDRAW_PAGE;
            }
        return APP_REDRAW_NONE;
    }
    const int k = aj_keypad_hit(s_keys, k_keys, 16, x, y);
    if (k < 0) return APP_REDRAW_NONE;
    const char* key = k_keys[k];
    if (!strcmp(key, "互换")) {
        const int t = s_from[s_cat];
        s_from[s_cat] = s_to[s_cat];
        s_to[s_cat] = t;
    } else if (!strcmp(key, "±")) {
        if (s_in[0] == '-') memmove(s_in, s_in + 1, strlen(s_in));
        else if (s_in[0] && strcmp(s_in, "0") && strlen(s_in) + 2 < sizeof(s_in)) { memmove(s_in + 1, s_in, strlen(s_in) + 1); s_in[0] = '-'; }
    } else {
        // 负号单独处理，其余交给通用编辑。/ Keep the sign aside and edit the digits.
        const bool neg = s_in[0] == '-';
        char digits[24];
        snprintf(digits, sizeof(digits), "%s", neg ? s_in + 1 : s_in);
        if (!strcmp(key, "00")) { aj_num_edit(digits, sizeof(digits), "0", 12, 8); aj_num_edit(digits, sizeof(digits), "0", 12, 8); }
        else aj_num_edit(digits, sizeof(digits), key, 12, 8);
        snprintf(s_in, sizeof(s_in), "%s%.22s", neg && digits[0] ? "-" : "", digits);
    }
    return APP_REDRAW_PAGE;
}

const app_desc_t app_ajie_convert = {
    .title = "单位换算 Converter",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = false,
    .on_enter = conv_enter,
    .on_exit = conv_exit,
    .render = conv_render,
    .on_gesture = conv_gesture,
    .on_tick = conv_tick,
};
