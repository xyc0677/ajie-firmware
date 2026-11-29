/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读笔记的 Markdown 输出（纯函数，不碰文件和硬件，主机上可测）：把一本书的划线、批注、书签和生词拼成一份
 * Markdown（带 YAML 头，Obsidian 能直接识别），通过回调一块一块吐出去，由调用方决定写文件还是进内存。
 *
 * AJie reading-notes Markdown output (pure functions: no files, no hardware; host-testable). One book's highlights,
 * notes, bookmarks and vocabulary become one Markdown document with a YAML header that Obsidian reads directly, handed
 * out in chunks through a callback so the caller decides between a file and memory.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ajie_bookmarks.h"
#include "ajie_highlights.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char word[48];
    char phon[48];
    char mean[160];
    char src[120];  ///< 出处（《书名》第N章第N页）/ Source ("《title》 chapter N page N")
} aj_notes_word_t;

typedef struct {
    const char* title;   ///< 书名（空则用文件名）/ Book title (file name when empty)
    const char* author;  ///< 作者，可空 / Author, may be NULL
    const char* path;    ///< 书路径，写进 YAML 头用来区分同名书 / Book path, written into the header to tell same-named books apart
    const aj_hl_t* hl;
    int n_hl;
    const aj_bookmark_t* bm;
    int n_bm;
    const aj_notes_word_t* words;
    int n_words;
    int tz_min;          ///< 时区偏移（分钟）/ Time zone offset in minutes
    uint32_t exported;   ///< 导出时间（unix 秒，0 = 不写）/ Export time (unix seconds, 0 = omit)
} aj_notes_book_t;

typedef void (*aj_notes_sink_t)(void* user, const char* s, size_t n);

/// 渲染一本书的 Markdown。 / Render one book's Markdown.
void ajie_notes_md_render(const aj_notes_book_t* b, aj_notes_sink_t sink, void* user);

/// Markdown 转义：\ ` * _ [ ] < > | ~ 前加反斜杠，行首的 # - + 也转义；换行变成 nl（NULL = 空格）。
/// 写进 out（0 结尾），放不下停在字符边界，返回写入字节数。
/// Markdown escaping: backslash before \ ` * _ [ ] < > | ~, line-start # - + too; a newline becomes nl (NULL = a space).
/// Written into out (NUL-terminated), cut on a character boundary when full; returns the bytes written.
size_t ajie_md_escape(char* out, size_t cap, const char* s, const char* nl);

/// 书名变成安全的文件名（不含扩展名）：非法字符换成下划线，去掉首尾空格与点，按 UTF-8 字符边界截到 max_bytes，
/// 空了给 "notes"。返回写入字节数。 / A title as a safe file name (no extension): illegal characters become
/// underscores, leading/trailing spaces and dots go, cut to max_bytes on a UTF-8 boundary, "notes" when empty.
size_t ajie_notes_sanitize_name(const char* title, char* out, size_t cap, size_t max_bytes);

/// unix 秒按时区格式化成 "YYYY-MM-DD" 或 "YYYY-MM-DD HH:MM"；t 为 0 写空串。 / Format unix seconds in a zone; "" for 0.
void ajie_notes_fmt_time(uint32_t t, int tz_min, bool with_clock, char* out, size_t cap);

#ifdef __cplusplus
}
#endif
