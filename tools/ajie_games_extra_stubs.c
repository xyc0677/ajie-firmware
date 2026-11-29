/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 主机游戏测试用的桩：ajie_prefs.c 把图片设置同步给 book_image，主机上不链接图片解码，这里给空实现。
 * Stubs for the host game tests: ajie_prefs.c pushes the image settings to book_image; the host does not link the
 * decoder, so these are no-ops.
 */
#include <stdbool.h>

void book_image_set_autolevel(bool on) { (void)on; }
