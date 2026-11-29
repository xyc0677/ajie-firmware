/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 联网小工具。见 ajie_net.h。/ AJie network helper. See ajie_net.h.
 */
#include "ajie_net.h"
#include "display.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"

esp_err_t ajie_https_get(const char* url, char** body, size_t* len, size_t max) {
    *body = NULL;
    if (len) *len = 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 12000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 2048,
        .user_agent = "AJie/1.0",
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return ESP_ERR_NO_MEM;
    esp_err_t err = esp_http_client_open(c, 0);
    if (err != ESP_OK) { esp_http_client_cleanup(c); return err; }
    esp_http_client_fetch_headers(c);
    int status = esp_http_client_get_status_code(c);
    char* buf = heap_caps_malloc(max + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t n = 0;
    if (!buf) err = ESP_ERR_NO_MEM;
    while (err == ESP_OK && n < max) {
        int r = esp_http_client_read(c, buf + n, (int)(max - n));
        if (r < 0) { err = ESP_FAIL; break; }
        if (r == 0) break;
        n += (size_t)r;
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (err == ESP_OK && (status < 200 || status >= 300)) err = ESP_ERR_INVALID_RESPONSE;
    if (err != ESP_OK) { free(buf); return err; }
    buf[n] = 0;
    *body = buf;
    if (len) *len = n;
    return ESP_OK;
}

bool ajie_net_online(void) {
    esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!sta || !esp_netif_is_netif_up(sta)) return false;
    esp_netif_ip_info_t ip;
    return esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr != 0;
}

/* ---- 下载到文件 / Download to a file ---- */

#define DL_URL_MAX 2560      // GitHub 跳转后的签名网址约 1.4 KB / Signed GitHub redirect URLs run about 1.4 KB
#define DL_CHUNK (32 * 1024) // 读写块放 PSRAM / Read/write chunk in PSRAM
#define DL_REDIRECTS 5

static bool is_redirect(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

// 打开、跟随重定向、按块交给 sink。sink 先收到一次 (NULL, 0, total) 表示响应头已到，可据长度拒绝。
// Open, follow redirects, hand chunks to the sink. The sink first gets (NULL, 0, total) once the headers are in,
// so it can refuse by length.
esp_err_t ajie_https_stream(const char* url, ajie_dl_sink_t sink, void* sink_user, ajie_dl_progress_t cb, void* user) {
    static const char* TAG = "ajie_dl";
    char* cur = heap_caps_malloc(DL_URL_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t* buf = heap_caps_malloc(DL_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cur || !buf) { free(cur); free(buf); return ESP_ERR_NO_MEM; }
    snprintf(cur, DL_URL_MAX, "%s", url);
    esp_err_t err = ESP_FAIL;
    esp_http_client_handle_t c = NULL;
    for (int hop = 0; hop <= DL_REDIRECTS; hop++) {
        esp_http_client_config_t cfg = {
            .url = cur,
            .timeout_ms = 15000,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .buffer_size = 4096,
            // 跳转后的请求行很长，发送缓冲要够放下。/ The redirected request line is long; the TX buffer must hold it.
            .buffer_size_tx = DL_URL_MAX + 256,
            .user_agent = "AJie/1.0",
            .disable_auto_redirect = true,
        };
        c = esp_http_client_init(&cfg);
        if (!c) { err = ESP_ERR_NO_MEM; break; }
        err = esp_http_client_open(c, 0);
        if (err != ESP_OK) break;
        esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (is_redirect(status)) {
            err = esp_http_client_set_redirection(c);
            if (err == ESP_OK) err = esp_http_client_get_url(c, cur, DL_URL_MAX);
            esp_http_client_close(c);
            esp_http_client_cleanup(c);
            c = NULL;
            if (err != ESP_OK) break;
            err = ESP_FAIL;
            continue;
        }
        if (status < 200 || status >= 300) {
            ESP_LOGW(TAG, "HTTP %d", status);
            err = ESP_ERR_INVALID_RESPONSE;
            break;
        }
        int64_t total = esp_http_client_get_content_length(c);
        if (total < 0) total = 0;
        err = sink(NULL, 0, (uint64_t)total, sink_user);
        if (err != ESP_OK) break;
        uint64_t done = 0;
        if (cb && !cb(0, (uint64_t)total, user)) err = ESP_ERR_INVALID_STATE;
        while (err == ESP_OK) {
            // 屏幕正在推送时先歇一下：TLS 解密和 SD 写入会和 epdiy 的行缓冲抢内存带宽，日志里出现过“行缓冲欠载”。
            // TCP 窗口会挡住发送方，所以最多等 1.5 s，不会丢数据。
            // Pause while the panel is being pushed: TLS decryption and SD writes compete with epdiy's line buffer for memory
            // bandwidth ("line buffer underrun" appeared in the log). The TCP window holds the sender back, so waiting at
            // most 1.5 s loses nothing.
            for (int w = 0; w < 300 && display_push_busy(); w++) vTaskDelay(pdMS_TO_TICKS(5));
            int r = esp_http_client_read(c, (char*)buf, DL_CHUNK);
            if (r < 0) { err = ESP_FAIL; break; }
            if (r == 0) {
                // 读完，或者连接中途断了。/ Either finished or the connection dropped.
                if (!esp_http_client_is_complete_data_received(c)) err = ESP_FAIL;
                break;
            }
            err = sink(buf, (size_t)r, (uint64_t)total, sink_user);
            done += (uint64_t)r;
            if (err == ESP_OK && cb && !cb(done, (uint64_t)total, user)) err = ESP_ERR_INVALID_STATE;
        }
        if (err == ESP_OK && total && done != (uint64_t)total) err = ESP_FAIL;
        break;
    }
    if (c) {
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "download failed: %s", esp_err_to_name(err));
    free(cur);
    free(buf);
    return err;
}

typedef struct { const char* part; FILE* f; uint64_t free_bytes; } file_sink_t;

static esp_err_t file_sink(const uint8_t* data, size_t n, uint64_t total, void* user) {
    file_sink_t* s = user;
    if (!data) {
        // 留 1 MB 余量给文件系统。/ Keep 1 MB of slack for the file system.
        if (s->free_bytes && total + 1024u * 1024u > s->free_bytes) return ESP_ERR_NO_MEM;
        if (s->f) fclose(s->f);  // 不会发生：每个请求只开一次 / Cannot happen: opened once per request
        s->f = fopen(s->part, "wb");
        return s->f ? ESP_OK : ESP_ERR_NOT_FOUND;
    }
    return s->f && fwrite(data, 1, n, s->f) == n ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t ajie_https_download(const char* url, const char* path, uint64_t free_bytes, ajie_dl_progress_t cb,
                              void* user) {
    char part[192];
    snprintf(part, sizeof(part), "%s.part", path);
    file_sink_t s = { .part = part, .free_bytes = free_bytes };
    esp_err_t err = ajie_https_stream(url, file_sink, &s, cb, user);
    if (s.f && fclose(s.f) != 0 && err == ESP_OK) err = ESP_FAIL;
    if (err == ESP_OK) {
        unlink(path);
        if (rename(part, path) != 0) err = ESP_FAIL;
    }
    if (err != ESP_OK) unlink(part);
    return err;
}
