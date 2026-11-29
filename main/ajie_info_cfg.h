/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 信息屏设置：日程订阅、行情关注列表、状态卡片、TRMNL 服务器，都存在 NVS（命名空间 ajinfo），
 * 由传书网页的通用设置表单填写。地址和密钥类字段不回显完整内容，只显示主机名或“已设置”。
 *
 * AJie info-screen settings: calendar subscriptions, the market watch list, status cards and the TRMNL
 * server, all in NVS (namespace ajinfo) and filled through the transfer page's generic settings form.
 * URLs and keys are never echoed in full; only the host or "set" is shown.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "esp_err.h"

#define AJ_INFO_URL_MAX 300
#define AJ_INFO_CAL_SLOTS 3
#define AJ_INFO_JSON_SLOTS 3

/// 读字符串设置（没设返回空串）。/ Read a string setting (empty when unset).
void aj_info_cfg_str(const char* key, char* out, size_t cap);
/// 读整数设置。/ Read an integer setting.
int aj_info_cfg_int(const char* key, int def);
esp_err_t aj_info_cfg_set_str(const char* key, const char* value);
esp_err_t aj_info_cfg_set_int(const char* key, int value);

/// 日程刷新间隔（小时）。/ Calendar refresh interval in hours.
int aj_info_cal_hours(void);
/// 行情、状态卡片刷新间隔（分钟）。/ Market and status-card refresh intervals in minutes.
int aj_info_market_min(void);
int aj_info_cards_min(void);
/// 有没有配置任何日程订阅 / 关注列表 / 卡片 / TRMNL。/ Whether anything is configured.
bool aj_info_cal_configured(void);
bool aj_info_market_configured(void);
bool aj_info_cards_configured(void);
bool aj_info_trmnl_configured(void);

/// 传书网页设置项与修改（ajie_webhooks.c 调用）。/ Transfer-page items and changes (called by ajie_webhooks.c).
void aj_info_settings_items(cJSON* items);
esp_err_t aj_info_settings_apply(cJSON* root);
