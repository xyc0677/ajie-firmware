/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 天气。见 ajie_weather.h。/ AJie weather. See ajie_weather.h.
 */
#include "ajie_weather.h"

#include "ajie_prefs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "ajie_net.h"
#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char* TAG = "ajie_weather";
#define NS "ajwx"

static aj_weather_t s_wx;
static char s_city[40];
static int32_t s_lat_e4, s_lon_e4;  // 经纬度 ×1e4，0 表示未知 / Coordinates x1e4, 0 = unknown
static bool s_has_coord;
static volatile bool s_busy;

static void save(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "city", s_city);
    nvs_set_i32(h, "lat", s_lat_e4);
    nvs_set_i32(h, "lon", s_lon_e4);
    nvs_set_u8(h, "hc", s_has_coord);
    nvs_set_blob(h, "wx", &s_wx, sizeof(s_wx));
    nvs_commit(h);
    nvs_close(h);
}

void ajie_weather_init(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(s_city);
    if (nvs_get_str(h, "city", s_city, &n) != ESP_OK) s_city[0] = 0;
    nvs_get_i32(h, "lat", &s_lat_e4);
    nvs_get_i32(h, "lon", &s_lon_e4);
    uint8_t hc = 0;
    nvs_get_u8(h, "hc", &hc);
    s_has_coord = hc;
    n = sizeof(s_wx);
    if (nvs_get_blob(h, "wx", &s_wx, &n) != ESP_OK || n != sizeof(s_wx)) memset(&s_wx, 0, sizeof(s_wx));
    nvs_close(h);
}

const aj_weather_t* ajie_weather_get(void) { return &s_wx; }
const char* ajie_weather_city(void) { return s_city; }
bool ajie_weather_busy(void) { return s_busy; }
bool ajie_weather_coords(float* lat, float* lon) {
    if (!s_has_coord || (!s_lat_e4 && !s_lon_e4)) return false;
    if (lat) *lat = (float)s_lat_e4 / 10000.0f;
    if (lon) *lon = (float)s_lon_e4 / 10000.0f;
    return true;
}

esp_err_t ajie_weather_set_city(const char* name) {
    if (!name || strlen(name) >= sizeof(s_city)) return ESP_ERR_INVALID_ARG;
    if (!strcmp(name, s_city)) return ESP_OK;
    snprintf(s_city, sizeof(s_city), "%s", name);
    s_has_coord = false;
    s_lat_e4 = s_lon_e4 = 0;
    memset(&s_wx, 0, sizeof(s_wx));
    save();
    return ESP_OK;
}

static void url_encode(const char* in, char* out, size_t n) {
    static const char* hex = "0123456789ABCDEF";
    size_t k = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p && k + 4 < n; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.') out[k++] = (char)*p;
        else { out[k++] = '%'; out[k++] = hex[*p >> 4]; out[k++] = hex[*p & 15]; }
    }
    out[k] = 0;
}

// 先按原名（中文）查，查不到再用英文查；“London, UK”这种带国家的只取逗号前。
// Search the name as given (Chinese) first, then in English; for "London, UK" use the part before the comma.
static esp_err_t geocode_try(const char* name, const char* lang) {
    char q[130], url[256];
    url_encode(name, q, sizeof(q));
    snprintf(url, sizeof(url), "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=%s&format=json", q, lang);
    char* body = NULL;
    esp_err_t err = ajie_https_get(url, &body, NULL, 16 * 1024);
    if (err != ESP_OK) return err;
    cJSON* root = cJSON_Parse(body);
    free(body);
    cJSON* r0 = root ? cJSON_GetArrayItem(cJSON_GetObjectItem(root, "results"), 0) : NULL;
    cJSON* lat = r0 ? cJSON_GetObjectItem(r0, "latitude") : NULL;
    cJSON* lon = r0 ? cJSON_GetObjectItem(r0, "longitude") : NULL;
    if (cJSON_IsNumber(lat) && cJSON_IsNumber(lon)) {
        s_lat_e4 = (int32_t)(lat->valuedouble * 10000);
        s_lon_e4 = (int32_t)(lon->valuedouble * 10000);
        s_has_coord = true;
        err = ESP_OK;
    } else err = ESP_ERR_NOT_FOUND;
    cJSON_Delete(root);
    return err;
}

static esp_err_t geocode(void) {
    esp_err_t err = geocode_try(s_city, "zh");
    if (err != ESP_ERR_NOT_FOUND) return err;
    err = geocode_try(s_city, "en");
    if (err != ESP_ERR_NOT_FOUND) return err;
    char head[sizeof(s_city)];
    snprintf(head, sizeof(head), "%s", s_city);
    char* cut = strpbrk(head, ",，");
    if (!cut) return ESP_ERR_NOT_FOUND;
    *cut = 0;
    while (cut > head && cut[-1] == ' ') *--cut = 0;
    err = geocode_try(head, "zh");
    return err == ESP_ERR_NOT_FOUND ? geocode_try(head, "en") : err;
}

static int16_t t10(cJSON* v) { return cJSON_IsNumber(v) ? (int16_t)(v->valuedouble * 10 + (v->valuedouble >= 0 ? 0.5 : -0.5)) : 0; }

esp_err_t ajie_weather_refresh(void) {
    if (!s_city[0]) return ESP_ERR_INVALID_STATE;
    if (!ajie_net_online()) return ESP_ERR_INVALID_STATE;
    esp_err_t err = ESP_OK;
    if (!s_has_coord) err = geocode();
    if (err != ESP_OK) { ESP_LOGW(TAG, "geocode %s", esp_err_to_name(err)); return err; }
    char url[320];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,weather_code"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=3",
             s_lat_e4 / 10000.0, s_lon_e4 / 10000.0);
    char* body = NULL;
    err = ajie_https_get(url, &body, NULL, 16 * 1024);
    if (err != ESP_OK) { ESP_LOGW(TAG, "forecast %s", esp_err_to_name(err)); return err; }
    cJSON* root = cJSON_Parse(body);
    free(body);
    // 城市所在时区：自动时区开着就拿来校本地时间。/ The city's zone sets local time when auto zone is on.
    cJSON* off = root ? cJSON_GetObjectItem(root, "utc_offset_seconds") : NULL;
    if (cJSON_IsNumber(off) && ajie_prefs_tz_auto()) ajie_prefs_set_tz_offset_min(off->valueint / 60);
    cJSON* cur = root ? cJSON_GetObjectItem(root, "current") : NULL;
    cJSON* daily = root ? cJSON_GetObjectItem(root, "daily") : NULL;
    if (!cur || !daily) { cJSON_Delete(root); return ESP_ERR_INVALID_RESPONSE; }
    aj_weather_t w = { .valid = true };
    struct timeval tv;
    gettimeofday(&tv, NULL);
    w.updated = (uint32_t)tv.tv_sec;
    snprintf(w.city, sizeof(w.city), "%s", s_city);
    w.temp10 = t10(cJSON_GetObjectItem(cur, "temperature_2m"));
    cJSON* hum = cJSON_GetObjectItem(cur, "relative_humidity_2m");
    w.humidity = cJSON_IsNumber(hum) ? (uint8_t)hum->valueint : 0;
    cJSON* code = cJSON_GetObjectItem(cur, "weather_code");
    w.code = cJSON_IsNumber(code) ? (uint8_t)code->valueint : 0;
    cJSON* dc = cJSON_GetObjectItem(daily, "weather_code");
    cJSON* dmax = cJSON_GetObjectItem(daily, "temperature_2m_max");
    cJSON* dmin = cJSON_GetObjectItem(daily, "temperature_2m_min");
    for (int i = 0; i < 3; i++) {
        cJSON* c = cJSON_GetArrayItem(dc, i);
        w.day[i].code = cJSON_IsNumber(c) ? (uint8_t)c->valueint : 0;
        w.day[i].max10 = t10(cJSON_GetArrayItem(dmax, i));
        w.day[i].min10 = t10(cJSON_GetArrayItem(dmin, i));
    }
    cJSON_Delete(root);
    s_wx = w;
    save();
    ESP_LOGI(TAG, "weather %s %d.%d C code %d", s_city, w.temp10 / 10, abs(w.temp10 % 10), w.code);
    return ESP_OK;
}

static void task(void* arg) {
    (void)arg;
    ajie_weather_refresh();
    s_busy = false;
    vTaskDelete(NULL);
}

void ajie_weather_refresh_async(void) {
    if (s_busy) return;
    s_busy = true;
    if (xTaskCreate(task, "ajie_wx", 8192, NULL, 3, NULL) != pdPASS) s_busy = false;
}

const char* ajie_weather_text(int c) {
    if (c == 0) return "晴";
    if (c <= 2) return "多云";
    if (c == 3) return "阴";
    if (c == 45 || c == 48) return "雾";
    if (c >= 51 && c <= 57) return "毛毛雨";
    if (c == 61 || c == 80) return "小雨";
    if (c == 63 || c == 81) return "中雨";
    if (c == 65 || c == 82) return "大雨";
    if (c == 66 || c == 67) return "冻雨";
    if (c >= 71 && c <= 77) return "雪";
    if (c == 85 || c == 86) return "阵雪";
    if (c >= 95) return "雷阵雨";
    return "—";
}
