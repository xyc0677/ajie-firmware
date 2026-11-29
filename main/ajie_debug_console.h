/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 调试控制台：给“真机冒烟测试”（tools/smoke/smoke.py）用的串口命令口。命令只从 USB-Serial-JTAG（接电脑的 USB 线）
 * 进来，不开任何网络接口；每条命令是一行文本，必须以 "!aj " 开头，回复行以 "AJ " 开头。为了日常使用不被误触，
 * 控制台默认“锁着”：开机后 60 秒内收到 "!aj hello" 握手才启用，之后一直有效到重启（"!aj bye" 可提前关掉）。
 * 注入走主循环已有的事件路径：触摸（点按、滑动，含三个触摸键）按帧送给手势识别，电源键点击送进 PMU 事件层，
 * 页面请求由主循环在下一轮处理。整个文件可用 AJIE_DEBUG_CONSOLE=0 编译掉。
 *
 * 命令：
 *   !aj hello | bye
 *   !aj key <1|2|3|pwr|pwr2>      三个触摸键 / 电源键单击 / 电源键双击（电源键只在阅读正文页接受，避免误锁屏）
 *   !aj tap <x> <y>               点按（触摸坐标）
 *   !aj swipe <x0> <y0> <x1> <y1> 滑动（约 200 ms）
 *   !aj open <页面标题片段>        按标题片段打开应用页（大小写不敏感）
 *   !aj goto home|shelf|settings|book <TF 卡上的书路径>
 *   !aj night <0|1>               夜间反色开关（整屏刷新一次）
 *   !aj books                     列出书库缓存里的书（路径），供 goto book 用
 *   !aj shot                      请求一张截屏（存到 /sdcard/screenshots）
 *   !aj state                     输出一行状态（页面、阅读器页码、堆、刷新统计、版本）
 *   !aj log-mark <文字>            往日志里打一个标记行
 *
 * AJie debug console: the serial command port for the on-device smoke test (tools/smoke/smoke.py). Commands arrive
 * only over USB-Serial-JTAG (the cable to the computer); no network interface is opened. A command is one text line
 * starting with "!aj " and every reply line starts with "AJ ". To keep everyday use safe the console is locked by
 * default: it needs "!aj hello" within 60 s after boot, and stays enabled until the next reboot ("!aj bye" turns it off
 * early). Injection reuses the main loop's own event paths: touch frames (taps, swipes, including the three touch
 * keys) go to the gesture recognizer, power-key clicks go into the PMU event layer, and page requests are handled by
 * the loop on its next round. The whole file compiles away with AJIE_DEBUG_CONSOLE=0.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "app.h"

#ifndef AJIE_DEBUG_CONSOLE
#define AJIE_DEBUG_CONSOLE 1
#endif

#if AJIE_DEBUG_CONSOLE
/// 开机时调用一次：起读串口的小任务。/ Call once at boot: starts the task that reads the serial port.
void ajie_debug_console_init(void);
/// 主循环每轮调用：记下当前页（给 state 用）。/ Main loop, every round: remember the current page (for state).
void ajie_debug_loop_tick(const app_desc_t* current);
/// 主循环每轮调用：到点的合成触摸帧；有就返回 true（touched=false 表示抬起帧）。
/// Main loop, every round: the next synthetic touch frame that is due; true when there is one (touched=false is the up frame).
bool ajie_debug_touch_frame(uint16_t* x, uint16_t* y, bool* touched);
/// 主循环每轮调用：取走待处理的页面请求（没有返回 NULL）。/ Main loop: take a pending page request (NULL when none).
const app_desc_t* ajie_debug_take_request(void);
/// 主循环每轮调用：有“整屏重画”请求就返回 true 并清掉。/ Main loop: true (and cleared) when a full redraw was requested.
bool ajie_debug_take_redraw(void);
#else
static inline void ajie_debug_console_init(void) {}
static inline void ajie_debug_loop_tick(const app_desc_t* current) { (void)current; }
static inline bool ajie_debug_touch_frame(uint16_t* x, uint16_t* y, bool* touched) { (void)x; (void)y; (void)touched; return false; }
static inline const app_desc_t* ajie_debug_take_request(void) { return NULL; }
static inline bool ajie_debug_take_redraw(void) { return false; }
#endif
