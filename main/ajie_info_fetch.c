/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 信息屏拉取：日程（ICS 订阅）、行情（Yahoo/Twelve Data/Frankfurter/CoinGecko）、状态卡片（GitHub、
 * 自定义 JSON）。都在工作任务里跑，结果交给 ajie_agenda / ajie_info_data。某一项失败时保留它上次的数据。
 *
 * AJie info-screen fetches: agenda (ICS subscriptions), market (Yahoo/Twelve Data/Frankfurter/CoinGecko)
 * and status cards (GitHub, custom JSON). They run in the worker task and hand results to ajie_agenda /
 * ajie_info_data. A failing item keeps its previous data.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_agenda.h"
#include "ajie_httpx.h"
#include "ajie_info_cfg.h"
#include "ajie_info_data.h"
#include "ajie_info_net.h"
#include "ajie_info_ui.h"
#include "ajie_jpath.h"
#include "ajie_prefs.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char* TAG = "ajie_info";

#define DAY 86400LL
#define ICS_MAX (3u * 1024 * 1024)
#define JSON_MAX (256u * 1024)

static void* ps(size_t n) { return heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM); }

static esp_err_t get(const char* url, const char* const* headers, size_t max, ajx_resp_t* r) {
    memset(r, 0, sizeof(*r));
    const ajx_req_t q = { .url = url, .headers = headers, .max = max, .timeout_ms = 20000 };
    esp_err_t err = ajx_request(&q, r);
    if (err == ESP_OK && r->status != 200) {
        ESP_LOGW(TAG, "HTTP %d", r->status);
        ajx_resp_free(r);
        err = r->status == 401 || r->status == 403 ? ESP_ERR_NOT_ALLOWED : ESP_ERR_INVALID_RESPONSE;
    }
    return err;
}

static void url_encode(const char* in, char* out, size_t n) {
    static const char* hex = "0123456789ABCDEF";
    size_t k = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p && k + 4 < n; p++) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') out[k++] = (char)*p;
        else { out[k++] = '%'; out[k++] = hex[*p >> 4]; out[k++] = hex[*p & 15]; }
    }
    out[k] = 0;
}

/* ---- 日程 / Agenda ---- */

esp_err_t ajie_agenda_fetch(void) {
    int64_t now;
    if (!aj_info_now(&now)) return ESP_ERR_INVALID_STATE;
    const int off = ajie_prefs_tz_offset_min();
    const int64_t today = aj_ics_floordiv(now + off * 60LL, DAY);
    int y, m, d;
    aj_ics_civil(today, &y, &m, &d);
    // 窗口：本月一号前一周到 70 天后，够月视图翻下个月。/ Window: a week before the 1st to 70 days ahead.
    aj_ics_out_t out = { .cap = AJ_AGENDA_CAP, .dev_off_min = off,
                         .win_lo = (aj_ics_days(y, m, 1) - 7) * DAY, .win_hi = (today + 70) * DAY };
    out.ev = ps(sizeof(aj_ics_event_t) * AJ_AGENDA_CAP);
    char* url = malloc(AJ_INFO_URL_MAX + 1);
    if (!out.ev || !url) { free(out.ev); free(url); return ESP_ERR_NO_MEM; }
    bool failed[AJ_INFO_CAL_SLOTS] = { 0 };
    int ok = 0, tried = 0;
    esp_err_t last = ESP_OK;
    for (int s = 0; s < AJ_INFO_CAL_SLOTS; s++) {
        char key[8];
        snprintf(key, sizeof(key), "cal%d", s + 1);
        aj_info_cfg_str(key, url, AJ_INFO_URL_MAX + 1);
        if (!url[0]) continue;
        tried++;
        ajx_resp_t r;
        esp_err_t err = get(url, NULL, ICS_MAX, &r);
        if (err == ESP_OK && (!r.body || !strstr(r.body, "BEGIN:VCALENDAR"))) { ajx_resp_free(&r); err = ESP_ERR_INVALID_RESPONSE; }
        if (err != ESP_OK) { failed[s] = true; last = err; ESP_LOGW(TAG, "ics %d: %s", s + 1, esp_err_to_name(err)); continue; }
        aj_ics_parser_t* p = aj_ics_new(&out);
        if (!p) { ajx_resp_free(&r); failed[s] = true; last = ESP_ERR_NO_MEM; continue; }
        out.cal = (uint8_t)s;
        aj_ics_feed(p, r.body, (int)r.len);
        ajx_resp_free(&r);
        const int events = aj_ics_finish(p);
        aj_ics_free(p);
        ESP_LOGI(TAG, "ics %d: %d VEVENT, %d instances so far", s + 1, events, out.n);
        ok++;
    }
    memset(url, 0, AJ_INFO_URL_MAX + 1);
    free(url);
    if (!tried) { free(out.ev); return ESP_ERR_NOT_FOUND; }
    if (!ok) { free(out.ev); return last; }
    // 失败的那个订阅保留上次的事件。/ Keep the previous events of a subscription that failed.
    int n_old;
    const aj_ics_event_t* old = ajie_agenda_current(&n_old);
    for (int i = 0; i < n_old && old; i++) {
        if (old[i].cal >= AJ_INFO_CAL_SLOTS || !failed[old[i].cal]) continue;
        if (out.n < out.cap) out.ev[out.n++] = old[i];
    }
    aj_ics_sort(out.ev, out.n);
    ajie_agenda_replace(out.ev, out.n, out.overflow, (uint32_t)now);
    return ok == tried ? ESP_OK : last;
}

/* ---- 行情 / Market ---- */

static int split_list(char* s, char** items, int max) {
    // 全角逗号、分号（EF BC 8C / EF BC 9B）先换成半角。/ Turn full-width commas and semicolons into ASCII first.
    for (unsigned char* p = (unsigned char*)s; p[0]; p++)
        if (p[0] == 0xEF && p[1] == 0xBC && (p[2] == 0x8C || p[2] == 0x9B)) { p[0] = ','; p[1] = ' '; p[2] = ' '; }
    int n = 0;
    char* save = NULL;
    for (char* p = strtok_r(s, ",; ", &save); p && n < max; p = strtok_r(NULL, ",; ", &save)) items[n++] = p;
    return n;
}

esp_err_t ajie_market_fetch(void) {
    int64_t now;
    if (!aj_info_now(&now)) return ESP_ERR_INVALID_STATE;
    char list[168];
    aj_info_cfg_str("mk_list", list, sizeof(list));
    char* items[AJ_QUOTE_MAX];
    const int n = split_list(list, items, AJ_QUOTE_MAX);
    if (!n) return ESP_ERR_NOT_FOUND;
    aj_quote_t* q = heap_caps_calloc(AJ_QUOTE_MAX, sizeof(aj_quote_t), MALLOC_CAP_SPIRAM);
    char* url = malloc(400);
    if (!q || !url) { free(q); free(url); return ESP_ERR_NO_MEM; }
    char td[72], cgk[72];
    aj_info_cfg_str("mk_td", td, sizeof(td));
    aj_info_cfg_str("mk_cg", cgk, sizeof(cgk));
    static const char* const k_cur[] = { "usd", "cny", "eur" };
    const int ci = aj_info_cfg_int("mk_cur", 0);
    const char* vs = k_cur[ci >= 0 && ci < 3 ? ci : 0];
    int nold;
    const aj_quote_t* old = ajie_market_quotes(&nold);
    int good = 0;
    // 先把币凑成一次请求。/ Batch all coins into one request.
    char ids[200] = "";
    for (int i = 0; i < n; i++) {
        snprintf(q[i].sym, sizeof(q[i].sym), "%s", items[i]);
        char id[32];
        q[i].kind = (uint8_t)aj_market_classify(items[i], id, sizeof(id));
        if (q[i].kind == AJ_Q_CRYPTO && strlen(ids) + strlen(id) + 2 < sizeof(ids)) {
            if (ids[0]) strcat(ids, ",");
            strcat(ids, id);
        }
    }
    char* cg_body = NULL;
    if (ids[0]) {
        snprintf(url, 400, "https://api.coingecko.com/api/v3/coins/markets?vs_currency=%s&ids=%s&sparkline=true&price_change_percentage=24h", vs, ids);
        const char* h[] = { "x-cg-demo-api-key", cgk, NULL };
        ajx_resp_t r;
        if (get(url, cgk[0] ? h : NULL, JSON_MAX, &r) == ESP_OK) cg_body = r.body;
    }
    int64_t start = aj_ics_floordiv(now, DAY) - 45;
    int sy, sm, sd;
    aj_ics_civil(start, &sy, &sm, &sd);
    for (int i = 0; i < n; i++) {
        char id[32];
        aj_market_classify(items[i], id, sizeof(id));
        bool ok = false;
        if (q[i].kind == AJ_Q_CRYPTO) {
            ok = cg_body && aj_market_parse_coingecko(cg_body, id, &q[i]);
            snprintf(q[i].cur, sizeof(q[i].cur), "%s", vs);
            for (char* c = q[i].cur; *c; c++) *c = (char)toupper((unsigned char)*c);
        } else {
            ajx_resp_t r;
            esp_err_t err;
            if (q[i].kind == AJ_Q_FX) {
                char* slash = strchr(id, '/');
                *slash = 0;
                snprintf(url, 400, "https://api.frankfurter.dev/v1/%04d-%02d-%02d..?base=%s&symbols=%s", sy, sm, sd, id, slash + 1);
                err = get(url, NULL, JSON_MAX, &r);
                ok = err == ESP_OK && aj_market_parse_frankfurter(r.body, slash + 1, &q[i]);
                if (ok) snprintf(q[i].name, sizeof(q[i].name), "%.12s/%.12s", id, slash + 1);
            } else {
                char enc[64];
                url_encode(id, enc, sizeof(enc));
                if (td[0]) snprintf(url, 400, "https://api.twelvedata.com/time_series?symbol=%s&interval=1day&outputsize=30&apikey=%s", enc, td);
                else snprintf(url, 400, "https://query1.finance.yahoo.com/v8/finance/chart/%s?range=1mo&interval=1d", enc);
                err = get(url, NULL, JSON_MAX, &r);
                ok = err == ESP_OK && (td[0] ? aj_market_parse_twelve(r.body, &q[i]) : aj_market_parse_yahoo(r.body, &q[i]));
            }
            if (err == ESP_OK) ajx_resp_free(&r);
        }
        if (!q[i].name[0]) snprintf(q[i].name, sizeof(q[i].name), "%s", items[i]);
        if (ok) { good++; continue; }
        // 失败：沿用上次同一代码的数据，标成过期。/ Failure: reuse the last data for the same symbol, marked stale.
        for (int k = 0; k < nold && old; k++) {
            if (!strcmp(old[k].sym, q[i].sym)) { q[i] = old[k]; break; }
        }
        q[i].ok = 0;
    }
    free(cg_body);
    memset(url, 0, 400);
    free(url);
    ajie_market_replace(q, n, good ? (uint32_t)now : (old ? ajie_market_updated() : 0));
    free(q);
    return good ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

/* ---- 状态卡片 / Status cards ---- */

static int gh_count(const char* url, const char* const* h) {
    ajx_resp_t r;
    if (get(url, h, JSON_MAX, &r) != ESP_OK) return -1;
    cJSON* root = cJSON_Parse(r.body);
    ajx_resp_free(&r);
    int v = -1;
    cJSON* tc = cJSON_GetObjectItem(root, "total_count");
    if (cJSON_IsNumber(tc)) v = tc->valueint;
    else if (cJSON_IsArray(root)) v = cJSON_GetArraySize(root);
    cJSON_Delete(root);
    return v;
}

esp_err_t ajie_cards_fetch(void) {
    int64_t now;
    if (!aj_info_now(&now)) return ESP_ERR_INVALID_STATE;
    aj_cards_t* c = heap_caps_calloc(1, sizeof(aj_cards_t), MALLOC_CAP_SPIRAM);
    char* url = malloc(AJ_INFO_URL_MAX + 1);
    char* tok = malloc(160);
    if (!c || !url || !tok) { free(c); free(url); free(tok); return ESP_ERR_NO_MEM; }
    const aj_cards_t* old = ajie_cards_get();
    int good = 0, tried = 0;
    aj_info_cfg_str("gh_user", c->gh_user, sizeof(c->gh_user));
    aj_info_cfg_str("gh_tok", tok + 7, 150);
    if (c->gh_user[0]) {
        tried++;
        c->gh_on = 1;
        c->gh_token = tok[7] != 0;
        memcpy(tok, "Bearer ", 7);
        const char* h[] = { "Accept", "application/vnd.github+json", "Authorization", tok, NULL };
        const char* hn[] = { "Accept", "application/vnd.github+json", NULL };
        const char* const* hh = c->gh_token ? h : hn;
        char u[48];
        url_encode(c->gh_user, u, sizeof(u));
        c->gh_notif = -1;
        if (c->gh_token) {
            c->gh_notif = gh_count("https://api.github.com/notifications?per_page=50", hh);
            c->gh_more = c->gh_notif >= 50;
        }
        snprintf(url, AJ_INFO_URL_MAX, "https://api.github.com/search/issues?q=is:pr+is:open+author:%s&per_page=1", u);
        c->gh_pr = gh_count(url, hh);
        snprintf(url, AJ_INFO_URL_MAX, "https://api.github.com/search/issues?q=is:pr+is:open+review-requested:%s&per_page=1", u);
        c->gh_review = gh_count(url, hh);
        snprintf(url, AJ_INFO_URL_MAX, "https://api.github.com/search/issues?q=is:issue+is:open+assignee:%s&per_page=1", u);
        c->gh_issue = gh_count(url, hh);
        c->gh_ok = c->gh_pr >= 0 || c->gh_review >= 0;
        if (c->gh_ok) good++;
        else if (old->gh_on) {
            c->gh_notif = old->gh_notif; c->gh_pr = old->gh_pr; c->gh_review = old->gh_review; c->gh_issue = old->gh_issue;
            c->gh_more = old->gh_more;
        }
    }
    memset(tok, 0, 160);
    free(tok);
    for (int i = 0; i < AJ_CARD_JSON; i++) {
        aj_json_card_t* j = &c->cj[i];
        char key[12], path[88];
        snprintf(key, sizeof(key), "cj%d_url", i + 1);
        aj_info_cfg_str(key, url, AJ_INFO_URL_MAX + 1);
        if (!url[0]) continue;
        tried++;
        j->on = 1;
        snprintf(key, sizeof(key), "cj%d_name", i + 1);
        aj_info_cfg_str(key, j->name, sizeof(j->name));
        snprintf(key, sizeof(key), "cj%d_unit", i + 1);
        aj_info_cfg_str(key, j->unit, sizeof(j->unit));
        snprintf(key, sizeof(key), "cj%d_path", i + 1);
        aj_info_cfg_str(key, path, sizeof(path));
        ajx_resp_t r;
        if (get(url, NULL, JSON_MAX, &r) == ESP_OK) {
            cJSON* root = cJSON_Parse(r.body);
            ajx_resp_free(&r);
            j->ok = root && aj_jpath_text(root, path, j->value, sizeof(j->value));
            cJSON_Delete(root);
        }
        if (j->ok) good++;
        else if (old->cj[i].on) snprintf(j->value, sizeof(j->value), "%s", old->cj[i].value);
    }
    memset(url, 0, AJ_INFO_URL_MAX + 1);
    free(url);
    if (!tried) { free(c); return ESP_ERR_NOT_FOUND; }
    c->updated = good ? (uint32_t)now : old->updated;
    ajie_cards_replace(c);
    free(c);
    return good == tried ? ESP_OK : good ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}
