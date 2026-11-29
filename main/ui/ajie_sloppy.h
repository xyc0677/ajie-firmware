/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 手写大数字：贝塞尔笔画加种子抖动，三套字形（几何 / 草书 / 马克笔），零堆分配。
 * 移植自 CrossMux lib/SloppyDigits（MIT，Copyright (c) 2025 CrossPoint Reader organization 等），
 * 字形数据 CrossMux 注明来自 nclock 的 alphabets.ts。
 *
 * AJie hand-drawn big digits: Bezier strokes with seeded jitter, three alphabets (geometric /
 * script / marker), no heap allocation. Ported from CrossMux lib/SloppyDigits (MIT, Copyright (c)
 * 2025 CrossPoint Reader organization et al.); CrossMux credits the glyph data to nclock's alphabets.ts.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "epdiy.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { AJ_SLOPPY_GEOMETRIC = 0, AJ_SLOPPY_SCRIPT, AJ_SLOPPY_MARKER, AJ_SLOPPY_COUNT } aj_sloppy_alpha_t;

typedef struct {
    uint8_t alphabet;    ///< aj_sloppy_alpha_t
    float wobble;        ///< 控制点抖动（字形单位，字框 100×160）/ Control-point jitter in glyph units (100x160 box)
    uint8_t stroke;      ///< 笔宽（像素）/ Pen width in pixels
    float slant_deg;     ///< 斜体角 / Shear angle
    float rotate_max;    ///< 单字最大旋转角 / Max per-digit rotation
    uint8_t gap;         ///< 字距（字形单位）/ Digit gap in glyph units
    bool one_plain;      ///< 1 只画一竖 / Draw 1 as a bare stem
} aj_sloppy_style_t;

#define AJ_SLOPPY_POINTS 20
#define AJ_SLOPPY_POSITIONS 10

typedef struct {
    int8_t glyph[10][AJ_SLOPPY_POINTS][2];  ///< 每个数字的控制点抖动 / Per-digit control-point jitter
    uint8_t count[10];
    int8_t pos[AJ_SLOPPY_POSITIONS][3];     ///< 每个位置的旋转与横纵比抖动 / Per-position rotation and aspect jitter
} aj_sloppy_seeds_t;

/// 随机一套手写风格（笔宽按本机屏幕放大）。/ Roll a random style (pen width scaled for this panel).
void aj_sloppy_roll_style(uint32_t seed, aj_sloppy_style_t* out);
/// 固定种子生成抖动，同一种子画出来一样。/ Seed the jitter; the same seed draws the same digits.
void aj_sloppy_prepare(uint32_t seed, const aj_sloppy_style_t* style, aj_sloppy_seeds_t* out);
/// 在 r 里居中画数字；换行分行（最多 4 行、每行 10 个），其它字符忽略。ink 为笔画灰度。
/// Draw digits centered in r; newlines split rows (up to 4 rows of 10), other characters are ignored. ink is the stroke gray.
void aj_sloppy_draw(uint8_t* fb, const aj_sloppy_style_t* style, const aj_sloppy_seeds_t* seeds, const char* digits,
                    EpdRect r, uint8_t ink);

#ifdef __cplusplus
}
#endif
