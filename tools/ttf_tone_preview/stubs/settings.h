/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 主机桩 / Host stub. */
#pragma once
static inline const char* app_settings_font_path(void) { return "builtin"; }
static inline void app_settings_set_font_path(const char* p) { (void)p; }
static inline const char* app_settings_ui_font_path(void) { return "builtin"; }
static inline void app_settings_set_ui_font_path(const char* p) { (void)p; }
