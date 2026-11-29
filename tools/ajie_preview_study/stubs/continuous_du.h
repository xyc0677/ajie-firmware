/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 学习工具主机预览用的连续 DU 桩（AJS_HOST 下页面不调用）。/ Continuous DU stub for the study preview (unused under AJS_HOST).
 */
#pragma once
#include <stdbool.h>
#include "epdiy.h"
static inline int continuous_du_dark_phases(void) { return 6; }
static inline bool continuous_du_busy(void) { return false; }
static inline void continuous_du_reset(void) {}
