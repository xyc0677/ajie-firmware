/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 通用 HTTP 请求。见 ajie_httpx.h。/ AJie generic HTTP request. See ajie_httpx.h.
 */
#include "ajie_httpx.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"

static const char* TAG = "ajie_httpx";

#define CHUNK 4096

static void* ps_malloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

static esp_http_client_method_t method_of(const char* m) {
    if (!m || !strcmp(m, "GET")) return HTTP_METHOD_GET;
    if (!strcmp(m, "POST")) return HTTP_METHOD_POST;
    if (!strcmp(m, "PUT")) return HTTP_METHOD_PUT;
    if (!strcmp(m, "DELETE")) return HTTP_METHOD_DELETE;
    if (!strcmp(m, "PROPFIND")) return HTTP_METHOD_PROPFIND;
    if (!strcmp(m, "MKCOL")) return HTTP_METHOD_MKCOL;
    if (!strcmp(m, "HEAD")) return HTTP_METHOD_HEAD;
    return HTTP_METHOD_GET;
}

// Basic 认证头：小型 base64 编码，免得为几十个字节引入库。/ Basic auth header with a tiny base64 encoder.
static void basic_auth(const char* user, const char* pass, char* out, size_t cap) {
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char raw[160];
    int n = snprintf(raw, sizeof(raw), "%s:%s", user, pass ? pass : "");
    if (n < 0 || n >= (int)sizeof(raw)) n = (int)sizeof(raw) - 1;
    size_t o = (size_t)snprintf(out, cap, "Basic ");
    for (int i = 0; i < n && o + 5 < cap; i += 3) {
        uint32_t v = (uint32_t)(uint8_t)raw[i] << 16;
        if (i + 1 < n) v |= (uint32_t)(uint8_t)raw[i + 1] << 8;
        if (i + 2 < n) v |= (uint8_t)raw[i + 2];
        out[o++] = k[(v >> 18) & 63];
        out[o++] = k[(v >> 12) & 63];
        out[o++] = i + 1 < n ? k[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? k[v & 63] : '=';
    }
    out[o] = 0;
    memset(raw, 0, sizeof(raw));
}

void ajx_host(const char* url, char* out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (!url) return;
    const char* p = strstr(url, "://");
    p = p ? p + 3 : url;
    const char* at = NULL;
    size_t n = 0;
    while (p[n] && p[n] != '/' && p[n] != '?' && p[n] != '#') { if (p[n] == '@') at = p + n; n++; }
    if (at) { n -= (size_t)(at + 1 - p); p = at + 1; }
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = 0;
}

static size_t origin_len(const char* url) {
    const char* p = strstr(url, "://");
    if (!p) return 0;
    p += 3;
    while (*p && *p != '/' && *p != '?' && *p != '#') p++;
    return (size_t)(p - url);
}

void ajx_resolve(const char* base, const char* ref, char* out, size_t cap) {
    if (!cap) return;
    if (!ref || !ref[0]) { snprintf(out, cap, "%s", base ? base : ""); return; }
    if (!strncmp(ref, "http://", 7) || !strncmp(ref, "https://", 8)) { snprintf(out, cap, "%s", ref); return; }
    if (!strncmp(ref, "//", 2)) {
        const char* s = strstr(base, "://");
        snprintf(out, cap, "%.*s:%s", s ? (int)(s - base) : 5, s ? base : "https", ref);
        return;
    }
    size_t ol = origin_len(base);
    if (ref[0] == '/') { snprintf(out, cap, "%.*s%s", (int)ol, base, ref); return; }
    // 相对路径：去掉查询串，接在最后一个斜杠后。/ Relative: drop the query, append after the last slash.
    size_t bl = strcspn(base, "?#");
    size_t dir = bl;
    while (dir > ol && base[dir - 1] != '/') dir--;
    if (dir <= ol) snprintf(out, cap, "%.*s/%s", (int)ol, base, ref);
    else snprintf(out, cap, "%.*s%s", (int)dir, base, ref);
}

void ajx_url_decode(const char* in, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < cap; i++) {
        if (in[i] == '%' && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2])) {
            char h[3] = { in[i + 1], in[i + 2], 0 };
            out[o++] = (char)strtol(h, NULL, 16);
            i += 2;
        } else out[o++] = in[i];
    }
    out[o] = 0;
}

void ajx_resp_free(ajx_resp_t* resp) {
    if (!resp) return;
    free(resp->body);
    resp->body = NULL;
    resp->len = 0;
}

static esp_err_t read_body(esp_http_client_handle_t h, const ajx_req_t* q, ajx_resp_t* r, int64_t cl, size_t base) {
    size_t cap = 0, total = cl > 0 ? (size_t)cl + base : 0;
    char* chunk = q->sink ? ps_malloc(CHUNK) : NULL;
    if (q->sink && !chunk) return ESP_ERR_NO_MEM;
    if (!q->sink && cl > 0 && (size_t)cl > q->max) { free(chunk); return ESP_ERR_INVALID_SIZE; }
    esp_err_t err = ESP_OK;
    for (;;) {
        if (q->cancel && *q->cancel) { err = ESP_ERR_INVALID_STATE; break; }
        char* dst;
        if (q->sink) dst = chunk;
        else {
            if (r->len + CHUNK + 1 > cap) {
                size_t want = cap ? cap * 2 : (cl > 0 ? (size_t)cl + 1 : 16384);
                if (want < r->len + CHUNK + 1) want = r->len + CHUNK + 1;
                if (want > q->max + CHUNK + 1) want = q->max + CHUNK + 1;
                char* nb = heap_caps_realloc(r->body, want, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (!nb) { err = ESP_ERR_NO_MEM; break; }
                r->body = nb;
                cap = want;
            }
            dst = r->body + r->len;
        }
        int n = esp_http_client_read(h, dst, CHUNK);
        if (n < 0) { err = ESP_FAIL; break; }
        if (n == 0) {
            // 写文件或已知长度时必须收全；内存里长度未知的（直到断开）放宽。
            // Files and known lengths must be complete; unknown-length in-memory bodies are lenient.
            if (!esp_http_client_is_complete_data_received(h) && (q->sink || cl > 0)) err = ESP_FAIL;
            break;
        }
        if (q->sink) {
            if (fwrite(chunk, 1, (size_t)n, q->sink) != (size_t)n) { err = ESP_ERR_NO_MEM; break; }
        }
        r->len += (size_t)n;
        if (!q->sink && r->len > q->max) { err = ESP_ERR_INVALID_SIZE; break; }
        if (q->sink && q->sink_limit && r->len > q->sink_limit) { err = ESP_ERR_INVALID_SIZE; break; }
        if (q->progress) q->progress(base + r->len, total, q->progress_user);
    }
    free(chunk);
    if (r->body) r->body[r->len] = 0;
    return err;
}

esp_err_t ajx_request(const ajx_req_t* q, ajx_resp_t* r) {
    memset(r, 0, sizeof(*r));
    if (!q || !q->url || strncmp(q->url, "http", 4)) return ESP_ERR_INVALID_ARG;
    esp_http_client_config_t cfg = {
        .url = q->url,
        .timeout_ms = q->timeout_ms > 0 ? q->timeout_ms : 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .user_agent = "AJie/1.0",
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) return ESP_ERR_NO_MEM;
    char host0[96], host[96];
    ajx_host(q->url, host0, sizeof(host0));
    char* auth = NULL;
    if (q->user && q->user[0]) {
        auth = malloc(240);
        if (auth) basic_auth(q->user, q->pass, auth, 240);
    }
    esp_http_client_method_t m = method_of(q->method);
    esp_err_t err = ESP_OK;
    for (int redirects = 0;; ++redirects) {
        esp_http_client_set_method(h, m);
        if (q->headers) for (int i = 0; q->headers[i] && q->headers[i + 1]; i += 2) esp_http_client_set_header(h, q->headers[i], q->headers[i + 1]);
        if (auth) esp_http_client_set_header(h, "Authorization", auth);
        char range[32];
        if (q->resume_from && q->sink) {
            snprintf(range, sizeof(range), "bytes=%u-", (unsigned)q->resume_from);
            esp_http_client_set_header(h, "Range", range);
        }
        const bool has_body = q->body && m != HTTP_METHOD_GET;
        if (has_body && q->content_type) esp_http_client_set_header(h, "Content-Type", q->content_type);
        int blen = has_body ? (int)q->body_len : 0;
        err = esp_http_client_open(h, blen);
        if (err == ESP_OK && blen > 0 && esp_http_client_write(h, q->body, blen) != blen) err = ESP_FAIL;
        int64_t cl = err == ESP_OK ? esp_http_client_fetch_headers(h) : -1;
        if (err == ESP_OK && cl < 0) err = ESP_FAIL;
        if (err != ESP_OK) break;
        int status = esp_http_client_get_status_code(h);
        if (status >= 301 && status <= 308 && status != 304 && redirects < 5) {
            esp_http_client_flush_response(h, NULL);
            if (esp_http_client_set_redirection(h) != ESP_OK) { err = ESP_ERR_INVALID_RESPONSE; break; }
            if (status == 303) m = HTTP_METHOD_GET;
            // 重定向到别的主机就不再带账号。/ Drop credentials when redirected to another host.
            char* now = ps_malloc(512);
            if (now && esp_http_client_get_url(h, now, 512) == ESP_OK) {
                ajx_host(now, host, sizeof(host));
                if (strcmp(host, host0) && auth) {
                    esp_http_client_delete_header(h, "Authorization");
                    free(auth);
                    auth = NULL;
                }
            }
            free(now);
            continue;
        }
        r->status = status;
        size_t base = 0;
        if (q->resume_from && q->sink) {
            if (status == 206) { r->partial = true; base = q->resume_from; }
            else if (status == 200) {
                // 服务器不支持续传：从头写。/ No range support: start the file over.
                fflush(q->sink);
                if (ftruncate(fileno(q->sink), 0) != 0) { err = ESP_FAIL; break; }
                rewind(q->sink);
            }
        }
        err = read_body(h, q, r, cl, base);
        break;
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    if (auth) { memset(auth, 0, 240); free(auth); }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s %s -> %s (status %d)", q->method ? q->method : "GET", host0, esp_err_to_name(err), r->status);
        ajx_resp_free(r);
    }
    return err;
}
