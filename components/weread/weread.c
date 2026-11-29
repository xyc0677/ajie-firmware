/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-FileCopyrightText: 2026 CrossMux / CrossPoint Reader contributors (WeReadWebApi)
 * SPDX-License-Identifier: MIT
 *
 * 微信读书网页接口客户端（设备端）。接口顺序、请求头、Cookie 处理、重试与限流策略移植自
 * CrossMux lib/WeReadWebApi/WeReadClient.cpp（MIT，见 LICENSE-CrossMux-MIT.txt）。
 * WeRead web API client (device side). Endpoint order, headers, cookie handling, retries and
 * throttling are ported from CrossMux lib/WeReadWebApi/WeReadClient.cpp (MIT).
 *
 * 接口对应 / Endpoint map:
 *   weread_login_begin    GET  /api/auth/getLoginUid               -> https://weread.qq.com/web/confirm?uid=
 *   weread_login_poll     GET  /api/auth/getLoginInfo?uid=&otp=     -> webLoginVid / accessToken
 *   weread_renew          POST /web/login/renewal                   -> Set-Cookie wr_skey
 *   weread_shelf          GET  /web/shelf/sync                      -> books[] + bookProgress[]
 *   weread_cache_book     POST /web/book/chapterInfos，再逐章 / then per chapter:
 *                         GET  /web/reader/<_e(book)>k<_e(chapter)>  (psvts)
 *                         POST /web/book/chapter/e_0 (+e_1,e_3 EPUB | t_0,t_1 文本/text)
 *   weread_get_progress   GET  /web/book/getProgress?bookId=
 *   weread_push_progress  GET  阅读页 / reader page，POST /web/book/read（进入 enter + 上报 report）
 *
 * 错误码 / Error codes:
 *   ESP_ERR_INVALID_STATE  未登录或会话失效且续期失败，需要重新扫码 / not logged in or session dead: scan again
 *   ESP_ERR_NOT_ALLOWED    系统时间未同步（签名需要 unix 时间）/ clock not synced (signing needs unix time)
 *   ESP_ERR_NOT_FINISHED   被 *cancel 取消 / cancelled through *cancel
 *   ESP_ERR_TIMEOUT/ESP_FAIL  网络错误（已重试）/ network error (after retries)
 *   ESP_ERR_INVALID_RESPONSE  接口返回不认识的内容 / unexpected response
 *   ESP_ERR_NOT_FOUND      没有可读章节 / 没有进度 / 没有本地章节映射 / nothing readable, no progress, no map
 *   整本缓存的具体原因（章节号、HTTP 码）另见 weread_cache_status()。
 *   For whole-book caching, weread_cache_status() gives the specific reason (chapter, HTTP code).
 *
 * 断点续传工作目录 / Resume work directory:
 *   <挂载点>/.ajie/wrdl/<bookId>/<chapterUid>.x  已下好的章节 XHTML / fetched chapter XHTML
 *   <挂载点>/.ajie/wrdl/<bookId>/<chapterUid>.s  无权限章节的空标记 / empty no-access marker
 *
 * NVS（命名空间 "weread"）/ NVS (namespace "weread"):
 *   vid skey rt name —— 登录凭据与昵称 / credentials and nickname
 *   fp               —— 本机 32 位随机 wr_fp，只生成一次 / per-device 32-char random wr_fp, generated once
 *   m<fnv32(bookId)> —— 该书 EPUB 侧车文件路径 / sidecar path of that book's cached EPUB
 */
#include "weread.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "weread_epub.h"
#include "weread_proto.h"

static const char* TAG = "weread";

#define HOST "https://weread.qq.com"
#define DEFAULT_REFERER HOST "/"
#define NVS_NS "weread"
#define REQ_TIMEOUT_MS 20000
#define LOGIN_TOTAL_MS 240000   ///< 二维码有效期（同 CrossMux）/ QR lifetime (as CrossMux)
#define LOGIN_POLL_GAP_MS 2000  ///< 两次轮询最少间隔 / minimum gap between login polls
#define REQUEST_GAP_MS 150      ///< 任意两次请求最少间隔 / minimum gap between any requests
#define CHAPTER_GAP_MS 300      ///< 两章之间最少间隔，防风控 / minimum gap between chapters (risk control)
#define NET_RETRY_BASE_MS 1000
#define NET_ATTEMPTS 3
#define CHAPTER_ATTEMPTS 3
#define MAX_JSON_BYTES (4U * 1024U * 1024U)
#define MAX_PAGE_BYTES (2U * 1024U * 1024U)
#define MAX_SHARD_BYTES (6U * 1024U * 1024U)
#define COOKIE_CAP 2048
#define PSVTS_CAP 128

typedef struct {
    uint8_t* data;  ///< NUL 结尾，PSRAM / NUL-terminated, PSRAM
    size_t len, cap;
    int status;
} resp_t;

typedef struct {
    wr_chapter_ref_t ref;
    bool paid;
} toc_entry_t;

static struct {
    SemaphoreHandle_t lock;
    StaticSemaphore_t lock_buf;
    bool loaded;
    char vid[48], skey[192], rt[320], fp[33], name[64];
    char cookie[COOKIE_CAP];  ///< 本次会话的全部 wr_* cookie / all wr_* cookies of this session
    bool creds_dirty;
    char login_uid[128];
    int64_t login_started_us, last_poll_us;
    esp_http_client_handle_t http;
    bool warm;        ///< 当前连接已成功用过（可复用）/ the connection served a request (reusable)
    bool conn_close;  ///< 服务器回了 Connection: close / server sent Connection: close
    bool chunked;     ///< 本次响应是分块传输 / this response uses chunked encoding
    int64_t last_req_us;
    volatile bool* cancel;
} s;

static portMUX_TYPE s_init_mux = portMUX_INITIALIZER_UNLOCKED;

static void lock(void) {
    taskENTER_CRITICAL(&s_init_mux);
    if (!s.lock) s.lock = xSemaphoreCreateMutexStatic(&s.lock_buf);
    taskEXIT_CRITICAL(&s_init_mux);
    xSemaphoreTake(s.lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s.lock); }

static bool cancelled(void) { return s.cancel && *s.cancel; }
static bool clock_ok(void) { return time(NULL) > 1704067200; }  // 2024-01-01

// 可取消的等待。/ Cancellable sleep.
static void sleep_ms(int64_t ms) {
    while (ms > 0 && !cancelled()) {
        int64_t step = ms > 50 ? 50 : ms;
        vTaskDelay(pdMS_TO_TICKS(step) ? pdMS_TO_TICKS(step) : 1);
        ms -= step;
    }
}

static void wait_gap(int64_t gap_ms) {
    int64_t due = s.last_req_us + gap_ms * 1000;
    int64_t now = esp_timer_get_time();
    if (s.last_req_us && now < due) sleep_ms((due - now) / 1000 + 1);
}

// ============================================================================================
// NVS 凭据 / NVS credentials
// ============================================================================================
static esp_err_t nvs_open_ns(nvs_handle_t* h) {
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, h);
    if (err == ESP_ERR_NVS_NOT_INITIALIZED) {
        (void)nvs_flash_init();
        err = nvs_open(NVS_NS, NVS_READWRITE, h);
    }
    return err;
}

static void nvs_get(nvs_handle_t h, const char* key, char* out, size_t cap) {
    size_t len = cap;
    if (nvs_get_str(h, key, out, &len) != ESP_OK) out[0] = 0;
}

static void save_creds(void) {
    nvs_handle_t h;
    if (nvs_open_ns(&h) != ESP_OK) return;
    nvs_set_str(h, "vid", s.vid);
    nvs_set_str(h, "skey", s.skey);
    nvs_set_str(h, "rt", s.rt);
    nvs_set_str(h, "name", s.name);
    nvs_commit(h);
    nvs_close(h);
    s.creds_dirty = false;
}

static void clear_creds(void) {
    s.vid[0] = s.skey[0] = s.rt[0] = s.name[0] = 0;
    s.cookie[0] = 0;
    nvs_handle_t h;
    if (nvs_open_ns(&h) != ESP_OK) return;
    nvs_erase_key(h, "vid");
    nvs_erase_key(h, "skey");
    nvs_erase_key(h, "rt");
    nvs_erase_key(h, "name");
    nvs_commit(h);
    nvs_close(h);
}

static esp_err_t load(void) {
    if (s.loaded) return ESP_OK;
    nvs_handle_t h;
    esp_err_t err = nvs_open_ns(&h);
    if (err != ESP_OK) return err;
    nvs_get(h, "vid", s.vid, sizeof(s.vid));
    nvs_get(h, "skey", s.skey, sizeof(s.skey));
    nvs_get(h, "rt", s.rt, sizeof(s.rt));
    nvs_get(h, "name", s.name, sizeof(s.name));
    nvs_get(h, "fp", s.fp, sizeof(s.fp));
    if (strlen(s.fp) != 32) {
        // 每台设备一次性生成的 wr_fp。/ wr_fp is generated once per device.
        uint8_t r[16];
        esp_fill_random(r, sizeof(r));
        for (int i = 0; i < 16; ++i) snprintf(s.fp + i * 2, 3, "%02x", r[i]);
        nvs_set_str(h, "fp", s.fp);
        nvs_commit(h);
    }
    nvs_close(h);
    s.loaded = true;
    return ESP_OK;
}

static void map_key(const char* book_id, char key[16]) { snprintf(key, 16, "m%08lx", (unsigned long)wr_fnv1a(book_id)); }

static void save_sidecar_path(const char* book_id, const char* path) {
    nvs_handle_t h;
    if (nvs_open_ns(&h) != ESP_OK) return;
    char key[16];
    map_key(book_id, key);
    nvs_set_str(h, key, path);
    nvs_commit(h);
    nvs_close(h);
}

static bool load_sidecar_path(const char* book_id, char* out, size_t cap) {
    nvs_handle_t h;
    if (nvs_open_ns(&h) != ESP_OK) return false;
    char key[16];
    map_key(book_id, key);
    size_t len = cap;
    bool ok = nvs_get_str(h, key, out, &len) == ESP_OK;
    nvs_close(h);
    return ok;
}

// ============================================================================================
// Cookie
// ============================================================================================
static void url_decode(const char* in, size_t len, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < cap; ++i) {
        if (in[i] == '%' && i + 2 < len && isxdigit((uint8_t)in[i + 1]) && isxdigit((uint8_t)in[i + 2])) {
            char hex[3] = {in[i + 1], in[i + 2], 0};
            out[o++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            out[o++] = in[i] == '+' ? ' ' : in[i];
        }
    }
    out[o] = 0;
}

static void set_persistent(char* field, size_t cap, const char* v, size_t len) {
    if (len >= cap) return;
    memcpy(field, v, len);
    field[len] = 0;
    s.creds_dirty = true;
}

// 收下 Set-Cookie 里的 wr_*（同 CrossMux absorbSetCookie）。/ Absorb wr_* from Set-Cookie (as absorbSetCookie).
static void absorb_set_cookie(const char* v) {
    while (*v == ' ') ++v;
    const char* eq = strchr(v, '=');
    if (!eq) return;
    const char* ne = eq;
    while (ne > v && ne[-1] == ' ') --ne;
    const size_t nl = (size_t)(ne - v);
    if (nl < 3 || memcmp(v, "wr_", 3)) return;
    const char* val = eq + 1;
    while (*val == ' ') ++val;
    const char* end = strchr(val, ';');
    if (!end) end = val + strlen(val);
    while (end > val && end[-1] == ' ') --end;
    const size_t vl = (size_t)(end - val);
    if (!wr_cookie_merge(s.cookie, sizeof(s.cookie), v, nl, val, vl)) {
        ESP_LOGW(TAG, "cookie rejected: %.*s", (int)nl, v);
        return;
    }
    if (nl == 6 && !memcmp(v, "wr_vid", 6)) set_persistent(s.vid, sizeof(s.vid), val, vl);
    else if (nl == 7 && !memcmp(v, "wr_skey", 7)) set_persistent(s.skey, sizeof(s.skey), val, vl);
    else if (nl == 5 && !memcmp(v, "wr_rt", 5)) set_persistent(s.rt, sizeof(s.rt), val, vl);
    else if (nl == 7 && !memcmp(v, "wr_name", 7) && vl) {
        char raw[192];
        url_decode(val, vl, raw, sizeof(raw));
        wr_utf8_copy(s.name, sizeof(s.name), raw);
        s.creds_dirty = true;
    }
}

static void build_cookie(bool with_session) {
    if (with_session) {
        if (s.vid[0]) wr_cookie_merge(s.cookie, sizeof(s.cookie), "wr_vid", 6, s.vid, strlen(s.vid));
        if (s.skey[0]) wr_cookie_merge(s.cookie, sizeof(s.cookie), "wr_skey", 7, s.skey, strlen(s.skey));
        if (s.rt[0]) wr_cookie_merge(s.cookie, sizeof(s.cookie), "wr_rt", 5, s.rt, strlen(s.rt));
    }
    if (s.fp[0]) wr_cookie_merge(s.cookie, sizeof(s.cookie), "wr_fp", 5, s.fp, strlen(s.fp));
}

// ============================================================================================
// HTTP
// ============================================================================================
static esp_err_t http_event(esp_http_client_event_t* e) {
    if (e->event_id == HTTP_EVENT_ON_HEADER && e->header_key && e->header_value) {
        if (!strcasecmp(e->header_key, "Set-Cookie")) absorb_set_cookie(e->header_value);
        else if (!strcasecmp(e->header_key, "Connection") && !strcasecmp(e->header_value, "close")) s.conn_close = true;
        else if (!strcasecmp(e->header_key, "Transfer-Encoding") && strstr(e->header_value, "chunked")) s.chunked = true;
    }
    return ESP_OK;
}

static void http_drop(void) {
    if (s.http) {
        esp_http_client_cleanup(s.http);
        s.http = NULL;
    }
    s.warm = false;
}

static esp_err_t http_ensure(void) {
    if (s.http) return ESP_OK;
    esp_http_client_config_t cfg = {
        .url = DEFAULT_REFERER,
        .crt_bundle_attach = esp_crt_bundle_attach,  // 证书校验开启 / certificate verification on
        .timeout_ms = REQ_TIMEOUT_MS,
        .buffer_size = 4096,
        .buffer_size_tx = 4096,
        .event_handler = http_event,
        .user_agent = WR_USER_AGENT,
        .keep_alive_enable = true,
        .disable_auto_redirect = true,
    };
    s.http = esp_http_client_init(&cfg);
    s.warm = false;
    return s.http ? ESP_OK : ESP_ERR_NO_MEM;
}

static void resp_free(resp_t* r) {
    WR_FREE(r->data);
    memset(r, 0, sizeof(*r));
}

static bool resp_reserve(resp_t* r, size_t need) {
    if (need + 1 <= r->cap) return true;
    size_t nc = r->cap ? r->cap : 8192;
    while (nc < need + 1) nc *= 2;
    uint8_t* p = wr_realloc(r->data, nc);
    if (!p) return false;
    r->data = p;
    r->cap = nc;
    return true;
}

static esp_err_t read_body(esp_http_client_handle_t h, resp_t* r, size_t limit, int64_t content_length) {
    if (content_length > 0 && (uint64_t)content_length > limit) return ESP_ERR_INVALID_SIZE;
    if (!resp_reserve(r, content_length > 0 ? (size_t)content_length : 8192)) return ESP_ERR_NO_MEM;
    for (;;) {
        if (cancelled()) return ESP_ERR_NOT_FINISHED;
        if (!resp_reserve(r, r->len + 4096)) return ESP_ERR_NO_MEM;
        int n = esp_http_client_read(h, (char*)r->data + r->len, 4096);
        if (n > 0) {
            r->len += (size_t)n;
            if (r->len > limit) return ESP_ERR_INVALID_SIZE;
            continue;
        }
        if (n == 0) break;
        return n == -ESP_ERR_HTTP_EAGAIN ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }
    r->data[r->len] = 0;
    return esp_http_client_is_complete_data_received(h) ? ESP_OK : ESP_FAIL;
}

/// 一次请求（含复用连接被关掉后的一次立即重连）。/ One request, reconnecting once if a reused socket died.
static esp_err_t http_req(const char* method, const char* url, const char* body, const char* referer, resp_t* r,
                          size_t limit, int timeout_ms, bool with_session) {
    resp_free(r);
    wait_gap(REQUEST_GAP_MS);
    if (cancelled()) return ESP_ERR_NOT_FINISHED;
    const int blen = body ? (int)strlen(body) : 0;
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if ((err = http_ensure()) != ESP_OK) return err;
        esp_http_client_handle_t h = s.http;
        const bool reused = s.warm;
        esp_http_client_set_url(h, url);
        esp_http_client_set_method(h, body ? HTTP_METHOD_POST : HTTP_METHOD_GET);
        esp_http_client_set_header(h, "Accept", "application/json, text/plain, */*");
        esp_http_client_set_header(h, "Origin", HOST);
        esp_http_client_set_header(h, "Referer", referer ? referer : DEFAULT_REFERER);
        build_cookie(with_session);
        if (s.cookie[0]) esp_http_client_set_header(h, "Cookie", s.cookie);
        else esp_http_client_delete_header(h, "Cookie");
        if (body) esp_http_client_set_header(h, "Content-Type", "application/json;charset=UTF-8");
        else esp_http_client_delete_header(h, "Content-Type");
        esp_http_client_set_timeout_ms(h, timeout_ms);
        s.conn_close = false;
        s.chunked = false;
        s.last_req_us = esp_timer_get_time();

        err = esp_http_client_open(h, blen);
        bool sent = err == ESP_OK && (blen == 0 || esp_http_client_write(h, body, blen) == blen);
        int64_t cl = sent ? esp_http_client_fetch_headers(h) : -1;
        if (!sent || cl < 0) {
            esp_http_client_close(h);
            s.warm = false;
            if (reused && attempt == 0 && cl != -ESP_ERR_HTTP_EAGAIN) continue;  // 旧连接失效，重连一次 / stale socket
            return cl == -ESP_ERR_HTTP_EAGAIN ? ESP_ERR_TIMEOUT : (err != ESP_OK ? err : ESP_FAIL);
        }
        r->status = esp_http_client_get_status_code(h);
        if (cl == 0 && !s.chunked) {
            // Content-Length: 0。客户端会把它当分块去等，所以直接收尾并断开。
            // Content-Length: 0. The client would wait for chunks, so finish here and drop the socket.
            err = resp_reserve(r, 0) ? ESP_OK : ESP_ERR_NO_MEM;
            if (err == ESP_OK) r->data[0] = 0;
            esp_http_client_close(h);
            s.warm = false;
            s.last_req_us = esp_timer_get_time();
            if (s.creds_dirty && s.vid[0] && s.skey[0]) save_creds();
            return err;
        }
        err = read_body(h, r, limit, cl);
        if (err != ESP_OK || s.conn_close) {
            esp_http_client_close(h);
            s.warm = false;
        } else {
            s.warm = true;
        }
        s.last_req_us = esp_timer_get_time();
        if (s.creds_dirty && s.vid[0] && s.skey[0]) save_creds();
        return err;
    }
    return err;
}

/// 带网络重试（CrossMux：最多 3 次，间隔 1s、2s）。/ With network retries (CrossMux: 3 tries, 1s/2s apart).
static esp_err_t http_req_retry(const char* method, const char* url, const char* body, const char* referer,
                                resp_t* r, size_t limit) {
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < NET_ATTEMPTS; ++i) {
        err = http_req(method, url, body, referer, r, limit, REQ_TIMEOUT_MS, true);
        if (err == ESP_OK || err == ESP_ERR_NOT_FINISHED || err == ESP_ERR_NO_MEM || err == ESP_ERR_INVALID_SIZE)
            return err;
        ESP_LOGW(TAG, "network retry %d: %s", i + 1, esp_err_to_name(err));
        http_drop();
        if (i + 1 < NET_ATTEMPTS) sleep_ms(NET_RETRY_BASE_MS * (i + 1));
    }
    return err;
}

// ============================================================================================
// JSON
// ============================================================================================
static void* json_malloc(size_t n) { return wr_malloc(n); }

// 大 JSON 节点放 PSRAM；释放仍是 free，与默认钩子兼容。/ Big JSON trees go to PSRAM; free stays compatible.
static cJSON* json_parse(const resp_t* r) {
    if (!r->data || !r->len) return NULL;
    cJSON_Hooks hooks = {json_malloc, free};
    cJSON_InitHooks(&hooks);
    cJSON* root = cJSON_ParseWithLength((const char*)r->data, r->len);
    cJSON_InitHooks(NULL);
    return root;
}

static int json_int(const cJSON* o, const char* key, int dflt) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsNumber(v)) return v->valueint;
    if (cJSON_IsBool(v)) return cJSON_IsTrue(v);
    if (cJSON_IsString(v) && v->valuestring) return atoi(v->valuestring);
    return dflt;
}

static double json_num(const cJSON* o, const char* key, double dflt) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsNumber(v)) return v->valuedouble;
    if (cJSON_IsString(v) && v->valuestring && v->valuestring[0]) return atof(v->valuestring);
    return dflt;
}

/// 字符串或数字都转成字符串（chapterUid、bookId 可能是数字）。/ String or number as text (ids may be numbers).
static bool json_text(const cJSON* o, const char* key, char* out, size_t cap) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    out[0] = 0;
    if (cJSON_IsString(v) && v->valuestring) wr_utf8_copy(out, cap, v->valuestring);
    else if (cJSON_IsNumber(v)) snprintf(out, cap, "%.0f", v->valuedouble);
    return out[0] != 0;
}

static int json_errcode(const cJSON* root) {
    int e = json_int(root, "errcode", 0);
    return e ? e : json_int(root, "errCode", 0);
}

static bool session_dead(const resp_t* r, const cJSON* root) {
    return r->status == 401 || r->status == 403 || (root && json_errcode(root) == -2012) ||
           (!root && wr_has_session_error(r->data, r->len));
}

// ============================================================================================
// 续期与带续期的 JSON 请求 / Renewal and JSON requests with renewal
// ============================================================================================
static esp_err_t renew_locked(void) {
    if (!s.vid[0] || !s.skey[0] || !s.rt[0]) return ESP_ERR_INVALID_STATE;
    resp_t r = {0};
    esp_err_t err = http_req_retry("POST", HOST "/web/login/renewal", "{\"rq\":\"%2Fweb%2Fbook%2Fread\",\"ql\":false}",
                                   DEFAULT_REFERER, &r, MAX_JSON_BYTES);
    if (err != ESP_OK) {
        resp_free(&r);
        return err;
    }
    cJSON* root = json_parse(&r);
    const bool ok = r.status == 200 && root && json_errcode(root) == 0 && json_int(root, "succ", 0) == 1 && s.vid[0] &&
                    s.skey[0];
    // AJie：5xx/429 或网关返回的非 JSON 只是服务器临时出错，不能因此清掉凭据逼用户重新扫码。
    // AJie: a 5xx/429 or a non-JSON gateway page is a transient server fault; it must not wipe the session.
    const bool transient = !ok && (r.status == 429 || r.status >= 500 || (r.status == 200 && !root));
    ESP_LOGI(TAG, "renewal: status=%d ok=%d transient=%d", r.status, ok, transient);
    cJSON_Delete(root);
    resp_free(&r);
    if (transient) return ESP_FAIL;
    if (!ok) {
        // CrossMux：续期失败即清凭据，需要重新扫码。/ CrossMux: a failed renewal clears the session.
        clear_creds();
        return ESP_ERR_INVALID_STATE;
    }
    save_creds();
    return ESP_OK;
}

/// GET/POST 一个 JSON 接口；会话失效时续期一次再试。/ JSON request; renews once on a dead session.
static esp_err_t api_json(const char* method, const char* path, const char* body, cJSON** out) {
    *out = NULL;
    char url[512];
    snprintf(url, sizeof(url), HOST "%s", path);
    for (int round = 0; round < 2; ++round) {
        resp_t r = {0};
        esp_err_t err = http_req_retry(method, url, body, DEFAULT_REFERER, &r, MAX_JSON_BYTES);
        if (err != ESP_OK) {
            resp_free(&r);
            return err;
        }
        cJSON* root = json_parse(&r);
        if (session_dead(&r, root)) {
            cJSON_Delete(root);
            resp_free(&r);
            if (round == 0) {
                const esp_err_t re = renew_locked();
                if (re == ESP_OK) continue;
                if (re != ESP_ERR_INVALID_STATE) return re;  // 续期临时失败：会话仍在 / transient: session kept
            }
            return ESP_ERR_INVALID_STATE;
        }
        const int status = r.status;
        resp_free(&r);
        if (status != 200 || !root) {
            cJSON_Delete(root);
            ESP_LOGW(TAG, "%s: status=%d", path, status);
            return ESP_ERR_INVALID_RESPONSE;
        }
        if (json_errcode(root) != 0) {
            ESP_LOGW(TAG, "%s: errcode=%d", path, json_errcode(root));
            cJSON_Delete(root);
            return ESP_ERR_INVALID_RESPONSE;
        }
        *out = root;
        return ESP_OK;
    }
    return ESP_ERR_INVALID_STATE;
}

// ============================================================================================
// 公共接口：凭据与登录 / Public API: credentials and login
// ============================================================================================
esp_err_t weread_init(void) {
    lock();
    esp_err_t err = load();
    unlock();
    return err;
}

bool weread_logged_in(void) {
    lock();
    load();
    bool ok = s.vid[0] && s.skey[0];
    unlock();
    return ok;
}

const char* weread_user_name(void) { return s.name; }

void weread_logout(void) {
    lock();
    load();
    clear_creds();
    s.login_uid[0] = 0;
    http_drop();
    unlock();
}

esp_err_t weread_login_begin(char* qr_url, size_t cap) {
    if (!qr_url || cap < 48) return ESP_ERR_INVALID_ARG;
    qr_url[0] = 0;
    lock();
    esp_err_t err = load();
    if (err != ESP_OK) goto out;
    s.cookie[0] = 0;  // 新登录不带旧会话 / a new login carries no old session
    s.login_uid[0] = 0;
    resp_t r = {0};
    err = http_req_retry("GET", HOST "/api/auth/getLoginUid", NULL, DEFAULT_REFERER, &r, MAX_JSON_BYTES);
    if (err == ESP_OK) {
        cJSON* root = json_parse(&r);
        char uid[sizeof(s.login_uid)];
        if (r.status == 200 && root && json_text(root, "uid", uid, sizeof(uid))) {
            char enc[sizeof(uid) * 3];
            if (wr_url_encode(uid, enc, sizeof(enc)) &&
                snprintf(qr_url, cap, HOST "/web/confirm?uid=%s", enc) < (int)cap) {
                memcpy(s.login_uid, uid, sizeof(uid));
                s.login_started_us = esp_timer_get_time();
                s.last_poll_us = 0;
            } else {
                qr_url[0] = 0;
                err = ESP_ERR_INVALID_SIZE;
            }
        } else {
            err = ESP_ERR_INVALID_RESPONSE;
        }
        cJSON_Delete(root);
    }
    resp_free(&r);
out:
    unlock();
    return err;
}

static bool contains_ci(const char* hay, const char* needle) {
    for (; hay && *hay; ++hay) {
        size_t i = 0;
        while (needle[i] && tolower((uint8_t)hay[i]) == tolower((uint8_t)needle[i])) ++i;
        if (!needle[i]) return true;
    }
    return false;
}

weread_login_state_t weread_login_poll(int timeout_ms) {
    lock();
    weread_login_state_t st = WEREAD_LOGIN_ERROR;
    if (load() != ESP_OK || !s.login_uid[0]) goto out;
    if (timeout_ms < 1000) timeout_ms = 1000;
    int64_t now = esp_timer_get_time();
    if ((now - s.login_started_us) / 1000 > LOGIN_TOTAL_MS) {
        s.login_uid[0] = 0;
        st = WEREAD_LOGIN_EXPIRED;
        goto out;
    }
    // 服务端若立刻返回，也别把它刷爆。/ Do not hammer the server if it answers immediately.
    if (s.last_poll_us) {
        int64_t wait = LOGIN_POLL_GAP_MS - (now - s.last_poll_us) / 1000;
        if (wait > timeout_ms) {
            sleep_ms(timeout_ms);
            st = WEREAD_LOGIN_WAITING;
            goto out;
        }
        if (wait > 0) sleep_ms(wait);
    }
    s.last_poll_us = esp_timer_get_time();
    char enc[sizeof(s.login_uid) * 3], url[600];
    wr_url_encode(s.login_uid, enc, sizeof(enc));
    snprintf(url, sizeof(url), HOST "/api/auth/getLoginInfo?uid=%s&otp=", enc);
    resp_t r = {0};
    esp_err_t err = http_req("GET", url, NULL, DEFAULT_REFERER, &r, MAX_JSON_BYTES, timeout_ms, false);
    if (err == ESP_ERR_TIMEOUT) {
        // 长轮询超时：还在等扫码。/ Long-poll timeout: still waiting for the scan.
        http_drop();
        st = WEREAD_LOGIN_WAITING;
        resp_free(&r);
        goto out;
    }
    if (err != ESP_OK) {
        http_drop();
        resp_free(&r);
        goto out;
    }
    cJSON* root = json_parse(&r);
    if (r.status != 200 || !root) {
        st = WEREAD_LOGIN_ERROR;
    } else if (json_errcode(root) == -2012) {
        s.login_uid[0] = 0;
        st = WEREAD_LOGIN_EXPIRED;
    } else if (json_int(root, "succeed", 0) == 1 || json_int(root, "succ", 0) == 1) {
        char vid[sizeof(s.vid)] = "", skey[sizeof(s.skey)] = "", rt[sizeof(s.rt)] = "", name[sizeof(s.name)] = "";
        if (!json_text(root, "webLoginVid", vid, sizeof(vid)) && !json_text(root, "vid", vid, sizeof(vid)))
            json_text(root, "userVid", vid, sizeof(vid));
        json_text(root, "accessToken", skey, sizeof(skey));
        json_text(root, "refreshToken", rt, sizeof(rt));
        if (!json_text(root, "name", name, sizeof(name))) json_text(root, "nickName", name, sizeof(name));
        if (vid[0] && skey[0] && wr_safe_token(vid)) {
            strcpy(s.vid, vid);
            strcpy(s.skey, skey);
            if (rt[0]) strcpy(s.rt, rt);
            if (name[0]) strcpy(s.name, name);
            wr_cookie_merge(s.cookie, sizeof(s.cookie), "wr_vid", 6, s.vid, strlen(s.vid));
            wr_cookie_merge(s.cookie, sizeof(s.cookie), "wr_skey", 7, s.skey, strlen(s.skey));
            save_creds();
            s.login_uid[0] = 0;
            st = WEREAD_LOGIN_OK;
            ESP_LOGI(TAG, "login ok");
        } else {
            st = WEREAD_LOGIN_ERROR;
        }
    } else {
        char code[64] = "";
        json_text(root, "logicCode", code, sizeof(code));
        if (!code[0] || !strcmp(code, "LOGIN_TIMEOUT")) st = WEREAD_LOGIN_WAITING;
        else if (contains_ci(code, "SCAN")) st = WEREAD_LOGIN_SCANNED;  // 未经实测 / unverified
        else if (contains_ci(code, "EXPIRE") || contains_ci(code, "INVALID")) {
            s.login_uid[0] = 0;
            st = WEREAD_LOGIN_EXPIRED;
        } else {
            ESP_LOGW(TAG, "login logicCode=%s", code);
            st = WEREAD_LOGIN_ERROR;
        }
    }
    cJSON_Delete(root);
    resp_free(&r);
out:
    unlock();
    return st;
}

esp_err_t weread_renew(void) {
    lock();
    esp_err_t err = load();
    if (err == ESP_OK) err = renew_locked();
    unlock();
    return err;
}

// ============================================================================================
// 书架 / Shelf
// ============================================================================================
static void normalize_cover(const char* in, char* out, size_t cap) {
    out[0] = 0;
    if (!in || !in[0]) return;
    if (!strncmp(in, "//", 2)) snprintf(out, cap, "https:%s", in);
    else if (!strncmp(in, "http://", 7)) snprintf(out, cap, "https://%s", in + 7);
    else if (!strncmp(in, "https://", 8)) wr_utf8_copy(out, cap, in);
    // 字符不合格的地址丢掉。/ Drop URLs with unsafe characters.
    for (const char* p = out; *p; ++p)
        if ((uint8_t)*p <= 0x20 || *p == '"' || *p == '\'' || *p == '<' || *p == '>' || *p == '\\') {
            out[0] = 0;
            return;
        }
}

esp_err_t weread_shelf(weread_book_t* out, int cap, int* count) {
    if (count) *count = 0;
    if (!out || cap <= 0 || !count) return ESP_ERR_INVALID_ARG;
    lock();
    esp_err_t err = load();
    if (err == ESP_OK && !(s.vid[0] && s.skey[0])) err = ESP_ERR_INVALID_STATE;
    cJSON* root = NULL;
    if (err == ESP_OK) err = api_json("GET", "/web/shelf/sync", NULL, &root);
    if (err != ESP_OK) goto out;
    const cJSON* books = cJSON_GetObjectItemCaseSensitive(root, "books");
    const cJSON* progress = cJSON_GetObjectItemCaseSensitive(root, "bookProgress");
    int total = cJSON_IsArray(books) ? cJSON_GetArraySize(books) : 0;
    weread_book_t* all = total ? wr_malloc(sizeof(*all) * (size_t)total) : NULL;
    if (total && !all) {
        err = ESP_ERR_NO_MEM;
        goto out;
    }
    int n = 0;
    const cJSON* b;
    cJSON_ArrayForEach(b, books) {
        weread_book_t* k = &all[n];
        memset(k, 0, sizeof(*k));
        if (!json_text(b, "bookId", k->book_id, sizeof(k->book_id)) || !wr_safe_token(k->book_id)) continue;
        json_text(b, "title", k->title, sizeof(k->title));
        json_text(b, "author", k->author, sizeof(k->author));
        char cover[512];
        json_text(b, "cover", cover, sizeof(cover));
        normalize_cover(cover, k->cover_url, sizeof(k->cover_url));
        double t = json_num(b, "readUpdateTime", 0);
        if (t <= 0) t = json_num(b, "updateTime", 0);
        k->read_time = t > 0 && t < 4294967295.0 ? (uint32_t)t : 0;
        k->finished = json_int(b, "finishReading", 0) != 0;
        char fmt[16];
        k->is_txt = json_text(b, "format", fmt, sizeof(fmt)) && !strcmp(fmt, "txt");  // 未经实测 / unverified
        k->progress_pct = -1;
        const cJSON* p;
        cJSON_ArrayForEach(p, progress) {
            char id[WEREAD_ID_MAX];
            if (json_text(p, "bookId", id, sizeof(id)) && !strcmp(id, k->book_id)) {
                double pct = json_num(p, "progress", -1);
                if (pct >= 0 && pct <= 100) k->progress_pct = (int)(pct + 0.5);
                break;
            }
        }
        ++n;
    }
    // 按最近阅读时间倒序（插入排序，稳定）。/ Newest read first (stable insertion sort).
    for (int i = 1; i < n; ++i) {
        weread_book_t tmp = all[i];
        int j = i;
        while (j > 0 && all[j - 1].read_time < tmp.read_time) {
            all[j] = all[j - 1];
            --j;
        }
        all[j] = tmp;
    }
    *count = n < cap ? n : cap;
    if (*count) memcpy(out, all, sizeof(*all) * (size_t)*count);
    WR_FREE(all);
    ESP_LOGI(TAG, "shelf: %d books (%d returned)", n, *count);
out:
    cJSON_Delete(root);
    unlock();
    return err;
}

esp_err_t weread_download(const char* url, uint8_t** data, size_t* len, size_t limit) {
    if (data) *data = NULL;
    if (len) *len = 0;
    if (!url || !data || !len || !limit) return ESP_ERR_INVALID_ARG;
    char fixed[WEREAD_URL_MAX + 16];
    normalize_cover(url, fixed, sizeof(fixed));
    if (!fixed[0]) return ESP_ERR_INVALID_ARG;
    lock();
    resp_t r = {0};
    esp_err_t err = ESP_OK;
    // 封面在 CDN 上，单独一个短连接，不带 Cookie。/ Covers live on a CDN: separate connection, no cookies.
    esp_http_client_config_t cfg = {
        .url = fixed,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = REQ_TIMEOUT_MS,
        .buffer_size = 4096,
        .user_agent = WR_USER_AGENT,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) {
        err = ESP_ERR_NO_MEM;
        goto out;
    }
    for (int redirects = 0;; ++redirects) {
        err = esp_http_client_open(h, 0);
        int64_t cl = err == ESP_OK ? esp_http_client_fetch_headers(h) : -1;
        if (err != ESP_OK || cl < 0) {
            err = err != ESP_OK ? err : ESP_FAIL;
            break;
        }
        int status = esp_http_client_get_status_code(h);
        if (status >= 301 && status <= 308 && status != 304 && redirects < 5) {
            esp_http_client_flush_response(h, NULL);
            if (esp_http_client_set_redirection(h) != ESP_OK) {
                err = ESP_ERR_INVALID_RESPONSE;
                break;
            }
            continue;
        }
        if (status != 200) {
            err = ESP_ERR_INVALID_RESPONSE;
            break;
        }
        r.status = status;
        err = read_body(h, &r, limit, cl);
        break;
    }
    esp_http_client_cleanup(h);
    if (err == ESP_OK) {
        const bool jpeg = r.len > 3 && r.data[0] == 0xFF && r.data[1] == 0xD8 && r.data[2] == 0xFF;
        const bool png = r.len > 8 && !memcmp(r.data, "\x89PNG\r\n\x1a\n", 8);
        if (!jpeg && !png) err = ESP_ERR_INVALID_RESPONSE;
    }
    if (err == ESP_OK) {
        *data = r.data;
        *len = r.len;
        r.data = NULL;
    }
out:
    resp_free(&r);
    unlock();
    return err;
}

// ============================================================================================
// 目录 / Table of contents
// ============================================================================================
static const cJSON* find_array(const cJSON* node, int depth) {
    if (!node || depth > 6) return NULL;
    const cJSON* c;
    cJSON_ArrayForEach(c, node) {
        if (cJSON_IsArray(c) && c->string && (!strcmp(c->string, "updated") || !strcmp(c->string, "chapterInfos")))
            return c;
    }
    cJSON_ArrayForEach(c, node) {
        if (cJSON_IsObject(c) || cJSON_IsArray(c)) {
            const cJSON* f = find_array(c, depth + 1);
            if (f) return f;
        }
    }
    return NULL;
}

static esp_err_t fetch_toc(const char* book_id, toc_entry_t** out, size_t* count) {
    *out = NULL;
    *count = 0;
    char body[128];
    snprintf(body, sizeof(body), "{\"bookIds\":[\"%s\"]}", book_id);
    cJSON* root = NULL;
    esp_err_t err = api_json("POST", "/web/book/chapterInfos", body, &root);
    if (err != ESP_OK) return err;
    const cJSON* arr = find_array(root, 0);
    int n = arr ? cJSON_GetArraySize(arr) : 0;
    toc_entry_t* t = n ? wr_malloc(sizeof(*t) * (size_t)n) : NULL;
    if (!n || !t) {
        cJSON_Delete(root);
        WR_FREE(t);
        return n ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_RESPONSE;
    }
    size_t k = 0;
    const cJSON* c;
    cJSON_ArrayForEach(c, arr) {
        toc_entry_t* e = &t[k];
        memset(e, 0, sizeof(*e));
        if (!json_text(c, "chapterUid", e->ref.uid, sizeof(e->ref.uid)) || !wr_safe_token(e->ref.uid)) continue;
        double idx = json_num(c, "chapterIdx", (double)(k + 1));
        e->ref.idx = idx >= 0 ? (uint32_t)idx : 0;
        json_text(c, "title", e->ref.title, sizeof(e->ref.title));
        e->paid = json_int(c, "paid", 0) != 0;
        ++k;
    }
    cJSON_Delete(root);
    if (!k) {
        WR_FREE(t);
        return ESP_ERR_INVALID_RESPONSE;
    }
    *out = t;
    *count = k;
    return ESP_OK;
}

// ============================================================================================
// 章节下载 / Chapter download
// ============================================================================================
// AJie 健壮性改造（相对 CrossMux 的单次流程）：
//   * 每章网络错误、服务器 5xx/429 等非 200 回应各自重试 3 次，退避 1/2/4 秒（429 再乘 4）；
//     重试前若 Wi-Fi 掉线，先等它重连（最多 30 秒）。
//   * 每章下好立刻写到 <挂载点>/.ajie/wrdl/<bookId>/<uid>.x（无权限的写 .s 标记），失败或取消都保留，
//     下次进来跳过这些章节接着下；全部完成后再一次性打包成 EPUB 并删掉工作目录。
//   * 失败原因（哪一章、HTTP 码、底层错误）记在 s_dl 里给界面显示，并逐请求打 "weread dl" 日志。
// AJie robustness changes (over CrossMux's single pass):
//   * Per chapter, network errors and non-200 replies (5xx/429 ...) are retried 3 times with 1/2/4 s
//     backoff (x4 for 429); a dropped Wi-Fi is awaited (up to 30 s) before retrying.
//   * Each chapter is written to <mount>/.ajie/wrdl/<bookId>/<uid>.x as soon as it arrives (a .s marker
//     for no-access chapters), kept on failure or cancel, and skipped by the next run; once all are in, the
//     EPUB is packaged in one go and the work directory removed.
//   * The failure (which chapter, HTTP code, low-level error) is kept in s_dl for the UI, and every request
//     logs a "weread dl" line.
// ============================================================================================
#define CHAPTER_RETRIES 3          ///< 网络/服务器错误每章重试次数 / retries per chapter for network/server errors
#define NET_WAIT_MS 30000          ///< 重试前等 Wi-Fi 重连的上限 / max wait for Wi-Fi before a retry
#define CLOCK_WAIT_MS 20000        ///< 开始前等对时的上限 / max wait for the clock before starting
#define MIN_FREE_BYTES (1U << 20)  ///< 开始下载至少要这么多空间 / free space needed to start
#define WORK_SUB "/.ajie/wrdl"

static weread_dl_status_t s_dl;
static weread_progress_cb_t s_cb;
static void* s_cb_user;
static int s_cb_done;

void weread_cache_status(weread_dl_status_t* out) {
    if (out) *out = s_dl;
}

static void notify(void) {
    if (s_cb) s_cb(s_cb_done, s_dl.total, s_cb_user);
}

static void dl_fail(weread_dl_reason_t reason, int chapter, int http, esp_err_t err) {
    s_dl.reason = reason;
    s_dl.chapter = chapter;
    if (http) s_dl.http_status = http;
    s_dl.err = err;
    s_dl.retry = 0;
    s_dl.offline = false;
    ESP_LOGE(TAG, "weread dl FAIL reason=%d ch=%d/%d http=%d err=%s", (int)reason, chapter, s_dl.total, http,
             esp_err_to_name(err));
}

/// STA 有链路且有地址。/ The station link is up and has an address.
static bool net_up(void) {
    esp_netif_t* n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    return n && esp_netif_is_netif_up(n) && esp_netif_get_ip_info(n, &ip) == ESP_OK && ip.ip.addr != 0;
}

/// 等 Wi-Fi 回来（重连由传书服务的 service_poll 驱动）。/ Wait for Wi-Fi (reconnects are driven by service_poll).
static bool wait_net(int64_t ms) {
    if (net_up()) return true;
    s_dl.offline = true;
    notify();
    ESP_LOGW(TAG, "weread dl wifi down, waiting up to %lld ms", (long long)ms);
    while (ms > 0 && !cancelled() && !net_up()) {
        sleep_ms(500);
        ms -= 500;
    }
    s_dl.offline = false;
    notify();
    return net_up();
}

static void log_heap(char* out, size_t cap) {
    snprintf(out, cap, "int=%u/%u psram=%u stack=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

typedef enum { RESP_CONTENT, RESP_AUTH, RESP_RETRY, RESP_ERROR } resp_class_t;

static resp_class_t classify(const resp_t* r) {
    // 同 CrossMux classifyChapterResponse；403 可能是没买，不当会话过期。
    // As CrossMux classifyChapterResponse; 403 may mean "not purchased", not an expired session.
    if (r->status == 401) return RESP_AUTH;
    if (r->status == 403 || (r->status == 200 && wr_is_empty_object(r->data, r->len))) return RESP_RETRY;
    return r->status == 200 ? RESP_CONTENT : RESP_ERROR;
}

typedef struct {
    const char* book_id;
    const toc_entry_t* ch;
    int no;  ///< 章节号（从 1 起，日志与界面用）/ chapter number (1-based, for logs and UI)
    char referer[256];
} ch_ctx_t;

/// 单次请求并打一行 weread dl 日志。/ One request plus a "weread dl" log line.
static esp_err_t ch_req(const ch_ctx_t* c, const char* stage, const char* url, const char* body, resp_t* r,
                        size_t limit) {
    const int64_t t0 = esp_timer_get_time();
    esp_err_t err = http_req(body ? "POST" : "GET", url, body, c->referer, r, limit, REQ_TIMEOUT_MS, true);
    char heap[96];
    log_heap(heap, sizeof(heap));
    ESP_LOGI(TAG, "weread dl ch=%d/%d uid=%s st=%s http=%d bytes=%u ms=%lld err=%s %s", c->no, s_dl.total,
             c->ch->ref.uid, stage, r->status, (unsigned)r->len, (long long)((esp_timer_get_time() - t0) / 1000),
             esp_err_to_name(err), heap);
    if (r->status) s_dl.http_status = r->status;
    return err;
}

static esp_err_t post_shard(const ch_ctx_t* c, const char* endpoint, const char* psvts, resp_t* r) {
    char body[1024], url[96];
    if (!wr_make_content_body(c->book_id, c->ch->ref.uid, psvts, (uint32_t)time(NULL), esp_random() % 10000, body,
                              sizeof(body)))
        return ESP_ERR_INVALID_ARG;
    snprintf(url, sizeof(url), HOST "%s", endpoint);
    return ch_req(c, endpoint + sizeof("/web/book/chapter/") - 1, url, body, r, MAX_SHARD_BYTES);
}

typedef enum { CH_OK, CH_SKIP, CH_WHOLE_BOOK } ch_result_t;

typedef struct {
    char* xhtml;
    size_t xhtml_len;
    uint8_t* zip;  ///< 整本 EPUB（PK 开头）/ whole-book EPUB (starts with PK)
    size_t zip_len;
} ch_out_t;

/// 一轮尝试的结论。/ Outcome of one attempt.
typedef enum {
    TRY_DONE,   ///< 拿到内容（或整本 ZIP）/ got content (or a whole ZIP)
    TRY_NOACC,  ///< 明确没有权限，直接跳过 / clearly no access: skip now
    TRY_SOFT,   ///< 403/空对象/试读壳/校验失败：重试后跳过 / 403, {}, preview shell, bad shard: retry then skip
    TRY_AUTH,   ///< 会话失效 / session dead
    TRY_NET,    ///< 传输失败 / transport failure
    TRY_HTTP,   ///< 非 200 回应 / non-200 reply
    TRY_FATAL,  ///< 内存不足、参数错、取消 / out of memory, bad argument, cancel
} try_t;

static bool is_zip(const uint8_t* d, size_t n) { return n >= 4 && d[0] == 'P' && d[1] == 'K' && d[2] == 3 && d[3] == 4; }

static try_t from_err(esp_err_t err) {
    if (err == ESP_ERR_NOT_FINISHED || err == ESP_ERR_NO_MEM || err == ESP_ERR_INVALID_ARG || err == ESP_ERR_INVALID_SIZE)
        return TRY_FATAL;
    return TRY_NET;  // 超时、连接失败、读到一半断开 / timeouts, connect failures, truncated bodies
}

static try_t from_class(resp_class_t k) {
    return k == RESP_AUTH ? TRY_AUTH : k == RESP_RETRY ? TRY_SOFT : k == RESP_ERROR ? TRY_HTTP : TRY_DONE;
}

/// 一轮：阅读页（psvts）→ e_0 →（t_0,t_1 | e_1,e_3）→ 解码。/ One pass: reader page -> e_0 -> shards -> decode.
static try_t fetch_once(const ch_ctx_t* c, char* psvts, esp_err_t* err, ch_result_t* result, ch_out_t* out) {
    resp_t a = {0}, b = {0}, d = {0};
    try_t t = TRY_DONE;
    *err = ESP_OK;
    // 1) 阅读页拿 psvts；跳转多半是登录失效。/ 1) Reader page for psvts; a redirect usually means a dead session.
    if (!psvts[0]) {
        if ((*err = ch_req(c, "reader", c->referer, NULL, &a, MAX_PAGE_BYTES)) != ESP_OK) {
            t = from_err(*err);
            goto done;
        }
        if (a.status == 401 || (a.status >= 301 && a.status <= 308)) t = TRY_AUTH;
        else if (a.status == 403 || (a.status == 200 && !wr_find_token(a.data, a.len, "psvts", psvts, PSVTS_CAP)))
            t = TRY_SOFT;
        else if (a.status != 200) t = TRY_HTTP;
        resp_free(&a);
        if (t != TRY_DONE) goto done;
    }
    // 2) e_0：EPUB 首片，或文本书的元数据 JSON，或整本 ZIP。/ 2) e_0: first EPUB shard, txt metadata or a whole ZIP.
    if ((*err = post_shard(c, "/web/book/chapter/e_0", psvts, &a)) != ESP_OK) {
        t = from_err(*err);
        goto done;
    }
    if ((t = from_class(classify(&a))) != TRY_DONE) goto done;
    bool plain = false;
    const uint8_t* shards[3] = {0};
    size_t lens[3] = {0}, count = 0;
    if (wr_is_json_object(a.data, a.len)) {
        char probe[64];
        if (wr_has_session_error(a.data, a.len)) {
            t = TRY_AUTH;
            goto done;
        }
        if (!wr_find_token(a.data, a.len, "bookId", probe, sizeof(probe))) {
            // 不认识的 JSON（多半是无权限）：跳过本章。/ Unknown JSON (likely no access): skip this chapter.
            ESP_LOGW(TAG, "weread dl ch=%d json %.*s", c->no, (int)(a.len < 120 ? a.len : 120), (char*)a.data);
            t = TRY_NOACC;
            goto done;
        }
        // 文本书：t_0 + t_1。/ Plain-text book: t_0 + t_1.
        plain = true;
        if ((*err = post_shard(c, "/web/book/chapter/t_0", psvts, &a)) != ESP_OK) {
            t = from_err(*err);
            goto done;
        }
        if ((t = from_class(classify(&a))) != TRY_DONE) goto done;
        if ((*err = post_shard(c, "/web/book/chapter/t_1", psvts, &b)) != ESP_OK) {
            t = from_err(*err);
            goto done;
        }
        if ((t = from_class(classify(&b))) != TRY_DONE) goto done;
        if (!wr_shard_valid(a.data, a.len) || !wr_shard_valid(b.data, b.len)) goto integrity;
        shards[0] = a.data, lens[0] = a.len, shards[1] = b.data, lens[1] = b.len, count = 2;
    } else if (is_zip(a.data, a.len)) {
        out->zip = a.data, out->zip_len = a.len, a.data = NULL;
        *result = CH_WHOLE_BOOK;
        goto done;
    } else {
        if (!wr_shard_valid(a.data, a.len)) goto integrity;
        if ((*err = post_shard(c, "/web/book/chapter/e_1", psvts, &b)) != ESP_OK) {
            t = from_err(*err);
            goto done;
        }
        if ((t = from_class(classify(&b))) != TRY_DONE) goto done;
        if ((*err = post_shard(c, "/web/book/chapter/e_3", psvts, &d)) != ESP_OK) {
            t = from_err(*err);
            goto done;
        }
        if ((t = from_class(classify(&d))) != TRY_DONE) goto done;
        if (!wr_shard_valid(b.data, b.len) || !wr_shard_valid(d.data, d.len)) goto integrity;
        shards[0] = a.data, lens[0] = a.len, shards[1] = b.data, lens[1] = b.len, shards[2] = d.data,
        lens[2] = d.len, count = 3;
    }
    // 3) 合并解码。/ 3) Combine and decode.
    {
        size_t dl = 0;
        uint8_t* dec = wr_decode_shards(shards, lens, count, &dl);
        resp_free(&a);
        resp_free(&b);
        resp_free(&d);
        if (!dec) goto integrity;
        if (!plain && is_zip(dec, dl)) {
            out->zip = dec, out->zip_len = dl;
            *result = CH_WHOLE_BOOK;
            goto done;
        }
        if (!plain && c->ch->paid && !wr_html_has_allowed_tag(dec, dl)) {
            // 付费章节只回了试读壳（同 CrossMux shouldRetryPaidPreview）。/ Paid preview shell (shouldRetryPaidPreview).
            WR_FREE(dec);
            ESP_LOGW(TAG, "weread dl ch=%d paid preview shell", c->no);
            t = TRY_SOFT;
            goto done;
        }
        out->xhtml = plain ? wr_xhtml_from_text(dec, dl, c->ch->ref.title, &out->xhtml_len)
                           : wr_xhtml_from_html(dec, dl, c->ch->ref.title, &out->xhtml_len);
        WR_FREE(dec);
        if (!out->xhtml) {
            *err = ESP_ERR_NO_MEM;
            t = TRY_FATAL;
            goto done;
        }
        *result = CH_OK;
        goto done;
    }
integrity:
    ESP_LOGW(TAG, "weread dl ch=%d uid=%s shard integrity failed", c->no, c->ch->ref.uid);
    t = TRY_SOFT;
done:
    resp_free(&a);
    resp_free(&b);
    resp_free(&d);
    return t;
}

/// 下载并解码一章（含重试、续期、等网）。psvts 跨章复用，失败时清空。
/// Fetch and decode one chapter (retries, renewal, waiting for Wi-Fi). psvts is reused across chapters.
static esp_err_t fetch_chapter(ch_ctx_t* c, char* psvts, int soft_max, ch_result_t* result, ch_out_t* out) {
    memset(out, 0, sizeof(*out));
    *result = CH_SKIP;
    if (!wr_reader_url(c->book_id, c->ch->ref.uid, c->referer, sizeof(c->referer))) return ESP_ERR_INVALID_ARG;
    bool renewed = false;
    int soft = 0, hard = 0;
    const int64_t t0 = esp_timer_get_time();
    for (;;) {
        if (cancelled()) return ESP_ERR_NOT_FINISHED;
        esp_err_t err = ESP_OK;
        s_dl.http_status = 0;
        const try_t t = fetch_once(c, psvts, &err, result, out);
        int64_t delay = 0;
        switch (t) {
            case TRY_DONE:
                ESP_LOGI(TAG, "weread dl ch=%d/%d done res=%s bytes=%u soft=%d hard=%d ms=%lld", c->no, s_dl.total,
                         *result == CH_WHOLE_BOOK ? "zip" : "ok",
                         (unsigned)(out->xhtml ? out->xhtml_len : out->zip_len), soft, hard,
                         (long long)((esp_timer_get_time() - t0) / 1000));
                s_dl.retry = 0;
                return ESP_OK;
            case TRY_NOACC:
                ESP_LOGW(TAG, "weread dl ch=%d/%d skipped (no access)", c->no, s_dl.total);
                return ESP_OK;
            case TRY_SOFT:
                psvts[0] = 0;
                if (++soft >= soft_max) {
                    ESP_LOGW(TAG, "weread dl ch=%d/%d skipped after %d tries", c->no, s_dl.total, soft);
                    s_dl.retry = 0;
                    return ESP_OK;  // *result 仍是 CH_SKIP / *result stays CH_SKIP
                }
                delay = NET_RETRY_BASE_MS << (soft - 1);
                break;
            case TRY_AUTH:
                psvts[0] = 0;
                if (!renewed) {
                    renewed = true;
                    err = renew_locked();
                    if (err == ESP_OK) continue;
                    if (err == ESP_ERR_INVALID_STATE) {
                        dl_fail(WEREAD_DL_AUTH, c->no, 0, err);
                        return err;
                    }
                    // 续期本身遇到网络错误：按网络错误重试。/ Renewal hit a network error: retry as such.
                    renewed = false;
                    goto hard_retry;
                }
                dl_fail(WEREAD_DL_AUTH, c->no, 0, ESP_ERR_INVALID_STATE);
                return ESP_ERR_INVALID_STATE;
            case TRY_NET:
            case TRY_HTTP:
            hard_retry:
                psvts[0] = 0;
                http_drop();
                if (++hard > CHAPTER_RETRIES) {
                    if (t == TRY_HTTP) {
                        dl_fail(WEREAD_DL_HTTP, c->no, s_dl.http_status, ESP_ERR_INVALID_RESPONSE);
                        return ESP_ERR_INVALID_RESPONSE;
                    }
                    dl_fail(WEREAD_DL_NETWORK, c->no, 0, err ? err : ESP_FAIL);
                    return err ? err : ESP_FAIL;
                }
                delay = NET_RETRY_BASE_MS << (hard - 1);
                if (t == TRY_HTTP && s_dl.http_status == 429) delay *= 4;  // 限流多等等 / back off harder when throttled
                break;
            case TRY_FATAL:
            default:
                if (err == ESP_ERR_NOT_FINISHED) return err;
                dl_fail(err == ESP_ERR_NO_MEM ? WEREAD_DL_NO_MEMORY : WEREAD_DL_PROTOCOL, c->no, 0, err);
                return err ? err : ESP_FAIL;
        }
        s_dl.retry = soft + hard;
        ESP_LOGW(TAG, "weread dl ch=%d/%d retry soft=%d hard=%d in %lld ms (http=%d err=%s)", c->no, s_dl.total, soft,
                 hard, (long long)delay, s_dl.http_status, esp_err_to_name(err));
        notify();
        sleep_ms(delay);
        if (t == TRY_NET || t == TRY_HTTP) (void)wait_net(NET_WAIT_MS);
    }
}

// ---- 文件 / Files ----
static bool write_file(const char* path, const void* data, size_t len) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;
    if (!ok) remove(path);
    return ok;
}

/// 先写 .part 再改名；FAT 改名前要删旧文件。/ Write .part then rename; FAT needs the old file removed first.
static bool commit_file(const char* part, const char* final_path) {
    remove(final_path);
    if (rename(part, final_path) != 0) {
        remove(part);
        return false;
    }
    return true;
}

static bool exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0;
}

/// 路径所在 FAT 卷的剩余字节；查不到返回 UINT64_MAX（不拦）。/ Free bytes on the path's FAT volume; UINT64_MAX if unknown.
static uint64_t fs_free(const char* path) {
    char mount[24];
    const char* slash = path[0] == '/' ? strchr(path + 1, '/') : NULL;
    size_t n = slash ? (size_t)(slash - path) : strlen(path);
    if (!n || n >= sizeof(mount)) return UINT64_MAX;
    memcpy(mount, path, n);
    mount[n] = 0;
    uint64_t total = 0, free_bytes = 0;
    return esp_vfs_fat_info(mount, &total, &free_bytes) == ESP_OK ? free_bytes : UINT64_MAX;
}

/// 写失败时分清是满了还是坏了。/ On a write failure, tell "full" from "broken".
static void storage_fail(const char* path, size_t need, int chapter) {
    const uint64_t f = fs_free(path);
    dl_fail(f != UINT64_MAX && f < (uint64_t)need + 65536 ? WEREAD_DL_NO_SPACE : WEREAD_DL_STORAGE, chapter, 0, ESP_FAIL);
}

/// 工作目录 <挂载点>/.ajie/wrdl/<bookId>，create 时逐级建。/ Work dir; created level by level when asked.
static bool work_dir(const char* out_dir, const char* book_id, char* out, size_t cap, bool create) {
    const char* slash = out_dir[0] == '/' ? strchr(out_dir + 1, '/') : NULL;
    int mount = slash ? (int)(slash - out_dir) : (int)strlen(out_dir);
    if (snprintf(out, cap, "%.*s" WORK_SUB "/%s", mount, out_dir, book_id) >= (int)cap) return false;
    if (create) {
        char p[160];
        snprintf(p, sizeof(p), "%.*s/.ajie", mount, out_dir);
        mkdir(p, 0775);
        snprintf(p, sizeof(p), "%.*s" WORK_SUB, mount, out_dir);
        mkdir(p, 0775);
        mkdir(out, 0775);
        struct stat st;
        return stat(out, &st) == 0 && S_ISDIR(st.st_mode);
    }
    return true;
}

static void chapter_path(const char* wd, const char* uid, const char* ext, char* out, size_t cap) {
    snprintf(out, cap, "%s/%s%s", wd, uid, ext);
}

/// 删掉工作目录里的所有文件和目录本身。/ Remove every file in the work dir, then the dir itself.
static void remove_work_dir(const char* wd) {
    DIR* d = opendir(wd);
    if (d) {
        struct dirent* e;
        char p[200];
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            if (snprintf(p, sizeof(p), "%s/%s", wd, e->d_name) < (int)sizeof(p)) remove(p);
        }
        closedir(d);
    }
    rmdir(wd);
}

int weread_cache_partial(const char* book_id, const char* out_dir) {
    if (!out_dir || !wr_safe_token(book_id)) return 0;
    char wd[160];
    if (!work_dir(out_dir, book_id, wd, sizeof(wd), false)) return 0;
    DIR* d = opendir(wd);
    if (!d) return 0;
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name);
        if (l > 2 && !strcmp(e->d_name + l - 2, ".x")) ++n;
    }
    closedir(d);
    return n;
}

/// 读整个文件到 PSRAM（调用方 WR_FREE）。/ Read a whole file into PSRAM (caller WR_FREEs).
static char* read_all(const char* path, size_t* len) {
    *len = 0;
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    struct stat st;
    char* buf = NULL;
    if (fstat(fileno(f), &st) == 0 && st.st_size > 0 && (uint64_t)st.st_size <= MAX_SHARD_BYTES) {
        buf = wr_malloc((size_t)st.st_size + 1);
        if (buf && fread(buf, 1, (size_t)st.st_size, f) == (size_t)st.st_size) {
            buf[st.st_size] = 0;
            *len = (size_t)st.st_size;
        } else {
            WR_FREE(buf);
            buf = NULL;
        }
    }
    fclose(f);
    return buf;
}

static esp_err_t write_sidecar(const char* epub_path, const char* book_id, const char* title, const wr_chapter_ref_t* refs,
                               size_t n) {
    char path[320], part[330];
    snprintf(path, sizeof(path), "%s.weread.json", epub_path);
    snprintf(part, sizeof(part), "%s.part", path);
    size_t len = 0;
    char* json = wr_sidecar_build(book_id, title, refs, n, &len);
    if (!json) return ESP_ERR_NO_MEM;
    bool ok = write_file(part, json, len) && commit_file(part, path);
    WR_FREE(json);
    if (!ok) return ESP_FAIL;
    save_sidecar_path(book_id, path);
    return ESP_OK;
}

/// 低层错误码映射到界面原因（目录等非章节阶段）。/ Map a low-level error to a UI reason (TOC and other stages).
static void fail_from_err(esp_err_t err, int chapter) {
    if (s_dl.reason != WEREAD_DL_OK) return;  // 已有更具体的原因 / a more specific reason is already set
    weread_dl_reason_t r = err == ESP_ERR_INVALID_STATE ? WEREAD_DL_AUTH
                           : err == ESP_ERR_NOT_ALLOWED ? WEREAD_DL_CLOCK
                           : err == ESP_ERR_NO_MEM      ? WEREAD_DL_NO_MEMORY
                           : err == ESP_ERR_NOT_FOUND   ? WEREAD_DL_NOTHING
                           : err == ESP_ERR_NOT_FINISHED ? WEREAD_DL_CANCELLED
                           : err == ESP_ERR_INVALID_RESPONSE
                               ? (s_dl.http_status && s_dl.http_status != 200 ? WEREAD_DL_HTTP : WEREAD_DL_PROTOCOL)
                               : WEREAD_DL_NETWORK;
    dl_fail(r, chapter, 0, err);
}

esp_err_t weread_cache_book(const weread_book_t* book, const char* out_dir, char* out_path, size_t cap,
                            weread_progress_cb_t cb, void* user, volatile bool* cancel) {
    if (out_path && cap) out_path[0] = 0;
    if (!book || !out_dir || !wr_safe_token(book->book_id)) return ESP_ERR_INVALID_ARG;
    lock();
    memset(&s_dl, 0, sizeof(s_dl));
    s.cancel = cancel;
    s_cb = cb;
    s_cb_user = user;
    s_cb_done = 0;
    toc_entry_t* toc = NULL;
    wr_chapter_ref_t* refs = NULL;
    wr_epub_t* epub = NULL;
    char* buf = NULL;
    size_t nref = 0, ntoc = 0;
    char final_path[300], part[310], wd[160], cp[200], cpp[210];
    const int64_t started = esp_timer_get_time();
    esp_err_t err = load();
    if (err == ESP_OK && !(s.vid[0] && s.skey[0])) err = ESP_ERR_INVALID_STATE;
    if (err != ESP_OK) goto out;
    // 签名要 unix 时间；刚联网时 SNTP 可能还没回来，等一会儿。/ Signing needs unix time; SNTP may still be on its way.
    for (int64_t w = 0; !clock_ok() && w < CLOCK_WAIT_MS && !cancelled(); w += 250) sleep_ms(250);
    if (!clock_ok()) {
        err = cancelled() ? ESP_ERR_NOT_FINISHED : ESP_ERR_NOT_ALLOWED;
        goto out;
    }
    if (!wait_net(NET_WAIT_MS)) {
        err = cancelled() ? ESP_ERR_NOT_FINISHED : ESP_ERR_TIMEOUT;
        goto out;
    }

    char base[96];
    wr_sanitize_filename(book->title, book->book_id, base, sizeof(base), 80);
    if (snprintf(final_path, sizeof(final_path), "%s/%s.epub", out_dir, base) >= (int)sizeof(final_path)) {
        err = ESP_ERR_INVALID_SIZE;
        dl_fail(WEREAD_DL_STORAGE, 0, 0, err);
        goto out;
    }
    snprintf(part, sizeof(part), "%s.part", final_path);
    if (fs_free(out_dir) < MIN_FREE_BYTES) {
        err = ESP_ERR_NO_MEM;
        dl_fail(WEREAD_DL_NO_SPACE, 0, 0, err);
        goto out;
    }
    if (!work_dir(out_dir, book->book_id, wd, sizeof(wd), true)) {
        err = ESP_FAIL;
        dl_fail(WEREAD_DL_STORAGE, 0, 0, err);
        goto out;
    }

    if ((err = fetch_toc(book->book_id, &toc, &ntoc)) != ESP_OK) goto out;
    s_dl.total = (int)ntoc;
    refs = wr_malloc(sizeof(*refs) * ntoc);
    if (!refs) {
        err = ESP_ERR_NO_MEM;
        goto out;
    }
    {
        char heap[96];
        log_heap(heap, sizeof(heap));
        ESP_LOGI(TAG, "weread dl start book=%s chapters=%u dir=%s %s", book->book_id, (unsigned)ntoc, wd, heap);
    }

    // 1) 逐章下载到工作目录；已有的跳过。/ 1) Fetch each chapter into the work dir; existing ones are reused.
    char psvts[PSVTS_CAP] = "";
    int skipped_run = 0;
    bool fetched_any = false;
    for (size_t i = 0; i < ntoc; ++i) {
        if (cancelled()) {
            err = ESP_ERR_NOT_FINISHED;
            goto out;
        }
        chapter_path(wd, toc[i].ref.uid, ".x", cp, sizeof(cp));
        if (exists(cp)) {
            ++s_dl.cached;
        } else {
            chapter_path(wd, toc[i].ref.uid, ".s", cpp, sizeof(cpp));
            if (exists(cpp)) {
                ++s_dl.skipped;
            } else {
                if (fetched_any) wait_gap(CHAPTER_GAP_MS + (int64_t)(esp_random() % 200));
                fetched_any = true;
                ch_result_t res;
                ch_out_t ch;
                ch_ctx_t ctx = {.book_id = book->book_id, .ch = &toc[i], .no = (int)i + 1};
                // 连续跳过几章后只试一次，免得没买的书刷几百次请求（网络错误仍照常重试）。
                // After several skips in a row try once only, so unpurchased books do not burn hundreds of
                // requests (network errors are still retried as usual).
                err = fetch_chapter(&ctx, psvts, skipped_run >= 3 ? 1 : CHAPTER_ATTEMPTS, &res, &ch);
                if (err != ESP_OK) goto out;
                if (res == CH_WHOLE_BOOK) {
                    // 服务器直接给了整本 EPUB：原样保存。/ The server returned a whole EPUB: store it as is.
                    bool ok = write_file(part, ch.zip, ch.zip_len) && commit_file(part, final_path);
                    const size_t zl = ch.zip_len;
                    WR_FREE(ch.zip);
                    if (!ok) {
                        storage_fail(out_dir, zl, (int)i + 1);
                        err = ESP_FAIL;
                        goto out;
                    }
                    for (size_t j = 0; j < ntoc; ++j) refs[j] = toc[j].ref;
                    nref = ntoc;
                    ESP_LOGW(TAG, "whole-book EPUB stored; chapter map may not match its spine");
                    goto sidecar;
                }
                if (res == CH_OK) {
                    snprintf(cpp, sizeof(cpp), "%s.part", cp);
                    bool ok = write_file(cpp, ch.xhtml, ch.xhtml_len) && commit_file(cpp, cp);
                    const size_t xl = ch.xhtml_len;
                    WR_FREE(ch.xhtml);
                    if (!ok) {
                        storage_fail(out_dir, xl, (int)i + 1);
                        err = ESP_FAIL;
                        goto out;
                    }
                    skipped_run = 0;
                } else {
                    // 无权限：留个标记，续传时不再请求。/ No access: leave a marker so a resume does not ask again.
                    (void)write_file(cpp, "", 0);
                    ++s_dl.skipped;
                    ++skipped_run;
                }
            }
        }
        s_cb_done = (int)(i + 1);
        notify();
    }

    // 2) 打包：按目录顺序把已下章节写进 EPUB。/ 2) Package: add fetched chapters to the EPUB in TOC order.
    {
        uint64_t need = 0;
        for (size_t i = 0; i < ntoc; ++i) {
            struct stat st;
            chapter_path(wd, toc[i].ref.uid, ".x", cp, sizeof(cp));
            if (stat(cp, &st) == 0) need += (uint64_t)st.st_size + 256;
        }
        if (!need) {
            err = ESP_ERR_NOT_FOUND;
            goto out;
        }
        if (fs_free(out_dir) < need + 262144) {
            err = ESP_ERR_NO_MEM;
            dl_fail(WEREAD_DL_NO_SPACE, 0, 0, err);
            goto out;
        }
    }
    http_drop();  // 打包不联网，先放掉 TLS / packaging is offline: release TLS first
    remove(part);
    epub = wr_epub_begin(part, book->book_id, book->title[0] ? book->title : book->book_id, book->author);
    if (!epub) {
        err = ESP_FAIL;
        storage_fail(out_dir, 65536, 0);
        goto out;
    }
    for (size_t i = 0; i < ntoc; ++i) {
        if (cancelled()) {
            err = ESP_ERR_NOT_FINISHED;
            goto out;
        }
        chapter_path(wd, toc[i].ref.uid, ".x", cp, sizeof(cp));
        size_t len = 0;
        buf = read_all(cp, &len);
        if (!buf) {
            if (exists(cp)) {
                // 读不出来就删掉，下次重下。/ Unreadable: delete so the next run fetches it again.
                ESP_LOGW(TAG, "weread dl ch=%u unreadable cache, dropped", (unsigned)i + 1);
                remove(cp);
                err = ESP_FAIL;
                dl_fail(WEREAD_DL_STORAGE, (int)i + 1, 0, err);
                goto out;
            }
            continue;
        }
        bool ok = wr_epub_add_chapter(epub, toc[i].ref.title, buf, len);
        WR_FREE(buf);
        buf = NULL;
        if (!ok) {
            err = ESP_FAIL;
            storage_fail(out_dir, len, (int)i + 1);
            goto out;
        }
        refs[nref++] = toc[i].ref;
    }
    if (!wr_epub_finish(epub)) {
        epub = NULL;
        err = ESP_FAIL;
        storage_fail(out_dir, 65536, 0);
        goto out;
    }
    epub = NULL;
    if (!commit_file(part, final_path)) {
        err = ESP_FAIL;
        dl_fail(WEREAD_DL_STORAGE, 0, 0, err);
        goto out;
    }
sidecar:
    err = write_sidecar(final_path, book->book_id, book->title, refs, nref);
    if (err != ESP_OK) {
        dl_fail(WEREAD_DL_STORAGE, 0, 0, err);
        goto out;
    }
    if (out_path) wr_utf8_copy(out_path, cap, final_path);
    remove_work_dir(wd);
    ESP_LOGI(TAG, "weread dl complete %u/%u chapters (reused %d, skipped %d) ms=%lld -> %s", (unsigned)nref,
             (unsigned)ntoc, s_dl.cached, s_dl.skipped, (long long)((esp_timer_get_time() - started) / 1000),
             final_path);
out:
    if (epub) wr_epub_abort(epub);  // 半成品 EPUB 删掉；章节缓存保留 / drop the partial EPUB; keep chapter cache
    WR_FREE(buf);
    if (err != ESP_OK) {
        remove(part);
        fail_from_err(err, 0);
    }
    WR_FREE(toc);
    WR_FREE(refs);
    s.cancel = NULL;
    s_cb = NULL;
    http_drop();  // 释放 TLS 内存 / free TLS memory
    unlock();
    return err;
}

// ============================================================================================
// 进度 / Progress
// ============================================================================================
/// 读侧车文件：给定 chapterUid 找序号，或给定序号取章节。/ Read the sidecar: uid -> index, or index -> chapter.
static esp_err_t sidecar_lookup(const char* book_id, const char* uid, int* index, int want, wr_chapter_ref_t* ref) {
    char path[340];
    if (!load_sidecar_path(book_id, path, sizeof(path))) return ESP_ERR_NOT_FOUND;
    FILE* f = fopen(path, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;
    resp_t r = {0};
    bool ok = true;
    for (;;) {
        if (!resp_reserve(&r, r.len + 4096)) {
            ok = false;
            break;
        }
        size_t n = fread(r.data + r.len, 1, 4096, f);
        r.len += n;
        if (n < 4096) break;
        if (r.len > MAX_JSON_BYTES) {
            ok = false;
            break;
        }
    }
    fclose(f);
    if (!ok) {
        resp_free(&r);
        return ESP_ERR_NO_MEM;
    }
    r.data[r.len] = 0;
    cJSON* root = json_parse(&r);
    resp_free(&r);
    char id[WEREAD_ID_MAX];
    const cJSON* chapters = cJSON_GetObjectItemCaseSensitive(root, "chapters");
    if (!root || !json_text(root, "bookId", id, sizeof(id)) || strcmp(id, book_id) || !cJSON_IsArray(chapters)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }
    esp_err_t err = ESP_ERR_NOT_FOUND;
    int i = 0;
    const cJSON* c;
    cJSON_ArrayForEach(c, chapters) {
        char cu[24];
        json_text(c, "uid", cu, sizeof(cu));
        if (uid && !strcmp(cu, uid)) {
            *index = i;
            err = ESP_OK;
            break;
        }
        if (!uid && i == want) {
            memset(ref, 0, sizeof(*ref));
            wr_utf8_copy(ref->uid, sizeof(ref->uid), cu);
            double idx = json_num(c, "idx", 0);
            ref->idx = idx > 0 ? (uint32_t)idx : 0;
            json_text(c, "title", ref->title, sizeof(ref->title));
            err = wr_safe_token(ref->uid) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
            break;
        }
        ++i;
    }
    cJSON_Delete(root);
    return err;
}

typedef struct {
    int score, depth;
    double progress;
    char uid[24];
} prog_pick_t;

// 移植 RemoteProgressParser 的打分：字段越全越好，同分取更浅的对象。
// Port of RemoteProgressParser scoring: more fields win, ties go to the shallower object.
static void pick_progress(const cJSON* o, const char* book_id, int depth, prog_pick_t* best) {
    if (!o || depth > 8) return;
    if (cJSON_IsObject(o)) {
        const char* keys[] = {"progress", "readingProgress", "bookProgress"};
        double p = -1;
        for (int k = 0; k < 3 && p < 0; ++k) {
            const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, keys[k]);
            if (cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= 100) p = v->valuedouble;
        }
        char id[WEREAD_ID_MAX] = "", uid[24] = "";
        bool has_id = json_text(o, "bookId", id, sizeof(id));
        if (p >= 0 && (!has_id || !strcmp(id, book_id))) {
            if (!json_text(o, "chapterUid", uid, sizeof(uid))) json_text(o, "chapterId", uid, sizeof(uid));
            int score = has_id + (uid[0] != 0) + (cJSON_GetObjectItemCaseSensitive(o, "chapterOffset") != NULL) +
                        (cJSON_GetObjectItemCaseSensitive(o, "updateTime") != NULL) +
                        (cJSON_GetObjectItemCaseSensitive(o, "appId") != NULL);
            if (score > best->score || (score == best->score && depth < best->depth)) {
                best->score = score;
                best->depth = depth;
                best->progress = p;
                strcpy(best->uid, uid);
            }
        }
    }
    const cJSON* c;
    cJSON_ArrayForEach(c, o) {
        if (cJSON_IsObject(c) || cJSON_IsArray(c)) pick_progress(c, book_id, depth + 1, best);
    }
}

esp_err_t weread_get_progress(const char* book_id, int* chapter_index, int* pct) {
    if (chapter_index) *chapter_index = -1;
    if (pct) *pct = -1;
    if (!wr_safe_token(book_id) || !chapter_index || !pct) return ESP_ERR_INVALID_ARG;
    lock();
    esp_err_t err = load();
    if (err == ESP_OK && !(s.vid[0] && s.skey[0])) err = ESP_ERR_INVALID_STATE;
    cJSON* root = NULL;
    if (err == ESP_OK) {
        char path[128];
        snprintf(path, sizeof(path), "/web/book/getProgress?bookId=%s", book_id);
        err = api_json("GET", path, NULL, &root);
    }
    if (err == ESP_OK) {
        prog_pick_t best = {-1, 99, 0, ""};
        pick_progress(root, book_id, 1, &best);
        if (best.score < 0) {
            err = ESP_ERR_NOT_FOUND;
        } else {
            *pct = (int)(best.progress + 0.5);
            if (best.uid[0]) (void)sidecar_lookup(book_id, best.uid, chapter_index, 0, NULL);
        }
    }
    cJSON_Delete(root);
    http_drop();
    unlock();
    return err;
}

esp_err_t weread_push_progress(const char* book_id, int chapter_index, int pct) {
    if (!wr_safe_token(book_id) || chapter_index < 0) return ESP_ERR_INVALID_ARG;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    lock();
    wr_chapter_ref_t ref;
    esp_err_t err = load();
    if (err == ESP_OK && !(s.vid[0] && s.skey[0])) err = ESP_ERR_INVALID_STATE;
    if (err == ESP_OK && !clock_ok()) err = ESP_ERR_NOT_ALLOWED;
    if (err == ESP_OK) err = sidecar_lookup(book_id, NULL, NULL, chapter_index, &ref);
    if (err != ESP_OK) goto out;
    char referer[256];
    if (!wr_reader_url(book_id, ref.uid, referer, sizeof(referer))) {
        err = ESP_ERR_INVALID_ARG;
        goto out;
    }
    for (int round = 0; round < 2; ++round) {
        // 阅读页给 psvts / pclts / token（同 CrossMux ReaderContextSink）。/ Reader page gives psvts/pclts/token.
        resp_t r = {0};
        char psvts[PSVTS_CAP], pclts[64] = "", token[64] = "";
        err = http_req_retry("GET", referer, NULL, referer, &r, MAX_PAGE_BYTES);
        if (err != ESP_OK) {
            resp_free(&r);
            break;
        }
        bool dead = r.status == 401 || r.status == 403;
        bool have = r.status == 200 && wr_find_token(r.data, r.len, "psvts", psvts, sizeof(psvts));
        if (have) {
            if (!wr_find_token(r.data, r.len, "pclts", pclts, sizeof(pclts))) pclts[0] = 0;
            if (!wr_find_token(r.data, r.len, "token", token, sizeof(token))) token[0] = 0;
        }
        resp_free(&r);
        if (dead) {
            err = round == 0 ? renew_locked() : ESP_ERR_INVALID_STATE;
            if (err == ESP_OK) continue;
            break;
        }
        if (!have) {
            err = ESP_ERR_INVALID_RESPONSE;
            break;
        }
        // 先“进入”再“上报”，同 CrossMux SendProgressEnter/Report。/ Enter then report, as CrossMux does.
        bool again = false;
        for (int report = 0; report < 2 && err == ESP_OK; ++report) {
            const uint32_t now = (uint32_t)time(NULL);
            wr_progress_req_t q = {
                .book_id = book_id, .chapter_uid = ref.uid, .chapter_idx = ref.idx, .chapter_offset = 0,
                .chapter_title = ref.title, .progress = (uint32_t)pct, .now = now, .psvts = psvts,
                .pclts = pclts, .token = token, .report = report != 0,
                .ts_ms = report ? (uint64_t)now * 1000ULL + esp_random() % 1000 : 0,
                .rn = report ? esp_random() % 1000 : 0,
            };
            char body[2048];
            if (!wr_make_progress_body(&q, body, sizeof(body))) {
                err = ESP_ERR_INVALID_ARG;
                break;
            }
            err = http_req_retry("POST", HOST "/web/book/read", body, referer, &r, MAX_JSON_BYTES);
            if (err != ESP_OK) break;
            cJSON* root = json_parse(&r);
            if (session_dead(&r, root)) {
                again = true;
            } else if (r.status != 200 || (root && json_errcode(root) != 0) ||
                       (r.len && (!root || (json_int(root, "succ", 0) != 1 && json_int(root, "succeed", 0) != 1 &&
                                            !cJSON_GetObjectItemCaseSensitive(root, "synckey"))))) {
                ESP_LOGW(TAG, "progress upload: status=%d", r.status);
                err = ESP_ERR_INVALID_RESPONSE;
            }
            cJSON_Delete(root);
            resp_free(&r);
            if (again) break;
        }
        if (again) {
            err = round == 0 ? renew_locked() : ESP_ERR_INVALID_STATE;
            if (err == ESP_OK) continue;
        }
        break;
    }
out:
    http_drop();
    unlock();
    return err;
}

// ============================================================================================
// AJie 笔记同步：通用 JSON 读取 / AJie notes sync: generic JSON read
// ============================================================================================
esp_err_t weread_api_get(const char* path, char** json) {
    if (json) *json = NULL;
    if (!path || path[0] != '/' || !json) return ESP_ERR_INVALID_ARG;
    lock();
    esp_err_t err = load();
    if (err == ESP_OK && !(s.vid[0] && s.skey[0])) err = ESP_ERR_INVALID_STATE;
    cJSON* root = NULL;
    if (err == ESP_OK) err = api_json("GET", path, NULL, &root);
    if (err == ESP_OK) {
        // 打印也走 PSRAM。/ Printing goes to PSRAM too.
        cJSON_Hooks hooks = {json_malloc, free};
        cJSON_InitHooks(&hooks);
        *json = cJSON_PrintUnformatted(root);
        cJSON_InitHooks(NULL);
        if (!*json) err = ESP_ERR_NO_MEM;
    }
    cJSON_Delete(root);
    unlock();
    return err;
}
