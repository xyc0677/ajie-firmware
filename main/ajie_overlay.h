/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 透明图片屏保：把带透明通道的 PNG（或把白色当透明的 JPG）按 alpha 叠到帧缓冲现有内容上。
 * 帧缓冲里是“休眠前那一页”时，叠完只推图片覆盖的那一块；是纯白时就是一张透明贴纸。
 * 只在锁屏时跑一次，PNG 逐块解压逐行处理，内存只要几十 KB，大图也不会占满 PSRAM。
 *
 * AJie transparent-picture saver: alpha-blend a PNG with a transparency channel (or a JPG whose white counts
 * as transparent) onto what the frame buffer already holds. With "the page before sleep" in the buffer only the
 * picture's rectangle needs pushing; on plain white it is a transparent sticker. Runs once at lock; the PNG is
 * inflated in small pieces and handled row by row, so tens of KB of memory are enough even for large pictures.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epdiy.h"

#ifndef AJ_OVERLAY_DIR
#define AJ_OVERLAY_DIR "/sdcard/.ajie/overlay"
#endif

/// 文件夹里能用的图片数（.png / .jpg / .jpeg）。/ How many usable pictures the folder holds.
int ajie_overlay_count(void);
/// 按设置（随机/顺序）选一张，路径写进 path；没有图片返回 false。顺序模式会把下标前进一格。
/// Pick one per preference (random / in order) into path; false when there is none. In-order mode advances the index.
bool ajie_overlay_pick(char* path, size_t cap);
/// 把 path 这张图按位置 pos（0 居中 1 右下角 2 铺满）叠到 fb 上，area 返回覆盖的矩形。
/// Blend the picture at path onto fb at position pos (0 centre, 1 bottom-right, 2 fill); area gets the covered rectangle.
bool ajie_overlay_blend_file(uint8_t* fb, const char* path, int pos, EpdRect* area);
/// 选一张并叠上去（按设置的位置）；area 可为 NULL。没有图或解码失败返回 false。
/// Pick one and blend it (per the position setting); area may be NULL. False when there is no picture or decoding fails.
bool ajie_overlay_draw(uint8_t* fb, EpdRect* area);
