/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 书库主机测试用的桩：指定书架目录（NVS 偏好）在测试里恒为空。
 * Stub for the library host test: the custom shelf folder (an NVS pref) is always empty here.
 */
const char* ajie_prefs_shelf_dir(void) { return ""; }
#include <stdbool.h>
// 图片文件夹判断：测试里没有图片文件夹。/ Picture-folder check: the test has no picture folders.
bool book_comic_dir_has_images(const char* dir) { (void)dir; return false; }
// 生成封面：测试里关掉，书库行为与以前一致。/ Generated covers are off in the test, so the library behaves as before.
bool ajie_prefs_gen_cover(void) { return false; }
bool ajie_cover_generate(const char* title, const char* author, unsigned char* out) { (void)title; (void)author; (void)out; return false; }
