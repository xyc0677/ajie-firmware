/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 官方传书页的对外入口：页面描述与独立 Wi-Fi 设置模式。
 * Public entry points of the official transfer page: its descriptor and the standalone Wi-Fi setup mode.
 */
#pragma once

#include "app.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const app_desc_t app_transfer;

/// 下一次进入 app_transfer 时直接打开 Wi-Fi 扫描/密码视图，不启动传书；保存、连接已保存或返回后
/// request_return 回到来源页。须在 `ctx->request_app = &app_transfer;` 之前调用。
/// Make the next app_transfer entry open the Wi-Fi scan/password views without starting transfer; saving,
/// using the saved network or going back calls request_return. Call right before `ctx->request_app = &app_transfer;`.
void app_transfer_open_wifi_setup(void);

#ifdef __cplusplus
}
#endif
