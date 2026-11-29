/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 固件自动检查更新。见 ajie_update.h。检查与安装都在一个工作任务里跑（栈在内部 RAM：写 flash 时 cache 关闭，
 * PSRAM 栈不能用），下载缓冲在 PSRAM。资源镜像有 TF 卡时先下载到卡上校验 sha256 再写分区，没卡时边下边写、
 * 在写头（最后一步）之前核对 sha256。
 *
 * AJie automatic firmware update check. See ajie_update.h. Checking and installing run in one worker task (stack in
 * internal RAM: the cache is off during flash writes, so a PSRAM stack cannot be used); download buffers live in
 * PSRAM. With a TF card the assets image is downloaded to the card and its sha256 checked before the partition is
 * written; without a card it is written while downloading and the sha256 is checked before the header (the last
 * step) is written.
 */
#include "ajie_update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "ajie_assets.h"
#include "ajie_common.h"
#include "ajie_httpx.h"
#include "ajie_net.h"
#include "ajie_reliability.h"
#include "ajie_session.h"
#include "ajie_update_pubkey.h"
#include "ajie_update_selftest.h"
#include "ajie_update_src.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "psa/crypto.h"
#include "read_pico_sd.h"

static const char* TAG = "ajie_update";

#define NS "ajupd"
#define URL_MAX 201
#define DL_URL_MAX 512
#define NOTES_MAX 2048
#define MANIFEST_MAX 16384
#define STAGE_DIR "/sdcard/.ajie/update"
#define STAGE_ASSETS STAGE_DIR "/assets.bin"
#define FILE_CHUNK 16384

_Static_assert(DL_URL_MAX == AJ_UPD_URL_MAX, "mirror buffers share the download URL size");
#define ATTEMPT_APP_US (300LL * 1000000LL)     ///< 程序每个来源最多下多久 / Longest time per source for the app
#define ATTEMPT_ASSETS_US (240LL * 1000000LL)  ///< 资源镜像每个来源最多下多久 / Longest time per source for the assets

typedef struct {
    char app_url[DL_URL_MAX], assets_url[DL_URL_MAX];
    char app_mirrors[AJ_UPD_MAX_MIRRORS][DL_URL_MAX], assets_mirrors[AJ_UPD_MAX_MIRRORS][DL_URL_MAX];
    int app_nm, assets_nm;
    char app_sha[65], assets_sha[65];
    char assets_tag[24];
    uint32_t app_size, assets_size;
    bool has_assets;
} plan_t;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_url[URL_MAX];
static char s_avail[24];
static char s_skip[24];  ///< 用户选了“跳过此版本”的版本号 / Version the user chose to skip
static char s_pub[16];   ///< 清单里的发布日期 / Release date from the manifest
static aj_upd_status_t s_st;
static char* s_notes;
static plan_t* s_plan;
static TaskHandle_t s_task;
static volatile bool s_cancel;
static volatile bool s_install;  ///< 工作任务做安装而不是检查 / The worker installs instead of checking
static int64_t s_deadline_us;       ///< 当前来源的截止时间（0 = 不限）/ Deadline of the current source (0 = none)
static volatile bool s_timed_out;   ///< 当前来源超时了 / The current source timed out

/* ---- 小工具 / Helpers ---- */

static void set_state(aj_upd_state_t st, const char* msg) {
    portENTER_CRITICAL(&s_mux);
    s_st.state = st;
    if (msg) snprintf(s_st.msg, sizeof(s_st.msg), "%s", msg);
    portEXIT_CRITICAL(&s_mux);
}

static void set_progress(int phase, int pct) {
    portENTER_CRITICAL(&s_mux);
    s_st.phase = phase;
    s_st.pct = pct;
    portEXIT_CRITICAL(&s_mux);
}

// "v0.10.2-beta" -> 0,10,2；比较前三段数字。/ Compare the first three numeric fields.
static int ver_cmp(const char* a, const char* b) {
    long x[3] = { 0 }, y[3] = { 0 };
    for (int pass = 0; pass < 2; pass++) {
        const char* p = pass ? b : a;
        long* o = pass ? y : x;
        while (*p == 'v' || *p == 'V') p++;
        for (int i = 0; i < 3 && *p; i++) {
            char* e;
            o[i] = strtol(p, &e, 10);
            if (e == p) break;
            p = *e == '.' ? e + 1 : e;
            if (*e != '.') break;
        }
    }
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

static bool url_ok(const char* u) {
    return u && (!strncmp(u, "https://", 8) || !strncmp(u, "http://", 7)) && strlen(u) < DL_URL_MAX;
}

static bool sha_ok(const char* h) {
    if (!h || strlen(h) != 64) return false;
    for (const char* p = h; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))) return false;
    return true;
}

static bool sha_match(const uint8_t d[32], const char* hex) {
    char s[65];
    for (int i = 0; i < 32; i++) snprintf(s + i * 2, 3, "%02x", d[i]);
    return !strcasecmp(s, hex);
}

static void nvs_put_str(const char* key, const char* v) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, key, v);
    nvs_commit(h);
    nvs_close(h);
}

static uint32_t today(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec > 1700000000 ? (uint32_t)(tv.tv_sec / 86400) : 0;
}

static bool sd_ready(uint64_t* free_bytes) {
    read_pico_sd_info_t info = { 0 };
    if (read_pico_sd_get_info(&info) != ESP_OK || !info.mounted) return false;
    if (free_bytes) *free_bytes = info.free_bytes;
    return true;
}

/* ---- 清单验签 / Manifest signature ---- */

static bool s_sig_req;  ///< NVS "upd_sig_req"：1 = 没有签名的清单一律拒绝；0（默认）= 只警告 / 1 rejects unsigned manifests; 0 (default) only warns

// ECDSA P-256 + SHA-256 的验签（PSA）：公钥是 65 字节未压缩点，签名是 64 字节 r||s。
// ECDSA P-256 / SHA-256 verification through PSA: a 65-byte uncompressed public point and a 64-byte r||s signature.
static bool sig_verify(const uint8_t* pub, const uint8_t* msg, size_t len, const uint8_t* sig) {
    psa_key_attributes_t at = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&at, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&at, 256);
    psa_set_key_usage_flags(&at, PSA_KEY_USAGE_VERIFY_MESSAGE);
    psa_set_key_algorithm(&at, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_key_id_t id = 0;
    if (psa_import_key(&at, pub, 65, &id) != PSA_SUCCESS) return false;
    const psa_status_t st = psa_verify_message(id, PSA_ALG_ECDSA(PSA_ALG_SHA_256), msg, len, sig, 64);
    psa_destroy_key(id);
    return st == PSA_SUCCESS;
}

// 第一次检查更新时验一次内置的测试向量，确认 PSA 验签这条路径本身是好的（与正式公钥无关）。
// On the first check, verify the built-in test vector to prove the PSA path works (independent of the production key).
static void sig_selftest_once(void) {
    static bool done;
    if (done) return;
    done = true;
    psa_crypto_init();
    const bool good = sig_verify(AJ_SELFTEST_PUBKEY, (const uint8_t*)AJ_SELFTEST_MSG, sizeof(AJ_SELFTEST_MSG) - 1, AJ_SELFTEST_SIG);
    uint8_t bad[64];
    memcpy(bad, AJ_SELFTEST_SIG, 64);
    bad[10] ^= 1;
    const bool reject = !sig_verify(AJ_SELFTEST_PUBKEY, (const uint8_t*)AJ_SELFTEST_MSG, sizeof(AJ_SELFTEST_MSG) - 1, bad);
    ESP_LOGI(TAG, "signature selftest: accept=%d reject-tampered=%d", good, reject);
}

/// 0 = 签名有效；1 = 清单没有签名；-1 = 签名无效或格式不对。/ 0 valid, 1 unsigned, -1 invalid or malformed.
static int manifest_sig_check(const cJSON* j) {
    const cJSON* sg = cJSON_GetObjectItem((cJSON*)j, "signature");
    if (!cJSON_IsString(sg) || !sg->valuestring[0]) return 1;
    uint8_t raw[64];
    if (!ajie_upd_hex_decode(sg->valuestring, raw, sizeof(raw))) return -1;
    char* msg = heap_caps_malloc(MANIFEST_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!msg) return -1;
    const size_t n = ajie_upd_sig_message(j, msg, MANIFEST_MAX);
    int rc = -1;
    if (n) {
        psa_crypto_init();
        rc = sig_verify(AJ_UPDATE_PUBKEY, (const uint8_t*)msg, n, raw) ? 0 : -1;
    }
    free(msg);
    return rc;
}

bool ajie_update_sig_required(void) { return s_sig_req; }
void ajie_update_set_sig_required(bool on) {
    s_sig_req = on;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "upd_sig_req", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

/* ---- 配置 / Configuration ---- */

void ajie_update_init(void) {
    nvs_handle_t h;
    // 出厂默认指向官网；用户在设置里清空保存成空串才表示“不检查”。/ Factory default points at the official site; a saved empty string means "do not check".
    snprintf(s_url, sizeof(s_url), "%s", AJ_UPDATE_DEFAULT_URL);
    char done[24] = "";
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_url);
        esp_err_t e = nvs_get_str(h, "url", s_url, &n);
        if (e == ESP_ERR_NVS_NOT_FOUND) snprintf(s_url, sizeof(s_url), "%s", AJ_UPDATE_DEFAULT_URL);
        else if (e != ESP_OK) s_url[0] = 0;
        n = sizeof(s_avail);
        if (nvs_get_str(h, "avail", s_avail, &n) != ESP_OK) s_avail[0] = 0;
        n = sizeof(s_skip);
        if (nvs_get_str(h, "skip", s_skip, &n) != ESP_OK) s_skip[0] = 0;
        n = sizeof(done);
        if (nvs_get_str(h, "done", done, &n) != ESP_OK) done[0] = 0;
        uint8_t sr = 0;
        if (nvs_get_u8(h, "upd_sig_req", &sr) == ESP_OK) s_sig_req = sr != 0;
        nvs_close(h);
    }
    // 上次在线升级后的第一次开机：升级成功提示一下，没起来（被回滚）也要说。/ First boot after an online update: say so on success, and also when the new firmware was rolled back.
    if (done[0]) {
        char msg[64];
        const char* run = esp_app_get_description()->version;
        if (!strcmp(done, run)) snprintf(msg, sizeof(msg), "已更新到 v%s", run);
        else snprintf(msg, sizeof(msg), "更新未生效，仍是 v%s", run);
        ajie_toast_set(msg);
        nvs_put_str("done", "");
    }
    // 已经升到（或超过）记下的版本就不再提示。/ Stop announcing once the running version has caught up.
    if (s_avail[0] && ver_cmp(s_avail, esp_app_get_description()->version) <= 0) {
        s_avail[0] = 0;
        nvs_put_str("avail", "");
    }
}

const char* ajie_update_url(void) { return s_url; }

esp_err_t ajie_update_set_url(const char* url) {
    if (!url) url = "";
    while (*url == ' ') url++;
    if (strlen(url) >= URL_MAX || (url[0] && strncmp(url, "https://", 8) && strncmp(url, "http://", 7)))
        return ESP_ERR_INVALID_ARG;
    if (!strcmp(url, s_url)) return ESP_OK;
    snprintf(s_url, sizeof(s_url), "%s", url);
    // 换了地址就忘掉旧结果，下次联网立即检查。/ A new address forgets the old result and checks on the next session.
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "url", s_url);
        nvs_set_u32(h, "day", 0);
        nvs_set_str(h, "avail", "");
        nvs_commit(h);
        nvs_close(h);
    }
    s_avail[0] = 0;
    set_state(AJ_UPD_IDLE, "");
    return ESP_OK;
}

bool ajie_update_available(char* version, size_t n) {
    if (!s_avail[0] || !strcmp(s_avail, s_skip)) return false;
    if (version && n) snprintf(version, n, "%s", s_avail);
    return true;
}

void ajie_update_status(aj_upd_status_t* out) {
    portENTER_CRITICAL(&s_mux);
    *out = s_st;
    portEXIT_CRITICAL(&s_mux);
}

const char* ajie_update_notes(void) { return s_notes ? s_notes : ""; }
const char* ajie_update_date(void) { return s_pub; }
static bool s_boot_changed;
bool ajie_update_bootloader_changed(void) { return s_boot_changed; }

// 跳过此版本：记下版本号，首页横幅和设置里不再提示它；更高的新版本出现时照常提示。
// Skip this version: remember it so the home banner and settings stop announcing it; a higher version announces itself again.
void ajie_update_skip(void) {
    char v[24];
    portENTER_CRITICAL(&s_mux);
    snprintf(v, sizeof(v), "%s", s_st.version);
    snprintf(s_skip, sizeof(s_skip), "%s", v);
    portEXIT_CRITICAL(&s_mux);
    nvs_put_str("skip", v);
}

bool ajie_update_is_skipped(void) { return s_skip[0] && !strcmp(s_skip, s_st.version); }

// 只有下载程序阶段能取消；写资源分区中途取消会留下半个镜像。/ Only the app download phase can be cancelled; cancelling mid-write of the assets leaves a half image.
bool ajie_update_can_cancel(void) { return s_task && s_install && s_st.phase == 1; }
void ajie_update_cancel(void) { if (ajie_update_can_cancel()) s_cancel = true; }

bool ajie_update_busy(void) { return s_task != NULL; }

/* ---- 检查 / Check ---- */

static bool copy_part(cJSON* o, char* url, char* sha, uint32_t* size, char mirrors[][DL_URL_MAX], int* nm) {
    cJSON* u = cJSON_GetObjectItem(o, "url");
    cJSON* h = cJSON_GetObjectItem(o, "sha256");
    cJSON* s = cJSON_GetObjectItem(o, "size");
    if (!cJSON_IsString(u) || !url_ok(u->valuestring) || !cJSON_IsString(h) || !sha_ok(h->valuestring)) return false;
    snprintf(url, DL_URL_MAX, "%s", u->valuestring);
    snprintf(sha, 65, "%s", h->valuestring);
    *size = cJSON_IsNumber(s) && s->valuedouble > 0 ? (uint32_t)s->valuedouble : 0;
    // 可选的 "mirrors": 主地址失败时按顺序换用。/ Optional "mirrors": used in order when the primary URL fails.
    *nm = ajie_upd_parse_mirrors(o, url, mirrors, AJ_UPD_MAX_MIRRORS);
    return true;
}

static void do_check(void) {
    set_state(AJ_UPD_CHECKING, "正在检查更新…");
    // 默认地址取不到时依次试备用清单（镜像）；用户自己填的地址不加备用。
    // With the default URL, fall back to the mirror manifests in turn; a user-entered URL gets none.
    const char* cand[3];
    const int nc = ajie_upd_manifest_candidates(s_url, AJ_UPDATE_DEFAULT_URL, AJ_UPDATE_MIRROR_MANIFEST_1,
                                                AJ_UPDATE_MIRROR_MANIFEST_2, cand);
    ajx_resp_t r = { 0 };
    int last_status = 0;
    int tried = 0;
    bool got = false;
    for (int i = 0; i < nc && !got && !s_cancel; i++) {
        if (i > 0) set_state(AJ_UPD_CHECKING, "正在换用镜像…");
        ajx_req_t q = { .method = "GET", .url = cand[i], .max = MANIFEST_MAX, .cancel = &s_cancel, .timeout_ms = 10000 };
        memset(&r, 0, sizeof(r));
        tried++;
        esp_err_t err = ajx_request(&q, &r);
        last_status = r.status;
        if (err == ESP_OK && r.status == 200 && r.body) {
            cJSON* probe = cJSON_Parse(r.body);  // 内容不是 JSON（被拦截页之类）也换下一个来源 / Not JSON (an interception page ...): next source
            got = probe != NULL;
            cJSON_Delete(probe);
        }
        if (!got) {
            ESP_LOGW(TAG, "manifest source %d failed (status %d)", i, r.status);
            ajx_resp_free(&r);
        }
    }
    if (!got) {
        char m[96];
        if (last_status) snprintf(m, sizeof(m), "取不到更新清单（HTTP %d，已试 %d 个来源）", last_status, tried);
        else snprintf(m, sizeof(m), "连不上更新服务器（已试 %d 个来源）", tried);
        set_state(AJ_UPD_FAILED, m);
        return;
    }
    cJSON* j = cJSON_Parse(r.body);
    ajx_resp_free(&r);
    // 官方地址（默认地址及其镜像）取到的清单要验签；用户自己填的地址说明他信任那个来源，不强制。
    // A manifest from the official source (default URL and its mirrors) is verified; a user-entered URL means the user trusts it.
    sig_selftest_once();
    if (!strcmp(s_url, AJ_UPDATE_DEFAULT_URL)) {
        const int sc = manifest_sig_check(j);
        if (sc < 0 || (sc > 0 && s_sig_req)) {
            cJSON_Delete(j);
            ESP_LOGW(TAG, "manifest rejected: signature %s", sc < 0 ? "invalid" : "missing");
            set_state(AJ_UPD_FAILED, sc < 0 ? "清单签名无效" : "清单没有签名");
            return;
        }
        if (sc > 0) ESP_LOGW(TAG, "unsigned manifest accepted (upd_sig_req=0)");
        else ESP_LOGI(TAG, "manifest signature ok");
    }
    cJSON* ver = cJSON_GetObjectItem(j, "version");
    cJSON* minv = cJSON_GetObjectItem(j, "min_version");
    cJSON* notes = cJSON_GetObjectItem(j, "notes");
    cJSON* pub = cJSON_GetObjectItem(j, "published");
    cJSON* app = cJSON_GetObjectItem(j, "app");
    cJSON* assets = cJSON_GetObjectItem(j, "assets");
    plan_t p = { 0 };
    bool ok = cJSON_IsString(ver) && ver->valuestring[0] && strlen(ver->valuestring) < 24 && cJSON_IsObject(app) &&
              copy_part(app, p.app_url, p.app_sha, &p.app_size, p.app_mirrors, &p.app_nm);
    if (ok && cJSON_IsObject(assets)) {
        ok = copy_part(assets, p.assets_url, p.assets_sha, &p.assets_size, p.assets_mirrors, &p.assets_nm);
        cJSON* tag = cJSON_GetObjectItem(assets, "tag");
        snprintf(p.assets_tag, sizeof(p.assets_tag), "%s", cJSON_IsString(tag) ? tag->valuestring : ver->valuestring);
        p.has_assets = ok;
    }
    if (!ok) {
        cJSON_Delete(j);
        set_state(AJ_UPD_FAILED, "更新清单格式不对");
        return;
    }
    if (!s_notes) s_notes = heap_caps_malloc(NOTES_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_notes) snprintf(s_notes, NOTES_MAX, "%s", cJSON_IsString(notes) ? notes->valuestring : "");
    snprintf(s_pub, sizeof(s_pub), "%s", cJSON_IsString(pub) ? pub->valuestring : "");
    // 可选字段：引导程序（bootloader）有变化时在线更新带不上，提示用户走网页安装。/ Optional field: a changed bootloader cannot ride on the online update, so tell the user to use the web installer.
    s_boot_changed = cJSON_IsTrue(cJSON_GetObjectItem(j, "bootloader_changed"));
    if (!s_plan) s_plan = heap_caps_malloc(sizeof(plan_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_plan) *s_plan = p;
    const char* cur = esp_app_get_description()->version;
    const ajie_assets_info_t* ai = ajie_assets_info();
    portENTER_CRITICAL(&s_mux);
    snprintf(s_st.version, sizeof(s_st.version), "%s", ver->valuestring);
    snprintf(s_st.min_version, sizeof(s_st.min_version), "%s", cJSON_IsString(minv) ? minv->valuestring : "");
    s_st.need_assets = p.has_assets && (!ai || strcmp(ai->tag, p.assets_tag) != 0);
    portEXIT_CRITICAL(&s_mux);
    const bool newer = ver_cmp(ver->valuestring, cur) > 0;
    const bool too_old = cJSON_IsString(minv) && ver_cmp(cur, minv->valuestring) < 0;
    cJSON_Delete(j);
    const uint32_t d = today();
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        if (d) nvs_set_u32(h, "day", d);
        nvs_set_str(h, "avail", newer ? s_st.version : "");  // 跳过的版本在 ajie_update_available() 里过滤 / Skipped versions are filtered in ajie_update_available()
        nvs_commit(h);
        nvs_close(h);
    }
    portENTER_CRITICAL(&s_mux);
    snprintf(s_avail, sizeof(s_avail), "%s", newer ? s_st.version : "");
    portEXIT_CRITICAL(&s_mux);
    if (!newer) set_state(AJ_UPD_LATEST, "已是最新版本");
    else if (too_old) set_state(AJ_UPD_INCOMPATIBLE, "当前版本太旧，请先用网页安装或 USB 刷机升级");
    else if (!s_plan) set_state(AJ_UPD_FAILED, "内存不足");
    else set_state(AJ_UPD_AVAILABLE, "");
    ESP_LOGI(TAG, "manifest %s (running %s) newer=%d too_old=%d assets=%d", s_st.version, cur, newer, too_old,
             s_st.need_assets);
}

/* ---- 安装 / Install ---- */

static bool on_progress(uint64_t done, uint64_t total, void* user) {
    const int phase = (int)(intptr_t)user;
    uint64_t t = total;
    if (!t && s_plan) t = phase == 1 ? s_plan->app_size : s_plan->assets_size;
    set_progress(phase, t ? (int)(done * 100 / t) : 0);
    if (s_deadline_us && esp_timer_get_time() > s_deadline_us) {  // 这个来源太慢：放弃，换下一个 / Too slow: give up on this source
        s_timed_out = true;
        return false;
    }
    return !s_cancel;
}

typedef struct {
    const esp_partition_t* part;
    esp_ota_handle_t h;
    bool begun;
    psa_hash_operation_t sha;
    uint32_t got;
} app_sink_t;

static esp_err_t app_sink(const uint8_t* data, size_t n, uint64_t total, void* user) {
    app_sink_t* s = user;
    if (!data) {
        if (total > s->part->size || (s_plan->app_size && total && total != s_plan->app_size)) return ESP_ERR_INVALID_SIZE;
        if (s->begun) return ESP_ERR_INVALID_STATE;
        esp_err_t err = esp_ota_begin(s->part, OTA_WITH_SEQUENTIAL_WRITES, &s->h);
        s->begun = err == ESP_OK;
        return err;
    }
    s->got += n;
    if (s->got > s->part->size) return ESP_ERR_INVALID_SIZE;
    if (psa_hash_update(&s->sha, data, n) != PSA_SUCCESS) return ESP_FAIL;
    return esp_ota_write(s->h, data, n);
}

// 资源镜像：先攒够头和条目表再 begin（和网页 OTA 的 assets_upload 一样），之后流式写。
// Assets: gather the header and entry table before begin (as the web OTA's assets_upload does), then stream.
typedef struct {
    ajie_assets_writer_t w;
    bool begun;
    uint8_t* head;
    size_t have, need;
    uint32_t total;
    psa_hash_operation_t sha;
    bool hash;  ///< 边写边算 sha（直写模式）/ Hash while writing (direct mode)
    int st;
} assets_sink_t;

#define HEAD_CAP (AJIE_ASSETS_HDR_SIZE + AJIE_ASSETS_ENTRY_SIZE * AJIE_ASSETS_MAX_ENTRIES)

static esp_err_t assets_feed(assets_sink_t* s, const uint8_t* data, size_t n) {
    if (s->hash && psa_hash_update(&s->sha, data, n) != PSA_SUCCESS) return ESP_FAIL;
    while (n && !s->begun) {
        size_t take = s->need - s->have < n ? s->need - s->have : n;
        memcpy(s->head + s->have, data, take);
        s->have += take;
        data += take;
        n -= take;
        if (s->have < s->need) continue;
        if (s->need == AJIE_ASSETS_HDR_SIZE) {
            size_t hdr = (size_t)(s->head[10] | s->head[11] << 8);
            if (hdr < AJIE_ASSETS_HDR_SIZE || hdr > HEAD_CAP) return ESP_ERR_INVALID_RESPONSE;
            if (hdr > s->have) { s->need = hdr; continue; }
        }
        esp_err_t err = ajie_assets_write_begin(&s->w, s->head, s->have, s->total, &s->st);
        if (err != ESP_OK) return err;
        s->begun = true;
        err = ajie_assets_write(&s->w, s->head, s->have);
        if (err != ESP_OK) return err;
    }
    return n ? ajie_assets_write(&s->w, data, n) : ESP_OK;
}

static esp_err_t assets_sink(const uint8_t* data, size_t n, uint64_t total, void* user) {
    assets_sink_t* s = user;
    if (!data) {
        if (!s->total) s->total = (uint32_t)total;
        const esp_partition_t* part = ajie_assets_partition();
        if (!s->total || !part || s->total > part->size) return ESP_ERR_INVALID_SIZE;
        return ESP_OK;
    }
    return assets_feed(s, data, n);
}

static esp_err_t file_sha(const char* path, uint8_t out[32], uint32_t* size) {
    FILE* f = fopen(path, "rb");
    uint8_t* buf = heap_caps_malloc(FILE_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    psa_hash_operation_t op = psa_hash_operation_init();
    esp_err_t err = f && buf && psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS ? ESP_OK : ESP_FAIL;
    *size = 0;
    while (err == ESP_OK) {
        size_t r = fread(buf, 1, FILE_CHUNK, f);
        if (!r) break;
        *size += (uint32_t)r;
        if (psa_hash_update(&op, buf, r) != PSA_SUCCESS) err = ESP_FAIL;
    }
    size_t len = 0;
    if (err == ESP_OK && psa_hash_finish(&op, out, 32, &len) != PSA_SUCCESS) err = ESP_FAIL;
    if (err != ESP_OK) psa_hash_abort(&op);
    if (f) fclose(f);
    free(buf);
    return err;
}

// 资源镜像：有 TF 卡先落盘验 sha 再写分区；否则直写、写头前验 sha。返回的 msg 给用户看。
// Assets: with a card, stage and verify before writing the partition; otherwise write directly and verify before
// the header. msg is shown to the user.
static esp_err_t install_assets_from(const char* url, char* msg, size_t mn, bool* retry) {
    *retry = false;
    assets_sink_t s = { .need = AJIE_ASSETS_HDR_SIZE, .total = s_plan->assets_size };
    s.head = heap_caps_malloc(HEAD_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s.head) { snprintf(msg, mn, "内存不足"); return ESP_ERR_NO_MEM; }
    uint8_t d[32];
    size_t dl = 0;
    esp_err_t err;
    uint64_t free_bytes = 0;
    const bool staged = sd_ready(&free_bytes) && free_bytes > (uint64_t)s_plan->assets_size + 2u * 1024u * 1024u;
    if (staged) {
        mkdir("/sdcard/.ajie", 0755);
        mkdir(STAGE_DIR, 0755);
        err = ajie_https_download(url, STAGE_ASSETS, free_bytes, on_progress, (void*)(intptr_t)2);
        uint32_t size = 0;
        if (err == ESP_OK) err = file_sha(STAGE_ASSETS, d, &size);
        if (err != ESP_OK) { snprintf(msg, mn, "资源镜像下载失败"); *retry = true; }
        else if (!sha_match(d, s_plan->assets_sha)) { err = ESP_ERR_INVALID_CRC; *retry = true; snprintf(msg, mn, "资源镜像校验失败（sha256 不符），未改动"); }
        if (err == ESP_OK) {
            // 校验过了才动分区。/ Touch the partition only after the check.
            s.total = size;
            FILE* f = fopen(STAGE_ASSETS, "rb");
            uint8_t* buf = heap_caps_malloc(FILE_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!f || !buf) err = ESP_FAIL;
            while (err == ESP_OK) {
                size_t r = fread(buf, 1, FILE_CHUNK, f);
                if (!r) break;
                err = assets_feed(&s, buf, r);
            }
            if (f) fclose(f);
            free(buf);
            if (err != ESP_OK) snprintf(msg, mn, "写入资源分区失败");
        }
        unlink(STAGE_ASSETS);
    } else {
        s.hash = true;
        s.sha = psa_hash_operation_init();
        err = psa_hash_setup(&s.sha, PSA_ALG_SHA_256) == PSA_SUCCESS ? ESP_OK : ESP_FAIL;
        if (err == ESP_OK) err = ajie_https_stream(url, assets_sink, &s, on_progress, (void*)(intptr_t)2);
        if (err == ESP_OK && psa_hash_finish(&s.sha, d, 32, &dl) != PSA_SUCCESS) err = ESP_FAIL;
        else if (err != ESP_OK) psa_hash_abort(&s.sha);
        if (err != ESP_OK) { snprintf(msg, mn, "资源镜像下载失败"); *retry = true; }
        else if (!sha_match(d, s_plan->assets_sha)) { err = ESP_ERR_INVALID_CRC; *retry = true; snprintf(msg, mn, "资源镜像校验失败（sha256 不符）"); }
    }
    if (err == ESP_OK && !s.begun) { err = ESP_ERR_INVALID_SIZE; snprintf(msg, mn, "资源镜像不完整"); }
    if (err == ESP_OK) {
        err = ajie_assets_write_end(&s.w, &s.st);
        if (err != ESP_OK) snprintf(msg, mn, "%s", ajie_assets_status_text(s.st));
    } else if (s.begun) ajie_assets_write_abort(&s.w);
    free(s.head);
    return err;
}

typedef struct {
    char* msg;
    size_t mn;
    esp_err_t err;
    int tried;
} assets_try_t;

static aj_src_result_t assets_try(const char* url, int index, void* user) {
    assets_try_t* t = user;
    if (index > 0) {
        set_state(AJ_UPD_INSTALLING, "正在换用镜像…");
        vTaskDelay(pdMS_TO_TICKS(400));  // 让进度页能看到提示 / Let the progress page show the notice
        set_state(AJ_UPD_INSTALLING, "正在下载资源镜像…");
    }
    set_progress(2, 0);
    s_timed_out = false;
    s_deadline_us = esp_timer_get_time() + ATTEMPT_ASSETS_US;
    bool retry = false;
    t->err = install_assets_from(url, t->msg, t->mn, &retry);
    s_deadline_us = 0;
    if (t->err == ESP_OK) return AJ_SRC_OK;
    ESP_LOGW(TAG, "assets source %d failed: %s%s", index, t->msg, s_timed_out ? " (timeout)" : "");
    return retry ? AJ_SRC_RETRY : AJ_SRC_ABORT;
}

// 资源镜像：主地址失败时依次换镜像，每个来源只试一次。/ Assets: on failure switch to the mirrors in turn, one try each.
static esp_err_t install_assets(char* msg, size_t mn) {
    assets_try_t t = { .msg = msg, .mn = mn, .err = ESP_FAIL };
    aj_src_result_t r = ajie_upd_try_sources(s_plan->assets_url, s_plan->assets_mirrors, s_plan->assets_nm, assets_try, &t,
                                             &t.tried);
    if (r != AJ_SRC_OK && t.tried > 1 && strlen(msg) + 32 < mn) {
        char extra[40];
        snprintf(extra, sizeof(extra), "（已试 %d 个来源）", t.tried);
        strncat(msg, extra, mn - strlen(msg) - 1);
    }
    return t.err;
}

typedef struct {
    app_sink_t a;
    esp_err_t err;
    bool sha_bad;
    int tried;
} app_try_t;

static aj_src_result_t app_try(const char* url, int index, void* user) {
    app_try_t* t = user;
    if (index > 0) {
        set_state(AJ_UPD_INSTALLING, "正在换用镜像…");
        vTaskDelay(pdMS_TO_TICKS(400));  // 让进度页能看到提示 / Let the progress page show the notice
        set_state(AJ_UPD_INSTALLING, "正在下载程序…");
    }
    if (t->a.begun) esp_ota_abort(t->a.h);  // 上一个来源写了一半：丢掉 / The previous source wrote part of it: drop that
    t->a.begun = false;
    t->a.got = 0;
    t->a.sha = psa_hash_operation_init();
    set_progress(1, 0);
    s_timed_out = false;
    s_deadline_us = esp_timer_get_time() + ATTEMPT_APP_US;
    esp_err_t err = psa_hash_setup(&t->a.sha, PSA_ALG_SHA_256) == PSA_SUCCESS ? ESP_OK : ESP_FAIL;
    if (err == ESP_OK) err = ajie_https_stream(url, app_sink, &t->a, on_progress, (void*)(intptr_t)1);
    s_deadline_us = 0;
    uint8_t d[32];
    size_t dl = 0;
    t->sha_bad = false;
    if (err == ESP_OK && psa_hash_finish(&t->a.sha, d, 32, &dl) != PSA_SUCCESS) err = ESP_FAIL;
    else if (err != ESP_OK) psa_hash_abort(&t->a.sha);
    if (err == ESP_OK && !sha_match(d, s_plan->app_sha)) { err = ESP_ERR_INVALID_CRC; t->sha_bad = true; }
    t->err = err;
    if (err == ESP_OK) return AJ_SRC_OK;
    ESP_LOGW(TAG, "app source %d failed: %s%s", index, esp_err_to_name(err), s_timed_out ? " (timeout)" : "");
    if (s_cancel || err == ESP_ERR_NO_MEM) return AJ_SRC_ABORT;
    return AJ_SRC_RETRY;
}

static void do_install(void) {
    char msg[96] = "";
    set_state(AJ_UPD_INSTALLING, "正在下载程序…");
    set_progress(1, 0);
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (running && esp_ota_get_state_partition(running, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        set_state(AJ_UPD_FAILED, "当前固件还在试用期，请正常使用 1 分钟后再升级");
        return;
    }
    app_try_t t = { .a = { .part = esp_ota_get_next_update_partition(NULL) } };
    if (!t.a.part) { set_state(AJ_UPD_FAILED, "当前分区表不支持在线升级"); return; }
    psa_crypto_init();
    // 主地址失败（连接、超时、HTTP 错误、sha256 不符）就依次换镜像，每个来源只试一次。
    // On failure of the primary URL (connect, timeout, HTTP error, sha256 mismatch) switch to the mirrors, one try each.
    aj_src_result_t sr = ajie_upd_try_sources(s_plan->app_url, s_plan->app_mirrors, s_plan->app_nm, app_try, &t, &t.tried);
    esp_err_t err = sr == AJ_SRC_OK ? ESP_OK : (t.err != ESP_OK ? t.err : ESP_FAIL);
    app_sink_t* ap = &t.a;
    if (err != ESP_OK) {
        if (s_cancel) snprintf(msg, sizeof(msg), "已取消，旧固件未改动");
        else if (t.sha_bad) snprintf(msg, sizeof(msg), "程序校验失败（sha256 不符，已试 %d 个来源），旧固件未改动", t.tried);
        else snprintf(msg, sizeof(msg), "程序下载失败（已试 %d 个来源），旧固件未改动", t.tried);
    }
    if (err == ESP_OK) {
        err = esp_ota_end(ap->h);
        ap->begun = false;
        if (err != ESP_OK) snprintf(msg, sizeof(msg), "程序镜像无效，旧固件未改动");
    }
    if (err == ESP_OK) {
        // 只接受同一项目、版本与清单一致的程序。/ Accept only the same project with the manifest's version.
        esp_app_desc_t desc;
        const esp_app_desc_t* cur = esp_app_get_description();
        if (esp_ota_get_partition_description(ap->part, &desc) != ESP_OK || strcmp(desc.project_name, cur->project_name)) {
            err = ESP_ERR_INVALID_VERSION;
            snprintf(msg, sizeof(msg), "下载的不是 %s 固件，已拒绝", cur->project_name);
        } else if (strcmp(desc.version, s_st.version)) {
            err = ESP_ERR_INVALID_VERSION;
            snprintf(msg, sizeof(msg), "程序版本（%.20s）与清单（%.20s）不符", desc.version, s_st.version);
        }
    }
    if (ap->begun) esp_ota_abort(ap->h);
    if (err == ESP_OK && s_st.need_assets) {
        set_state(AJ_UPD_INSTALLING, "正在下载资源镜像…");
        set_progress(2, 0);
        err = install_assets(msg, sizeof(msg));
    }
    if (err == ESP_OK) err = esp_ota_set_boot_partition(ap->part);
    if (err != ESP_OK) {
        if (!msg[0]) snprintf(msg, sizeof(msg), "升级失败：%s", esp_err_to_name(err));
        ESP_LOGW(TAG, "install failed: %s (%s)", msg, esp_err_to_name(err));
        set_state(AJ_UPD_FAILED, msg);
        return;
    }
    nvs_put_str("done", s_st.version);  // 下次开机据此提示成功或回滚 / Next boot reports success or rollback from this
    ESP_LOGI(TAG, "update %s written to %s, restarting", s_st.version, ap->part->label);
    set_state(AJ_UPD_DONE, "升级完成，正在重启…");
    vTaskDelay(pdMS_TO_TICKS(2500));
    esp_restart();
}

static void worker(void* arg) {
    (void)arg;
    if (s_install) do_install();
    else do_check();
    s_task = NULL;
    vTaskDelete(NULL);
}

static bool spawn(bool install) {
    if (s_task) return false;
    s_cancel = false;
    s_install = install;
    // 栈在内部 RAM（安装要写 flash）。/ Stack in internal RAM (installing writes flash).
    if (xTaskCreatePinnedToCore(worker, "ajie_upd", 10240, NULL, 4, &s_task, 1) != pdPASS) {
        s_task = NULL;
        return false;
    }
    return true;
}

bool ajie_update_check_async(void) {
    if (!s_url[0]) return false;
    return spawn(false);
}

bool ajie_update_install_async(void) {
    aj_upd_status_t st;
    ajie_update_status(&st);
    if (st.state != AJ_UPD_AVAILABLE || !s_plan) return false;
    return spawn(true);
}

void ajie_update_on_session(bool up) {
    if (!up) {
        // 只等检查（很快）；安装中的下载会因断网失败，旧固件不动。/ Wait only for a check (short); an install
        // loses its network and fails without touching the old firmware.
        if (s_task && !s_install) {
            s_cancel = true;
            for (int i = 0; i < 30 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
        }
        return;
    }
    if (!s_url[0] || !ajie_rel_auto_net_allowed() || s_task) return;
    uint32_t last = 0;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "day", &last);
        nvs_close(h);
    }
    const uint32_t d = today();
    if (d && last == d) return;  // 今天查过了 / Already checked today
    ESP_LOGI(TAG, "daily check");
    spawn(false);
}

/* ---- 网页设置 / Web settings ---- */

void ajie_update_settings_items(cJSON* a) {
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "key", "update_url");
    cJSON_AddStringToObject(o, "label", "更新清单地址");
    cJSON_AddStringToObject(o, "group", "固件更新");
    cJSON_AddStringToObject(o, "type", "text");
    cJSON_AddStringToObject(o, "value", s_url);
    cJSON_AddStringToObject(o, "placeholder", "https://veradroid.wenjin.jp/static/ajie/update.json（留空不检查）");
    cJSON_AddItemToArray(a, o);
    o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "key", "update_check");
    cJSON_AddStringToObject(o, "label", "立即检查更新");
    cJSON_AddStringToObject(o, "group", "固件更新");
    cJSON_AddStringToObject(o, "type", "action");
    cJSON_AddItemToArray(a, o);
}

esp_err_t ajie_update_settings_apply(cJSON* root) {
    esp_err_t err = ESP_OK;
    cJSON* u = cJSON_GetObjectItem(root, "update_url");
    if (cJSON_IsString(u) && ajie_update_set_url(u->valuestring) != ESP_OK) err = ESP_ERR_INVALID_ARG;
    if (cJSON_IsTrue(cJSON_GetObjectItem(root, "update_check"))) ajie_update_check_async();
    return err;
}
