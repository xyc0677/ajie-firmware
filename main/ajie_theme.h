/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 主题：只在方块风格里变化——图标风格（线条/实心）、装饰密度（简洁/标准/丰富）、首页时钟（大/小）、
 * 开机诗句（内置/自定义 TXT）、屏保图片包（screensaver 下的子文件夹）。取值存在 ajie_prefs（按用户）；这里管
 * 自定义诗句的读取、图片包列表、首页小时钟，以及传书网页的导入导出 JSON（“主题商店”的预设在网页里）。
 *
 * AJie theme: variations inside the Blocks style only - icon style (line/solid), ornament density
 * (plain/standard/rich), home clock (large/small), boot poems (built-in/custom TXT) and screensaver
 * packs (subfolders of screensaver). Values live in ajie_prefs (per user); this module reads custom
 * poems, lists packs, draws the small home clock and handles the transfer page's import/export JSON
 * (the "theme store" presets live in the web page).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "epdiy.h"
#include "esp_err.h"

#define AJ_THEME_PACKS_MAX 8
#define AJ_THEME_POEMS_FILE "poems.txt"   ///< 在用户数据目录下 / Under the user data folder
#define AJ_THEME_POEMS_MAX (64 * 1024)

/// 注册诗句来源、丢掉上一个用户的缓存（开机与切换用户时调用）。/ Register the poem source and drop the cache.
void ajie_theme_init(void);
/// 列出 screensaver 下的子文件夹（最多 8 个），返回个数。/ List screensaver subfolders (up to 8).
int ajie_theme_packs(char names[][32], int max);
/// 首页小时钟（一行大字时间 + 日期星期）。/ The small home clock (one line of time plus date and weekday).
void ajie_theme_draw_small_clock(uint8_t* fb, EpdRect r);

/// /ajie?k=theme：{"icon":0,"deco":1,"clock":0,"poems":0,"pack":"","packs":[...],"poem_count":N}。
char* ajie_theme_json(void);
/// 导入：同形状，缺的键不动。/ Import the same shape; missing keys stay.
esp_err_t ajie_theme_set_json(const char* json);
/// /ajie?k=poems POST {"text":"..."}：一行一首，“作者|句一|句二”或直接写句子；存到用户目录并切到自定义。
/// POST {"text":"..."}: one poem per line, "author|line|line" or plain text; saved to the user folder, switches to custom.
esp_err_t ajie_theme_set_poems(const char* json);
