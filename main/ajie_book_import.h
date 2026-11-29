/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 传书后处理，见 ajie_book_import.c。/ Post-upload helpers, see ajie_book_import.c.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/// ZIP 压缩包导入：把 zip_path 里的图书逐个解到 dest_dir（只取支持的格式、只用文件名、重名自动加 -2；有条目数、总量和
/// 单条 4 MiB 的上限）。返回导入本数，打不开返回负数；report 写一句人话。
/// ZIP import: extract each supported book into dest_dir (supported formats only, base name only, duplicates get -2; caps on
/// entry count, total size and 4 MiB per entry). Returns the number imported, or negative when it cannot be opened.
int ajie_book_import_zip(const char* zip_path, const char* dest_dir, char* report, size_t report_cap, void* ctx);

/// 设置里开了“按书名改名”时，把刚传完的书改成“书名 - 作者.扩展名”；改了返回 true，new_name 是新文件名。
/// When "rename by title" is on, rename the just-uploaded book to "Title - Author.ext"; true if renamed.
bool ajie_book_post_upload(const char* path, char* new_name, size_t cap, void* ctx);
