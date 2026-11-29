/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 日程数据：订阅解析出来的事件（设备本地时间，已排序）存在 PSRAM，并缓存到内部存储，开机后首页组件
 * 离线也能显示。工作任务交来新结果，主线程下次取用时换上。
 *
 * AJie agenda data: events parsed from the subscriptions (device-local, sorted) live in PSRAM and are
 * cached on internal storage so the home widget works offline after a reboot. The worker hands over new
 * results; the main thread swaps them in on its next read.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ajie_ics.h"
#include "epdiy.h"

#define AJ_AGENDA_CAP 600

#ifndef AJ_INFO_DIR
#define AJ_INFO_DIR "/flash/.ajinfo"
#endif

/// 取事件（主线程）；第一次调用时从缓存读。/ Events (main thread); the first call loads the cache.
const aj_ics_event_t* ajie_agenda_events(int* n);
/// 工作任务用：只看当前那份，不读缓存也不换。/ For the worker: the current set, without loading or swapping.
const aj_ics_event_t* ajie_agenda_current(int* n);
uint32_t ajie_agenda_updated(void);
bool ajie_agenda_overflow(void);
/// 工作任务交结果：接管 ev（PSRAM），写缓存。/ Worker hand-over: takes ev (PSRAM) and writes the cache.
void ajie_agenda_replace(aj_ics_event_t* ev, int n, bool overflow, uint32_t updated);
/// 与设备本地第 day 天有交集的事件下标，最多 max 个；返回总数。/ Indices of events touching local day `day`; returns the total.
int ajie_agenda_on_day(int64_t day, int* idx, int max);
/// 事件时间文字：全天 / 09:00 / 09:00–10:30（跨天的显示“续”）。/ Time text for an event on a given day.
void ajie_agenda_time_text(const aj_ics_event_t* e, int64_t day, bool range, char* out, size_t cap);
/// 首页组件：今天剩下的和明天的日程。/ Home widget: the rest of today and tomorrow.
void aj_w_agenda(uint8_t* fb, EpdRect r);
/// 建缓存目录。/ Create the cache directory.
void ajie_info_mkdir(void);
