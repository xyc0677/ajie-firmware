/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 资源缺失提示页。内置字体在 assets 分区里，分区缺失或损坏（比如只用网页升了程序）时 TTF 引擎无字可用，
 * 这里用编进程序的 ASCII 点阵（main/font/rescue_font.h，约 12 KB）画英文+拼音说明，并开传书网页：
 * 存过 Wi-Fi 就连上并显示网址，否则开热点。用户在网页“设备 → 固件升级”上传 ajie-assets.bin 后传书组件自己重启。
 * 这一版程序能自我修复，所以进来就确认 OTA 有效，免得重启后被回滚到旧程序。
 *
 * Assets-missing page. The built-in font lives in the assets partition; when that partition is missing or broken
 * (for example after a web update of the app alone) the TTF engine has no font, so this page draws English +
 * pinyin instructions with the ASCII bitmap font compiled into the app (main/font/rescue_font.h, about 12 KB)
 * and starts the transfer web page: it joins the saved Wi-Fi and shows the URL, or opens the hotspot. After
 * ajie-assets.bin is uploaded under "Device > Firmware update" the transfer component restarts by itself.
 * This app can repair itself from here, so it confirms the OTA right away to avoid a rollback on that restart.
 */
#include "ajie_assets_rescue.h"

#include <stdio.h>
#include <string.h>

#include "ajie_assets.h"
#include "book_store.h"
#include "display.h"
#include "epdiy.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_transfer.h"
#include "rescue_font.h"

static const char* TAG = "ajie_rescue";

#define RS_MARGIN 28
#define RS_LINE 36
// 已有 Wi-Fi 连不上就改开热点。/ Fall back to the hotspot when the saved Wi-Fi does not connect.
#define RS_STA_TIMEOUT_MS 30000

/* ---- 点阵文字 / Bitmap text ---- */

static int glyph_index(char c) {
    const unsigned char u = (unsigned char)c;
    return u >= RESCUE_FONT_FIRST && u <= RESCUE_FONT_LAST ? u - RESCUE_FONT_FIRST : '?' - RESCUE_FONT_FIRST;
}

static int text_w(const char* s, int scale) {
    int w = 0;
    for (; *s; s++) w += k_rescue_font_adv[glyph_index(*s)] * scale;
    return w;
}

static void draw_glyph(uint8_t* fb, int x, int y, char c, int scale) {
    const uint8_t* bits = k_rescue_font_bits[glyph_index(c)];
    x += k_rescue_font_xoff[glyph_index(c)] * scale;
    for (int row = 0; row < RESCUE_FONT_H; row++) {
        for (int col = 0; col < RESCUE_FONT_W; col++) {
            if (!(bits[row * RESCUE_FONT_ROW_BYTES + col / 8] & (0x80 >> (col % 8)))) continue;
            if (scale == 1) epd_draw_pixel(x + col, y + row, 0x00, fb);
            else epd_fill_rect((EpdRect){ .x = x + col * scale, .y = y + row * scale, .width = scale, .height = scale },
                               0x00, fb);
        }
    }
}

static void draw_text(uint8_t* fb, int x, int y, const char* s, int scale) {
    for (; *s; s++) {
        draw_glyph(fb, x, y, *s, scale);
        x += k_rescue_font_adv[glyph_index(*s)] * scale;
    }
}

// 按空格折行，返回下一行的 y。/ Wrap at spaces; returns the y of the next line.
static int draw_wrapped(uint8_t* fb, int y, const char* s, int scale) {
    const int width = epd_rotated_display_width() - 2 * RS_MARGIN;
    char line[96];
    while (*s) {
        size_t n = 0, cut = 0;
        int w = 0;
        while (s[n] && n < sizeof(line) - 1) {
            const int cw = k_rescue_font_adv[glyph_index(s[n])] * scale;
            if (w + cw > width) break;
            w += cw;
            if (s[n] == ' ') cut = n;
            n++;
        }
        if (s[n] && cut > 0) n = cut;
        memcpy(line, s, n);
        line[n] = '\0';
        draw_text(fb, RS_MARGIN, y, line, scale);
        y += RS_LINE * scale;
        s += n;
        while (*s == ' ') s++;
    }
    return y;
}

static void draw_center(uint8_t* fb, int y, const char* s, int scale) {
    int x = (epd_rotated_display_width() - text_w(s, scale)) / 2;
    draw_text(fb, x < RS_MARGIN ? RS_MARGIN : x, y, s, scale);
}

static const char* status_code(int st) {
    switch (st) {
    case AJIE_ASSETS_NO_PARTITION: return "no assets partition";
    case AJIE_ASSETS_BAD_MAGIC: return "assets partition empty";
    case AJIE_ASSETS_BAD_VERSION: return "assets format too new/old";
    case AJIE_ASSETS_BAD_HDR_CRC:
    case AJIE_ASSETS_BAD_TABLE:
    case AJIE_ASSETS_BAD_ENTRY: return "assets header damaged";
    case AJIE_ASSETS_BAD_DATA_CRC: return "assets data damaged";
    case AJIE_ASSETS_MISSING_ENTRY: return "font missing in assets";
    case AJIE_ASSETS_MAP_FAILED: return "assets map failed";
    default: return "assets invalid";
    }
}

/* ---- 页面 / Page ---- */

typedef struct {
    bool started;
    read_pico_transfer_mode_t mode;
    read_pico_transfer_status_t st;
    int pct;  // 上传进度，-1 = 没在传 / Upload percent, -1 = idle
} rescue_view_t;

static void paint(EpdiyHighlevelState* hl, uint8_t* fb, const rescue_view_t* v, int status) {
    const int W = epd_rotated_display_width(), H = epd_rotated_display_height();
    epd_fill_rect((EpdRect){ .x = 0, .y = 0, .width = W, .height = H }, 0xFF, fb);
    int y = 56;
    draw_center(fb, y, "AJie", 2);
    y += 2 * RS_LINE + 24;
    draw_center(fb, y, "Assets missing", 1);
    y += RS_LINE + 20;
    epd_fill_rect((EpdRect){ .x = RS_MARGIN, .y = y, .width = W - 2 * RS_MARGIN, .height = 3 }, 0x00, fb);
    y += 24;
    y = draw_wrapped(fb, y, "Assets missing. Please reinstall AJie via the web installer or the transfer page.", 1);
    y += 10;
    y = draw_wrapped(fb, y, "Ziyuan queshi. Qing yong wangye anzhuangqi huo chuanshu wangye chongxin anzhuang AJie.", 1);
    y += 24;
    epd_fill_rect((EpdRect){ .x = RS_MARGIN, .y = y, .width = W - 2 * RS_MARGIN, .height = 1 }, 0x00, fb);
    y += 24;

    char line[128];
    if (!v->started) {
        y = draw_wrapped(fb, y, "Starting transfer page... / Zhengzai kaiqi chuanshu wangye...", 1);
    } else if (v->mode == READ_PICO_TRANSFER_MODE_STA && !v->st.network_ready) {
        snprintf(line, sizeof(line), "Joining Wi-Fi %s ... / Zhengzai lianjie Wi-Fi", v->st.wifi_ssid);
        y = draw_wrapped(fb, y, line, 1);
    } else if (v->st.network_ready) {
        if (v->mode == READ_PICO_TRANSFER_MODE_AP) {
            snprintf(line, sizeof(line), "1. Join Wi-Fi %s", v->st.ssid);
            y = draw_wrapped(fb, y, line, 1);
            y = draw_wrapped(fb, y, "   Password / Mima: " READ_PICO_TRANSFER_PASSWORD, 1);
        } else {
            snprintf(line, sizeof(line), "1. Use Wi-Fi %s", v->st.wifi_ssid);
            y = draw_wrapped(fb, y, line, 1);
        }
        y = draw_wrapped(fb, y, "2. Open / Dakai:", 1);
        draw_center(fb, y + 6, v->st.url, 2);
        y += 2 * RS_LINE + 18;
        y = draw_wrapped(fb, y, "3. Device > Firmware update:", 1);
        y = draw_wrapped(fb, y, "   upload ajie-assets.bin", 1);
        y = draw_wrapped(fb, y, "   Shebei > Gujian shengji:", 1);
        y = draw_wrapped(fb, y, "   shangchuan ajie-assets.bin", 1);
        // AJie：网页升级要输入这个码。/ AJie: the web update asks for this code.
        snprintf(line, sizeof(line), "Update code / Shengji ma: %s", v->st.ota_code);
        y = draw_wrapped(fb, y + 8, line, 1);
    } else {
        y = draw_wrapped(fb, y, "Network failed, retrying... / Wangluo shibai, chongshi zhong...", 1);
    }
    y += 16;
    if (v->pct >= 0) {
        snprintf(line, sizeof(line), "Receiving / Jieshou zhong: %d%%", v->pct);
        y = draw_wrapped(fb, y, line, 1);
        const int bw = W - 2 * RS_MARGIN;
        epd_draw_rect((EpdRect){ .x = RS_MARGIN, .y = y, .width = bw, .height = 24 }, 0x00, fb);
        epd_fill_rect((EpdRect){ .x = RS_MARGIN, .y = y, .width = bw * v->pct / 100, .height = 24 }, 0x00, fb);
    }
    const esp_app_desc_t* app = esp_app_get_description();
    snprintf(line, sizeof(line), "AJie %s - %s", app->version, status_code(status));
    draw_center(fb, H - 56, line, 1);
    guard_draw_result(hl, update_display_full(hl));
}

static uint64_t rescue_free_bytes(void* ctx) {
    return book_store_free_bytes((const book_store_root_t*)ctx);
}

static bool start_transfer(book_store_root_t* root, read_pico_transfer_mode_t mode) {
    if (book_store_upload_root(root) != ESP_OK) {
        // 卡在但挂不上时 upload_root 会拒绝；这里只为补传资源，退到内置存储也行（SD 在前，内置在后）。
        // upload_root refuses a present-but-unmounted card; for the assets upload the internal store is fine
        // (SD first, internal last).
        book_store_root_t roots[2];
        int n = 0;
        if (book_store_roots(roots, &n) != ESP_OK || n <= 0) return false;
        *root = roots[n - 1];
    }
    read_pico_transfer_cfg_t cfg = {
        .mode = mode,
        .root_dir = root->path,
        .is_flash = root->is_flash,
        .file_limit = book_store_file_limit(root),
        .free_bytes_cb = rescue_free_bytes,
        .free_bytes_ctx = root,
    };
    esp_err_t err = read_pico_transfer_start(&cfg);
    ESP_LOGI(TAG, "transfer mode=%d root=%s: %s", (int)mode, root->path, esp_err_to_name(err));
    return err == ESP_OK;
}

void ajie_assets_rescue_run(EpdiyHighlevelState* hl, uint8_t* fb) {
    const int status = ajie_assets_status();
    ESP_LOGE(TAG, "assets unusable (%s), showing the assets-missing page", status_code(status));
    // 这一版程序能在这里修好自己：确认有效，传完资源重启时不被回滚。/ This app can fix itself here: confirm it so the
    // restart after the assets upload is not rolled back.
    esp_ota_mark_app_valid_cancel_rollback();

    static book_store_root_t root;
    rescue_view_t v = { .pct = -1 };
    paint(hl, fb, &v, status);

    char ssid[33] = "";
    bool saved = false;
    read_pico_transfer_get_saved_wifi(ssid, &saved);
    v.mode = saved ? READ_PICO_TRANSFER_MODE_STA : READ_PICO_TRANSFER_MODE_AP;
    v.started = start_transfer(&root, v.mode);
    if (!v.started && v.mode == READ_PICO_TRANSFER_MODE_STA) {
        v.mode = READ_PICO_TRANSFER_MODE_AP;
        v.started = start_transfer(&root, v.mode);
    }
    const int64_t since = esp_timer_get_time() / 1000;
    rescue_view_t shown = v;
    bool dirty = true;
    for (;;) {
        if (v.started) {
            read_pico_transfer_service_poll();
            read_pico_transfer_get_status(&v.st);
            v.pct = v.st.state == READ_PICO_TRANSFER_UPLOADING && v.st.cur_total
                ? (int)((uint64_t)v.st.cur_bytes * 100 / v.st.cur_total) / 25 * 25 : -1;
            const int64_t now = esp_timer_get_time() / 1000;
            if (v.mode == READ_PICO_TRANSFER_MODE_STA && !v.st.network_ready && now - since > RS_STA_TIMEOUT_MS) {
                ESP_LOGW(TAG, "saved Wi-Fi did not connect, opening the hotspot");
                read_pico_transfer_stop();
                v.mode = READ_PICO_TRANSFER_MODE_AP;
                v.started = start_transfer(&root, v.mode);
                memset(&v.st, 0, sizeof(v.st));
                dirty = true;
            }
        } else {
            // 起不来就隔一会儿再试（比如内置存储还没挂好）。/ Retry later when start failed (e.g. storage not mounted yet).
            vTaskDelay(pdMS_TO_TICKS(5000));
            v.started = start_transfer(&root, v.mode);
            dirty = v.started;
        }
        if (v.st.network_ready != shown.st.network_ready || strcmp(v.st.url, shown.st.url) != 0
            || v.pct != shown.pct || v.mode != shown.mode || v.started != shown.started) {
            dirty = true;
        }
        if (dirty) {
            paint(hl, fb, &v, status);
            shown = v;
            dirty = false;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
