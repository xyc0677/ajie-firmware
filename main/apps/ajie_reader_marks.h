/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读器“选词 / 划线 / 书摘 / 全书搜索”的画面（交互思路参考 KOReader：长按选词、按住拖动扩选、弹出卡片里查词、
 * 划线、批注、全书搜索；搜索结果列章节名加上下文，点了跳过去并高亮）。这里只画 framebuffer 和算命中区，
 * 状态由 app_book.c 持有。方块扁平风格，纯黑白；书里摘出来的字用阅读字体画。
 *
 * AJie reader screens for selection, highlights, notes and full-book search (interaction after KOReader: hold to
 * select a word, keep holding and drag to extend, a popup card to look up, highlight, annotate or search the book;
 * results list the chapter title and context, and a tap jumps there with the match marked). This file only paints
 * the framebuffer and computes hit areas; app_book.c owns the state. Flat block style in pure black and white; text
 * taken from the book is drawn with the reading font.
 *
 * 冻结：只在主循环或已加绘制锁的预渲染里调用。/ Frozen: call from the main loop or the locked preparation task only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epdiy.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 选词卡片 / Selection card ---- */

typedef enum {
    AJ_RM_C_VOCAB = 0,  ///< 加入生词本 / Add to the vocabulary book
    AJ_RM_C_MARK,       ///< 划线 / 删划线 / Highlight or remove it
    AJ_RM_C_NOTE,       ///< 批注 / Note
    AJ_RM_C_FIND,       ///< 全书搜索这个词 / Search the book for it
    AJ_RM_C_LESS,       ///< 少一字（词）/ One character (word) less
    AJ_RM_C_MORE,       ///< 多一字（词）/ One character (word) more
    AJ_RM_C_CLOSE,      ///< 关闭 / Close
    AJ_RM_C_COUNT,
} aj_rm_card_item_t;

typedef struct {
    const char* text;   ///< 选中的文字 / Selected text
    const char* phon;   ///< 音标，可空 / Phonetic, may be NULL
    const char* mean;   ///< 释义，可空 / Meaning, may be NULL
    const char* info;   ///< 一行状态（查词中、已加入…），可空 / One status line, may be NULL
    const char* note;   ///< 已有的批注，可空 / Existing note, may be NULL
    bool marked;        ///< 选区落在已有划线上 / The selection lies on an existing highlight
    bool word;          ///< 英文按词调整 / Adjust by English words
    bool top;           ///< 卡片放上半屏 / Place the card in the upper half
    bool in_vocab;      ///< 已在生词本里 / Already in the vocabulary book
} aj_rm_card_t;

EpdRect aj_rm_card_rect(bool top);
void aj_rm_draw_card(uint8_t* fb, const aj_rm_card_t* c);
/// 命中按钮返回 aj_rm_card_item_t；卡片内空白 -1，卡片外 -2。/ Button on hit; -1 blank inside the card; -2 outside.
int aj_rm_card_hit(int x, int y, bool top, EpdRect* rect);

/// 划线：基线下一道实心黑线。/ Highlight: a solid black rule under the baseline.
void aj_rm_underline(uint8_t* fb, EpdRect span, int baseline, int px);
/// 有批注的划线末尾的小方块。/ The small square ending a highlight that carries a note.
void aj_rm_note_mark(uint8_t* fb, EpdRect span, int baseline, int px);

/* ---- 屏幕键盘 / On-screen keyboard ---- */

typedef enum { AJ_RM_IN_FIND = 0, AJ_RM_IN_NOTE } aj_rm_input_mode_t;
/// aj_rm_input_apply 的结果。/ Results of aj_rm_input_apply.
#define AJ_RM_IN_EDIT 0
#define AJ_RM_IN_DONE 1
#define AJ_RM_IN_CANCEL 2
#define AJ_RM_IN_NONE 3

/// quote：批注时显示划线原文，可空。/ quote: the highlighted text when writing a note, may be NULL.
void aj_rm_draw_input(uint8_t* fb, aj_rm_input_mode_t mode, const char* quote, const char* text, size_t cap);
/// 命中键返回键号，否则 -1。/ Key id on hit, else -1.
int aj_rm_input_hit(int x, int y, aj_rm_input_mode_t mode, EpdRect* rect);
/// 按键改 buf（UTF-8，按字符退格）；返回 AJ_RM_IN_*。/ Apply a key to buf (UTF-8, backspace by character); returns AJ_RM_IN_*.
int aj_rm_input_apply(int id, aj_rm_input_mode_t mode, char* buf, size_t cap);
/// 输入框与键盘所在区（局部刷新用）。/ The field and keyboard area (for partial refresh).
EpdRect aj_rm_input_area(void);

/* ---- 搜索结果 / Search results ---- */

typedef struct {
    const char* query;
    int scanned, chapters, count, leaf, failed;
    bool running, truncated;
} aj_rm_find_t;
/// 一行：chap 章节名，ctx 上下文，pre/len 为命中在 ctx 里的字节区间。/ One row: chapter title, context, match bytes in ctx.
typedef void (*aj_rm_find_row_fn)(int index, char* chap, size_t chap_n, const char** ctx, int* pre, int* len, void* user);
#define AJ_RM_FIND_ROWS 9
void aj_rm_draw_find(uint8_t* fb, const aj_rm_find_t* f, aj_rm_find_row_fn row, void* user);
EpdRect aj_rm_find_row_rect(int row);
/// 状态与进度条所在区（扫描时只刷这一块和列表）。/ The status and progress area.
EpdRect aj_rm_find_status_rect(void);
/// 右上角“改词”按钮。/ The "edit query" button at the top right.
EpdRect aj_rm_find_edit_rect(void);

#ifdef __cplusplus
}
#endif
