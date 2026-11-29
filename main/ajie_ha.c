/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 家居数据层。见 ajie_ha.h。/ AJie Home data layer. See ajie_ha.h.
 */
#include "ajie_ha.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ajie_httpx.h"
#include "ajie_lunar.h"
#include "ajie_ui.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

static const char* TAG = "ajie_ha";

#define NS "ajha"
#define URL_MAX 200
#define TOKEN_MAX 400
#define CACHE_PATH "/sdcard/.ajie/ha_cache.json"
#define RESP_MAX (32 * 1024)

static aj_ha_entity_t* s_ents;   // PSRAM，AJ_HA_MAX 项 / PSRAM, AJ_HA_MAX entries
static aj_ha_state_t* s_states;  // PSRAM
static int s_n = -1;             // -1 = 还没读 / not loaded yet
static char s_updated[8];
static bool s_cache_loaded;
static SemaphoreHandle_t s_lock;

static void lock(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

/* ---- NVS ---- */

static void get_str(const char* key, char* out, size_t cap) {
    nvs_handle_t h;
    out[0] = 0;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n = cap;
    if (nvs_get_str(h, key, out, &n) != ESP_OK) out[0] = 0;
    nvs_close(h);
}

static esp_err_t set_str(const char* key, const char* v) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = v[0] ? nvs_set_str(h, key, v) : nvs_erase_key(h, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static int get_u8(const char* key, int dflt) {
    nvs_handle_t h;
    uint8_t v = (uint8_t)dflt;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, key, &v); nvs_close(h); }
    return v;
}

static void set_u8(const char* key, int v) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, key, (uint8_t)v);
    nvs_commit(h);
    nvs_close(h);
}

static bool id_ok(const char* s) {
    size_t n = strlen(s);
    if (n < 3 || n >= AJ_HA_ID_MAX) return false;
    const char* dot = strchr(s, '.');
    if (!dot || dot == s || !dot[1] || strchr(dot + 1, '.')) return false;
    for (const char* p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '.')) return false;
    return true;
}

static bool name_ok(const char* s) {
    size_t n = strlen(s);
    if (n >= AJ_HA_NAME_MAX) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) return false;
    return true;
}

// 解析实体列表 JSON 到 out，返回个数；格式错返回 -1。/ Parse an entity-list JSON into out; -1 on bad shape.
static int parse_entities(const char* json, aj_ha_entity_t* out) {
    cJSON* root = cJSON_Parse(json);
    cJSON* items = cJSON_GetObjectItem(root, "items");
    int n = 0;
    if (!cJSON_IsArray(items) || cJSON_GetArraySize(items) > AJ_HA_MAX) { cJSON_Delete(root); return -1; }
    cJSON* it;
    cJSON_ArrayForEach(it, items) {
        cJSON* id = cJSON_GetObjectItem(it, "id");
        cJSON* name = cJSON_GetObjectItem(it, "name");
        cJSON* kind = cJSON_GetObjectItem(it, "kind");
        if (!cJSON_IsString(id) || !id_ok(id->valuestring) || (name && (!cJSON_IsString(name) || !name_ok(name->valuestring))) ||
            !cJSON_IsNumber(kind) || kind->valueint < 0 || kind->valueint >= AJ_HA_KIND_COUNT) { n = -1; break; }
        memset(&out[n], 0, sizeof(out[n]));
        snprintf(out[n].id, sizeof(out[n].id), "%s", id->valuestring);
        snprintf(out[n].name, sizeof(out[n].name), "%s", name ? name->valuestring : "");
        out[n].kind = (uint8_t)kind->valueint;
        n++;
    }
    cJSON_Delete(root);
    return n;
}

static bool ensure_mem(void) {
    if (!s_ents) s_ents = heap_caps_calloc(AJ_HA_MAX, sizeof(aj_ha_entity_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_states) s_states = heap_caps_calloc(AJ_HA_MAX, sizeof(aj_ha_state_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_ents && s_states;
}

static void load_cache(void);

// 调用方持锁。/ Caller holds the lock.
static void load_entities(void) {
    if (s_n >= 0 || !ensure_mem()) return;
    s_n = 0;
    char* buf = heap_caps_malloc(4000, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return;
    get_str("ents", buf, 4000);
    if (buf[0]) {
        int n = parse_entities(buf, s_ents);
        s_n = n > 0 ? n : 0;
    }
    free(buf);
    load_cache();
}

bool ajie_ha_configured(void) {
    char url[URL_MAX + 1];
    get_str("url", url, sizeof(url));
    return url[0] != 0;
}

int ajie_ha_count(void) {
    lock();
    load_entities();
    int n = s_n > 0 ? s_n : 0;
    unlock();
    return n;
}

bool ajie_ha_entity(int i, aj_ha_entity_t* out) {
    lock();
    load_entities();
    bool ok = i >= 0 && i < s_n;
    if (ok) *out = s_ents[i];
    unlock();
    return ok;
}

bool ajie_ha_state(int i, aj_ha_state_t* out) {
    lock();
    load_entities();
    bool ok = i >= 0 && i < s_n && s_states[i].ok;
    if (ok) *out = s_states[i];
    unlock();
    return ok;
}

void ajie_ha_updated(char* out, int cap) {
    lock();
    load_entities();
    snprintf(out, (size_t)cap, "%s", s_updated);
    unlock();
}

int ajie_ha_interval_min(void) {
    int v = get_u8("min", 15);
    return v >= 5 && v <= 120 ? v : 15;
}

bool ajie_ha_confirm(void) { return get_u8("confirm", 1) != 0; }

bool ajie_ha_is_on(const char* s) {
    return !strcmp(s, "on") || !strcmp(s, "open") || !strcmp(s, "playing") || !strcmp(s, "home") || !strcmp(s, "unlocked");
}

const char* ajie_ha_cond_text(const char* c) {
    static const char* const map[][2] = {
        { "sunny", "晴" }, { "clear-night", "晴夜" }, { "partlycloudy", "多云" }, { "cloudy", "阴" },
        { "rainy", "雨" }, { "pouring", "大雨" }, { "lightning", "雷" }, { "lightning-rainy", "雷雨" },
        { "snowy", "雪" }, { "snowy-rainy", "雨夹雪" }, { "hail", "冰雹" }, { "fog", "雾" },
        { "windy", "风" }, { "windy-variant", "风" }, { "exceptional", "异常" },
    };
    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) if (!strcmp(c, map[i][0])) return map[i][1];
    return c;
}

/* ---- 缓存文件 / Cache file ---- */

static void save_cache(void) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "t", s_updated);
    cJSON* arr = cJSON_AddArrayToObject(root, "s");
    for (int i = 0; i < s_n; i++) {
        const aj_ha_state_t* st = &s_states[i];
        cJSON* o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", s_ents[i].id);
        cJSON_AddBoolToObject(o, "ok", st->ok);
        cJSON_AddStringToObject(o, "v", st->state);
        cJSON_AddStringToObject(o, "u", st->unit);
        cJSON_AddStringToObject(o, "x", st->extra);
        cJSON_AddStringToObject(o, "tp", st->temp);
        cJSON_AddStringToObject(o, "h", st->hum);
        cJSON* fc = cJSON_AddArrayToObject(o, "fc");
        for (int k = 0; k < st->fc_n; k++) {
            cJSON* f = cJSON_CreateArray();
            cJSON_AddItemToArray(f, cJSON_CreateString(st->fc[k].cond));
            cJSON_AddItemToArray(f, cJSON_CreateNumber(st->fc[k].hi));
            cJSON_AddItemToArray(f, cJSON_CreateNumber(st->fc[k].lo));
            cJSON_AddItemToArray(f, cJSON_CreateNumber(st->fc[k].wday));
            cJSON_AddItemToArray(fc, f);
        }
        cJSON_AddItemToArray(arr, o);
    }
    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!text) return;
    mkdir("/sdcard/.ajie", 0775);
    FILE* f = fopen(CACHE_PATH, "wb");
    if (f) { fputs(text, f); fclose(f); }
    cJSON_free(text);
}

static void copy_str(cJSON* o, const char* k, char* out, size_t cap) {
    cJSON* x = cJSON_GetObjectItem(o, k);
    snprintf(out, cap, "%s", cJSON_IsString(x) ? x->valuestring : "");
}

// 调用方持锁；只认 id 对得上的项。/ Caller holds the lock; only entries whose id still matches.
static void load_cache(void) {
    if (s_cache_loaded) return;
    s_cache_loaded = true;
    FILE* f = fopen(CACHE_PATH, "rb");
    if (!f) return;
    char* buf = heap_caps_malloc(16 * 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t n = buf ? fread(buf, 1, 16 * 1024 - 1, f) : 0;
    fclose(f);
    if (!buf) return;
    buf[n] = 0;
    cJSON* root = cJSON_Parse(buf);
    free(buf);
    copy_str(root, "t", s_updated, sizeof(s_updated));
    cJSON* arr = cJSON_GetObjectItem(root, "s");
    int i = 0;
    cJSON* o;
    if (cJSON_IsArray(arr)) cJSON_ArrayForEach(o, arr) {
        if (i >= s_n) break;
        cJSON* id = cJSON_GetObjectItem(o, "id");
        if (cJSON_IsString(id) && !strcmp(id->valuestring, s_ents[i].id)) {
            aj_ha_state_t* st = &s_states[i];
            memset(st, 0, sizeof(*st));
            st->ok = cJSON_IsTrue(cJSON_GetObjectItem(o, "ok"));
            copy_str(o, "v", st->state, sizeof(st->state));
            copy_str(o, "u", st->unit, sizeof(st->unit));
            copy_str(o, "x", st->extra, sizeof(st->extra));
            copy_str(o, "tp", st->temp, sizeof(st->temp));
            copy_str(o, "h", st->hum, sizeof(st->hum));
            cJSON* fc = cJSON_GetObjectItem(o, "fc");
            cJSON* fa;
            if (cJSON_IsArray(fc)) cJSON_ArrayForEach(fa, fc) {
                if (st->fc_n >= 3 || cJSON_GetArraySize(fa) < 4) break;
                aj_ha_fc_t* d = &st->fc[st->fc_n++];
                cJSON* c = cJSON_GetArrayItem(fa, 0);
                snprintf(d->cond, sizeof(d->cond), "%s", cJSON_IsString(c) ? c->valuestring : "");
                d->hi = (int16_t)cJSON_GetArrayItem(fa, 1)->valueint;
                d->lo = (int16_t)cJSON_GetArrayItem(fa, 2)->valueint;
                d->wday = (uint8_t)(cJSON_GetArrayItem(fa, 3)->valueint % 7);
            }
        }
        i++;
    }
    cJSON_Delete(root);
}

/* ---- 网络 / Network ---- */

typedef struct {
    char url[URL_MAX + 1];
    char auth[TOKEN_MAX + 16];
} conn_t;

static bool conn_load(conn_t* c) {
    get_str("url", c->url, sizeof(c->url));
    size_t n = strlen(c->url);
    while (n && c->url[n - 1] == '/') c->url[--n] = 0;
    char token[TOKEN_MAX + 1];
    get_str("token", token, sizeof(token));
    snprintf(c->auth, sizeof(c->auth), "Bearer %s", token);
    memset(token, 0, sizeof(token));
    return c->url[0] && strlen(c->auth) > 7;
}

static esp_err_t call(const conn_t* c, const char* method, const char* path, const char* body, ajx_resp_t* r) {
    char* url = malloc(URL_MAX + 128);
    if (!url) return ESP_ERR_NO_MEM;
    snprintf(url, URL_MAX + 128, "%s%s", c->url, path);
    const char* hdr[] = { "Authorization", c->auth, NULL };
    ajx_req_t q = { .method = method, .url = url, .headers = hdr, .body = body, .body_len = body ? strlen(body) : 0,
                    .content_type = body ? "application/json" : NULL, .max = RESP_MAX, .timeout_ms = 15000 };
    esp_err_t err = ajx_request(&q, r);
    free(url);
    if (err == ESP_OK && (r->status == 401 || r->status == 403)) { ajx_resp_free(r); return ESP_ERR_INVALID_STATE; }
    if (err == ESP_OK && r->status == 404) { ajx_resp_free(r); return ESP_ERR_NOT_FOUND; }
    if (err == ESP_OK && (r->status < 200 || r->status >= 300 || !r->body)) { ajx_resp_free(r); return ESP_ERR_INVALID_RESPONSE; }
    return err;
}

// 数字状态保留一位小数；非数字原样。/ Numeric states keep one decimal; others stay as is.
static void fmt_number(const char* in, char* out, size_t cap) {
    char* end = NULL;
    double v = strtod(in, &end);
    if (end && end != in && !*end) {
        const char* dot = strchr(in, '.');
        if (dot && strlen(dot + 1) > 1) { snprintf(out, cap, "%.1f", v); return; }
    }
    snprintf(out, cap, "%s", in);
}

static void num_attr(cJSON* attrs, const char* k, char* out, size_t cap) {
    cJSON* x = cJSON_GetObjectItem(attrs, k);
    if (cJSON_IsNumber(x)) {
        double v = x->valuedouble;
        if (fabs(v - round(v)) < 0.05) snprintf(out, cap, "%d", (int)round(v));
        else snprintf(out, cap, "%.1f", v);
    } else if (cJSON_IsString(x)) snprintf(out, cap, "%s", x->valuestring);
    else out[0] = 0;
}

static int wday_of(const char* iso) {
    int y = 0, m = 0, d = 0;
    if (sscanf(iso, "%d-%d-%d", &y, &m, &d) != 3) return 0;
    int days = ajie_days_from_civil(y, m, d);
    return ((days % 7) + 11) % 7;  // 1970-01-01 是周四 / 1970-01-01 was a Thursday
}

static void parse_forecast(cJSON* arr, aj_ha_state_t* st) {
    st->fc_n = 0;
    cJSON* f;
    if (cJSON_IsArray(arr)) cJSON_ArrayForEach(f, arr) {
        if (st->fc_n >= 3) break;
        aj_ha_fc_t* d = &st->fc[st->fc_n];
        cJSON* c = cJSON_GetObjectItem(f, "condition");
        cJSON* t = cJSON_GetObjectItem(f, "datetime");
        cJSON* hi = cJSON_GetObjectItem(f, "temperature");
        cJSON* lo = cJSON_GetObjectItem(f, "templow");
        if (!cJSON_IsString(c) || !cJSON_IsNumber(hi)) continue;
        snprintf(d->cond, sizeof(d->cond), "%s", c->valuestring);
        d->hi = (int16_t)round(hi->valuedouble);
        d->lo = (int16_t)(cJSON_IsNumber(lo) ? round(lo->valuedouble) : hi->valuedouble);
        d->wday = (uint8_t)(cJSON_IsString(t) ? wday_of(t->valuestring) : 0);
        st->fc_n++;
    }
}

// 拉一个实体：结果先写进 out（不持锁），调用方再合并。/ Fetch one entity into out without the lock.
static esp_err_t fetch_one(const conn_t* c, const aj_ha_entity_t* e, aj_ha_state_t* out) {
    char path[AJ_HA_ID_MAX + 16];
    snprintf(path, sizeof(path), "/api/states/%s", e->id);
    ajx_resp_t r = { 0 };
    esp_err_t err = call(c, "GET", path, NULL, &r);
    if (err != ESP_OK) return err;
    cJSON* root = cJSON_Parse(r.body);
    ajx_resp_free(&r);
    cJSON* state = cJSON_GetObjectItem(root, "state");
    cJSON* attrs = cJSON_GetObjectItem(root, "attributes");
    if (!cJSON_IsString(state)) { cJSON_Delete(root); return ESP_ERR_INVALID_RESPONSE; }
    memset(out, 0, sizeof(*out));
    out->ok = true;
    copy_str(attrs, "unit_of_measurement", out->unit, sizeof(out->unit));
    copy_str(attrs, "friendly_name", out->extra, sizeof(out->extra));
    switch (e->kind) {
        case AJ_HA_WEATHER:
            snprintf(out->state, sizeof(out->state), "%s", state->valuestring);
            num_attr(attrs, "temperature", out->temp, sizeof(out->temp));
            num_attr(attrs, "humidity", out->hum, sizeof(out->hum));
            copy_str(attrs, "temperature_unit", out->unit, sizeof(out->unit));
            parse_forecast(cJSON_GetObjectItem(attrs, "forecast"), out);  // 旧版 HA 在属性里 / Older HA keeps it here
            break;
        case AJ_HA_CALENDAR: {
            cJSON* msg = cJSON_GetObjectItem(attrs, "message");
            cJSON* start = cJSON_GetObjectItem(attrs, "start_time");
            snprintf(out->state, sizeof(out->state), "%s", cJSON_IsString(msg) && msg->valuestring[0] ? msg->valuestring : "");
            out->extra[0] = 0;
            int y, mo, d, h, mi;
            if (cJSON_IsString(start) && sscanf(start->valuestring, "%d-%d-%d %d:%d", &y, &mo, &d, &h, &mi) == 5)
                snprintf(out->extra, sizeof(out->extra), "%d月%d日 %02d:%02d", mo, d, h, mi);
            else if (cJSON_IsString(start) && sscanf(start->valuestring, "%d-%d-%d", &y, &mo, &d) == 3)
                snprintf(out->extra, sizeof(out->extra), "%d月%d日 全天", mo, d);
            break;
        }
        default:
            fmt_number(state->valuestring, out->state, sizeof(out->state));
            break;
    }
    cJSON_Delete(root);
    if (e->kind == AJ_HA_WEATHER && out->fc_n == 0) {
        // 新版 HA：预报要调动作取。/ Newer HA: the forecast comes from an action with response data.
        char body[AJ_HA_ID_MAX + 48];
        snprintf(body, sizeof(body), "{\"entity_id\":\"%s\",\"type\":\"daily\"}", e->id);
        if (call(c, "POST", "/api/services/weather/get_forecasts?return_response", body, &r) == ESP_OK) {
            cJSON* fr = cJSON_Parse(r.body);
            ajx_resp_free(&r);
            cJSON* sr = cJSON_GetObjectItem(fr, "service_response");
            parse_forecast(cJSON_GetObjectItem(cJSON_GetObjectItem(sr, e->id), "forecast"), out);
            cJSON_Delete(fr);
        }
    }
    return ESP_OK;
}

static void stamp_now(void) {
    int y, mo, d, wd, h, mi;
    if (aj_local_time(&y, &mo, &d, &wd, &h, &mi)) snprintf(s_updated, sizeof(s_updated), "%02d:%02d", h, mi);
    else snprintf(s_updated, sizeof(s_updated), "--:--");
}

esp_err_t ajie_ha_fetch_all(int* ok_count, volatile bool* cancel) {
    *ok_count = 0;
    conn_t* c = malloc(sizeof(*c));
    aj_ha_entity_t* e = malloc(sizeof(*e));
    aj_ha_state_t* st = malloc(sizeof(*st));
    if (!c || !e || !st) { free(c); free(e); free(st); return ESP_ERR_NO_MEM; }
    esp_err_t res = ESP_OK;
    if (!conn_load(c)) res = ESP_ERR_NOT_SUPPORTED;
    const int n = ajie_ha_count();
    for (int i = 0; res == ESP_OK && i < n && !(cancel && *cancel); i++) {
        if (!ajie_ha_entity(i, e)) break;
        esp_err_t err = fetch_one(c, e, st);
        if (err == ESP_ERR_INVALID_STATE) { res = err; break; }
        lock();
        if (i < s_n && !strcmp(s_ents[i].id, e->id)) {
            if (err == ESP_OK) { s_states[i] = *st; (*ok_count)++; }
            else if (err == ESP_ERR_NOT_FOUND) { memset(&s_states[i], 0, sizeof(s_states[i])); }
        }
        unlock();
        if (err != ESP_OK) ESP_LOGW(TAG, "%s: %s", e->id, esp_err_to_name(err));
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND && *ok_count == 0 && i == 0) res = err;  // 第一项就连不上 / First one unreachable
    }
    if (*ok_count > 0) {
        lock();
        stamp_now();
        save_cache();
        unlock();
        res = ESP_OK;
    }
    memset(c, 0, sizeof(*c));
    free(c); free(e); free(st);
    return res;
}

esp_err_t ajie_ha_toggle(int i) {
    conn_t* c = malloc(sizeof(*c));
    aj_ha_entity_t* e = malloc(sizeof(*e));
    aj_ha_state_t* st = malloc(sizeof(*st));
    esp_err_t err = (!c || !e || !st) ? ESP_ERR_NO_MEM : ESP_OK;
    if (err == ESP_OK && !conn_load(c)) err = ESP_ERR_NOT_SUPPORTED;
    if (err == ESP_OK && !ajie_ha_entity(i, e)) err = ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) {
        char domain[24], path[64], body[AJ_HA_ID_MAX + 24];
        const char* dot = strchr(e->id, '.');
        snprintf(domain, sizeof(domain), "%.*s", (int)(dot - e->id), e->id);
        static const char* const own[] = { "switch", "light", "fan", "input_boolean", "automation", "cover", "media_player", "climate", "humidifier", "siren" };
        bool has = false;
        for (unsigned k = 0; k < sizeof(own) / sizeof(own[0]); k++) if (!strcmp(domain, own[k])) has = true;
        if (!strcmp(domain, "script") || !strcmp(domain, "scene") || !strcmp(domain, "button")) {
            // 脚本和场景没有开关状态：直接运行。/ Scripts and scenes have no on/off: just run them.
            snprintf(path, sizeof(path), "/api/services/%s/%s", domain, !strcmp(domain, "button") ? "press" : "turn_on");
        } else snprintf(path, sizeof(path), "/api/services/%s/toggle", has ? domain : "homeassistant");
        snprintf(body, sizeof(body), "{\"entity_id\":\"%s\"}", e->id);
        ajx_resp_t r = { 0 };
        err = call(c, "POST", path, body, &r);
        if (err == ESP_OK) ajx_resp_free(&r);
    }
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(400));  // 等设备回报新状态 / Let the device report its new state
        if (fetch_one(c, e, st) == ESP_OK) {
            lock();
            if (i < s_n && !strcmp(s_ents[i].id, e->id)) { s_states[i] = *st; stamp_now(); save_cache(); }
            unlock();
        }
    }
    if (c) memset(c, 0, sizeof(*c));
    free(c); free(e); free(st);
    return err;
}

/* ---- 首页组件 / Home widget ---- */

void aj_w_ha(uint8_t* fb, EpdRect r) {
    aj_text_t(fb, r.x, r.y, AJ_PX_TINY, "家居", true, AJ_T_INK, 15);
    char t[24];
    ajie_ha_updated(t, sizeof(t));
    const int n = ajie_ha_count();
    if (!ajie_ha_configured() || n == 0) {
        aj_text_wrap_t(fb, r.x, r.y + 70, r.width, AJ_PX_SMALL, AJ_PX_SMALL + 10, "在传书网页「设备」里填写 Home Assistant 地址、令牌和实体", 3, false, AJ_T_INK, 15);
        return;
    }
    if (t[0]) {
        char u[32];
        snprintf(u, sizeof(u), "更新 %s", t);
        aj_text_right_t(fb, r.x + r.width, r.y, AJ_PX_TINY, u, false, AJ_T_INK, 15);
    }
    // 最多 4 格：2×2，每格名字 + 大数字或黑白块。/ Up to four cells in 2x2: name plus a big value or a block.
    const int cw = (r.width - 16) / 2, ch = (r.height - 50 - 16) / 2;
    aj_ha_entity_t e;
    aj_ha_state_t st;
    int shown = 0;
    for (int i = 0; i < n && shown < 4; i++) {
        if (!ajie_ha_entity(i, &e) || e.kind == AJ_HA_CALENDAR) continue;
        const int x = r.x + (shown % 2) * (cw + 16), y = r.y + 50 + (shown / 2) * (ch + 16);
        const bool ok = ajie_ha_state(i, &st);
        aj_text_fit_t(fb, x, y, cw, AJ_PX_TINY, e.name[0] ? e.name : (ok && st.extra[0] ? st.extra : e.id), false, AJ_T_INK, 15);
        const int vy = y + 34;
        if (!ok) aj_text_t(fb, x, vy, AJ_PX_H2, "—", true, AJ_T_INK, 15);
        else if (e.kind == AJ_HA_SWITCH) {
            const bool on = ajie_ha_is_on(st.state);
            EpdRect b = { x, vy + 4, 96, 52 };
            if (on) aj_fill(fb, b, AJ_INK);
            else { aj_fill(fb, b, AJ_INK); aj_fill(fb, (EpdRect){ b.x + 4, b.y + 4, b.width - 8, b.height - 8 }, AJ_WHITE); }
            aj_text_center_t(fb, b.x + b.width / 2, b.y + 10, AJ_PX_SMALL, on ? "开" : "关", true, on ? 15 : AJ_T_INK, on ? 0 : 15);
        } else {
            char v[64];
            if (e.kind == AJ_HA_WEATHER) snprintf(v, sizeof(v), "%s%s", st.temp, "°");
            else snprintf(v, sizeof(v), "%s", st.state);
            aj_text_t(fb, x, vy - 6, 64, v, true, AJ_T_INK, 15);
            const char* u = e.kind == AJ_HA_WEATHER ? ajie_ha_cond_text(st.state) : st.unit;
            if (u[0]) aj_text_t(fb, x + aj_text_w(64, v, true) + 8, vy + 26, AJ_PX_SMALL, u, false, AJ_T_INK, 15);
        }
        shown++;
    }
}

/* ---- 传书网页 / Transfer page ---- */

static cJSON* add_item(cJSON* arr, const char* key, const char* label, const char* type) {
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "key", key);
    cJSON_AddStringToObject(o, "label", label);
    cJSON_AddStringToObject(o, "group", "Home Assistant");
    cJSON_AddStringToObject(o, "type", type);
    cJSON_AddItemToArray(arr, o);
    return o;
}

void ajie_ha_settings_items(cJSON* a) {
    char url[URL_MAX + 1];
    get_str("url", url, sizeof(url));
    cJSON* o = add_item(a, "ha_url", "地址", "text");
    cJSON_AddStringToObject(o, "value", url);
    cJSON_AddStringToObject(o, "placeholder", "http://homeassistant.local:8123");
    cJSON_AddNumberToObject(o, "maxlength", URL_MAX);
    // 只看有没有，不读出令牌。/ Only check presence; the token is never read back.
    nvs_handle_t h;
    size_t n = 0;
    bool has = false;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        has = nvs_get_str(h, "token", NULL, &n) == ESP_OK && n > 1;
        nvs_close(h);
    }
    o = add_item(a, "ha_token", "长期访问令牌", "text");
    cJSON_AddStringToObject(o, "value", "");
    cJSON_AddStringToObject(o, "placeholder", has ? "已设置，重新输入可修改" : "HA 个人资料 → 安全 → 长期访问令牌");
    cJSON_AddNumberToObject(o, "maxlength", TOKEN_MAX);
    cJSON_AddBoolToObject(o, "secret", true);
    o = add_item(a, "ha_min", "信息屏刷新间隔", "enum");
    static const int mv[] = { 5, 10, 15, 30, 60 };
    static const char* const ml[] = { "5 分钟", "10 分钟", "15 分钟", "30 分钟", "60 分钟" };
    cJSON_AddNumberToObject(o, "value", ajie_ha_interval_min());
    cJSON* opts = cJSON_AddArrayToObject(o, "options");
    for (int i = 0; i < 5; i++) {
        cJSON* x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "value", mv[i]);
        cJSON_AddStringToObject(x, "label", ml[i]);
        cJSON_AddItemToArray(opts, x);
    }
    cJSON_AddBoolToObject(add_item(a, "ha_confirm", "切换开关前确认", "bool"), "value", ajie_ha_confirm());
}

static bool text_ok(const char* s, size_t max) {
    size_t n = strlen(s);
    if (n > max) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) return false;
    return true;
}

esp_err_t ajie_ha_settings_apply(cJSON* root) {
    esp_err_t err = ESP_OK;
    cJSON* x = cJSON_GetObjectItem(root, "ha_url");
    if (cJSON_IsString(x)) {
        const char* v = x->valuestring;
        if (v[0] && ((strncmp(v, "http://", 7) && strncmp(v, "https://", 8)) || strchr(v, ' ') || !text_ok(v, URL_MAX))) err = ESP_ERR_INVALID_ARG;
        else set_str("url", v);
    }
    x = cJSON_GetObjectItem(root, "ha_token");
    if (cJSON_IsString(x)) {
        if (!text_ok(x->valuestring, TOKEN_MAX) || strchr(x->valuestring, ' ')) err = ESP_ERR_INVALID_ARG;
        else set_str("token", x->valuestring);
    }
    x = cJSON_GetObjectItem(root, "ha_min");
    if (cJSON_IsNumber(x)) {
        int v = x->valueint;
        if (v != 5 && v != 10 && v != 15 && v != 30 && v != 60) err = ESP_ERR_INVALID_ARG;
        else set_u8("min", v);
    }
    x = cJSON_GetObjectItem(root, "ha_confirm");
    if (cJSON_IsBool(x)) set_u8("confirm", cJSON_IsTrue(x));
    return err;
}

char* ajie_ha_entities_json(void) {
    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(root, "items");
    lock();
    load_entities();
    for (int i = 0; i < s_n; i++) {
        cJSON* o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", s_ents[i].id);
        cJSON_AddStringToObject(o, "name", s_ents[i].name);
        cJSON_AddNumberToObject(o, "kind", s_ents[i].kind);
        cJSON_AddItemToArray(arr, o);
    }
    unlock();
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

esp_err_t ajie_ha_entities_set(const char* json) {
    aj_ha_entity_t* tmp = heap_caps_calloc(AJ_HA_MAX, sizeof(aj_ha_entity_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!tmp) return ESP_ERR_NO_MEM;
    int n = parse_entities(json, tmp);
    if (n < 0) { free(tmp); return ESP_ERR_INVALID_ARG; }
    // 规范化后再存，NVS 里不留多余字段。/ Store a normalized copy without extra fields.
    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(root, "items");
    for (int i = 0; i < n; i++) {
        cJSON* o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", tmp[i].id);
        cJSON_AddStringToObject(o, "name", tmp[i].name);
        cJSON_AddNumberToObject(o, "kind", tmp[i].kind);
        cJSON_AddItemToArray(arr, o);
    }
    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    esp_err_t err = text ? set_str("ents", n ? text : "") : ESP_ERR_NO_MEM;
    cJSON_free(text);
    if (err == ESP_OK) {
        lock();
        if (ensure_mem()) {
            // 保留 id 没变的缓存状态。/ Keep cached states whose ids did not change.
            aj_ha_state_t* keep = heap_caps_calloc(AJ_HA_MAX, sizeof(aj_ha_state_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (keep && s_n > 0) {
                for (int i = 0; i < n; i++)
                    for (int k = 0; k < s_n; k++)
                        if (!strcmp(tmp[i].id, s_ents[k].id)) keep[i] = s_states[k];
            }
            memcpy(s_ents, tmp, sizeof(aj_ha_entity_t) * AJ_HA_MAX);
            if (keep) memcpy(s_states, keep, sizeof(aj_ha_state_t) * AJ_HA_MAX);
            else memset(s_states, 0, sizeof(aj_ha_state_t) * AJ_HA_MAX);
            free(keep);
            s_n = n;
            s_cache_loaded = true;
        }
        unlock();
    }
    free(tmp);
    return err;
}
