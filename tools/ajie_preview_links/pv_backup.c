/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 预览用：包进备份页，好直接切到“正在重启”。/ Preview helper: include the backup page to show the reboot notice.
 */
#include "app_ajie_backup.c"
void pv_bk_view(int v) { (void)v; snprintf(s_msg, sizeof(s_msg), "已恢复 42 项设置和 9 个文件\n正在重启…"); s_view = V_REBOOT; }
