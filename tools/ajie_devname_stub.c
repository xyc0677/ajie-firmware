// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 主机测试桩：不链接 ajie_prefs.c 的测试里，状态栏用到的设备名称。/ Host test stub: the device name the status bar uses, for tests that do not link ajie_prefs.c.
const char* ajie_prefs_device_name(void) { return "AJie"; }
