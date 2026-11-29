/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 双语对照（生词释义）：把 /sdcard/words 下背单词的 ECDICT 派生词书里六级、考研、雅思、托福、GRE
 * 这些“难词”连同第一条中文释义装进 PSRAM 哈希表（同时出现在四级/高考/中考词书里的算简单词不收），
 * 排版时给英文段落列出本段的难词释义（book_layout 的释义回调）。
 * AJie bilingual glosses: loads the "hard" words of the ECDICT-derived word books in /sdcard/words (CET-6, kaoyan,
 * IELTS, TOEFL, GRE) with their first Chinese sense into a PSRAM hash table (words also in the CET-4/gaokao/zhongkao
 * books count as easy and are skipped), and lists a paragraph's hard words for book_layout's gloss callback.
 *
 * 冻结：装载/释放只在主任务、持阅读器绘制锁时做；查询只读，可在预渲染线程里调用。
 * Frozen: load/free on the main task under the reader draw lock only; lookups are read-only and safe in the
 * preparation task.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

/// 装载词书（已装过直接返回）；返回收进来的难词数，0 表示卡上没有可用词书。
/// Load the word books (no-op when loaded); returns the hard words kept, 0 when the card has none.
int ajie_gloss_load(void);
void ajie_gloss_free(void);
bool ajie_gloss_ready(void);
/// 查一个英文词（含常见词形还原），是难词就写出短释义。/ Look up one English word (with common inflections); writes a
/// short meaning when it is a hard word.
bool ajie_gloss_word(const char* word, char* mean, size_t cap);
/// book_layout_gloss_fn：本段 [lo,hi) 的难词释义一行，"word 释义 · word 释义"，最多 6 个。
/// book_layout_gloss_fn: one line of this paragraph's hard words, "word meaning · word meaning", at most 6.
size_t ajie_gloss_paragraph(const char* text, size_t lo, size_t hi, char* out, size_t cap, void* user);
/// 从 TSV 的释义列取第一条短义（去词性，至多 max 字节，按字符边界）。主机可测。
/// Take the first short sense from a TSV meaning column (part of speech dropped, at most max bytes). Host-testable.
void ajie_gloss_short(const char* meaning, char* out, size_t max);
