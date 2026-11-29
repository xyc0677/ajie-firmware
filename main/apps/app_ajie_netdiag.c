/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 网络诊断：连上已存的 Wi-Fi 后逐项检测——Wi-Fi 信号与地址、对时服务器、天气接口、
 * 微信读书、字体下载线路（jsDelivr / GitHub）、KOReader 同步服务器，以及传书网页里配好的
 * OPDS / WebDAV 地址。每项先解析域名再发 HTTPS 请求，显示耗时，失败时说明卡在哪一步。
 *
 * AJie network diagnostics: after joining the saved Wi-Fi, check in turn the Wi-Fi signal and
 * address, the time server, the weather API, WeRead, the font mirrors (jsDelivr / GitHub), the
 * KOReader sync server and any OPDS / WebDAV address set on the web page. Each target is resolved
 * first, then requested over HTTPS; the page shows the time taken or the step that failed.
 *
 * 冻结：网络都在工作任务里做，主循环只读结果画图；离页时等工作任务退出再断网。
 * Frozen: All network work runs in the worker; the main loop only reads results. On exit the
 * worker is joined before the network goes down.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_httpx.h"
#include "ajie_session.h"
#include "ajie_sync_cfg.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define MAX_CHECKS 11
#define ROW_Y 330
#define ROW_H 68

typedef enum { C_WAIT = 0, C_RUN, C_OK, C_FAIL, C_SKIP } cstate_t;
typedef enum { K_WIFI, K_DNS, K_HTTP } ckind_t;

typedef struct {
    const char* label;
    ckind_t kind;
    char url[AJ_SYNC_URL_MAX + 1];
    char host[64];
    volatile cstate_t state;
    int ms;
    char detail[48];
} check_t;

static check_t* s_c;  // PSRAM 里的检测表 / Check table in PSRAM
static int s_n;
static aj_net_state_t s_net;
static TaskHandle_t s_task;
static volatile bool s_cancel;
static volatile int s_gen;
static int s_drawn_gen = -1;
static bool s_done;
static EpdRect s_btn;

static void add(const char* label, ckind_t kind, const char* url) {
    if (s_n >= MAX_CHECKS) return;
    check_t* c = &s_c[s_n++];
    memset(c, 0, sizeof(*c));
    c->label = label;
    c->kind = kind;
    snprintf(c->url, sizeof(c->url), "%s", url ? url : "");
    if (kind == K_DNS) snprintf(c->host, sizeof(c->host), "%.63s", c->url);
    else if (kind == K_HTTP) ajx_host(c->url, c->host, sizeof(c->host));
}

static void build_list(void) {
    s_n = 0;
    add("Wi-Fi", K_WIFI, NULL);
    add("对时服务器", K_DNS, "pool.ntp.org");
    add("天气", K_HTTP, "https://api.open-meteo.com/v1/forecast?latitude=0&longitude=0&current=temperature_2m");
    add("天气城市查询", K_HTTP, "https://geocoding-api.open-meteo.com/v1/search?name=London&count=1");
    add("微信读书", K_HTTP, "https://weread.qq.com/");
    add("字体线路 jsDelivr", K_HTTP, "https://cdn.jsdelivr.net/npm/@fontpkg/smiley-sans@2.0.4/package.json");
    add("字体线路 GitHub", K_HTTP, "https://github.com/");
    aj_src_cfg_t cfg;
    char url[AJ_SYNC_URL_MAX + 16];
    bool ko = ajie_sync_cfg_get(AJ_SRC_KOSYNC, &cfg);
    snprintf(url, sizeof(url), "%s/healthcheck", ko && cfg.url[0] ? cfg.url : AJ_KOSYNC_DEFAULT_URL);
    add("KOReader 同步", K_HTTP, url);
    if (ajie_sync_cfg_get(AJ_SRC_OPDS1, &cfg) && cfg.url[0]) add("OPDS 书库 1", K_HTTP, cfg.url);
    if (ajie_sync_cfg_get(AJ_SRC_OPDS2, &cfg) && cfg.url[0]) add("OPDS 书库 2", K_HTTP, cfg.url);
    if (ajie_sync_cfg_get(AJ_SRC_DAV, &cfg) && cfg.url[0]) add("WebDAV", K_HTTP, cfg.url);
    memset(&cfg, 0, sizeof(cfg));
}

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static bool resolve(const char* host, char* why, size_t n) {
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo* res = NULL;
    int rc = getaddrinfo(host, NULL, &hints, &res);
    if (rc || !res) { snprintf(why, n, "域名解析失败"); return false; }
    freeaddrinfo(res);
    return true;
}

static void run_one(check_t* c) {
    const int64_t t0 = now_ms();
    if (c->kind == K_WIFI) {
        wifi_ap_record_t ap = {0};
        esp_netif_ip_info_t ip = {0};
        esp_netif_t* nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) { snprintf(c->detail, sizeof(c->detail), "没连上"); c->state = C_FAIL; return; }
        if (nif) esp_netif_get_ip_info(nif, &ip);
        snprintf(c->host, sizeof(c->host), "%.32s", (const char*)ap.ssid);
        snprintf(c->detail, sizeof(c->detail), "%d dBm · " IPSTR, ap.rssi, IP2STR(&ip.ip));
        c->ms = -1;
        c->state = C_OK;
        return;
    }
    if (!resolve(c->host, c->detail, sizeof(c->detail))) { c->state = C_FAIL; return; }
    if (c->kind == K_DNS) {
        c->ms = (int)(now_ms() - t0);
        snprintf(c->detail, sizeof(c->detail), "解析正常");
        c->state = C_OK;
        return;
    }
    ajx_req_t q = { .method = "GET", .url = c->url, .max = 2048, .cancel = &s_cancel, .timeout_ms = 10000 };
    ajx_resp_t r = {0};
    esp_err_t err = ajx_request(&q, &r);
    ajx_resp_free(&r);
    c->ms = (int)(now_ms() - t0);
    // 正文超过上限也说明已经连通。/ A body over the limit still means the server answered.
    if (err == ESP_OK || err == ESP_ERR_INVALID_SIZE) {
        if (err == ESP_OK && r.status >= 500) snprintf(c->detail, sizeof(c->detail), "服务器出错 %d", r.status);
        else if (err == ESP_OK && r.status) snprintf(c->detail, sizeof(c->detail), "连通 · HTTP %d", r.status);
        else snprintf(c->detail, sizeof(c->detail), "连通");
        c->state = err == ESP_OK && r.status >= 500 ? C_FAIL : C_OK;
        return;
    }
    if (err == ESP_ERR_TIMEOUT || err == ESP_ERR_HTTP_EAGAIN) snprintf(c->detail, sizeof(c->detail), "超时");
    else if (err == ESP_ERR_HTTP_CONNECT) snprintf(c->detail, sizeof(c->detail), "连接或加密握手失败");
    else if (err == ESP_ERR_NO_MEM) snprintf(c->detail, sizeof(c->detail), "内存不足");
    else snprintf(c->detail, sizeof(c->detail), "失败：%.32s", esp_err_to_name(err));
    c->state = C_FAIL;
}

static void worker(void* arg) {
    (void)arg;
    for (int i = 0; i < s_n && !s_cancel; i++) {
        s_c[i].state = C_RUN;
        s_gen++;
        run_one(&s_c[i]);
        s_gen++;
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static void start_worker(void) {
    if (s_task) return;
    s_cancel = false;
    for (int i = 0; i < s_n; i++) { s_c[i].state = C_WAIT; s_c[i].detail[0] = 0; s_c[i].ms = 0; }
    if (xTaskCreate(worker, "aj_diag", 8192, NULL, 4, &s_task) != pdPASS) {
        s_task = NULL;
        for (int i = 0; i < s_n; i++) { s_c[i].state = C_FAIL; snprintf(s_c[i].detail, sizeof(s_c[i].detail), "内存不足"); }
    }
    s_gen++;
}

/* ---- 画面 / Drawing ---- */

static void summary(uint8_t* fb, EpdRect r) {
    int ok = 0, fail = 0, run = 0;
    for (int i = 0; i < s_n; i++) {
        if (s_c[i].state == C_OK) ok++;
        else if (s_c[i].state == C_FAIL) fail++;
        else run++;
    }
    const char* big;
    char sub[64] = "";
    switch (s_net) {
        case AJ_NET_NO_WIFI: big = "还没有连过 Wi-Fi"; snprintf(sub, sizeof(sub), "先在「设置 → Wi-Fi」里选择网络"); break;
        case AJ_NET_FAILED: big = "Wi-Fi 连不上"; snprintf(sub, sizeof(sub), "检查路由器或重新输入密码"); break;
        case AJ_NET_CONNECTING: big = "正在连接 Wi-Fi"; break;
        default:
            if (run) { big = "正在检测"; snprintf(sub, sizeof(sub), "%d / %d", ok + fail, s_n); }
            else if (!fail) { big = "全部正常"; snprintf(sub, sizeof(sub), "%d 项都能连上", s_n); }
            else { big = "有连不上的项"; snprintf(sub, sizeof(sub), "%d 项正常 · %d 项失败", ok, fail); }
    }
    const bool bad = s_net == AJ_NET_NO_WIFI || s_net == AJ_NET_FAILED || (s_done && fail);
    if (bad) aj_card_dark(fb, r);
    else aj_card(fb, r);
    const int b = bad ? 0 : 15, t = bad ? 15 : AJ_T_INK;
    aj_text_t(fb, r.x + 28, r.y + 22, AJ_PX_H2, big, true, t, b);
    if (sub[0]) aj_text_t(fb, r.x + 28, r.y + 22 + AJ_PX_H2 + 14, AJ_PX_SMALL, sub, false, t, b);
    if (!bad) aj_squares(fb, r.x + r.width - 30, r.y + 34, 3, 10, AJ_INK);
}

static void row(uint8_t* fb, int y, const check_t* c) {
    const int x = AJ_MARGIN;
    aj_text_t(fb, x, y + 6, AJ_PX_SMALL, c->label, true, AJ_T_INK, 15);
    aj_text_fit_t(fb, x, y + 6 + AJ_PX_SMALL + 6, 330, AJ_PX_TINY - 2, c->host, false, AJ_T_INK, 15);
    const int xr = AJ_W - AJ_MARGIN;
    char right[24] = "";
    switch (c->state) {
        case C_WAIT: snprintf(right, sizeof(right), "等待"); break;
        case C_RUN: snprintf(right, sizeof(right), "检测中…"); break;
        case C_OK:
            if (c->ms >= 0) snprintf(right, sizeof(right), "%d ms", c->ms);
            else snprintf(right, sizeof(right), "已连接");
            break;
        case C_FAIL: snprintf(right, sizeof(right), "失败"); break;
        default: break;
    }
    // 结果签：成功白底黑框，失败黑底白字。/ Result tag: framed for success, solid for failure.
    const int tw = aj_text_w(AJ_PX_TINY, right, true) + 24;
    EpdRect tag = { xr - tw, y + 6, tw, 36 };
    if (c->state == C_FAIL) aj_fill(fb, tag, AJ_INK);
    else if (c->state == C_OK) aj_round_stroke(fb, tag, 0, 2, AJ_INK);
    aj_text_center_t(fb, tag.x + tw / 2, tag.y + 4, AJ_PX_TINY, right, true, c->state == C_FAIL ? 15 : AJ_T_INK,
                     c->state == C_FAIL ? 0 : 15);
    if (c->detail[0]) aj_text_right_t(fb, xr, y + 6 + AJ_PX_SMALL + 6, AJ_PX_TINY - 2, c->detail, false, AJ_T_INK, 15);
    aj_hline(fb, x, y + ROW_H - 2, AJ_W - 2 * AJ_MARGIN, AJ_LINE);
}

static void diag_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "网络诊断", true, NULL);
    s_drawn_gen = s_gen;
    summary(fb, (EpdRect){ AJ_MARGIN, AJ_BODY_TOP + 20, AJ_W - 2 * AJ_MARGIN, 128 });
    if (!s_c) return;
    for (int i = 0; i < s_n; i++) row(fb, ROW_Y + i * ROW_H, &s_c[i]);
    s_btn = (EpdRect){ AJ_MARGIN, AJ_H - 40 - 88, AJ_W - 2 * AJ_MARGIN, 88 };
    const bool can = s_net == AJ_NET_READY && !s_task;
    aj_button(fb, s_btn, s_net == AJ_NET_NO_WIFI ? "去连接 Wi-Fi" : can ? "重新检测" : "检测中…", can || s_net == AJ_NET_NO_WIFI);
}

static void diag_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_c) s_c = heap_caps_calloc(MAX_CHECKS, sizeof(check_t), MALLOC_CAP_SPIRAM);
    if (s_c) build_list();
    s_done = false;
    s_net = s_c ? ajie_session_begin() : AJ_NET_FAILED;
    s_gen++;
}

static void diag_exit(app_ctx_t* ctx) {
    (void)ctx;
    s_cancel = true;
    for (int i = 0; i < 150 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (!s_task) {
        ajie_session_end();
        free(s_c);
        s_c = NULL;
    }
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t diag_tick(app_ctx_t* ctx) {
    (void)ctx;
    if (s_net == AJ_NET_CONNECTING) {
        s_net = ajie_session_poll();
        if (s_net == AJ_NET_READY) start_worker();
        if (s_net != AJ_NET_CONNECTING) s_gen++;
    }
    if (s_net == AJ_NET_READY && !s_task && s_c && !s_done) {
        bool all = true;
        for (int i = 0; i < s_n; i++) if (s_c[i].state == C_WAIT || s_c[i].state == C_RUN) all = false;
        if (all) { s_done = true; s_gen++; }
    }
    if (s_gen == s_drawn_gen) return APP_REDRAW_NONE;
    return APP_REDRAW_PAGE;
}

static app_redraw_t diag_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_btn, ev->x0, ev->y0)) {
        if (s_net == AJ_NET_NO_WIFI) {
            app_transfer_open_wifi_setup();
            ctx->request_app = &app_transfer;
            return APP_REDRAW_NONE;
        }
        if (s_net == AJ_NET_FAILED) { ajie_session_end(); s_net = ajie_session_begin(); s_gen++; return APP_REDRAW_PAGE; }
        if (s_net == AJ_NET_READY && !s_task) { s_done = false; start_worker(); return APP_REDRAW_PAGE; }
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_netdiag = {
    .title = "网络诊断 Network",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = diag_enter,
    .on_exit = diag_exit,
    .render = diag_render,
    .on_gesture = diag_gesture,
    .on_tick = diag_tick,
};
