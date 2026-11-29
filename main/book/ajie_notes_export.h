/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读笔记导出：把每本书的划线、批注、书签、生词按书导出成 Markdown。
 *   · 写到 TF 卡 <书摘目录>/<书名>.md（0 号用户是 /sdcard/.ajie/notes）；同名但不同的书加 -<哈希> 后缀，
 *     不覆盖用户自己放进去的文件。
 *   · 传书网页：/ajie?k=notes_md 一次给出每本书的 Markdown，网页按书下载或合并下载。
 *   · 可选推送（默认全关）：WebDAV（<WebDAV 备份目录>/notes/）与通用 Webhook（每本书 POST 一份 JSON）。
 * 数据来源：书摘 JSON（ajie_highlights）、书签文件（ajie_bookmarks）、生词本里出处写着《书名》的词。
 * 书名/作者优先用书摘文件里的书名；主循环调用时再用书库补作者。
 *
 * AJie reading-notes export: each book's highlights, notes, bookmarks and vocabulary as Markdown.
 *   · Written to the card as <notes folder>/<title>.md (/sdcard/.ajie/notes for user 0); a same-named but different
 *     book gets a -<hash> suffix, and a file the user put there is never overwritten.
 *   · Transfer page: /ajie?k=notes_md returns every book's Markdown at once; the page downloads per book or merged.
 *   · Optional push (all off by default): WebDAV (<WebDAV backup folder>/notes/) and a generic webhook (one JSON POST
 *     per book).
 * Sources: the highlights JSON (ajie_highlights), bookmark files (ajie_bookmarks) and vocabulary entries whose source
 * names 《title》. The title comes from the notes file; the main loop also fills in the author from the library.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

typedef struct {
    int books;        ///< 有笔记的书数 / Books with notes
    int highlights;
    int bookmarks;
    int words;
    int files;        ///< 写到卡上的文件数 / Files written to the card
    int pushed;       ///< 推送成功的份数 / Pushes that succeeded
    int push_failed;  ///< 推送失败的份数 / Pushes that failed
    char last_name[96];
} aj_notes_result_t;

/// 写 Markdown 到 TF 卡。use_library 为 true（只在主循环）时用书库补作者。无笔记返回 ESP_OK 且 books=0。
/// Write Markdown to the card. use_library (main loop only) fills authors from the library. No notes: ESP_OK, books=0.
esp_err_t ajie_notes_export_to_card(bool use_library, aj_notes_result_t* r);

/// 传书网页用：{"books":[{"name","title","hl","bm","words","md"}],"truncated":bool}，malloc 分配，调用方 free。
/// For the transfer page: see above; malloc'd, the caller frees. NULL when out of memory.
char* ajie_notes_md_json(void);

/// 按设置推送（WebDAV / Webhook）。会阻塞联网，只在工作任务里调用。 / Push per settings; blocking, worker tasks only.
esp_err_t ajie_notes_push(aj_notes_result_t* r);

/// 后台任务：导出到卡，push 为 true 时再按设置推送。同一时间只跑一个。
/// Background job: export to the card and, when push is true, push per settings. One at a time.
bool ajie_notes_job_start(bool push);
bool ajie_notes_job_busy(void);
/// 状态：0 空闲 1 进行中 2 完成 3 失败；msg 是一句话结果。 / State: 0 idle 1 running 2 done 3 failed; msg is a one-line result.
int ajie_notes_job_state(aj_notes_result_t* r, char* msg, size_t msg_cap);
