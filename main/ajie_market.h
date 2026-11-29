/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 行情：关注列表的分类、各家公开接口的 JSON 解析、价格格式化。纯 C + cJSON，主机可测。只显示，不交易。
 * 接口：股票/指数用 Yahoo Finance 图表接口（非官方、免密钥，仅个人查看）或填了密钥的 Twelve Data；
 * 汇率用 Frankfurter（欧洲央行数据，开源、免密钥）；加密货币用 CoinGecko 公开接口（可选 Demo 密钥）。
 *
 * AJie market board: watch-list classification, JSON parsing for each public API and price formatting.
 * Plain C + cJSON, host-testable. Display only, never trading. Stocks/indices use the Yahoo Finance chart
 * endpoint (unofficial, keyless, personal viewing) or Twelve Data with a key; FX uses Frankfurter (ECB
 * data, open source, keyless); crypto uses the CoinGecko public API (optional demo key).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AJ_QUOTE_PTS 30
#define AJ_QUOTE_MAX 8

typedef enum { AJ_Q_STOCK = 0, AJ_Q_FX, AJ_Q_CRYPTO } aj_quote_kind_t;

typedef struct {
    char sym[20];        ///< 用户填的代码 / Symbol as typed
    char name[28];       ///< 显示名 / Display name
    char cur[8];         ///< 计价货币 / Quote currency
    uint8_t kind, ok, npts, pad;
    double price;
    float chg_pct;       ///< 日涨跌幅（%）/ Daily change in percent
    float pts[AJ_QUOTE_PTS];  ///< 迷你折线，旧在前 / Sparkline, oldest first
} aj_quote_t;

/// 按写法分类：含“/”是汇率，“cg:”前缀或常见币种代码是加密货币，其余是股票/指数。id 写接口用的代码。
/// Classify: "/" means FX, a "cg:" prefix or a common coin ticker means crypto, anything else is a
/// stock or index. id receives the code used by the API.
aj_quote_kind_t aj_market_classify(const char* sym, char* id, size_t cap);
bool aj_market_parse_yahoo(const char* json, aj_quote_t* q);
bool aj_market_parse_twelve(const char* json, aj_quote_t* q);
/// Frankfurter 时间序列，to 为目标货币。/ Frankfurter time series; `to` is the target currency.
bool aj_market_parse_frankfurter(const char* json, const char* to, aj_quote_t* q);
/// CoinGecko /coins/markets 数组里找 id。/ Find id in a CoinGecko /coins/markets array.
bool aj_market_parse_coingecko(const char* json, const char* id, aj_quote_t* q);
/// 价格按量级取小数位，万以上加千分位。/ Decimals by magnitude; thousands separators from 10,000 up.
void aj_market_fmt_price(double v, char* out, size_t cap);
/// 把一串数重采样成最多 AJ_QUOTE_PTS 个点。/ Resample a series to at most AJ_QUOTE_PTS points.
void aj_market_set_pts(aj_quote_t* q, const double* v, int n);
