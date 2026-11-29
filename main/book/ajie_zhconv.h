/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 简繁转换（显示层）：在章节 UTF-8 文本上原地把简体换成繁体或反过来，不改书文件。
 * 表来自 OpenCC（Apache-2.0）裁成的单字一对一映射加二字词，只收 UTF-8 等长的映射，
 * 所以转换后每个字的字节偏移不变，进度、书签、划线照常对得上。
 * AJie Simplified/Traditional conversion (display layer): converts chapter UTF-8 text in place, never the book file.
 * Tables are OpenCC (Apache-2.0) trimmed to one-to-one characters plus two-character phrases, with equal UTF-8
 * lengths only, so every byte offset is unchanged and progress, bookmarks and highlights still line up.
 *
 * 冻结：纯函数，不分配内存，可在主机上测。/ Frozen: pure functions, no allocation, host-testable.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef enum { AJ_ZH_OFF = 0, AJ_ZH_S2T, AJ_ZH_T2S, AJ_ZH_COUNT } aj_zh_mode_t;

/// 原地转换 len 字节；返回改动的字数。/ Convert len bytes in place; returns the characters changed.
size_t ajie_zhconv_apply(char* utf8, size_t len, aj_zh_mode_t mode);
/// 单字查表（无映射返回原字）。/ Single-character lookup (returns the input when unmapped).
uint32_t ajie_zhconv_char(uint32_t cp, aj_zh_mode_t mode);
/// 设置面板显示用的名字。/ Name for the settings sheet.
const char* ajie_zhconv_name(aj_zh_mode_t mode);
