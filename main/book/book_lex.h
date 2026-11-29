/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 中日文取词：长按选词时找“最长的已知词”，并顺带取出读音和释义。数据来自 TF 卡上已有的两份词库：
 *   - 成语库 /sdcard/games/idioms.bin（成语接龙用，四字成语，带拼音和释义）；
 *   - 日语词书（/sdcard/words 里首部写了 "lang: ja" 的 TSV，第一列是汉字写法，如 JLPT N5-N1 词书）。
 * 没有命中时，日文按“字种连续段”取：片假名整段、汉字整段、平假名整段（不带助词的猜测）。
 * 中文没有通用词库时仍按调用方的默认（两字）处理，只有成语能整词选中。
 *
 * AJie CJK word picking: on a long press, find the longest known word covering the pressed character and fetch
 * its reading and meaning. Data comes from two books already on the card: the idiom file /sdcard/games/idioms.bin
 * (four-character idioms with pinyin and an explanation) and Japanese word books (TSV in /sdcard/words whose header
 * says "lang: ja"; the first column is the kanji spelling, e.g. the JLPT N5-N1 books). Without a hit, Japanese falls
 * back to script runs (a katakana run, a kanji run, a hiragana run). Chinese has no general lexicon, so only idioms
 * are picked as whole words; the caller keeps its default (two characters) otherwise.
 *
 * 只在主循环任务里调用（读卡会花几十到几百毫秒）。/ Main-loop task only (card reads take tens to hundreds of ms).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/// ctx[0..len) 里偏移 at 处的字符被按下：找覆盖它的最长已知词（起点最多往前 3 个字符），返回 true 并写出
/// [*lo,*hi) 与读音、释义（可为 NULL）。/ Find the longest known word covering the character at `at`
/// (the start may be up to 3 characters before); true with [*lo,*hi) and the reading and meaning (may be NULL).
bool book_lex_find(const char* ctx, size_t len, size_t at, size_t* lo, size_t* hi, char* phon, size_t phon_n,
                   char* mean, size_t mean_n);

/// 整词精确查：成语或日语词书的汉字写法完全一致。/ Exact lookup: an idiom, or a Japanese book's spelling.
/// ja_ok：上下文是日文才去扫日语词书（中文不扫，省几百毫秒）。/ ja_ok: scan the Japanese books only for Japanese context (skipped for Chinese).
bool book_lex_lookup(const char* word, bool ja_ok, char* phon, size_t phon_n, char* mean, size_t mean_n);

/// 日文字种连续段（片假名/汉字/平假名各自成段）。ctx 里没有假名返回 false（按中文处理）。
/// Japanese script run (katakana, kanji and hiragana each form a run); false when ctx has no kana (treat as Chinese).
bool book_lex_script_run(const char* ctx, size_t len, size_t at, size_t* lo, size_t* hi);

/// ctx 里是否有日文假名。/ Whether ctx contains Japanese kana.
bool book_lex_has_kana(const char* ctx, size_t len);

#ifdef __cplusplus
}
#endif
