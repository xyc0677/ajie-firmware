/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 划线与书摘、生词本、本地查词。
 *
 * 书摘：每本书一份 JSON /sdcard/.ajie/notes/<路径哈希>.json（哈希与书签同为 FNV-1a），传书网页直接拼起来导出：
 *   {"v":1,"path":"…","title":"…","size":书文件字节,"items":[
 *     {"ch":章,"off":章内字节偏移,"len":字节数,"pct":全书百分比,"t":unix 秒,"chap":"章节名","text":"划线原文","note":"批注"}]}
 * 一次只装载当前这本（最多 AJ_HL_MAX 条，放 PSRAM）；书文件大小变了，旧条目照样列出和导出，但不再画下划线（偏移已失效）。
 * 生词本：往背单词的词书 /sdcard/words/生词本.tsv 追加一行“单词\t音标\t释义\t例句”（背单词的公开格式，不碰它的内部）。
 * 查词：顺序扫 /sdcard/words 下背单词已下载的 ECDICT 词书（跳过日语词书和生词本），先原词后常见词形还原。
 *
 * AJie highlights and notes, the vocabulary book and local dictionary lookup.
 * Notes: one JSON file per book, /sdcard/.ajie/notes/<path hash>.json (FNV-1a like bookmarks), concatenated as is by
 * the transfer page export (format above). Only the current book is loaded (at most AJ_HL_MAX entries, in PSRAM);
 * when the book file size changes the old entries are still listed and exported but no longer underlined.
 * Vocabulary: append "word\tphonetic\tmeaning\texample" to the words app's book /sdcard/words/生词本.tsv (its public
 * format; its internals are untouched). Lookup: scan the ECDICT word books the words app downloaded into
 * /sdcard/words (skipping Japanese books and the vocabulary book), the word first and then common inflections.
 *
 * 冻结：只在主循环里调用（导出 JSON 例外：传书页 HTTP 任务调用，此时阅读器已退出）；不画屏。
 * Frozen: main loop only (except the export, called by the transfer HTTP task while the reader is closed); never draws.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifndef AJ_HL_DIR
/// 当前用户的书摘目录（0 号用户为 /sdcard/.ajie/notes）；主机测试可预先定义成固定字符串。
/// The current user's notes folder (/sdcard/.ajie/notes for user 0); host tests may predefine a fixed string.
#define AJ_HL_DIR ajie_hl_dir()
#endif
const char* ajie_hl_dir(void);
#define AJ_HL_MAX 256
#define AJ_HL_TEXT 480
#define AJ_HL_NOTE 240
#define AJ_HL_CHAP 96

typedef struct {
    uint16_t ch;                ///< 章节索引 / Chapter index
    uint8_t pct;                ///< 全书百分比 / Whole-book percent
    uint8_t flags;              ///< 保留 / Reserved
    uint32_t off, len;          ///< 章内 UTF-8 字节区间 / In-chapter UTF-8 byte range
    uint32_t t;                 ///< 添加时间（unix 秒，未对时为 0）/ Added (unix seconds, 0 when the clock is unset)
    char chap[AJ_HL_CHAP];    ///< 章节名 / Chapter title
    char text[AJ_HL_TEXT];    ///< 划线原文（过长截断）/ Highlighted text (truncated when long)
    char note[AJ_HL_NOTE];    ///< 批注，可空 / Note, may be empty
} aj_hl_t;

/// 装载这本书的书摘（先卸载上一本）。/ Load this book's notes (unloading the previous one).
bool ajie_hl_load(const char* path, uint32_t file_size, const char* title);
void ajie_hl_unload(void);
int ajie_hl_count(void);
const aj_hl_t* ajie_hl_at(int index);
/// 偏移仍然有效（书文件没变）。/ Offsets are still valid (the book file is unchanged).
bool ajie_hl_offsets_valid(void);
/// 第一条与 chapter 章 [lo,hi) 有重叠的书摘下标，没有 -1。/ First note overlapping [lo,hi) in chapter, or -1.
int ajie_hl_find(uint16_t chapter, uint32_t lo, uint32_t hi);
/// 加一条（按章节、偏移排序），out_index 可空。满了 ESP_ERR_NO_MEM；写卡失败 ESP_ERR_INVALID_STATE（留在内存）。
/// Add one (sorted by chapter and offset); out_index may be NULL. ESP_ERR_NO_MEM when full; ESP_ERR_INVALID_STATE
/// when the card write fails (kept in RAM).
esp_err_t ajie_hl_add(const aj_hl_t* note, int* out_index);
esp_err_t ajie_hl_set_note(int index, const char* note);
esp_err_t ajie_hl_remove(int index);
/// 读任意一本的书摘文件到调用方数组（不影响当前装载的那本）；返回条数，失败 -1。path/title 可空。
/// Read any book's notes file into caller storage (the loaded book is untouched); the count, or -1; path/title may be NULL.
int ajie_hl_read_file(const char* file, aj_hl_t* items, int max, char* path, size_t path_cap, char* title, size_t title_cap,
                      uint32_t* size);
/// 传书网页用：{"books":[每本的 JSON,…]}，malloc 分配，调用方 free；没有书摘也返回空数组。
/// For the transfer page: {"books":[each book's JSON,...]}, malloc'd, the caller frees; an empty array when none.
char* ajie_hl_export_json(void);

/* ---- 生词本与查词 / Vocabulary and lookup ---- */

#define AJ_VOCAB_FILE "生词本.tsv"
/// 追加一个生词；已经在生词本里返回 ESP_ERR_INVALID_STATE（不重复写）。/ Append a word; ESP_ERR_INVALID_STATE when already there.
esp_err_t ajie_vocab_add(const char* word, const char* phon, const char* mean, const char* note);
/// 这个词是否已经在生词本里。/ Whether the word is already in the vocabulary book.
bool ajie_vocab_has(const char* word);
/// 查本地词书；找到返回 true 并写出音标和释义（释义里多条用“；”连接）。has_dict 说明卡上有没有可查的词书。
/// Look the word up in local word books; true with the phonetic and meaning (senses joined by "；") when found.
/// has_dict tells whether any lookup book exists on the card.
bool ajie_dict_lookup(const char* word, char* phon, size_t phon_n, char* mean, size_t mean_n, bool* has_dict);

/* ---- 小工具（可在主机上测）/ Helpers (host-testable) ---- */

/// 生成英文单词的候选原形（原词在前，小写），返回个数。/ Candidate base forms of an English word (word first, lower case).
int ajie_word_forms(const char* word, char out[][64], int max);
/// 写一个 JSON 字符串（带引号与转义）到 out，返回写入字节数（不含 0），放不下截断在字符边界。
/// Write a quoted, escaped JSON string into out; returns the bytes written (without NUL), truncating on a char boundary.
size_t ajie_json_quote(char* out, size_t cap, const char* s);
