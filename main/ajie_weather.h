/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 天气：数据来自 open-meteo（免费、免密钥）。城市名先地理编码成经纬度，再取当前天气和三天预报，
 * 结果存在 NVS，离线也能显示上次的数据。刷新只在联网时由工作任务做。
 *
 * AJie weather from open-meteo (free, no key). The city name is geocoded to coordinates, then current
 * weather and a three-day forecast are fetched and kept in NVS so the last result shows offline.
 * Refreshes run in a worker task while online.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    bool valid;
    uint32_t updated;     ///< 更新时间（unix 秒）/ Update time (unix seconds)
    char city[40];
    int16_t temp10;       ///< 当前温度 ×10 / Current temperature x10
    uint8_t humidity;
    uint8_t code;         ///< WMO 天气代码 / WMO weather code
    struct { uint8_t code; int16_t max10, min10; } day[3];
} aj_weather_t;

void ajie_weather_init(void);
const aj_weather_t* ajie_weather_get(void);
/// 设置的城市名（可能还没查到坐标）。/ Configured city name (coordinates may be pending).
const char* ajie_weather_city(void);
/// 改城市：保存名字，清掉旧坐标和旧数据。/ Change city: save the name and clear old coordinates and data.
esp_err_t ajie_weather_set_city(const char* name);
/// 阻塞刷新（地理编码 + 取天气），工作任务里调用。/ Blocking refresh (geocode + fetch); worker task only.
esp_err_t ajie_weather_refresh(void);
/// 起一个短命任务后台刷新；已在刷新时什么都不做。/ Refresh in a short-lived task; no-op while one runs.
void ajie_weather_refresh_async(void);
bool ajie_weather_busy(void);
/// 天气城市坐标（度）；还没查到返回 false。/ Weather city coordinates in degrees; false until geocoded.
bool ajie_weather_coords(float* lat, float* lon);
/// 天气代码对应的中文。/ Chinese text for a weather code.
const char* ajie_weather_text(int code);
