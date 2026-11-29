/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 家居：Home Assistant 信息屏的数据层。地址、长期访问令牌（不回显）、刷新间隔存在 NVS 命名空间 "ajha"，
 * 实体列表（entity_id、显示名、类型）也存在那里，只在传书网页里改。用 HA REST API 拉状态
 * （GET /api/states/<id>）、切换开关（POST /api/services/<domain>/toggle）、取天气预报
 * （POST /api/services/weather/get_forecasts?return_response）。最近一次结果缓存在内存并写到
 * /sdcard/.ajie/ha_cache.json，首页组件离线也能显示。网络函数阻塞，只能在工作任务里用。
 * 做法参考 TRMNL 的 Home Assistant 插件（REST + 长期令牌）和 ESPHome e-paper 仪表盘（定时刷新、其余时间睡眠），
 * 代码为自写。
 *
 * AJie Home: the data layer of the Home Assistant info screen. Address, long-lived access token (never
 * echoed), refresh interval and the entity list (entity_id, display name, kind) live in NVS namespace
 * "ajha" and are edited on the transfer page only. States come from the HA REST API (GET /api/states/<id>),
 * switches toggle via POST /api/services/<domain>/toggle and the weather forecast via
 * POST /api/services/weather/get_forecasts?return_response. The latest results are cached in RAM and in
 * /sdcard/.ajie/ha_cache.json so the home widget works offline. Network calls block: worker tasks only.
 * Modeled on the TRMNL Home Assistant plugin (REST + long-lived token) and ESPHome e-paper dashboards
 * (periodic refresh, sleeping in between); the code is written here.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"
#include "epdiy.h"
#include "esp_err.h"

#define AJ_HA_MAX 12
#define AJ_HA_ID_MAX 64
#define AJ_HA_NAME_MAX 40

typedef enum { AJ_HA_SENSOR = 0, AJ_HA_SWITCH, AJ_HA_WEATHER, AJ_HA_CALENDAR, AJ_HA_KIND_COUNT } aj_ha_kind_t;

typedef struct {
    char id[AJ_HA_ID_MAX];
    char name[AJ_HA_NAME_MAX];
    uint8_t kind;
} aj_ha_entity_t;

typedef struct {
    char cond[16];  ///< HA 天气状况英文 / HA condition string
    int16_t hi, lo;
    uint8_t wday;   ///< 0 = 周日 / 0 = Sunday
} aj_ha_fc_t;

typedef struct {
    bool ok;            ///< 拿到过状态 / A state was received
    char state[48];     ///< 状态值（数字或 on/off、天气状况、日程标题）/ State (number, on/off, condition, event title)
    char unit[16];
    char extra[64];     ///< 日程时间 / 友好名 / Event time, friendly name
    char temp[12];      ///< 天气：气温 / Weather: temperature
    char hum[8];        ///< 天气：湿度 / Weather: humidity
    aj_ha_fc_t fc[3];   ///< 天气预报 / Forecast
    uint8_t fc_n;
} aj_ha_state_t;

/// 读配置（地址空返回 false）。/ Load config; false when the address is empty.
bool ajie_ha_configured(void);
/// 实体个数和第 i 个（拷贝）。/ Entity count and a copy of entity i.
int ajie_ha_count(void);
bool ajie_ha_entity(int i, aj_ha_entity_t* out);
/// 第 i 个的缓存状态（拷贝），没有返回 false。/ Cached state of entity i; false when none.
bool ajie_ha_state(int i, aj_ha_state_t* out);
/// 上次刷新时间“HH:MM”，没有为空串。/ Last refresh "HH:MM", or empty.
void ajie_ha_updated(char* out, int cap);
/// 信息屏刷新间隔（分钟）。/ Info-screen refresh interval (minutes).
int ajie_ha_interval_min(void);
/// 切换开关前是否二次确认。/ Whether toggling asks for confirmation.
bool ajie_ha_confirm(void);
/// 开关类实体当前是否“开”。/ Whether a switch-like state reads as on.
bool ajie_ha_is_on(const char* state);
/// HA 天气状况转中文。/ HA weather condition in Chinese.
const char* ajie_ha_cond_text(const char* cond);

/// 拉全部实体状态，返回成功个数；ESP_ERR_INVALID_STATE = 令牌无效；ESP_ERR_NOT_SUPPORTED = 未配置。
/// Fetch all states; returns OK count. INVALID_STATE = bad token; NOT_SUPPORTED = not configured.
esp_err_t ajie_ha_fetch_all(int* ok_count, volatile bool* cancel);
/// 切换第 i 个开关并刷新它的状态。/ Toggle switch i and refresh its state.
esp_err_t ajie_ha_toggle(int i);

/// 首页组件：画缓存里的前几个实体。/ Home widget: draws the first cached entities.
void aj_w_ha(uint8_t* fb, EpdRect r);

/// 传书网页的设置项与修改（地址、令牌、间隔、确认）。/ Transfer-page items and changes.
void ajie_ha_settings_items(cJSON* items);
esp_err_t ajie_ha_settings_apply(cJSON* root);
/// 扩展数据 "ha_entities"：{"items":[{"id","name","kind"}]}。/ Extension data "ha_entities".
char* ajie_ha_entities_json(void);
esp_err_t ajie_ha_entities_set(const char* json);
