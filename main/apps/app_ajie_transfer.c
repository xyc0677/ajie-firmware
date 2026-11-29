/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 传书页：进页即开传书服务。已保存 Wi-Fi 时走已有 Wi-Fi，否则开设备热点；上次选的方式记在 NVS。
 * 大卡片放二维码、网址和网络名，下面是接收进度与已收到本数。Wi-Fi 扫描和密码输入在独立的设置页
 * （官方传书页的配网视图），本页只负责传书。
 *
 * AJie transfer page: entering starts the transfer service, on the saved Wi-Fi when there is one and
 * on the device hotspot otherwise; the last chosen mode is kept in NVS. A large card holds the QR
 * code, URL and network name, with upload progress and the received count below. Wi-Fi scanning and
 * password entry live on a separate setup page (the official transfer page's provisioning views).
 *
 * 冻结：设计要求：传书与 Wi-Fi 设置分开；离页停服；停留期间不计空闲自动休眠；不做按下高亮。
 * 卡失效时先停服再清根，二维码只在网络快照变化或用户切换时编码，render 不编码。
 * Frozen: users asked to split transfer from Wi-Fi setup; leaving stops the service; idle auto-sleep
 * does not run while current; no press highlight. Lost media stops the service before clearing the
 * root. QR codes are encoded only on network changes or user switching, never from render.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_session.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "book_progress.h"
#include "book_store.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_log.h"
#include "nvs.h"
#include "read_pico_transfer.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ui_wifi_qr.h"

static const char* TAG = "ajie_transfer";

// 已有 Wi-Fi 等这么久还没拿到地址就算失败。/ STA counts as failed after this long without an address.
#define STA_TIMEOUT_MS 25000
#define POLL_MS 1000

#define SEG_Y (AJ_BODY_TOP + 14)
#define SEG_H 84
#define CARD_Y (SEG_Y + SEG_H + 18)
#define CARD_H 604
#define QR_SIZE 300
#define STATUS_Y (CARD_Y + CARD_H + 14)
#define STATUS_H 184
#define BTN_H 96
#define BTN_Y (AJ_H - BTN_H - 28)

typedef enum { H_NONE = -1, H_SEG_STA, H_SEG_AP, H_QR, H_ERR_A, H_ERR_B, H_WIFI, H_STOP, H_COUNT } hit_id_t;

static book_store_root_t s_root;
static read_pico_transfer_status_t s_st;
static read_pico_transfer_mode_t s_mode;
static bool s_pending, s_started, s_changed, s_failed, s_media_lost;
static bool s_qr_url, s_qr_ok, s_to_setup, s_wifi_saved;
static esp_err_t s_font_err, s_err;
static int64_t s_start_ms, s_poll_ms;
static uint64_t s_free;
static char s_wifi_ssid[33];
static const char* s_note;
static EpdRect s_hit[H_COUNT];

/* ---- NVS：上次的传书方式 / Last transfer mode ---- */

#define TMODE_UNSET 0xFF

static uint8_t tmode_get(void) {
    uint8_t v = TMODE_UNSET;
    nvs_handle_t h;
    if (nvs_open("ajie", NVS_READONLY, &h) != ESP_OK) return v;
    if (nvs_get_u8(h, "tmode", &v) != ESP_OK || v > 1) v = TMODE_UNSET;
    nvs_close(h);
    return v;
}

static void tmode_set(read_pico_transfer_mode_t m) {
    if (tmode_get() == (uint8_t)m) return;
    nvs_handle_t h;
    if (nvs_open("ajie", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "tmode", (uint8_t)m);
    nvs_commit(h);
    nvs_close(h);
}

/* ---- 服务 / Service ---- */

static uint64_t free_bytes(void* arg) { return book_store_free_bytes(arg); }

static void clear_qr(void) {
    ui_wifi_qr_clear();
    s_qr_ok = false;
}

// 已有 Wi-Fi 只给网页码；热点先给连接码，可切换为网页码。
// STA shows the URL code only; AP starts with the join code and can switch to the URL code.
static void prepare_qr(void) {
    clear_qr();
    if (!s_st.network_ready) return;
    s_qr_ok = s_qr_url || s_mode == READ_PICO_TRANSFER_MODE_STA
        ? ui_wifi_qr_prepare_url(s_st.url)
        : ui_wifi_qr_prepare(s_st.ssid, READ_PICO_TRANSFER_PASSWORD);
}

static void reload_saved_wifi(void) {
    s_wifi_ssid[0] = 0;
    s_wifi_saved = false;
    read_pico_transfer_get_saved_wifi(s_wifi_ssid, &s_wifi_saved);
}

// 先等接收任务退出再读最终计数，记下本页期间是否改过文件。
// Join reception before reading the final counts, and remember whether files changed on this page.
static void stop_session(void) {
    clear_qr();
    read_pico_transfer_stop();
    read_pico_transfer_status_t fin = {0};
    read_pico_transfer_get_status(&fin);
    if (s_started && fin.changed_count) s_changed = true;
    s_started = false;
}

static void queue_start(read_pico_transfer_mode_t mode) {
    s_mode = mode;
    s_qr_url = mode == READ_PICO_TRANSFER_MODE_STA;
    clear_qr();
    memset(&s_st, 0, sizeof(s_st));
    s_st.mode = mode;
    s_failed = false;
    s_err = ESP_OK;
    s_note = NULL;
    reload_saved_wifi();
    s_pending = true;
}

static void start_now(app_ctx_t* ctx) {
    s_pending = false;
    // 和官方传书页一样：卡上字库关着才开放字体目录。/ As on the official page: expose the font dir only with SD fonts closed.
    if (s_font_err != ESP_OK) s_font_err = ttf_font_suspend_sd(true);
    esp_err_t err = s_font_err == ESP_OK ? book_store_upload_root(&s_root) : s_font_err;
    if (err == ESP_OK) {
        s_media_lost = false;
        read_pico_transfer_cfg_t cfg = { .mode = s_mode, .root_dir = s_root.path, .is_flash = s_root.is_flash,
            .font_dir = s_root.is_flash ? NULL : "/sdcard/fonts",
            .file_limit = book_store_file_limit(&s_root), .free_bytes_cb = free_bytes, .free_bytes_ctx = &s_root,
            .file_changed_cb = book_progress_forget, .hooks = ajie_web_hooks() };
        err = read_pico_transfer_start(&cfg);
        s_started = err == ESP_OK;
        read_pico_transfer_get_status(&s_st);
        s_free = book_store_free_bytes(&s_root);
    }
    s_st.mode = s_mode;
    s_err = err;
    s_failed = err != ESP_OK;
    s_start_ms = s_poll_ms = ctx->now_ms;
    if (err == ESP_OK) prepare_qr();
    ESP_LOGI(TAG, "start mode=%d root=%s result=%s", (int)s_mode, s_root.path, esp_err_to_name(err));
}

/* ---- 绘制 / Drawing ---- */

static void fmt_bytes(char* out, size_t n, uint64_t b) {
    if (b >= (1ull << 30)) snprintf(out, n, "%.1f GB", b / 1073741824.0);
    else snprintf(out, n, "%.1f MB", b / 1048576.0);
}

// 网址尽量用大字，放不下再缩。/ Keep the URL large, shrinking only when it does not fit.
static void draw_url(uint8_t* fb, int cx, int y, int width, const char* url) {
    int px = AJ_PX_H2;
    while (px > AJ_PX_TINY && aj_text_w(px, url, true) > width) px -= 2;
    aj_text_center_t(fb, cx, y + (AJ_PX_H2 - px) / 2, px, url, true, AJ_T_INK, 15);
}

static void draw_center_fit(uint8_t* fb, int cx, int y, int width, int px, const char* s, bool bold) {
    int w = aj_text_w(px, s, bold);
    if (w <= width) aj_text_center_t(fb, cx, y, px, s, bold, AJ_T_INK, 15);
    else aj_text_fit_t(fb, cx - width / 2, y, width, px, s, bold, AJ_T_INK, 15);
}

static void two_buttons(uint8_t* fb, EpdRect r, const char* a, bool a_primary, const char* b, bool b_primary,
                        hit_id_t ha, hit_id_t hb) {
    const int gap = 20, w = (r.width - gap) / 2;
    s_hit[ha] = (EpdRect){ r.x, r.y, w, r.height };
    s_hit[hb] = (EpdRect){ r.x + w + gap, r.y, r.width - w - gap, r.height };
    aj_button(fb, s_hit[ha], a, a_primary);
    aj_button(fb, s_hit[hb], b, b_primary);
}

static void draw_card_message(uint8_t* fb, EpdRect card, const char* title, const char* line1, const char* line2) {
    const int cx = card.x + card.width / 2;
    aj_icon(fb, cx - 32, card.y + 110, s_mode == READ_PICO_TRANSFER_MODE_STA ? AJ_ICON_WIFI : AJ_ICON_TRANSFER,
            64, AJ_INK, AJ_WHITE);
    aj_text_center_t(fb, cx, card.y + 210, AJ_PX_H2, title, true, AJ_T_INK, 15);
    if (line1) draw_center_fit(fb, cx, card.y + 280, card.width - 60, AJ_PX_BODY, line1, false);
    if (line2) draw_center_fit(fb, cx, card.y + 330, card.width - 60, AJ_PX_SMALL, line2, false);
}

static void draw_card(uint8_t* fb) {
    EpdRect card = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, CARD_H };
    aj_card(fb, card);
    const int sh = aj_style() == 0 ? 6 : 0;
    const int cx = card.x + (card.width - sh) / 2;
    const int inner = card.width - sh - 48;
    const bool sta = s_mode == READ_PICO_TRANSFER_MODE_STA;
    char line[96];
    EpdRect btns = { card.x + 24, card.y + card.height - sh - 24 - 88, inner, 88 };

    if (s_media_lost) {
        draw_card_message(fb, card, "TF 卡已移除", "传书已停止", "重试将改用内置存储");
        s_hit[H_ERR_A] = (EpdRect){ cx - 150, btns.y, 300, btns.height };
        aj_button(fb, s_hit[H_ERR_A], "重试", true);
        return;
    }
    if (s_failed) {
        if (sta && s_err == ESP_OK) {
            snprintf(line, sizeof(line), "Wi-Fi：%s", s_wifi_ssid);
            draw_card_message(fb, card, "连不上 Wi-Fi", line, "检查路由器，或改用设备热点");
            two_buttons(fb, btns, "改用设备热点", true, "重试", false, H_ERR_A, H_ERR_B);
        } else {
            snprintf(line, sizeof(line), "错误：%s", esp_err_to_name(s_err));
            draw_card_message(fb, card, "传书没有启动", line, sta ? "可重试或改用设备热点" : "请重试");
            if (sta) two_buttons(fb, btns, "改用设备热点", true, "重试", false, H_ERR_A, H_ERR_B);
            else {
                s_hit[H_ERR_B] = (EpdRect){ cx - 150, btns.y, 300, btns.height };
                aj_button(fb, s_hit[H_ERR_B], "重试", true);
            }
        }
        return;
    }
    if (!s_st.network_ready) {
        if (sta) {
            snprintf(line, sizeof(line), "%s", s_wifi_ssid);
            draw_card_message(fb, card, "正在连接 Wi-Fi…", line, NULL);
        } else draw_card_message(fb, card, "正在开启热点…", NULL, NULL);
        return;
    }

    // 就绪：二维码、说明、网址、网络名。/ Ready: QR, caption, URL, network name.
    EpdRect qr = { cx - QR_SIZE / 2, card.y + 20, QR_SIZE, QR_SIZE };
    if (s_qr_ok) ui_wifi_qr_draw(fb, qr);
    else aj_text_center_t(fb, cx, qr.y + QR_SIZE / 2 - AJ_PX_SMALL, AJ_PX_SMALL, "二维码生成失败，请手输网址", false,
                          AJ_T_INK, 15);
    const bool url_code = sta || s_qr_url;
    aj_text_center_t(fb, cx, card.y + 336, AJ_PX_SMALL, url_code ? "手机扫码打开传书网页" : "手机扫码连接设备热点", false,
                     AJ_T_INK, 15);
    draw_url(fb, cx, card.y + 382, inner, s_st.url);
    if (sta) snprintf(line, sizeof(line), "Wi-Fi：%s", s_st.wifi_ssid[0] ? s_st.wifi_ssid : s_wifi_ssid);
    else snprintf(line, sizeof(line), "热点：%s · 口令 %s", s_st.ssid, READ_PICO_TRANSFER_PASSWORD);
    draw_center_fit(fb, cx, card.y + 444, inner, AJ_PX_BODY, line, false);
    if (!sta) {
        s_hit[H_QR] = (EpdRect){ cx - 170, card.y + 500, 340, 76 };
        aj_button(fb, s_hit[H_QR], s_qr_url ? "显示热点码" : "显示网页码", false);
    }
}

static EpdRect status_rect(void) { return (EpdRect){ AJ_MARGIN, STATUS_Y, AJ_W - 2 * AJ_MARGIN, STATUS_H }; }

static void draw_status(uint8_t* fb) {
    EpdRect r = status_rect();
    aj_fill(fb, r, AJ_WHITE);
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    const int x = r.x + 26, w = r.width - sh - 52;
    char line[96], a[24], b[24];
    snprintf(line, sizeof(line), "已收到 %u 本", s_st.done_count);
    if (s_st.state == READ_PICO_TRANSFER_UPLOADING && !s_media_lost) {
        aj_text_right_t(fb, x + w, r.y + 26, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
        int rw = aj_text_w(AJ_PX_SMALL, line, false) + 20;
        aj_text_fit_t(fb, x, r.y + 22, w - rw, AJ_PX_BODY, s_st.cur_name[0] ? s_st.cur_name : "正在接收", true, AJ_T_INK, 15);
        int pct = s_st.cur_total ? (int)((uint64_t)s_st.cur_bytes * 100 / s_st.cur_total) : 0;
        aj_progress(fb, (EpdRect){ x, r.y + 80, w, 16 }, pct, AJ_LINE);
        fmt_bytes(a, sizeof(a), s_st.cur_bytes);
        fmt_bytes(b, sizeof(b), s_st.cur_total);
        char prog[64];
        snprintf(prog, sizeof(prog), "%s / %s", a, b);
        aj_text_t(fb, x, r.y + 116, AJ_PX_SMALL, prog, false, AJ_T_INK, 15);
        snprintf(prog, sizeof(prog), "%d%%", pct);
        aj_text_right_t(fb, x + w, r.y + 116, AJ_PX_SMALL, prog, true, AJ_T_INK, 15);
        return;
    }
    const char* state = "已停止";
    if (s_note) state = s_note;
    else if (s_media_lost) state = "存储已移除";
    else if (s_failed) state = "未连接";
    else if (s_pending || !s_st.network_ready) state = "正在准备…";
    else if (s_st.state == READ_PICO_TRANSFER_ERROR) state = "上次上传失败，请重试";
    else if (s_st.state == READ_PICO_TRANSFER_READY) state = "等待上传";
    aj_text_fit_t(fb, x, r.y + 22, w, AJ_PX_BODY, state, true, AJ_T_INK, 15);
    if (s_mode == READ_PICO_TRANSFER_MODE_AP && s_st.network_ready) {
        char c[40];
        snprintf(c, sizeof(c), "%u 台已连接", s_st.sta_count);
        aj_text_right_t(fb, x + w, r.y + 26, AJ_PX_SMALL, c, false, AJ_T_INK, 15);
    }
    aj_text_t(fb, x, r.y + 76, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    if (!s_media_lost && s_root.path[0]) {
        fmt_bytes(a, sizeof(a), s_free);
        snprintf(line, sizeof(line), "%s · 剩余 %s%s · 同名覆盖", s_root.is_flash ? "内置存储" : "TF 卡", a,
                 s_root.is_flash ? " · 单本 ≤ 1 MB" : "");
        aj_text_fit_t(fb, x, r.y + 120, w, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    }
}

static void transfer_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    for (int i = 0; i < H_COUNT; i++) s_hit[i] = (EpdRect){ 0, 0, 0, 0 };
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    // AJie：网页升级固件要输入这个升级码。/ AJie: web firmware updates need this code.
    char code[24] = "";
    if (s_st.network_ready && s_st.ota_code[0]) snprintf(code, sizeof(code), "升级码 %s", s_st.ota_code);
    aj_header(fb, "传书", true, code[0] ? code : NULL);
    two_buttons(fb, (EpdRect){ AJ_MARGIN, SEG_Y, AJ_W - 2 * AJ_MARGIN, SEG_H },
                "已有 Wi-Fi", s_mode == READ_PICO_TRANSFER_MODE_STA, "设备热点", s_mode == READ_PICO_TRANSFER_MODE_AP,
                H_SEG_STA, H_SEG_AP);
    draw_card(fb);
    draw_status(fb);
    two_buttons(fb, (EpdRect){ AJ_MARGIN, BTN_Y, AJ_W - 2 * AJ_MARGIN, BTN_H }, "Wi-Fi 设置", false, "停止", true,
                H_WIFI, H_STOP);
}

/* ---- 生命周期 / Lifecycle ---- */

static void transfer_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    // 先关卡上字库再开放字体替换；主循环的字体重试也暂停。
    // Close the card font before allowing replacement; event-loop font retries pause too.
    s_font_err = ttf_font_suspend_sd(true);
    display_set_bulk_io(true);
    memset(&s_root, 0, sizeof(s_root));
    s_started = s_changed = s_media_lost = false;
    s_free = 0;
    reload_saved_wifi();
    read_pico_transfer_mode_t mode;
    uint8_t saved = tmode_get();
    if (s_to_setup && s_wifi_saved) mode = READ_PICO_TRANSFER_MODE_STA;  // 刚配过网就用它 / Just provisioned: use it
    else if (saved == READ_PICO_TRANSFER_MODE_AP) mode = READ_PICO_TRANSFER_MODE_AP;
    else if (saved == READ_PICO_TRANSFER_MODE_STA) mode = s_wifi_saved ? READ_PICO_TRANSFER_MODE_STA : READ_PICO_TRANSFER_MODE_AP;
    else mode = s_wifi_saved ? READ_PICO_TRANSFER_MODE_STA : READ_PICO_TRANSFER_MODE_AP;
    if (s_to_setup && s_wifi_saved) tmode_set(mode);
    s_to_setup = false;
    queue_start(mode);
}

static void transfer_exit(app_ctx_t* ctx) {
    (void)ctx;
    s_pending = false;
    stop_session();
    ttf_font_suspend_sd(false);
    display_set_bulk_io(false);
    if (s_changed) book_store_notify_changed();
    s_changed = false;
    ui_menu_handle_set_enabled(true);
}

// 先等 HTTP 退出再清旧根，在途请求不会写到另一存储。
// Join HTTP before clearing the old root so in-flight requests never move to other storage.
static void transfer_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    if (s_root.is_flash) return;
    s_pending = false;
    stop_session();
    memset(&s_root, 0, sizeof(s_root));
    memset(&s_st, 0, sizeof(s_st));
    s_st.mode = s_mode;
    s_free = 0;
    s_media_lost = true;
}

static bool status_same(const read_pico_transfer_status_t* a, const read_pico_transfer_status_t* b) {
    return a->state == b->state && a->network_ready == b->network_ready && a->sta_count == b->sta_count &&
           a->done_count == b->done_count && a->changed_count == b->changed_count && a->last_error == b->last_error &&
           !strcmp(a->url, b->url) && !strcmp(a->ssid, b->ssid) && !strcmp(a->wifi_ssid, b->wifi_ssid);
}

static app_redraw_t transfer_tick(app_ctx_t* ctx) {
    if (s_pending) {
        if (ctx->consumed) return APP_REDRAW_NONE;
        start_now(ctx);
        return APP_REDRAW_PAGE;
    }
    if (!s_started || ctx->consumed || ctx->now_ms - s_poll_ms < POLL_MS) return APP_REDRAW_NONE;
    s_poll_ms = ctx->now_ms;
    read_pico_transfer_service_poll();
    read_pico_transfer_status_t next = {0};
    read_pico_transfer_get_status(&next);
    // 已有 Wi-Fi 报错或超时：停服，给出改用热点 / 重试。/ STA error or timeout: stop and offer hotspot / retry.
    if (s_mode == READ_PICO_TRANSFER_MODE_STA && !next.network_ready &&
        (next.state == READ_PICO_TRANSFER_ERROR || next.state == READ_PICO_TRANSFER_STOPPED ||
         ctx->now_ms - s_start_ms > STA_TIMEOUT_MS)) {
        ESP_LOGW(TAG, "sta failed state=%d err=%s", (int)next.state, esp_err_to_name(next.last_error));
        stop_session();
        s_st = next;
        s_failed = true;
        s_err = ESP_OK;
        return APP_REDRAW_PAGE;
    }
    const bool progress = next.cur_bytes != s_st.cur_bytes || next.cur_total != s_st.cur_total ||
                          strcmp(next.cur_name, s_st.cur_name);
    if (status_same(&next, &s_st)) {
        if (!progress) return APP_REDRAW_NONE;
        // 只有进度在动：重画状态卡，局部 GL16。/ Only progress moved: repaint the status card, local GL16.
        s_st = next;
        draw_status(ctx->fb);
        return APP_REDRAW_AREA;
    }
    const bool net_changed = next.network_ready != s_st.network_ready || strcmp(next.url, s_st.url) ||
                             strcmp(next.ssid, s_st.ssid);
    if (next.done_count != s_st.done_count || next.changed_count != s_st.changed_count) s_free = book_store_free_bytes(&s_root);
    s_st = next;
    s_st.mode = s_mode;
    s_note = NULL;
    if (net_changed) prepare_qr();
    return APP_REDRAW_PAGE;
}

static EpdRect transfer_area(app_ctx_t* ctx) { (void)ctx; return status_rect(); }

static bool transfer_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_GL16, status_rect()));
    return true;
}

/* ---- 触摸 / Touch ---- */

// 正在接收时拒绝停服；返回 false 表示要保持现状。/ Refuse to stop during reception; false keeps things as they are.
static bool stop_if_idle(void) {
    if (s_started && !read_pico_transfer_try_stop_if_idle()) {
        s_note = "正在接收，传完再切换";
        return false;
    }
    stop_session();
    return true;
}

static app_redraw_t switch_mode(read_pico_transfer_mode_t mode) {
    if (!stop_if_idle()) return APP_REDRAW_PAGE;
    tmode_set(mode);
    queue_start(mode);
    return APP_REDRAW_PAGE;
}

static app_redraw_t open_setup(app_ctx_t* ctx) {
    if (!stop_if_idle()) return APP_REDRAW_PAGE;
    s_pending = false;
    s_to_setup = true;
    app_transfer_open_wifi_setup();
    ctx->request_app = &app_transfer;
    return APP_REDRAW_NONE;
}

static void go_back(app_ctx_t* ctx) {
    // 没有来源页也先停服，取消尚未执行的启动。/ Stop even without history, cancelling a queued start.
    s_pending = false;
    stop_session();
    ctx->request_return = true;
}

static app_redraw_t transfer_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { go_back(ctx); return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y) || ui_rect_hit(s_hit[H_STOP], x, y)) { go_back(ctx); return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_hit[H_WIFI], x, y)) return open_setup(ctx);
    if (ui_rect_hit(s_hit[H_SEG_STA], x, y)) {
        reload_saved_wifi();
        if (!s_wifi_saved) return open_setup(ctx);
        if (s_mode == READ_PICO_TRANSFER_MODE_STA && !s_failed && !s_media_lost) return APP_REDRAW_NONE;
        return switch_mode(READ_PICO_TRANSFER_MODE_STA);
    }
    if (ui_rect_hit(s_hit[H_SEG_AP], x, y)) {
        if (s_mode == READ_PICO_TRANSFER_MODE_AP && !s_failed && !s_media_lost) return APP_REDRAW_NONE;
        return switch_mode(READ_PICO_TRANSFER_MODE_AP);
    }
    if (ui_rect_hit(s_hit[H_QR], x, y) && s_mode == READ_PICO_TRANSFER_MODE_AP && s_st.network_ready) {
        s_qr_url = !s_qr_url;
        prepare_qr();
        return APP_REDRAW_PAGE;
    }
    // 卡片里的按钮：A = 重试（卡移除）/ 改用热点；B = 重试。
    // Card buttons: A = retry (media lost) / switch to hotspot; B = retry.
    if (ui_rect_hit(s_hit[H_ERR_A], x, y) && (s_failed || s_media_lost))
        return switch_mode(s_media_lost ? s_mode : READ_PICO_TRANSFER_MODE_AP);
    if (ui_rect_hit(s_hit[H_ERR_B], x, y) && s_failed) return switch_mode(s_mode);
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_transfer = {
    .title = "传书 Transfer",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = transfer_enter,
    .on_exit = transfer_exit,
    .on_media_lost = transfer_media_lost,
    .render = transfer_render,
    .present = transfer_present,
    .on_gesture = transfer_gesture,
    .on_tick = transfer_tick,
    .area_hint = transfer_area,
};
