/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 微信读书笔记同步：用已登录的账号拉有笔记的书（/api/user/notebook，失败时退回书架），逐本取划线
 * （/web/book/bookmarklist）和我的想法（/web/review/list?listType=11&mine=1），排成 Markdown 存到
 * /sdcard/.ajie/weread-notes/<书名>.md。笔记没变的书跳过（按 notebook 的 sort 时间戳）。接口参考开源导出工具，
 * 只看接口；请求、Cookie、续期走 components/weread。阻塞调用，只能在后台任务里用。
 *
 * AJie WeRead notes sync: with the logged-in account, list books with notes (/api/user/notebook, falling back
 * to the shelf), fetch each book's highlights (/web/book/bookmarklist) and own thoughts (/web/review/list with
 * listType=11&mine=1), and write Markdown to /sdcard/.ajie/weread-notes/<title>.md. Books whose notes did not
 * change are skipped (by the notebook "sort" stamp). Endpoints follow open-source exporters (interfaces only);
 * requests, cookies and renewal go through components/weread. Blocking: background task only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#define AJ_WRNOTES_DIR "/sdcard/.ajie/weread-notes"
#define AJ_WRNOTES_MAX 200

typedef void (*aj_wrnotes_progress_t)(int done, int total, const char* title, void* user);

/// 同步全部笔记。written 回填新写的文件数。ESP_ERR_INVALID_STATE = 没登录或登录过期。
/// Sync all notes; written gets the number of files written. ESP_ERR_INVALID_STATE = not logged in or expired.
esp_err_t ajie_wrnotes_sync(volatile bool* cancel, aj_wrnotes_progress_t cb, void* user, int* written);

/// 列出本机笔记文件名（不含 .md，按名字排序），返回个数。names 每项 AJ_WRNOTES_NAME 字节。
/// List local note files (without .md, sorted by name); returns the count. Each name is AJ_WRNOTES_NAME bytes.
#define AJ_WRNOTES_NAME 112
int ajie_wrnotes_list(char (*names)[AJ_WRNOTES_NAME], int cap);
/// 读第 i 个笔记（按 ajie_wrnotes_list 的顺序），*text 由 malloc 分配。/ Read note i (list order); *text is malloc'd.
bool ajie_wrnotes_read(const char* name, char** text, size_t* len);
