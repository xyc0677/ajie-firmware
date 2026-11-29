/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 背单词引擎：TF 卡 /sdcard/words 里的 .tsv 词书（单词\t音标\t释义\t例句），每本一个进度文件
 * （/sdcard/words/.ajw/<名字>.prg，每词 8 字节，答一题就地写一条），全局每日统计（stats.bin），
 * 学习设置存 NVS（命名空间 "ajwords"）。间隔重复用 SM-2（P. A. Wozniak 1990，
 * https://super-memory.com/english/ol/sm2.htm），整数实现：认识 = q4，模糊 = q3，不认识 = q1；
 * q<4 的词当场再出，直到点“认识”。词书索引与进度放 PSRAM。只在主循环任务里调用。
 *
 * AJie words engine: TSV word books in /sdcard/words (word\tphonetic\tmeaning\texample), one progress
 * file per book (/sdcard/words/.ajw/<name>.prg, 8 bytes per word, written in place per answer), global
 * daily stats (stats.bin) and study settings in NVS (namespace "ajwords"). Scheduling is SM-2
 * (P. A. Wozniak 1990) in integers: Know = q4, Unsure = q3, Forgot = q1; cards graded below q4 come back
 * in the same session until Know. The book index and progress live in PSRAM. Main-loop task only.
 *
 * 日语词书（"# lang: ja"，或音标列是假名）：音标列写“假名 罗马字”，不做 IPA 转换；拼写测验改成按读音输入假名，
 * 比较时片假名当平假名、忽略 ～ 和括号。
 * Japanese books ("# lang: ja", or a kana phonetic column): the phonetic column is "kana romaji" and skips
 * the IPA fold; the spelling quiz types the reading in kana, comparing katakana as hiragana and ignoring ～
 * and brackets.
 *
 * 冻结：进度按词哈希校验，词书改了顺序或增删词，对不上的词按新词处理，不报错。
 * Frozen: Progress is checked against a per-word hash; when a book is edited, mismatched words are new.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef AJW_DIR
#define AJW_DIR "/sdcard/words"
#endif
/// 传书网页把词书当图书传到这里，文件名以 .words.txt 结尾；进背单词时搬进 AJW_DIR。
/// The transfer page uploads word books here as "*.words.txt"; entering the app moves them into AJW_DIR.
#ifndef AJW_UPLOAD_DIR
#define AJW_UPLOAD_DIR "/sdcard/books"
#endif
#define AJW_MAX_WORDS 20000
#define AJW_MAX_BOOKS 24
#define AJW_NAME_MAX 64

typedef struct {
    char word[64];
    char phon[96];   ///< 已转成 ASCII 近似；日语为“假名 罗马字”原样 / Folded to ASCII; Japanese "kana romaji" as is
    char mean[720];  ///< 释义，\n 分行 / Meaning, '\n' separated
    char note[360];  ///< 例句或备注 / Example or note
} ajw_card_t;

typedef struct {
    char file[AJW_NAME_MAX];   ///< 文件名（不含目录）/ File name without directory
    char title[AJW_NAME_MAX];  ///< "# title:" 或文件名主干 / "# title:" or the file stem
    int total;                 ///< 进度文件里的总词数，没开过为 -1 / Word count from progress, -1 if never opened
    int seen;                  ///< 学过的词数 / Words studied
} ajw_book_info_t;

typedef enum { AJW_FORGOT = 0, AJW_UNSURE = 1, AJW_KNOW = 2 } ajw_grade_t;

typedef struct {
    int new_today;   ///< 今天新学 / New words today
    int rev_today;   ///< 今天复习 / Reviews today
    int streak;      ///< 连续天数 / Day streak
    int best;        ///< 最长连续 / Best streak
    int days;        ///< 累计学习天数 / Total study days
    bool clock_ok;   ///< 已对时 / Clock is set
} ajw_stats_t;

/* ---- 设置（NVS）/ Settings (NVS) ---- */
int ajw_new_per_day(void);
int ajw_rev_per_day(void);
void ajw_set_new_per_day(int n);
void ajw_set_rev_per_day(int n);
const char* ajw_current_file(void);
void ajw_set_current_file(const char* file);

/* ---- 日期与统计 / Date and stats ---- */
/// 今天的天序号（1970-01-01 = 0）；没对时用最后一次学习那天。/ Today's day number; falls back to the last study day.
int ajw_today(void);
void ajw_stats_get(ajw_stats_t* out);

/* ---- 词书 / Books ---- */
/// 把 AJW_UPLOAD_DIR 里的 *.words.txt 搬成 AJW_DIR 下的 .tsv，返回搬了几本。/ Move uploaded "*.words.txt" in; returns the count.
int ajw_import_uploads(void);
/// 列出 AJW_DIR 里的 .tsv/.txt 词书（按文件名排序）。/ List word books in AJW_DIR, sorted by name.
int ajw_list_books(ajw_book_info_t* out, int max);
/// 打开词书：扫一遍建索引并读进度（大词书约一秒）。/ Open a book: index it and load progress (about a second for big books).
bool ajw_open(const char* file);
void ajw_close(void);
bool ajw_is_open(void);
const char* ajw_title(void);
const char* ajw_file(void);
int ajw_count(void);
/// 当前词书是日语（"# lang: ja" 或第一张卡的音标是假名）。/ The open book is Japanese.
bool ajw_is_japanese(void);
int ajw_seen_count(void);
/// 间隔已到 21 天的“熟词”数。/ Mature words (interval of 21 days or more).
int ajw_mature_count(void);
int ajw_due_count(void);
int ajw_new_left(void);
bool ajw_read(int idx, ajw_card_t* out);
/// 清空本书进度。/ Reset this book's progress.
bool ajw_reset_progress(void);

/* ---- 学习 / Study ---- */
/// 组今天的队列：先到期复习（受复习上限），再新词（受新词数；extra 再加一组）。返回张数。
/// Build today's queue: due reviews (review cap) then new words (daily new count; extra adds a batch). Returns its size.
int ajw_session_start(bool extra);
/// 不组队列，只算今天还能学几张（同 ajw_session_start(false) 的张数）。/ Today's remaining cards without building the queue.
int ajw_plan_count(void);
/// 当前卡片的词序号，学完为 -1。/ Current card's word index, -1 when done.
int ajw_session_current(void);
bool ajw_session_current_is_new(void);
/// 还剩几张（含要再出的）。/ Cards left, repeats included.
int ajw_session_left(void);
int ajw_session_done(void);
void ajw_session_answer(ajw_grade_t g);

/* ---- 拼写 / Spelling ---- */
/// 随机挑一个学过的词，没有返回 -1。/ A random studied word, -1 when none.
int ajw_pick_learned(void);
/// 拼错：让它今天到期。/ Misspelled: make it due today.
void ajw_mark_due(int idx);

/* ---- 解析（可在主机上测）/ Parsing (host-testable) ---- */
/// 解析一行 TSV 到 card（就地改写 line）。注释或空行返回 false。/ Parse one TSV line in place; false for comments and blanks.
bool ajw_parse_line(char* line, ajw_card_t* out);
/// IPA 转 ASCII 近似（内置字体没有 IPA 字形）。/ Fold IPA to ASCII (the built-in font has no IPA glyphs).
void ajw_fold_ipa(const char* in, char* out, size_t n);
/// 比较拼写：忽略大小写和首尾空格。/ Compare spelling ignoring case and surrounding spaces.
bool ajw_spell_equal(const char* typed, const char* word);

/* ---- 日语（可在主机上测）/ Japanese (host-testable) ---- */
/// 字符串里有平假名或片假名。/ The string contains hiragana or katakana.
bool ajw_has_kana(const char* s);
/// 只由假名、长音和 ～ 等符号组成（没有汉字）。/ Only kana, the long-vowel mark and marks such as ～ (no kanji).
bool ajw_all_kana(const char* s);
/// 卡片的读音：音标列空格前的假名，没有就用单词本身。/ The card's reading: the kana before the space, else the word.
void ajw_reading(const ajw_card_t* c, char* out, size_t n);
/// 音标列空格后的罗马字（可能为空）。/ The romaji after the space (may be empty).
const char* ajw_romaji(const ajw_card_t* c);
/// 比较假名读音：片假名当平假名，忽略空格、～〜、括号和句点。/ Compare kana readings, katakana as hiragana.
bool ajw_kana_equal(const char* typed, const char* reading);
/// 读音里要输入的假名个数。/ Number of kana to type for the reading.
int ajw_kana_count(const char* reading);
/// 提示：保留输入里对的前缀再补一个假名（用读音原来的平/片假名），写进 out。/ Hint: keep the correct prefix plus one kana.
void ajw_kana_hint(const char* typed, const char* reading, char* out, size_t n);

#ifdef __cplusplus
}
#endif

/// AJie 多用户：换用户后丢掉缓存（设置、统计、打开的词书）。/ AJie users: drop caches after a user switch.
void ajw_user_changed(void);
