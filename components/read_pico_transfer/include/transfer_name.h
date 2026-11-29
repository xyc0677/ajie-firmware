/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 书名整理：把任意来源（网页、Calibre、OPDS、压缩包）给的文件名整理成设备能存的名字，不拒绝、不报错。
 * 纯 C，不依赖 ESP-IDF（除 unique 用 POSIX stat），主机可测。
 *
 * Book file-name tidy-up: turn any incoming name (web, Calibre, OPDS, archive) into one the device can store, without
 * rejecting it. Plain C with no ESP-IDF dependency (unique uses POSIX stat), host-testable.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/// 整理后的名字最多这么多字节（含扩展名，不含 NUL）。/ Maximum bytes of a tidied name (extension included, NUL excluded).
#define TRANSFER_NAME_MAX 110

/// 整理 in -> out。非法 ASCII 字符（/ \ : * ? " < > |、控制字符）换成 "_"，连续的点合并成一个，去掉首尾空格和首部的点，
/// 丢弃坏 UTF-8；过长时先去掉站点标记（如 "(z-library.sk, 1lib.sk)"），再按 UTF-8 字符边界截断并保留扩展名（含 .fb2.zip）。
/// 没有扩展名时 *has_ext 为 false，名字只做整理。返回 out 是否被改动（与 in 不同）。cap 至少 TRANSFER_NAME_MAX+1。
/// Tidy in -> out. Illegal ASCII (/ \ : * ? " < > | and controls) become "_", dot runs collapse to one, leading dots and edge
/// spaces go, bad UTF-8 is dropped; when too long, site tags such as "(z-library.sk, 1lib.sk)" are removed first, then the
/// base is cut at a UTF-8 boundary keeping the extension (.fb2.zip included). Returns whether out differs from in.
bool transfer_name_sanitize(const char *in, char *out, size_t cap);

/// 图书支持的扩展名（不含 .zip）；.fb2.zip 单独判断。/ Supported book extensions (.zip excluded); .fb2.zip judged separately.
bool transfer_name_book_ext_ok(const char *name);
/// 名字以 .zip 结尾但不是 .fb2.zip（多本书的压缩包）。/ Name ends in .zip but is not .fb2.zip (a multi-book archive).
bool transfer_name_is_book_zip(const char *name);

/// 在 dir 里为 name 找一个还没被占用的名字：先试 name，被占用则在扩展名前加 -2、-3…（保持总长 ≤ TRANSFER_NAME_MAX）。
/// 名字比较不区分大小写（FAT）。成功返回 true。/ Find a free name in dir: try name, then add -2, -3... before the extension
/// (total length <= TRANSFER_NAME_MAX). Comparison ignores case (FAT). Returns true on success.
bool transfer_name_unique(const char *dir, const char *name, char *out, size_t cap);
