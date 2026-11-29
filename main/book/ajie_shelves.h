/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 多书架：书的分类。两种来源——书库根目录（/sdcard/books、/flash/books）下的子目录自动成为分类；
 * 再加手动标签（书架长按“设置分类”）。手动标签优先于文件夹。分类可以在传书网页里起中文显示名、新建、删除。
 * 数据存 /sdcard/.ajie/shelves.json：{"cats":[{"id","name"}],"tags":{"书路径":"分类 id"},"last":"当前筛选"}。
 * 思路参考 KOReader 的 collections（readcollection.lua：一份文件存全部集合，条目只存路径，丢失的文件读时剔除），
 * 代码为自写。
 *
 * AJie multiple shelves: book categories. Subfolders of the library roots (/sdcard/books, /flash/books)
 * become categories automatically, plus manual tags (shelf long-press "Set category"); a manual tag wins
 * over the folder. Categories can get Chinese display names, be created or deleted on the transfer page.
 * Stored in /sdcard/.ajie/shelves.json. Modeled on KOReader collections (readcollection.lua: one file
 * holds every collection, entries keep only paths, missing files are dropped on read); written here.
 *
 * 主循环和 HTTP 任务都会调用，内部加锁。/ Called from the main loop and the HTTP task; locked internally.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "ajie_library.h"
#include "esp_err.h"

#define AJ_SHELF_MAX 32
#define AJ_SHELF_ID_MAX 48
#define AJ_SHELF_NAME_MAX 40

/// 筛选：全部 / 未分类，其余 >= 0 是分类下标。/ Filter: all / uncategorized; >= 0 is a category index.
#define AJ_SHELF_ALL (-2)
#define AJ_SHELF_NONE (-1)

/// 按当前书库重算文件夹分类（扫描后调用）。/ Recompute folder categories from the library (after a scan).
void ajie_shelves_refresh(void);
int ajie_shelves_count(void);
/// 分类 id（文件夹名或手动新建的英文名）与显示名。/ Category id (folder or created name) and display name.
bool ajie_shelves_id(int i, char* out, size_t cap);
bool ajie_shelves_name(int i, char* out, size_t cap);
/// 是不是来自文件夹。/ Whether it comes from a folder.
bool ajie_shelves_is_folder(int i);
/// 书所属分类下标，-1 未分类。/ Category index of a book, -1 when uncategorized.
int ajie_shelves_of(const aj_book_t* b);
/// 书是否有手动标签。/ Whether the book has a manual tag.
bool ajie_shelves_has_tag(const aj_book_t* b);
/// 手动设置分类；cat < 0 清除手动标签。/ Set a manual category; cat < 0 clears the manual tag.
esp_err_t ajie_shelves_set(const aj_book_t* b, int cat);
/// 新建分类（英文名，[A-Za-z0-9 _-]），已存在返回原下标；失败 -1。/ Create a category; returns its index or -1.
int ajie_shelves_add(const char* id);
/// 把分类 vi 往前（dir < 0）或往后挪一位，顺序记到 shelves.json 的 "order"。/ Move category vi one place up (dir < 0) or down; the order is kept in "order" of shelves.json.
esp_err_t ajie_shelves_move(int vi, int dir);
/// 改显示名（空串 = 回到 id / 文件夹名）；文件夹分类也能改名。/ Set the display name (empty = back to the id / folder name); folder categories can be renamed too.
esp_err_t ajie_shelves_rename(int vi, const char* name);
/// 删除手动分类（连同它的标签）；文件夹分类返回 ESP_ERR_NOT_SUPPORTED。/ Delete a manual category with its tags; folder categories return ESP_ERR_NOT_SUPPORTED.
esp_err_t ajie_shelves_remove(int vi);
/// 批量把书库序号 lib_idx[0..n) 的书放进分类 vi（vi < 0 清除手动标签），只写一次文件。/ Put the books lib_idx[0..n) into category vi (vi < 0 clears the manual tags); one file write.
esp_err_t ajie_shelves_set_many(const int* lib_idx, int n, int vi);
/// 记住的筛选（AJ_SHELF_ALL / AJ_SHELF_NONE / 下标）。/ Remembered filter.
int ajie_shelves_filter(void);
void ajie_shelves_set_filter(int f);
/// 书是否通过筛选。/ Whether a book passes the filter.
bool ajie_shelves_match(const aj_book_t* b, int filter);

/// 扩展数据 "shelves"：{"cats":[{"id","name","folder","books"}]}；写入同形状（只认 cats 的 id/name，缺的手动分类删除）。
/// Extension data "shelves": {"cats":[{"id","name","folder","books"}]}; set takes the same shape (id/name only;
/// manual categories left out are deleted together with their tags).
char* ajie_shelves_json(void);
esp_err_t ajie_shelves_set_json(const char* json);
