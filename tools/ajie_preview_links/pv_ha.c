/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 预览用：把页面源码包进来，好直接设内部状态（信息屏、重启提示）。
 * Preview helper: include the page sources so internal state (info mode, reboot notice) can be set directly.
 */
#include "app_ajie_ha.c"
void pv_ha_info(void) { s_info = IS_SLEEP; s_offline = false; }
