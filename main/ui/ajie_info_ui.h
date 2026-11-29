/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 信息屏共用绘制：分段标签、粗线与迷你折线、涨跌三角、“几分钟前更新”、联网/设置提示，以及当前时间。
 * 只画 framebuffer，纯黑白方块风格。
 *
 * AJie info-screen drawing helpers: segmented tabs, thick lines and sparklines, up/down triangles,
 * "updated N minutes ago", network/setup hints and the current time. Framebuffer only, pure black and
 * white in the Blocks style.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epdiy.h"

/// 当前 UTC 秒（PMU 时间 + 本机计时器）；没对过时返回 false。/ Current UTC seconds; false before the clock is set.
bool aj_info_now(int64_t* utc);
/// 当前设备本地秒。/ Current device-local seconds.
bool aj_info_now_local(int64_t* local);
/// w 像素粗的直线。/ A straight line w pixels thick.
void aj_info_line(uint8_t* fb, int x0, int y0, int x1, int y1, int w);
/// 迷你折线：纯黑 3px 线，末点画实心方块。/ Sparkline: solid 3px black line, a filled square on the last point.
void aj_info_spark(uint8_t* fb, EpdRect r, const float* pts, int n);
/// 实心三角，up 朝上。/ Filled triangle pointing up or down.
void aj_info_tri(uint8_t* fb, int cx, int cy, int size, bool up);
/// 分段标签条（选中黑底白字）；hits 记命中区。返回高度。/ Segmented tabs (active is inverted); returns height.
int aj_info_tabs(uint8_t* fb, int y, const char* const* labels, int n, int active, EpdRect* hits);
/// “N 分钟前更新”；没更新过写空串。/ "Updated N minutes ago"; empty when never updated.
void aj_info_ago(uint32_t updated, char* out, size_t cap);
/// 页面中部的联网状态与传书地址；返回下一行 y。/ Network status and transfer URL mid-page; returns the next y.
int aj_info_net_hint(uint8_t* fb, int y, const char* empty_hint);
