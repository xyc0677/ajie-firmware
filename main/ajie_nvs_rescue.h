/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 主 NVS 抢救：nvs_flash_init 报“没有空页”或“版本不对”时，原来的做法是整片擦掉（Wi-Fi、微信读书登录、
 * 进度、设置一起没了）。这里先把整个分区原样读进 PSRAM，按 NVS 的页/条目格式只读解析出全部有效条目（逐条校验 CRC），
 * 擦除并重新初始化后按优先级写回（Wi-Fi、微信读书、同步账号、设置、进度在前），原始镜像留在 PSRAM，
 * TF 卡挂好后转存到 /sdcard/.ajie/nvs-rescue-*.bin 备查。
 *
 * AJie main-NVS rescue: when nvs_flash_init reports "no free pages" or "new version found" the old code erased
 * the whole partition (Wi-Fi, WeRead login, progress and settings all lost). Here the raw partition is first
 * copied into PSRAM and parsed read-only with the NVS page/entry format (every entry CRC-checked); after the erase
 * and re-init the entries are written back by priority (Wi-Fi, WeRead, sync accounts, settings, progress first).
 * The raw image stays in PSRAM and is saved to /sdcard/.ajie/nvs-rescue-*.bin once the card is mounted.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

/// 抢救并重新初始化默认 NVS 分区，返回最终 nvs_flash_init 的结果。/ Rescue and re-init the default NVS partition;
/// returns the final nvs_flash_init result.
esp_err_t ajie_nvs_rescue_reinit(esp_err_t first_err);
/// 有还没转存到 TF 卡的原始镜像。/ A raw image is waiting to be saved to the TF card.
bool ajie_nvs_rescue_pending(void);
/// 转存原始镜像与摘要到 TF 卡（卡已挂载时调用），成功后释放 PSRAM。/ Save the raw image and a summary to the card.
void ajie_nvs_rescue_export(void);
/// 本次开机做过抢救：写回条目数与失败数。/ Whether a rescue ran this boot: restored and failed entry counts.
bool ajie_nvs_rescue_result(int* restored, int* failed);
