/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 行情与状态卡片的数据：结果存在 PSRAM 并缓存到内部存储（离线显示上次的数据）。工作任务交来新结果，
 * 主线程下次读取时换上。
 *
 * AJie market and status-card data: results live in PSRAM and are cached on internal storage (the last
 * values show offline). The worker hands over new results; the main thread swaps them in on its next read.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ajie_market.h"

#define AJ_CARD_JSON 3

typedef struct {
    uint8_t on, ok;
    char name[24];
    char value[40];
    char unit[12];
} aj_json_card_t;

typedef struct {
    uint8_t gh_on, gh_ok, gh_token, gh_more;   ///< gh_more：通知超过 50 条 / More than 50 notifications
    int32_t gh_notif, gh_pr, gh_review, gh_issue;  ///< -1 未知 / -1 unknown
    char gh_user[40];
    aj_json_card_t cj[AJ_CARD_JSON];
    uint32_t updated;
} aj_cards_t;

/// 行情（主线程）。/ Quotes (main thread).
const aj_quote_t* ajie_market_quotes(int* n);
uint32_t ajie_market_updated(void);
/// 工作任务交结果（复制）。/ Worker hand-over (copied).
void ajie_market_replace(const aj_quote_t* q, int n, uint32_t updated);

const aj_cards_t* ajie_cards_get(void);
void ajie_cards_replace(const aj_cards_t* c);
