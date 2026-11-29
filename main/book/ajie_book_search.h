/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 全书搜索：逐章载入正文（与阅读同一份文本，偏移可直接跳转）、找到就记“章节 + 章内偏移 + 上下文”，
 * 不让全书常驻内存；每次 step 只扫一章，调用方在主循环里一轮一章推进，显示进度、可随时取消。
 * 英文字母不分大小写，其它字符逐字节比对；结果最多 AJ_FIND_MAX 条，放 PSRAM。
 *
 * AJie full-book search: load the text chapter by chapter (the same text as reading, so offsets jump directly) and
 * record "chapter + in-chapter offset + context" per hit, never keeping the whole book in memory; each step scans
 * one chapter, so the caller advances one chapter per main-loop tick, shows progress and can cancel at any time.
 * ASCII letters ignore case, everything else compares bytes; at most AJ_FIND_MAX hits, in PSRAM.
 *
 * 冻结：只在主循环里调用；书源要已打开（book_open）。/ Frozen: main loop only; the book source must be open.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AJ_FIND_MAX 300
#define AJ_FIND_QUERY 64
#define AJ_FIND_CTX 160

typedef struct {
    uint16_t ch;              ///< 章节 / Chapter
    uint16_t len;             ///< 命中字节数 / Match bytes
    uint32_t off;             ///< 章内偏移 / In-chapter offset
    uint16_t pre;             ///< ctx 里命中开始的字节位置 / Byte index of the match inside ctx
    char ctx[AJ_FIND_CTX];    ///< 命中前后的一段（空白并成一个空格）/ Text around the match (blanks collapsed)
} aj_find_hit_t;

/// 开始一次搜索（替换上一次）。空词或内存不足返回 false。/ Start a search (replacing the last one); false for an empty query or no memory.
bool ajie_find_begin(const char* query);
/// 扫下一章；返回 true 表示还没扫完。/ Scan the next chapter; true while chapters remain.
bool ajie_find_step(void);
bool ajie_find_running(void);
void ajie_find_cancel(void);
/// 释放结果。/ Free the results.
void ajie_find_free(void);
const char* ajie_find_query(void);
int ajie_find_scanned(void);     ///< 已扫章数 / Chapters scanned
int ajie_find_chapters(void);    ///< 总章数 / Total chapters
int ajie_find_count(void);
bool ajie_find_truncated(void);  ///< 结果太多，后面的没记 / Too many hits, the rest were not kept
int ajie_find_failed(void);      ///< 读不出来的章数 / Chapters that failed to load
const aj_find_hit_t* ajie_find_at(int i);

/// 在 text 里从 from 起找 query（ASCII 不分大小写），没有返回 SIZE_MAX。/ Find query in text from `from` (ASCII case-insensitive).
size_t ajie_find_in(const char* text, size_t len, size_t from, const char* query, size_t qlen);
/// 取 [off,off+len) 前后的上下文到 hit（空白折叠、按字符边界）。/ Fill hit's context around [off,off+len).
void ajie_find_context(const char* text, size_t text_len, size_t off, size_t len, aj_find_hit_t* hit);
