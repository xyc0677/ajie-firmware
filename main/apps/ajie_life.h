/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 生活工具共用：TF 卡 /sdcard/.ajie 下的小数据文件、NVS 小块、照片解码与铺满/留白贴图、方块数字键盘、
 * 传书网页 /ajie?k= 扩展数据分发、相框屏保与习惯首页组件的入口。
 *
 * Shared by AJie's life tools: small data files under /sdcard/.ajie, small NVS blobs, photo decoding with
 * fill/fit blits, a Blocks number pad, dispatch of the transfer page's /ajie?k= extension data, and the
 * entry points for the photo-frame screensaver and the habits home widget.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epdiy.h"
#include "esp_err.h"

#ifndef AJ_LIFE_DIR
#define AJ_LIFE_DIR "/sdcard/.ajie"
#endif
#ifndef AJ_SD_ROOT
#define AJ_SD_ROOT "/sdcard"
#endif

/* ---- 存储 / Storage ---- */

/// TF 卡是否已挂载。/ Whether the TF card is mounted.
bool aj_life_card(void);
/// 读 AJ_LIFE_DIR/name 到 PSRAM（0 结尾，调用方 free），没有返回 NULL。/ Read a data file into PSRAM (NUL-terminated).
char* aj_life_read(const char* name, size_t* len);
/// 先写 .tmp 再改名，目录不在就建。/ Write via .tmp and rename, creating the folder.
bool aj_life_write(const char* name, const char* data, size_t len);
/// NVS 命名空间 "ajlife" 里的小块。/ Small blobs in NVS namespace "ajlife".
bool aj_life_nvs_get(const char* key, void* buf, size_t* len);
bool aj_life_nvs_set(const char* key, const void* buf, size_t len);
/// 今天的日序号（ajie_days_from_civil），未对时返回 false。/ Today's day number; false when the clock is unset.
bool aj_life_today(int* day);

/* ---- 照片 / Photos ---- */

bool aj_is_image_name(const char* name);
/// 解码内存里的 JPG/PNG（至多 2 MB）到灰度图，调用方 free(*px)。/ Decode an in-memory JPG/PNG to gray.
bool aj_photo_decode(const uint8_t* data, size_t len, uint8_t** px, uint16_t* w, uint16_t* h);
/// 读文件并解码。/ Read a file and decode it.
bool aj_photo_load(const char* path, uint8_t** px, uint16_t* w, uint16_t* h);
/// 贴进 r：fill 居中裁剪铺满，否则等比留白（白边）。按 4×4 抖动。/ Fill (center crop) or fit (white bars).
void aj_photo_blit(uint8_t* fb, EpdRect r, const uint8_t* px, int w, int h, bool fill);

/// 打卡格（和阅读热力图同一套）：0 空框，不到一半小方块，过半斜纹，达标实心。
/// Check cell (same language as the reading heatmap): empty frame, small square, hatching, solid.
void aj_mark_cell(uint8_t* fb, EpdRect c, int value, int goal);
/// 实心 / 斜纹交替的方块条（不用灰色区分）。/ A block bar, solid or hatched (no gray).
void aj_block_bar(uint8_t* fb, EpdRect r, bool hatched);

/* ---- 数字键盘 / Number pad ---- */

/// 在 area 里画 cols×rows 的方块键，labels 为空串的格子不画；dark 位掩码为黑底键。rects 收命中区。
/// Draw a cols x rows key grid in area; empty labels are skipped; dark is a bitmask of black keys.
void aj_keypad(uint8_t* fb, EpdRect area, int cols, int rows, const char* const* labels, uint32_t dark,
               EpdRect* rects);
/// 命中第几个键，没有返回 -1。/ Index of the key hit, or -1.
int aj_keypad_hit(const EpdRect* rects, const char* const* labels, int n, int x, int y);
/// 数字输入编辑：key 为 "0".."9" "." "退格" "清零"，max_int 整数位上限，max_dec 小数位上限。
/// Edit a number string: keys "0".."9", ".", "退格" (backspace), "清零" (clear).
void aj_num_edit(char* buf, size_t cap, const char* key, int max_int, int max_dec);

/* ---- 网页扩展与入口 / Web extension and entry points ---- */

/// /ajie?k=habits|ledger 的读写；不认识的名字返回 NULL / ESP_ERR_NOT_FOUND。
/// Reads and writes for /ajie?k=habits|ledger; unknown names return NULL / ESP_ERR_NOT_FOUND.
char* ajie_life_ext_get(const char* name);
esp_err_t ajie_life_ext_set(const char* name, const char* json, size_t len);
/// 相框屏保：从相框选的文件夹随机画一张，没有图返回 false。/ Frame saver: a random photo from the frame folder.
bool ajie_frame_saver_draw(uint8_t* fb);
/// 首页“习惯”组件。/ The "habits" home widget.
void aj_w_habits(uint8_t* fb, EpdRect r);
/// 乐谱页在看谱时要不要接管三键翻页（主循环用）。/ Whether the score page takes the keys to turn pages.
bool app_ajie_score_wants_keys(void);
