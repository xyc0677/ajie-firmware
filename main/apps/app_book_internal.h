/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 阅读器内部共享：app_book.c 与拆出的 app_book_img.c 共用的状态与函数声明。只在 main/apps 内部使用。
 * Reader internals shared by app_book.c and the split-out app_book_img.c; used inside main/apps only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "book_layout.h"
#include "epdiy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BOOK_IMG_SLOTS 3                // 正文插图缓存幅数 / Inline image cache slots
#define BOOK_IMG_BYTES (1400u * 1024u)  // 插图缓存总字节上限 / Inline image cache byte budget

// 正文插图缓存：按块索引；只在主任务解码，预渲染缺图就不交付缓存帧。
// Inline image cache keyed by block; decoded on the main task only; preparation with a missing image delivers no frame.
typedef struct {
    size_t block;
    uint8_t* px;
    uint16_t w, h;
    bool failed;
    uint32_t used;
} img_slot_t;

// app_book.c 里的状态，插图缓存要读写它们。/ State owned by app_book.c that the image cache reads and writes.
extern char* s_text;
extern blk_t* s_blocks;
extern size_t s_block_count, s_text_len, s_chapter, s_page;
extern uint8_t* s_image_pixels;
extern size_t s_image_block;
extern TaskHandle_t s_prep_task;
extern int s_predecode_page;
extern bool s_draw_gray;
extern img_slot_t s_img[BOOK_IMG_SLOTS];
extern uint32_t s_img_clock, s_img_draw_stamp;
extern bool s_prep_missing, s_image_borrowed;
void lock_draw(void);
void unlock_draw(void);
EpdRect body_rect(void);
void log_heap(const char* where);

// app_book_img.c 提供。/ Provided by app_book_img.c.
void img_cache_clear(void);
img_slot_t* img_find(size_t block);
void size_inline_image(blk_t* block, void* user);
bool draw_inline_image(uint8_t* fb, size_t block, EpdRect box, void* user);
bool predecode_next(void);
