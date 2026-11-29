/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 刷屏期间的点按补发（实验项，设置里默认关）。墨水屏刷新要 0.2~0.5 s，主循环这段时间在等刷新，读不到触摸；
 * 一次点按（按下又抬起）若恰好发生在刷新里就丢了。这里起一个小任务，只在“正在推屏”时每 10 ms 读一次触摸芯片，
 * 记下这次点按的坐标；刷新结束后 600 ms 内，主循环把它当作一次“按下 + 抬起”补发给手势识别。只补发“按下又抬起、
 * 位移小、时长短”的点按；手指还按着（长按、滑动的开头）一律不补，由主循环自己读。
 *
 * AJie touch catch during a push (experiment, off by default). An e-paper push takes 0.2-0.5 s and the main loop
 * waits for it, so a tap (down and up) inside a push is lost. A small task reads the touch chip every 10 ms only
 * while a push is in flight and remembers the tap; within 600 ms after the push the main loop replays it as a
 * down + up to the gesture recognizer. Only a short, small-movement tap that ended is replayed; a finger that is still
 * down (long press, the start of a swipe) is never replayed - the main loop reads that itself.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cst836u.h"

/// 开机时调用一次；起任务（设置关着时任务空转，只多 10 ms 一次的睡眠唤醒）。/ Call once at boot; the task idles while disabled.
void ajie_touch_catch_init(cst836u_handle_t tp);
/// 有一次可补发的点按（抬起后 600 ms 内）就取走并返回 true。/ Take a replayable tap (within 600 ms of its release).
bool ajie_touch_catch_take(uint16_t* x, uint16_t* y);
/// 统计：捕获 / 补发 / 因手指仍按着而放弃 的次数。/ Counters: captured / replayed / dropped because the finger stayed down.
void ajie_touch_catch_stats(int* captured, int* replayed, int* dropped);
void ajie_touch_catch_note_replayed(void);
