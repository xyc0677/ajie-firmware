/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 最小 i18n：界面语言（中文 / English）与界面大小（标准 / 大）。
 * 中文是源语言：代码里写中文，`aj_tr(zh)` 在英文下查映射表换成英文，查不到就原样返回中文。中文下 aj_tr 只是读一个全局变量，
 * 没有额外开销。映射表在 ajie_i18n_tab.inc，按需要增量维护；带 printf 占位符的串用整条格式串做键，英文的占位符个数和顺序必须相同。
 * 文字绘制入口（ajie_ui.c 的 aj_text_*、ui_kit.c 的 ui_text*）统一经过 aj_tr，所以调用处写中文字面量就行；
 * 先 snprintf 拼好再画的串，要在 snprintf 的格式参数上包一层 aj_tr("…%d…")。
 *
 * AJie minimal i18n: UI language (Chinese / English) and UI size (standard / large). Chinese is the source language:
 * code keeps Chinese literals and `aj_tr(zh)` swaps in English from a table, falling back to the Chinese text when
 * there is no entry. In Chinese aj_tr only reads a global. The table is ajie_i18n_tab.inc, maintained incrementally;
 * printf-style strings use the whole format string as the key and the English one must keep the same placeholders in
 * the same order. Text drawing entry points (aj_text_* in ajie_ui.c, ui_text* in ui_kit.c) all go through aj_tr, so
 * callers pass Chinese literals; strings built with snprintf first need aj_tr("…%d…") around the format.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { AJ_LANG_ZH = 0, AJ_LANG_EN = 1, AJ_LANG_COUNT } aj_lang_t;

/// 当前语言（只读，aj_tr 内联用）/ Current language (read by the inline aj_tr)
extern volatile uint8_t g_aj_lang;
/// 界面大小：0 标准 1 大 / UI size: 0 standard, 1 large
extern volatile uint8_t g_aj_ui_large;

/// 开机读一次 NVS。/ Load from NVS once at boot.
void ajie_i18n_init(void);
aj_lang_t ajie_i18n_lang(void);
void ajie_i18n_set_lang(aj_lang_t lang);
bool ajie_i18n_ui_large(void);
void ajie_i18n_set_ui_large(bool large);

/// 英文查表（只在英文下被调用）。/ English lookup (only called in English).
const char* aj_tr_en(const char* zh);

/// 把中文源串换成当前语言；没有英文条目就返回原串。/ Map a Chinese source string to the current language; the
/// original when there is no English entry.
static inline const char* aj_tr(const char* zh) {
    return (g_aj_lang == AJ_LANG_ZH || zh == 0 || zh[0] == 0) ? zh : aj_tr_en(zh);
}

static inline bool ajie_i18n_en(void) { return g_aj_lang == AJ_LANG_EN; }
static inline bool aj_ui_large(void) { return g_aj_ui_large != 0; }

/// 语言名，用于设置行值。/ Language name for the settings value.
const char* ajie_i18n_lang_name(aj_lang_t lang);

#ifdef __cplusplus
}
#endif
