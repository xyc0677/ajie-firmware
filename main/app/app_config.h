/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 应用界面刷新档位。日常用均衡配置；ALL_DU 只做整机 DU 实验。
 *
 * App refresh profile. Daily use is balanced; ALL_DU is a whole-device
 * DU experiment only.
 */

#pragma once

#include "epdiy.h"

// 日常整页用 GL16，白底残影靠残影预算（display.c）周期 GC16 压掉。
// KEY2、铺白、睡眠画面这类「清屏重来」仍直接走 GC16。
// Daily pages use GL16; the ghost budget (display.c) periodically GC16-cleans the gray floor.
// KEY2, wipe-to-white and sleep faces still go GC16.
#define APP_REFRESH_BALANCED 0
#define APP_REFRESH_ALL_DU 1
#define APP_REFRESH_PROFILE APP_REFRESH_BALANCED

#if APP_REFRESH_PROFILE == APP_REFRESH_ALL_DU
#define APP_PAGE_REFRESH_MODE MODE_DU
#define APP_PAGE_FORCE_FULL 0
#define APP_SETTLE_REFRESH_MODE MODE_DU
#else
#define APP_PAGE_REFRESH_MODE MODE_GL16
// APP_REDRAW_FULL（KEY2 清残影、首帧、换字体、enter_full 进页）仍是整屏 GC16。
// APP_REDRAW_FULL (KEY2, first frame, font change, enter_full) stays GC16.
#define APP_PAGE_FORCE_FULL 1
// 触摸抬手定稿：笔迹连续 DU 之后白底已脏，顺手用 GC16 清一次。
// Touch settle: continuous DU dirties the white; GC16 once on lift.
#define APP_SETTLE_REFRESH_MODE MODE_GC16
#endif

// 手指、传感器等连续变化过程始终优先响应速度。/ Motion always prefers DU.
#define APP_DYNAMIC_REFRESH_MODE MODE_DU

// 旧：差分刷（DU/GL16）连续多少次后升 GC16。AJie 已改为按累计残影面积（display.c 残影预算），此值不再使用，
// 仅为兼容保留。/ Legacy: soft pushes before a GC16. AJie now uses the accumulated-ghost-area budget in display.c;
// kept only for compatibility, no longer read.
#define APP_GC16_EVERY 14
