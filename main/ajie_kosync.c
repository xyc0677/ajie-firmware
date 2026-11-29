/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 的 KOReader 进度同步。见 ajie_kosync.h。
 * 书籍标识（局部 MD5）移植自 CrossMux lib/KOReaderSync/KOReaderDocumentId.cpp（MIT, Copyright (c) 0x1abin）。
 *
 * AJie KOReader progress sync. See ajie_kosync.h.
 * The document id (partial MD5) is ported from CrossMux lib/KOReaderSync/KOReaderDocumentId.cpp (MIT, Copyright (c) 0x1abin).
 */
#include "ajie_kosync.h"
#include "ajie_reliability.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_httpx.h"
#include "ajie_net.h"
#include "ajie_sync_cfg.h"
#include "book_source.h"
#include "book_store.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_rom_md5.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "read_pico_transfer.h"

static const char* TAG = "ajie_kosync";

#define DEVICE_NAME "AJie"
#define PENDING_MAX 4
#define ACCEPT "application/vnd.koreader.v1+json"

static void* ps_calloc(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

/* ---- 书籍标识 / Document id ---- */

static const char* base_name(const char* path) {
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}

bool ajie_kosync_doc_id(const char* path, char out[33]) {
    out[0] = 0;
    if (ajie_kosync_id_mode() == 1) {
        const char* n = base_name(path);
        if (!n[0]) return false;
        ajie_md5_hex(n, strlen(n), out);
        return true;
    }
    // KOReader 局部 MD5：偏移 0 和 1024<<(2i)（i=0..9）各取 1 KB。
    // KOReader partial MD5: 1 KB at offset 0 and at 1024<<(2i) for i = 0..9.
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    uint8_t* buf = malloc(1024);
    if (!buf) { fclose(f); return false; }
    md5_context_t c;
    esp_rom_md5_init(&c);
    for (int i = -1; i < 10; i++) {
        long off = i < 0 ? 0 : (long)(1024L << (2 * i));
        if (fseek(f, off, SEEK_SET) != 0) break;
        size_t n = fread(buf, 1, 1024, f);
        if (n == 0) break;
        esp_rom_md5_update(&c, buf, (uint32_t)n);
    }
    fclose(f);
    free(buf);
    uint8_t d[16];
    esp_rom_md5_final(d, &c);
    for (int i = 0; i < 16; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
    return true;
}

static void device_id(char out[33]) {
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char raw[24];
    snprintf(raw, sizeof(raw), "AJie-%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    ajie_md5_hex(raw, strlen(raw), out);
    for (int i = 0; out[i]; i++) if (out[i] >= 'a' && out[i] <= 'f') out[i] -= 32;
}

/* ---- 协议 / Protocol ---- */

static esp_err_t call(const char* method, const char* path, const char* body, bool auth, ajx_resp_t* r) {
    aj_src_cfg_t* c = malloc(sizeof(*c));
    if (!c) return ESP_ERR_NO_MEM;
    if (!ajie_sync_cfg_get(AJ_SRC_KOSYNC, c)) { free(c); return ESP_ERR_NOT_SUPPORTED; }
    char* url = malloc(AJ_SYNC_URL_MAX + 96);
    if (!url) { free(c); return ESP_ERR_NO_MEM; }
    snprintf(url, AJ_SYNC_URL_MAX + 96, "%s%s", c->url, path);
    const char* hdr_auth[] = { "Accept", ACCEPT, "x-auth-user", c->user, "x-auth-key", c->pass, NULL };
    const char* hdr_plain[] = { "Accept", ACCEPT, NULL };
    ajx_req_t q = {
        .method = method, .url = url, .headers = auth ? hdr_auth : hdr_plain,
        .body = body, .body_len = body ? strlen(body) : 0, .content_type = "application/json",
        .max = 8192, .timeout_ms = 12000,
    };
    esp_err_t err = ajx_request(&q, r);
    memset(c, 0, sizeof(*c));
    free(c);
    free(url);
    return err;
}

static esp_err_t status_err(int st) {
    if (st >= 200 && st < 300) return ESP_OK;
    if (st == 401 || st == 403) return ESP_ERR_INVALID_STATE;
    if (st == 404) return ESP_ERR_NOT_FOUND;
    return ESP_ERR_INVALID_RESPONSE;
}

esp_err_t ajie_kosync_auth(void) {
    ajx_resp_t r;
    esp_err_t err = call("GET", "/users/auth", NULL, true, &r);
    if (err == ESP_OK) err = status_err(r.status);
    ajx_resp_free(&r);
    return err;
}

esp_err_t ajie_kosync_register(void) {
    aj_src_cfg_t* c = malloc(sizeof(*c));
    if (!c) return ESP_ERR_NO_MEM;
    if (!ajie_sync_cfg_get(AJ_SRC_KOSYNC, c)) { free(c); return ESP_ERR_NOT_SUPPORTED; }
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "username", c->user);
    cJSON_AddStringToObject(o, "password", c->pass);
    char* body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    memset(c, 0, sizeof(*c));
    free(c);
    if (!body) return ESP_ERR_NO_MEM;
    ajx_resp_t r;
    esp_err_t err = call("POST", "/users/create", body, false, &r);
    cJSON_free(body);
    if (err == ESP_OK) err = r.status == 402 || r.status == 409 ? ESP_ERR_INVALID_STATE : status_err(r.status);
    ajx_resp_free(&r);
    return err;
}

esp_err_t ajie_kosync_pull(const char* path, aj_kosync_remote_t* out) {
    memset(out, 0, sizeof(*out));
    char id[33], p[64];
    if (!ajie_kosync_doc_id(path, id)) return ESP_ERR_NOT_FOUND;
    snprintf(p, sizeof(p), "/syncs/progress/%s", id);
    ajx_resp_t r;
    esp_err_t err = call("GET", p, NULL, true, &r);
    if (err == ESP_OK) err = status_err(r.status);
    if (err == ESP_OK && r.status == 204) err = ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) {
        cJSON* root = cJSON_Parse(r.body ? r.body : "");
        cJSON* pc = cJSON_GetObjectItem(root, "percentage");
        if (!cJSON_IsNumber(pc)) err = ESP_ERR_NOT_FOUND;  // 服务器对没有记录的书返回 {} / {} for unknown documents
        else {
            out->percentage = (float)pc->valuedouble;
            float v = out->percentage;
            if (!isfinite(v) || v < 0) v = 0;
            if (v > 1) v = 1;
            out->pct = (int)lroundf(v * 100.0f);
            cJSON* x = cJSON_GetObjectItem(root, "device");
            if (cJSON_IsString(x)) snprintf(out->device, sizeof(out->device), "%s", x->valuestring);
            x = cJSON_GetObjectItem(root, "device_id");
            if (cJSON_IsString(x)) snprintf(out->device_id, sizeof(out->device_id), "%s", x->valuestring);
            x = cJSON_GetObjectItem(root, "timestamp");
            if (cJSON_IsNumber(x)) out->timestamp = (int64_t)x->valuedouble;
            char did[33];
            device_id(did);
            out->ours = !strcasecmp(out->device_id, did);
        }
        cJSON_Delete(root);
    }
    ajx_resp_free(&r);
    return err;
}

esp_err_t ajie_kosync_push(const char* path, int pct, int chapter) {
    char id[33], did[33], xp[64];
    if (!ajie_kosync_doc_id(path, id)) return ESP_ERR_NOT_FOUND;
    device_id(did);
    const char* ext = strrchr(path, '.');
    // EPUB：KOReader 的 DocFragment 与 spine 一一对应（从 1 起），给章节开头。
    // EPUB: KOReader DocFragments map 1:1 to spine items (1-based); point at the chapter start.
    if (ext && !strcasecmp(ext, ".epub")) snprintf(xp, sizeof(xp), "/body/DocFragment[%d]/body", chapter + 1);
    else snprintf(xp, sizeof(xp), "%d%%", pct);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "document", id);
    cJSON_AddStringToObject(o, "progress", xp);
    cJSON_AddNumberToObject(o, "percentage", pct / 100.0);
    cJSON_AddStringToObject(o, "device", DEVICE_NAME);
    cJSON_AddStringToObject(o, "device_id", did);
    char* body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!body) return ESP_ERR_NO_MEM;
    ajx_resp_t r;
    esp_err_t err = call("PUT", "/syncs/progress", body, true, &r);
    cJSON_free(body);
    if (err == ESP_OK) err = status_err(r.status);
    ajx_resp_free(&r);
    return err;
}

/* ---- 待传队列（NVS）/ Pending queue (NVS) ---- */

typedef struct {
    char path[BOOK_STORE_PATH_MAX];
    uint8_t pct;
    uint8_t used;
    uint16_t chapter;
} pending_t;

static SemaphoreHandle_t s_mu;
static int s_pending_n = -1;

static void ensure_mu(void) { if (!s_mu) s_mu = xSemaphoreCreateMutex(); }
static void lock(void) { ensure_mu(); xSemaphoreTake(s_mu, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mu); }

static pending_t* pending_load(void) {
    pending_t* p = ps_calloc(sizeof(pending_t) * PENDING_MAX);
    if (!p) return NULL;
    nvs_handle_t h;
    size_t n = sizeof(pending_t) * PENDING_MAX;
    if (nvs_open("ajsync", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, "ks_pend", p, &n) != ESP_OK || n != sizeof(pending_t) * PENDING_MAX)
            memset(p, 0, sizeof(pending_t) * PENDING_MAX);
        nvs_close(h);
    }
    for (int i = 0; i < PENDING_MAX; i++) p[i].path[BOOK_STORE_PATH_MAX - 1] = 0;
    return p;
}

static void pending_store(const pending_t* p) {
    nvs_handle_t h;
    int n = 0;
    for (int i = 0; i < PENDING_MAX; i++) n += p[i].used != 0;
    if (nvs_open("ajsync", NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t err = n ? nvs_set_blob(h, "ks_pend", p, sizeof(pending_t) * PENDING_MAX) : nvs_erase_key(h, "ks_pend");
        if (err == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
    s_pending_n = n;
}

static void pending_add(const char* path, int pct, int chapter) {
    lock();
    pending_t* p = pending_load();
    if (p) {
        int slot = -1;
        for (int i = 0; i < PENDING_MAX && slot < 0; i++) if (p[i].used && !strcmp(p[i].path, path)) slot = i;
        for (int i = 0; i < PENDING_MAX && slot < 0; i++) if (!p[i].used) slot = i;
        if (slot < 0) { memmove(p, p + 1, sizeof(pending_t) * (PENDING_MAX - 1)); slot = PENDING_MAX - 1; }
        snprintf(p[slot].path, sizeof(p[slot].path), "%s", path);
        p[slot].pct = (uint8_t)pct;
        p[slot].chapter = (uint16_t)chapter;
        p[slot].used = 1;
        pending_store(p);
        free(p);
    }
    unlock();
}

int ajie_kosync_pending_count(void) {
    if (s_pending_n >= 0) return s_pending_n;
    lock();
    pending_t* p = pending_load();
    int n = 0;
    if (p) { for (int i = 0; i < PENDING_MAX; i++) n += p[i].used != 0; free(p); }
    s_pending_n = n;
    unlock();
    return n;
}

int ajie_kosync_flush_pending(void) {
    int ok = 0;
    for (int i = 0; i < PENDING_MAX; i++) {
        lock();
        pending_t* p = pending_load();
        unlock();
        if (!p) return ok;
        int slot = -1;
        for (int k = 0; k < PENDING_MAX && slot < 0; k++) if (p[k].used) slot = k;
        if (slot < 0) { free(p); s_pending_n = 0; break; }
        pending_t e = p[slot];
        free(p);
        esp_err_t err = ajie_kosync_push(e.path, e.pct, e.chapter);
        // 文件已不在了也删掉这一条。/ Drop entries whose file is gone too.
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) break;
        if (err == ESP_OK) ok++;
        lock();
        p = pending_load();
        if (p) {
            for (int k = 0; k < PENDING_MAX; k++)
                if (p[k].used && !strcmp(p[k].path, e.path) && p[k].pct == e.pct) p[k].used = 0;
            pending_store(p);
            free(p);
        }
        unlock();
    }
    return ok;
}

/* ---- 遍历书根 / Walk the book roots ---- */

static bool book_ext(const char* name) {
    const char* e = strrchr(name, '.');
    return e && (!strcasecmp(e, ".epub") || !strcasecmp(e, ".txt"));
}

int ajie_books_with_progress(aj_book_visit_t visit, void* user, volatile bool* cancel) {
    book_store_root_t roots[2];
    int nroots = 0, count = 0;
    if (book_store_roots(roots, &nroots) != ESP_OK) return 0;
    char* path = malloc(BOOK_STORE_PATH_MAX);
    if (!path) return 0;
    for (int r = 0; r < nroots; r++) {
        DIR* d = opendir(roots[r].path);
        if (!d) continue;
        struct dirent* e;
        while ((e = readdir(d)) && !(cancel && *cancel)) {
            if (e->d_name[0] == '.' || !book_ext(e->d_name)) continue;
            if (snprintf(path, BOOK_STORE_PATH_MAX, "%s/%s", roots[r].path, e->d_name) >= BOOK_STORE_PATH_MAX) continue;
            struct stat st;
            book_progress_t p;
            if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            if (!book_progress_load(path, (uint32_t)st.st_size, &p)) continue;
            visit(path, &p, user);
            count++;
        }
        closedir(d);
    }
    free(path);
    return count;
}

/* ---- 阅读器后台引擎 / Reader background engine ---- */

typedef enum { K_IDLE = 0, K_CONNECTING, K_WORKING } kstate_t;

static kstate_t s_state;
static bool s_own_net;
static int64_t s_t0, s_poll_ms, s_retry_at;
static volatile bool s_worker_done, s_cancel;
static TaskHandle_t s_task;
static book_store_root_t s_root;
// 开书拉取 / Pull on open
static char* s_open_path;
static int s_open_pct = -1;
static bool s_pull_want;
// 结果 / Result
static bool s_remote_ready;
static aj_kosync_remote_t s_remote;
static char* s_remote_path;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static uint64_t free_bytes(void* arg) { return book_store_free_bytes(arg); }

static bool engine_on(void) {
    if (!ajie_kosync_enabled() || !ajie_kosync_auto()) return false;
    aj_src_cfg_t* c = malloc(sizeof(*c));
    if (!c) return false;
    bool ok = ajie_sync_cfg_get(AJ_SRC_KOSYNC, c);
    memset(c, 0, sizeof(*c));
    free(c);
    return ok;
}

static bool ensure_bufs(void) {
    if (!s_open_path) s_open_path = ps_calloc(BOOK_STORE_PATH_MAX);
    if (!s_remote_path) s_remote_path = ps_calloc(BOOK_STORE_PATH_MAX);
    return s_open_path && s_remote_path;
}

void ajie_kosync_book_opened(const char* path, int local_pct) {
    if (!path || !engine_on() || !ensure_bufs()) return;
    lock();
    snprintf(s_open_path, BOOK_STORE_PATH_MAX, "%s", path);
    s_open_pct = local_pct;
    s_pull_want = true;
    s_remote_ready = false;
    unlock();
    s_retry_at = 0;
}

void ajie_kosync_book_closed(const char* path, int pct, int chapter) {
    if (!path || !engine_on() || !ensure_bufs()) return;
    lock();
    bool same = !strcmp(s_open_path, path);
    bool unchanged = same && pct == s_open_pct;
    if (same) { s_pull_want = false; s_remote_ready = false; s_open_pct = pct; }
    unlock();
    if (unchanged) return;
    pending_add(path, pct, chapter);
    s_retry_at = 0;
}

static void worker(void* arg) {
    (void)arg;
    while (!s_cancel) {
        if (ajie_kosync_pending_count() > 0) {
            int before = ajie_kosync_pending_count();
            ajie_kosync_flush_pending();
            if (ajie_kosync_pending_count() >= before) s_retry_at = now_ms() + 5 * 60 * 1000;
        }
        lock();
        bool want = s_pull_want;
        char* path = NULL;
        int local = s_open_pct;
        if (want) {
            s_pull_want = false;
            path = malloc(BOOK_STORE_PATH_MAX);
            if (path) snprintf(path, BOOK_STORE_PATH_MAX, "%s", s_open_path);
        }
        unlock();
        if (!want) break;
        if (!path) break;
        aj_kosync_remote_t rem;
        esp_err_t err = ajie_kosync_pull(path, &rem);
        ESP_LOGI(TAG, "pull %s: %s remote=%d local=%d ours=%d", base_name(path), esp_err_to_name(err), rem.pct, local, rem.ours);
        if (err == ESP_OK && !rem.ours && rem.pct != local && !s_cancel) {
            lock();
            // 书没换才交给阅读器。/ Hand over only if the same book is still open.
            if (!strcmp(path, s_open_path)) {
                s_remote = rem;
                snprintf(s_remote_path, BOOK_STORE_PATH_MAX, "%s", path);
                s_remote_ready = true;
            }
            unlock();
        }
        free(path);
        if (ajie_kosync_pending_count() == 0 && !s_pull_want) break;
    }
    s_worker_done = true;
    s_task = NULL;
    vTaskDelete(NULL);
}

static void engine_stop_net(void) {
    if (s_own_net) read_pico_transfer_stop();
    s_own_net = false;
    s_state = K_IDLE;
}

static bool start_worker(void) {
    s_worker_done = false;
    s_cancel = false;
    if (xTaskCreatePinnedToCore(worker, "kosync", 8192, NULL, 3, &s_task, 1) != pdPASS) {
        s_task = NULL;
        return false;
    }
    s_state = K_WORKING;
    return true;
}

bool ajie_kosync_reader_tick(void) {
    int64_t now = now_ms();
    switch (s_state) {
        case K_IDLE: {
            if (s_task) break;  // 上一个工作任务还没退出 / The previous worker has not exited yet
            if (!s_pull_want && (s_pending_n == 0 || now < s_retry_at)) break;
            if (!s_pull_want && ajie_kosync_pending_count() == 0) break;
            if (now < s_retry_at) break;
            if (!engine_on()) { s_pull_want = false; s_retry_at = now + 60000; break; }
            if (ajie_net_online()) {
                // 别的页面已经连着网：直接用。/ Another page is already online: reuse it.
                s_own_net = false;
                if (!start_worker()) s_retry_at = now + 60000;
                break;
            }
            // AJie：安全模式和低电量省电时不自己联网（别的页面联着网时上面已复用）。/ AJie: no own network in safe mode
            // or low-battery saving (an existing connection is reused above).
            if (!ajie_rel_auto_net_allowed()) { s_pull_want = false; s_retry_at = now + 5 * 60 * 1000; break; }
            char ssid[33];
            bool configured = false;
            read_pico_transfer_get_saved_wifi(ssid, &configured);
            // Wi-Fi 初始化要一大块内部内存；不够就这次不连。/ Wi-Fi init needs a large internal block; skip if short.
            if (!configured || heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 24 * 1024 ||
                book_store_upload_root(&s_root) != ESP_OK) {
                s_pull_want = false;
                s_retry_at = now + 5 * 60 * 1000;
                break;
            }
            read_pico_transfer_cfg_t cfg = { .mode = READ_PICO_TRANSFER_MODE_STA, .root_dir = s_root.path,
                .is_flash = s_root.is_flash, .file_limit = book_store_file_limit(&s_root),
                .free_bytes_cb = free_bytes, .free_bytes_ctx = &s_root, .file_changed_cb = book_progress_forget,
                .no_http = true };
            esp_err_t err = read_pico_transfer_start(&cfg);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "wifi %s", esp_err_to_name(err));  // start 失败时自己会清理 / start cleans up on failure
                s_pull_want = false;
                s_retry_at = now + 5 * 60 * 1000;
                break;
            }
            s_own_net = true;
            s_state = K_CONNECTING;
            s_t0 = s_poll_ms = now;
            break;
        }
        case K_CONNECTING: {
            if (now - s_poll_ms < 500) break;
            s_poll_ms = now;
            read_pico_transfer_service_poll();
            read_pico_transfer_status_t st = {0};
            read_pico_transfer_get_status(&st);
            if (st.network_ready) {
                if (!start_worker()) { engine_stop_net(); s_retry_at = now + 60000; }
            } else if (st.state == READ_PICO_TRANSFER_ERROR || now - s_t0 > 25000) {
                ESP_LOGW(TAG, "wifi not ready");
                engine_stop_net();
                s_pull_want = false;
                s_retry_at = now + 5 * 60 * 1000;
            }
            break;
        }
        case K_WORKING:
            if (s_own_net && now - s_poll_ms >= 500) { s_poll_ms = now; read_pico_transfer_service_poll(); }
            if (s_worker_done) engine_stop_net();
            break;
    }
    return s_remote_ready;
}

void ajie_kosync_reader_exit(void) {
    s_cancel = true;
    for (int i = 0; i < 30 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_state != K_IDLE && !s_task) engine_stop_net();
    else if (s_task) {
        // 工作任务还卡在网络请求里：先关网让它出错退出。/ Worker still in a request: stop Wi-Fi so it fails out.
        engine_stop_net();
    }
    lock();
    s_pull_want = false;
    s_remote_ready = false;
    unlock();
}

bool ajie_kosync_take_remote(const char* path, aj_kosync_remote_t* out) {
    if (!s_remote_ready || !s_remote_path) return false;
    lock();
    bool ok = s_remote_ready && path && !strcmp(path, s_remote_path);
    if (ok) *out = s_remote;
    s_remote_ready = false;
    unlock();
    return ok;
}

bool ajie_kosync_busy(void) { return s_state != K_IDLE; }

bool ajie_kosync_locate(int pct, size_t* chapter, uint16_t* permille) {
    size_t n = book_chapter_count();
    uint32_t total = book_total_bytes();
    if (!n || !total) return false;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    uint32_t target = (uint32_t)((uint64_t)total * (uint32_t)pct / 100);
    size_t c = 0;
    while (c + 1 < n && book_chapter_byte_offset(c + 1) <= target) c++;
    uint32_t a = book_chapter_byte_offset(c);
    uint32_t b = c + 1 < n ? book_chapter_byte_offset(c + 1) : total;
    *chapter = c;
    *permille = b > a ? (uint16_t)((uint64_t)(target - a) * 1000 / (b - a)) : 0;
    if (*permille > 999) *permille = 999;
    return true;
}
