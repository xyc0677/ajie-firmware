// 小游戏主机环境的入口。/ Entry points of the games host environment.
// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
extern uint8_t host_fb[];
/// update_display_area_with 被调用的次数。/ How many times update_display_area_with ran.
extern int host_area_pushes;
void host_font_load(const char* path);
void host_rng_seed(uint32_t seed);
void host_save(const char* dir, const char* name);
