/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 资源分区缺失或损坏时的提示页：用编进程序的 ASCII 点阵字体画英文+拼音说明，开传书网页，
 * 等用户在“设备 → 固件升级”上传 ajie-assets.bin（成功后传书组件自己重启）。不返回。
 *
 * Assets-missing page for a missing or broken assets partition: draws English + pinyin instructions with the
 * ASCII bitmap font compiled into the app, starts the transfer web page, and waits for ajie-assets.bin to be
 * uploaded under "Device > Firmware update" (the transfer component restarts on success). Never returns.
 */
#pragma once

#include <stdint.h>

#include "epd_highlevel.h"

void ajie_assets_rescue_run(EpdiyHighlevelState* hl, uint8_t* fb);
