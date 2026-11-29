/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 信息屏设置。见 ajie_info_cfg.h。/ AJie info-screen settings. See ajie_info_cfg.h.
 */
#include "ajie_info_cfg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_httpx.h"
#include "ajie_info_net.h"
#include "nvs.h"

#define NS "ajinfo"

typedef enum { K_TEXT = 0, K_SECRET, K_URL_SECRET, K_URL } kind_t;

typedef struct {
    const char* key;
    const char* label;
    const char* group;
    uint16_t max;
    uint8_t kind;
    const char* hint;
} text_t;

static const text_t k_text[] = {
    { "cal1", "日历订阅一（ICS 链接）", "日程订阅", AJ_INFO_URL_MAX, K_URL_SECRET, "https://… 或 webcal://…/basic.ics" },
    { "cal2", "日历订阅二", "日程订阅", AJ_INFO_URL_MAX, K_URL_SECRET, "可留空" },
    { "cal3", "日历订阅三", "日程订阅", AJ_INFO_URL_MAX, K_URL_SECRET, "可留空" },
    { "mk_list", "关注列表", "行情看板", 160, K_TEXT, "^GSPC,AAPL,600519.SS,USD/CNY,BTC" },
    { "mk_td", "Twelve Data 密钥（股票，可选）", "行情看板", 64, K_SECRET, "" },
    { "mk_cg", "CoinGecko Demo 密钥（可选）", "行情看板", 64, K_SECRET, "" },
    { "gh_user", "GitHub 用户名", "状态卡片", 39, K_TEXT, "例如 octocat" },
    { "gh_tok", "GitHub 令牌（看通知需要）", "状态卡片", 120, K_SECRET, "" },
    { "cj1_name", "卡片一名称", "状态卡片", 24, K_TEXT, "例如 快递" },
    { "cj1_url", "卡片一 JSON 地址", "状态卡片", AJ_INFO_URL_MAX, K_URL_SECRET, "https://…" },
    { "cj1_path", "卡片一字段路径", "状态卡片", 80, K_TEXT, "$.data.count" },
    { "cj1_unit", "卡片一单位", "状态卡片", 12, K_TEXT, "件" },
    { "cj2_name", "卡片二名称", "状态卡片", 24, K_TEXT, "" },
    { "cj2_url", "卡片二 JSON 地址", "状态卡片", AJ_INFO_URL_MAX, K_URL_SECRET, "" },
    { "cj2_path", "卡片二字段路径", "状态卡片", 80, K_TEXT, "" },
    { "cj2_unit", "卡片二单位", "状态卡片", 12, K_TEXT, "" },
    { "cj3_name", "卡片三名称", "状态卡片", 24, K_TEXT, "" },
    { "cj3_url", "卡片三 JSON 地址", "状态卡片", AJ_INFO_URL_MAX, K_URL_SECRET, "" },
    { "cj3_path", "卡片三字段路径", "状态卡片", 80, K_TEXT, "" },
    { "cj3_unit", "卡片三单位", "状态卡片", 12, K_TEXT, "" },
    { "tr_url", "TRMNL 服务器", "TRMNL", 160, K_URL, "https://trmnl.app 或 http://192.168.1.5:2300" },
    { "tr_key", "设备密钥（Access-Token）", "TRMNL", 64, K_SECRET, "" },
};

typedef struct {
    const char* key;
    const char* label;
    const char* group;
    int def;
    int n;
    int vals[6];
    const char* labels[6];
} enum_t;

static const enum_t k_enum[] = {
    { "cal_h", "日程自动刷新", "日程订阅", 6, 5, { 1, 3, 6, 12, 24 }, { "每小时", "3 小时", "6 小时", "12 小时", "每天" } },
    { "mk_cur", "加密货币计价", "行情看板", 0, 3, { 0, 1, 2 }, { "USD", "CNY", "EUR" } },
    { "mk_min", "行情自动刷新", "行情看板", 30, 4, { 15, 30, 60, 180 }, { "15 分钟", "30 分钟", "1 小时", "3 小时" } },
    { "cd_min", "卡片自动刷新", "状态卡片", 30, 4, { 15, 30, 60, 180 }, { "15 分钟", "30 分钟", "1 小时", "3 小时" } },
    { "tr_size", "上报屏幕尺寸", "TRMNL", 0, 2, { 0, 1 }, { "800×480（兼容）", "684×1216（竖屏）" } },
    { "tr_rot", "横图旋转", "TRMNL", 0, 3, { 0, 1, 2 }, { "顺时针", "逆时针", "不旋转" } },
};

static const struct { const char* key; const char* label; const char* group; int what; } k_action[] = {
    { "cal_go", "立即更新日程", "日程订阅", AJ_INFO_JOB_AGENDA },
    { "mk_go", "立即更新行情", "行情看板", AJ_INFO_JOB_MARKET },
    { "cd_go", "立即更新卡片", "状态卡片", AJ_INFO_JOB_CARDS },
};

#define COUNT(a) ((int)(sizeof(a) / sizeof(a[0])))

void aj_info_cfg_str(const char* key, char* out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n = cap;
    if (nvs_get_str(h, key, out, &n) != ESP_OK) out[0] = 0;
    nvs_close(h);
}

static const enum_t* find_enum(const char* key) {
    for (int i = 0; i < COUNT(k_enum); i++) if (!strcmp(k_enum[i].key, key)) return &k_enum[i];
    return NULL;
}

int aj_info_cfg_int(const char* key, int def) {
    const enum_t* e = find_enum(key);
    if (e) def = e->def;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return def;
    int32_t v = def;
    if (nvs_get_i32(h, key, &v) != ESP_OK) v = def;
    nvs_close(h);
    return (int)v;
}

esp_err_t aj_info_cfg_set_str(const char* key, const char* value) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = value[0] ? nvs_set_str(h, key, value) : nvs_erase_key(h, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t aj_info_cfg_set_int(const char* key, int value) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_i32(h, key, value);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

int aj_info_cal_hours(void) { return aj_info_cfg_int("cal_h", 6); }
int aj_info_market_min(void) { return aj_info_cfg_int("mk_min", 30); }
int aj_info_cards_min(void) { return aj_info_cfg_int("cd_min", 30); }

static bool has(const char* key) {
    char v[8];
    aj_info_cfg_str(key, v, sizeof(v));
    return v[0] != 0;
}

bool aj_info_cal_configured(void) { return has("cal1") || has("cal2") || has("cal3"); }
bool aj_info_market_configured(void) { return has("mk_list"); }
bool aj_info_cards_configured(void) { return has("gh_user") || has("cj1_url") || has("cj2_url") || has("cj3_url"); }
bool aj_info_trmnl_configured(void) { return has("tr_url"); }

/* ---- 网页设置项 / Web items ---- */

static cJSON* add_item(cJSON* arr, const char* key, const char* label, const char* group, const char* type) {
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "key", key);
    cJSON_AddStringToObject(o, "label", label);
    cJSON_AddStringToObject(o, "group", group);
    cJSON_AddStringToObject(o, "type", type);
    cJSON_AddItemToArray(arr, o);
    return o;
}

void aj_info_settings_items(cJSON* a) {
    char* v = malloc(AJ_INFO_URL_MAX + 1);
    if (!v) return;
    for (int i = 0; i < COUNT(k_text); i++) {
        const text_t* t = &k_text[i];
        aj_info_cfg_str(t->key, v, AJ_INFO_URL_MAX + 1);
        cJSON* o = add_item(a, t->key, t->label, t->group, "text");
        const bool secret = t->kind == K_SECRET || t->kind == K_URL_SECRET;
        cJSON_AddStringToObject(o, "value", secret ? "" : v);
        if (secret && v[0]) {
            // 链接只露主机名，密钥只说已设置。/ Links show only the host; keys only say they are set.
            char ph[160], host[64];
            if (t->kind == K_URL_SECRET) {
                ajx_host(v, host, sizeof(host));
                snprintf(ph, sizeof(ph), "已设置：%s/…（重新输入可修改，保存空白即清除）", host);
            } else snprintf(ph, sizeof(ph), "已设置（重新输入可修改，保存空白即清除）");
            cJSON_AddStringToObject(o, "placeholder", ph);
        } else cJSON_AddStringToObject(o, "placeholder", secret && !t->hint[0] ? "未设置" : t->hint);
        cJSON_AddNumberToObject(o, "maxlength", t->max);
        if (secret) cJSON_AddBoolToObject(o, "secret", true);
        if (!strcmp(t->key, "mk_list"))
            cJSON_AddStringToObject(o, "desc", "逗号分隔，最多 8 个：股票/指数写代码，汇率写 USD/CNY，币写 BTC 或 cg:币ID");
        else if (!strcmp(t->key, "cj1_path")) cJSON_AddStringToObject(o, "desc", "例如 $.items[0].count、data.length");
        else if (!strcmp(t->key, "tr_key")) cJSON_AddStringToObject(o, "desc", "留空时设备会用 MAC 向服务器 /api/setup 申请");
        else if (!strcmp(t->key, "cal1")) cJSON_AddStringToObject(o, "desc", "Google/Outlook/iCloud 的公开或私密 ICS 链接");
    }
    for (int i = 0; i < COUNT(k_enum); i++) {
        const enum_t* e = &k_enum[i];
        cJSON* o = add_item(a, e->key, e->label, e->group, "enum");
        cJSON_AddNumberToObject(o, "value", aj_info_cfg_int(e->key, e->def));
        cJSON* opts = cJSON_AddArrayToObject(o, "options");
        for (int k = 0; k < e->n; k++) {
            cJSON* x = cJSON_CreateObject();
            cJSON_AddNumberToObject(x, "value", e->vals[k]);
            cJSON_AddStringToObject(x, "label", e->labels[k]);
            cJSON_AddItemToArray(opts, x);
        }
    }
    for (int i = 0; i < COUNT(k_action); i++) add_item(a, k_action[i].key, k_action[i].label, k_action[i].group, "action");
    free(v);
}

static bool text_ok(const char* s, size_t max) {
    const size_t n = strlen(s);
    if (n > max) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) return false;
    return true;
}

esp_err_t aj_info_settings_apply(cJSON* root) {
    esp_err_t err = ESP_OK;
    char* buf = malloc(AJ_INFO_URL_MAX + 16);
    if (!buf) return ESP_ERR_NO_MEM;
    for (int i = 0; i < COUNT(k_text); i++) {
        const text_t* t = &k_text[i];
        cJSON* x = cJSON_GetObjectItem(root, t->key);
        if (!cJSON_IsString(x)) continue;
        const char* s = x->valuestring;
        while (*s == ' ') s++;
        if (t->kind == K_URL || t->kind == K_URL_SECRET) {
            // webcal:// 就是 https://。/ webcal:// is https://.
            if (!strncmp(s, "webcal://", 9)) snprintf(buf, AJ_INFO_URL_MAX + 16, "https://%s", s + 9);
            else snprintf(buf, AJ_INFO_URL_MAX + 16, "%s", s);
            const bool scheme = !buf[0] || !strncmp(buf, "http://", 7) || !strncmp(buf, "https://", 8);
            if (!scheme || strchr(buf, ' ') || !text_ok(buf, t->max)) { err = ESP_ERR_INVALID_ARG; continue; }
            // 服务器地址去掉末尾斜杠。/ Strip a trailing slash from the server address.
            size_t n = strlen(buf);
            if (t->kind == K_URL) while (n > 0 && buf[n - 1] == '/') buf[--n] = 0;
        } else {
            if (!text_ok(s, t->max)) { err = ESP_ERR_INVALID_ARG; continue; }
            snprintf(buf, AJ_INFO_URL_MAX + 16, "%s", s);
        }
        if (aj_info_cfg_set_str(t->key, buf) != ESP_OK) err = ESP_FAIL;
        if (!strcmp(t->key, "tr_url") || !strcmp(t->key, "tr_key")) ajie_info_trmnl_reset();
    }
    for (int i = 0; i < COUNT(k_enum); i++) {
        const enum_t* e = &k_enum[i];
        cJSON* x = cJSON_GetObjectItem(root, e->key);
        if (!cJSON_IsNumber(x)) continue;
        bool ok = false;
        for (int k = 0; k < e->n; k++) ok |= e->vals[k] == x->valueint;
        if (!ok) { err = ESP_ERR_INVALID_ARG; continue; }
        if (aj_info_cfg_set_int(e->key, x->valueint) != ESP_OK) err = ESP_FAIL;
    }
    for (int i = 0; i < COUNT(k_action); i++)
        if (cJSON_IsTrue(cJSON_GetObjectItem(root, k_action[i].key))) ajie_info_job_async(k_action[i].what);
    memset(buf, 0, AJ_INFO_URL_MAX + 16);
    free(buf);
    return err;
}
