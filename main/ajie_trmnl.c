/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie TRMNL 兼容客户端。见 ajie_trmnl.h。协议依据 docs.trmnl.com 的 BYOS 设备接口说明。
 * AJie TRMNL-compatible client. See ajie_trmnl.h. Protocol per the BYOS device API notes on docs.trmnl.com.
 */
#include "ajie_trmnl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_agenda.h"
#include "ajie_httpx.h"
#include "ajie_info_cfg.h"
#include "ajie_info_net.h"
#include "ajie_info_ui.h"
#include "ajie_trmnl_img.h"
#include "ajie_ui.h"
#include "book_image.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_wifi.h"
#include "read_pico_pmu.h"

static const char* TAG = "ajie_trmnl";

#define IMG_FILE AJ_INFO_DIR "/trmnl.img"
#define META_FILE AJ_INFO_DIR "/trmnl.txt"
#define IMG_MAX (2u * 1024 * 1024)
#define FRAME_BYTES ((size_t)AJ_W * AJ_H)

static uint8_t* s_frame;
static uint8_t* volatile s_next;
static volatile bool s_has_next;
static char s_filename[80];
static char s_msg[96];
static volatile int s_refresh = 900;
static volatile uint32_t s_updated;
static bool s_meta_loaded;

void ajie_trmnl_device_id(char* out, size_t cap) {
    uint8_t m[6] = { 0 };
    esp_read_mac(m, ESP_MAC_WIFI_STA);
    snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

const uint8_t* ajie_trmnl_frame(void) { return s_frame; }
int ajie_trmnl_refresh_s(void) { return s_refresh; }
const char* ajie_trmnl_msg(void) { return s_msg; }
uint32_t ajie_trmnl_updated(void) { return s_updated; }

void ajie_info_trmnl_reset(void) {
    s_filename[0] = 0;
    s_msg[0] = 0;
}

bool ajie_trmnl_take_new(void) {
    if (!s_has_next) return false;
    uint8_t* old = s_frame;
    s_frame = s_next;
    s_next = NULL;
    s_has_next = false;
    free(old);
    return true;
}

void ajie_trmnl_release(void) {
    free(s_frame);
    s_frame = NULL;
}

static void load_meta(void) {
    if (s_meta_loaded) return;
    s_meta_loaded = true;
    FILE* f = fopen(META_FILE, "r");
    if (!f) return;
    char line[80];
    if (fgets(line, sizeof(line), f)) { line[strcspn(line, "\r\n")] = 0; snprintf(s_filename, sizeof(s_filename), "%s", line); }
    if (fgets(line, sizeof(line), f)) { const int r = atoi(line); if (r >= 60 && r <= 86400) s_refresh = r; }
    if (fgets(line, sizeof(line), f)) s_updated = (uint32_t)strtoul(line, NULL, 10);
    fclose(f);
}

static void save_meta(void) {
    ajie_info_mkdir();
    FILE* f = fopen(META_FILE, "w");
    if (!f) return;
    fprintf(f, "%s\n%d\n%lu\n", s_filename, s_refresh, (unsigned long)s_updated);
    fclose(f);
}

// 解码一张图并画成整屏帧（PSRAM）。/ Decode an image into a full-screen frame (PSRAM).
static uint8_t* make_frame(const uint8_t* data, size_t len) {
    uint8_t* gray = NULL;
    int w = 0, h = 0;
    int rc = aj_img_decode(data, len, &gray, &w, &h);
    if (rc == -2 && len > 3 && data[0] == 0xFF && data[1] == 0xD8) {
        // JPEG 交给阅读器的解码器（最大 648×1000）。/ JPEG goes to the reader's decoder (up to 648x1000).
        uint16_t jw = 0, jh = 0;
        if (book_image_decode_fit(data, len, 4u << 20, 1216, 1216, &gray, &jw, &jh)) { w = jw; h = jh; rc = 0; }
    }
    if (rc != 0 || !gray) { ESP_LOGW(TAG, "decode %d", rc); return NULL; }
    uint8_t* frame = heap_caps_malloc(FRAME_BYTES, MALLOC_CAP_SPIRAM);
    if (frame) {
        aj_img_fit_t fit;
        aj_img_plan(w, h, AJ_W, AJ_H, (aj_img_rot_t)aj_info_cfg_int("tr_rot", 0), &fit);
        aj_img_render(gray, w, h, &fit, frame, AJ_W, AJ_H);
    }
    free(gray);
    return frame;
}

void ajie_trmnl_load_cache(void) {
    load_meta();
    if (s_frame) return;
    FILE* f = fopen(IMG_FILE, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = n > 0 && n <= (long)IMG_MAX ? heap_caps_malloc((size_t)n, MALLOC_CAP_SPIRAM) : NULL;
    if (d && fread(d, 1, (size_t)n, f) == (size_t)n) s_frame = make_frame(d, (size_t)n);
    free(d);
    fclose(f);
}

static void set_msg(const char* m) { snprintf(s_msg, sizeof(s_msg), "%s", m); }

static esp_err_t http_get(const char* url, const char* const* headers, size_t max, ajx_resp_t* r) {
    memset(r, 0, sizeof(*r));
    const ajx_req_t q = { .url = url, .headers = headers, .max = max, .timeout_ms = 20000 };
    return ajx_request(&q, r);
}

// 没有密钥：拿 MAC 去 /api/setup 换。/ No key: trade the MAC for one at /api/setup.
static esp_err_t setup(const char* server, const char* id, const char* fw, char* key, size_t cap) {
    char url[200];
    snprintf(url, sizeof(url), "%s/api/setup", server);
    const char* h[] = { "ID", id, "FW-Version", fw, "Model", "og", "Content-Type", "application/json", NULL };
    ajx_resp_t r;
    esp_err_t err = http_get(url, h, 16 * 1024, &r);
    if (err != ESP_OK) { set_msg("连不上 TRMNL 服务器"); return err; }
    cJSON* root = cJSON_Parse(r.body);
    ajx_resp_free(&r);
    cJSON* st = cJSON_GetObjectItem(root, "status");
    cJSON* k = cJSON_GetObjectItem(root, "api_key");
    cJSON* fid = cJSON_GetObjectItem(root, "friendly_id");
    if (cJSON_IsNumber(st) && st->valueint == 200 && cJSON_IsString(k) && k->valuestring[0]) {
        snprintf(key, cap, "%s", k->valuestring);
        aj_info_cfg_set_str("tr_key", key);
        if (cJSON_IsString(fid)) { char m[64]; snprintf(m, sizeof(m), "已登记，设备码 %s", fid->valuestring); set_msg(m); }
        err = ESP_OK;
    } else {
        cJSON* msg = cJSON_GetObjectItem(root, "message");
        set_msg(cJSON_IsString(msg) ? "服务器拒绝登记：先在服务器上添加本机 MAC" : "服务器没有给出设备密钥");
        err = ESP_ERR_NOT_ALLOWED;
    }
    cJSON_Delete(root);
    return err;
}

esp_err_t ajie_trmnl_fetch(void) {
    load_meta();
    char server[168], key[72], id[24], fw[32], url[400], img[400];
    aj_info_cfg_str("tr_url", server, sizeof(server));
    if (!server[0]) return ESP_ERR_NOT_FOUND;
    aj_info_cfg_str("tr_key", key, sizeof(key));
    ajie_trmnl_device_id(id, sizeof(id));
    snprintf(fw, sizeof(fw), "%s", esp_app_get_description()->version);
    if (!key[0]) {
        esp_err_t err = setup(server, id, fw, key, sizeof(key));
        if (err != ESP_OK) return err;
    }
    // 设备状态头。/ Device status headers.
    char rate[12], volt[12], rssi[8], wd[8], ht[8];
    snprintf(rate, sizeof(rate), "%d", s_refresh);
    const pmu_snapshot_t* p = read_pico_pmu_ready() ? read_pico_pmu_get() : NULL;
    snprintf(volt, sizeof(volt), "%.2f", p ? p->battery_mv / 1000.0 : 4.0);
    wifi_ap_record_t ap = { 0 };
    snprintf(rssi, sizeof(rssi), "%d", esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0);
    const bool portrait = aj_info_cfg_int("tr_size", 0) == 1;
    snprintf(wd, sizeof(wd), "%d", portrait ? AJ_W : 800);
    snprintf(ht, sizeof(ht), "%d", portrait ? AJ_H : 480);
    const char* h[] = { "ID", id, "Access-Token", key, "Refresh-Rate", rate, "Battery-Voltage", volt, "FW-Version", fw,
                        "RSSI", rssi, "Width", wd, "Height", ht, "Content-Type", "application/json",
                        portrait ? NULL : "Model", "og", NULL };
    snprintf(url, sizeof(url), "%s/api/display", server);
    ajx_resp_t r;
    esp_err_t err = http_get(url, h, 32 * 1024, &r);
    memset(key, 0, sizeof(key));
    if (err != ESP_OK) { set_msg("连不上 TRMNL 服务器"); return err; }
    if (r.status == 401 || r.status == 403) {
        ajx_resp_free(&r);
        set_msg("设备密钥不对：在网页里重填或清空后重新登记");
        return ESP_ERR_NOT_ALLOWED;
    }
    cJSON* root = cJSON_Parse(r.body);
    ajx_resp_free(&r);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); set_msg("服务器回复看不懂"); return ESP_ERR_INVALID_RESPONSE; }
    cJSON* rr = cJSON_GetObjectItem(root, "refresh_rate");
    if (cJSON_IsNumber(rr)) {
        int v = rr->valueint;
        s_refresh = v < 60 ? 60 : v > 86400 ? 86400 : v;
    }
    cJSON* st = cJSON_GetObjectItem(root, "status");
    const int status = cJSON_IsNumber(st) ? st->valueint : 0;
    if (status == 202) {
        cJSON_Delete(root);
        set_msg("服务器还没登记本机，稍后自动重试");
        save_meta();
        return ESP_OK;
    }
    cJSON* iu = cJSON_GetObjectItem(root, "image_url");
    cJSON* fn = cJSON_GetObjectItem(root, "filename");
    if (status != 0 || !cJSON_IsString(iu) || !iu->valuestring[0]) {
        cJSON_Delete(root);
        set_msg("服务器没有给出图片");
        return ESP_ERR_INVALID_RESPONSE;
    }
    char name[80];
    snprintf(name, sizeof(name), "%s", cJSON_IsString(fn) ? fn->valuestring : "");
    ajx_resolve(url, iu->valuestring, img, sizeof(img));
    cJSON_Delete(root);
    int64_t now = 0;
    aj_info_now(&now);
    // 文件名没变且已有图就不重下（TRMNL 约定）。/ Same filename and an image on hand: skip the download (TRMNL convention).
    if (name[0] && !strcmp(name, s_filename) && (s_frame || s_has_next)) {
        s_updated = (uint32_t)now;
        s_msg[0] = 0;
        save_meta();
        return ESP_OK;
    }
    err = http_get(img, NULL, IMG_MAX, &r);
    if (err != ESP_OK || r.status != 200 || !r.body) {
        if (err == ESP_OK) ajx_resp_free(&r);
        set_msg("图片下载失败");
        return err != ESP_OK ? err : ESP_ERR_INVALID_RESPONSE;
    }
    uint8_t* frame = make_frame((const uint8_t*)r.body, r.len);
    if (!frame) { ajx_resp_free(&r); set_msg("图片格式不支持（要 PNG、BMP 或 JPEG）"); return ESP_ERR_NOT_SUPPORTED; }
    ajie_info_mkdir();
    FILE* f = fopen(IMG_FILE, "wb");
    if (f) { fwrite(r.body, 1, r.len, f); fclose(f); }
    ajx_resp_free(&r);
    if (s_has_next) { s_has_next = false; free(s_next); }
    s_next = frame;
    s_has_next = true;
    snprintf(s_filename, sizeof(s_filename), "%s", name);
    s_updated = (uint32_t)now;
    s_msg[0] = 0;
    save_meta();
    return ESP_OK;
}
