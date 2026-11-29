/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 行情解析。见 ajie_market.h。/ AJie quote parsing. See ajie_market.h.
 */
#include "ajie_market.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "esp_heap_caps.h"

static const struct { const char* sym; const char* id; } k_coins[] = {
    { "BTC", "bitcoin" }, { "ETH", "ethereum" }, { "SOL", "solana" }, { "DOGE", "dogecoin" },
    { "XRP", "ripple" }, { "BNB", "binancecoin" }, { "ADA", "cardano" }, { "TON", "the-open-network" },
    { "LTC", "litecoin" }, { "TRX", "tron" }, { "USDT", "tether" }, { "USDC", "usd-coin" },
};

aj_quote_kind_t aj_market_classify(const char* sym, char* id, size_t cap) {
    if (!cap) return AJ_Q_STOCK;
    id[0] = 0;
    if (!strncmp(sym, "cg:", 3) || !strncmp(sym, "CG:", 3)) {
        size_t k = 0;
        for (const char* p = sym + 3; *p && k + 1 < cap; p++) id[k++] = (char)tolower((unsigned char)*p);
        id[k] = 0;
        return AJ_Q_CRYPTO;
    }
    if (strchr(sym, '/')) {
        size_t k = 0;
        for (const char* p = sym; *p && k + 1 < cap; p++) id[k++] = (char)toupper((unsigned char)*p);
        id[k] = 0;
        return AJ_Q_FX;
    }
    for (unsigned i = 0; i < sizeof(k_coins) / sizeof(k_coins[0]); i++) {
        if (!strcasecmp(sym, k_coins[i].sym)) { snprintf(id, cap, "%s", k_coins[i].id); return AJ_Q_CRYPTO; }
    }
    snprintf(id, cap, "%s", sym);
    return AJ_Q_STOCK;
}

void aj_market_set_pts(aj_quote_t* q, const double* v, int n) {
    q->npts = 0;
    if (n <= 0) return;
    const int m = n < AJ_QUOTE_PTS ? n : AJ_QUOTE_PTS;
    for (int i = 0; i < m; i++) {
        // 均匀取点，首尾保留。/ Even picks keeping both ends.
        const int idx = m == 1 ? n - 1 : (int)((int64_t)i * (n - 1) / (m - 1));
        q->pts[i] = (float)v[idx];
    }
    q->npts = (uint8_t)m;
}

static double num(const cJSON* x) {
    if (cJSON_IsNumber(x)) return x->valuedouble;
    if (cJSON_IsString(x)) return atof(x->valuestring);
    return NAN;
}

static double* series_buf(int n) { return heap_caps_malloc(sizeof(double) * (size_t)(n > 0 ? n : 1), MALLOC_CAP_SPIRAM); }

static void finish_change(aj_quote_t* q, double prev) {
    if (isnan((double)q->chg_pct) && prev > 0) q->chg_pct = (float)((q->price - prev) / prev * 100.0);
    if (isnan((double)q->chg_pct)) q->chg_pct = 0;
}

bool aj_market_parse_yahoo(const char* json, aj_quote_t* q) {
    cJSON* root = cJSON_Parse(json);
    cJSON* r0 = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(root, "chart"), "result"), 0);
    cJSON* meta = cJSON_GetObjectItem(r0, "meta");
    const double price = num(cJSON_GetObjectItem(meta, "regularMarketPrice"));
    if (isnan(price)) { cJSON_Delete(root); return false; }
    q->price = price;
    q->chg_pct = (float)num(cJSON_GetObjectItem(meta, "regularMarketChangePercent"));
    cJSON* nm = cJSON_GetObjectItem(meta, "shortName");
    if (!cJSON_IsString(nm)) nm = cJSON_GetObjectItem(meta, "symbol");
    if (cJSON_IsString(nm)) snprintf(q->name, sizeof(q->name), "%s", nm->valuestring);
    cJSON* cur = cJSON_GetObjectItem(meta, "currency");
    if (cJSON_IsString(cur)) snprintf(q->cur, sizeof(q->cur), "%s", cur->valuestring);
    cJSON* close = cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(r0, "indicators"), "quote"), 0), "close");
    const int n = cJSON_GetArraySize(close);
    double* v = series_buf(n + 1);
    int k = 0;
    for (cJSON* c = close ? close->child : NULL; c && v; c = c->next) {
        const double x = num(c);
        if (!isnan(x)) v[k++] = x;
    }
    double prev = k >= 2 ? v[k - 2] : NAN;
    // 最后一根不是今天时，用最后一根当昨收。/ When the last bar is not today, it is the previous close.
    if (k >= 1 && fabs(v[k - 1] - price) > price * 1e-4) prev = v[k - 1];
    if (v && k) { if (fabs(v[k - 1] - price) > price * 1e-4) v[k++] = price; aj_market_set_pts(q, v, k); }
    free(v);
    finish_change(q, prev);
    q->ok = 1;
    cJSON_Delete(root);
    return true;
}

bool aj_market_parse_twelve(const char* json, aj_quote_t* q) {
    cJSON* root = cJSON_Parse(json);
    cJSON* vals = cJSON_GetObjectItem(root, "values");
    const int n = cJSON_GetArraySize(vals);
    if (n < 1) { cJSON_Delete(root); return false; }
    double* v = series_buf(n);
    int k = 0;
    // 新的在前，倒过来。/ Newest first; reverse.
    for (int i = n - 1; i >= 0 && v; i--) {
        const double x = num(cJSON_GetObjectItem(cJSON_GetArrayItem(vals, i), "close"));
        if (!isnan(x)) v[k++] = x;
    }
    if (!v || !k) { free(v); cJSON_Delete(root); return false; }
    q->price = v[k - 1];
    q->chg_pct = NAN;
    aj_market_set_pts(q, v, k);
    finish_change(q, k >= 2 ? v[k - 2] : NAN);
    free(v);
    cJSON* meta = cJSON_GetObjectItem(root, "meta");
    cJSON* sym = cJSON_GetObjectItem(meta, "symbol");
    if (cJSON_IsString(sym) && !q->name[0]) snprintf(q->name, sizeof(q->name), "%s", sym->valuestring);
    cJSON* cur = cJSON_GetObjectItem(meta, "currency");
    if (cJSON_IsString(cur)) snprintf(q->cur, sizeof(q->cur), "%s", cur->valuestring);
    q->ok = 1;
    cJSON_Delete(root);
    return true;
}

bool aj_market_parse_frankfurter(const char* json, const char* to, aj_quote_t* q) {
    cJSON* root = cJSON_Parse(json);
    cJSON* rates = cJSON_GetObjectItem(root, "rates");
    const int n = cJSON_GetArraySize(rates);
    if (n < 1) { cJSON_Delete(root); return false; }
    double* v = series_buf(n);
    int k = 0;
    for (cJSON* d = rates->child; d && v; d = d->next) {
        const double x = num(cJSON_GetObjectItem(d, to));
        if (!isnan(x)) v[k++] = x;
    }
    if (!v || !k) { free(v); cJSON_Delete(root); return false; }
    q->price = v[k - 1];
    q->chg_pct = NAN;
    aj_market_set_pts(q, v, k);
    finish_change(q, k >= 2 ? v[k - 2] : NAN);
    free(v);
    snprintf(q->cur, sizeof(q->cur), "%s", to);
    q->ok = 1;
    cJSON_Delete(root);
    return true;
}

bool aj_market_parse_coingecko(const char* json, const char* id, aj_quote_t* q) {
    cJSON* root = cJSON_Parse(json);
    cJSON* hit = NULL;
    for (cJSON* c = cJSON_IsArray(root) ? root->child : NULL; c; c = c->next) {
        cJSON* x = cJSON_GetObjectItem(c, "id");
        if (cJSON_IsString(x) && !strcmp(x->valuestring, id)) { hit = c; break; }
    }
    const double price = num(cJSON_GetObjectItem(hit, "current_price"));
    if (!hit || isnan(price)) { cJSON_Delete(root); return false; }
    q->price = price;
    q->chg_pct = (float)num(cJSON_GetObjectItem(hit, "price_change_percentage_24h"));
    if (isnan((double)q->chg_pct)) q->chg_pct = 0;
    cJSON* nm = cJSON_GetObjectItem(hit, "name");
    if (cJSON_IsString(nm)) snprintf(q->name, sizeof(q->name), "%s", nm->valuestring);
    cJSON* sp = cJSON_GetObjectItem(cJSON_GetObjectItem(hit, "sparkline_in_7d"), "price");
    const int n = cJSON_GetArraySize(sp);
    double* v = series_buf(n);
    int k = 0;
    for (cJSON* c = sp ? sp->child : NULL; c && v; c = c->next) {
        const double x = num(c);
        if (!isnan(x)) v[k++] = x;
    }
    if (v && k) aj_market_set_pts(q, v, k);
    free(v);
    q->ok = 1;
    cJSON_Delete(root);
    return true;
}

void aj_market_fmt_price(double v, char* out, size_t cap) {
    if (!cap) return;
    const double a = fabs(v);
    if (a >= 10000) {
        char raw[32];
        snprintf(raw, sizeof(raw), "%.0f", a);
        const int n = (int)strlen(raw);
        size_t k = 0;
        if (v < 0 && k + 1 < cap) out[k++] = '-';
        for (int i = 0; i < n && k + 1 < cap; i++) {
            if (i && (n - i) % 3 == 0 && k + 1 < cap) out[k++] = ',';
            if (k + 1 < cap) out[k++] = raw[i];
        }
        out[k] = 0;
    } else if (a >= 10) snprintf(out, cap, "%.2f", v);
    else if (a >= 1) snprintf(out, cap, "%.4f", v);
    else snprintf(out, cap, "%.4g", v);
}
