/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 记账本数据：每笔支出有日期、金额（分）、分类、备注（中文可）。存 TF 卡 /sdcard/.ajie/ledger.csv
 * （UTF-8，表头 id,date,amount,category,note，Excel/WPS 可直接打开），内存副本在 PSRAM。持锁，HTTP 任务可调。
 * 分类与 CSV 列参考 Ivy Wallet / Money Manager EX 的导出格式思路（代码为自写）。
 *
 * AJie ledger data: each expense has a date, an amount in cents, a category and a note (Chinese works).
 * Stored in /sdcard/.ajie/ledger.csv (UTF-8 with an id,date,amount,category,note header, opens in
 * Excel/WPS) with a PSRAM copy. Locked; safe from the HTTP task. Categories and CSV columns follow the
 * export ideas of Ivy Wallet / Money Manager EX (code written here).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define AJ_LEDGER_MAX 3000
#define AJ_LEDGER_NOTE 64
#define AJ_LEDGER_CATS 10

typedef struct {
    uint32_t id;
    int32_t day;     ///< ajie_days_from_civil / Day number
    int32_t cents;   ///< 金额（分，>0）/ Amount in cents
    uint8_t cat;     ///< 分类下标 / Category index
    char note[AJ_LEDGER_NOTE];
} aj_ledger_item_t;

/// 预设分类名（最后一个是“其他”）。/ Preset category names (the last is "other").
const char* ajie_ledger_cat_name(int cat);
/// 没有 TF 卡时为 false（记账需要卡）。/ False without a TF card (the ledger needs one).
bool ajie_ledger_ready(void);
/// 按日期倒序的第 i 笔，复制到 out。/ The i-th entry, newest first.
bool ajie_ledger_at(int i, aj_ledger_item_t* out);
int ajie_ledger_count(void);
esp_err_t ajie_ledger_add(int day, int32_t cents, int cat, const char* note);
esp_err_t ajie_ledger_del(uint32_t id);
/// 某月合计（分）；sums 为每类合计，可为 NULL；n 返回笔数。/ Month total in cents with per-category sums.
int64_t ajie_ledger_month(int y, int m, int64_t sums[AJ_LEDGER_CATS], int* n);

/// 网页用：{"card":bool,"cats":[...],"items":[{"id","date","amount","cat","note"}]}（全部，新的在前）。
char* ajie_ledger_to_json(void);
/// {"add":{"date","amount","cat","note"}} 或 {"del":id}。/ Add or delete one entry.
esp_err_t ajie_ledger_apply_json(const char* json);
/// AJie 多用户：换用户后丢掉缓存。/ AJie users: drop the cache after a user switch.
void ajie_ledger_reload(void);
