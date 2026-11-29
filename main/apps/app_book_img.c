/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 阅读器的正文插图缓存，从 app_book.c 拆出（行为不变）。
 * The reader's inline image cache, split out of app_book.c (behaviour unchanged).
 */
#include <string.h>

#include "app_book_internal.h"
#include "ajie_reader_extras.h"
#include "book_source.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char* TAG = "book";

/* ---- 正文插图缓存 / Inline image cache ---- */
void img_cache_clear(void) {
    if (s_image_borrowed) { s_image_pixels = NULL; s_image_borrowed = false; s_image_block = SIZE_MAX; }
    for (int i = 0; i < BOOK_IMG_SLOTS; ++i) { free(s_img[i].px); s_img[i] = (img_slot_t){.block = SIZE_MAX}; }
    s_predecode_page = -1;
}
img_slot_t* img_find(size_t block) {
    for (int i = 0; i < BOOK_IMG_SLOTS; ++i) if (s_img[i].block == block && (s_img[i].px || s_img[i].failed)) return &s_img[i];
    return NULL;
}
static size_t img_bytes(void) {
    size_t n = 0;
    for (int i = 0; i < BOOK_IMG_SLOTS; ++i) if (s_img[i].px) n += (size_t)s_img[i].w * s_img[i].h;
    return n;
}
// 淘汰最久没用、且不在本次绘制里用过的一格；没得淘汰返回 NULL。
// Evict the least recently used slot not used by the current draw; NULL when nothing can go.
static img_slot_t* img_evict(void) {
    img_slot_t* victim = NULL;
    for (int i = 0; i < BOOK_IMG_SLOTS; ++i) {
        img_slot_t* e = &s_img[i];
        if ((!e->px && !e->failed) || e->used == s_img_draw_stamp) continue;
        if (!victim || e->used < victim->used) victim = e;
    }
    if (victim) { free(victim->px); *victim = (img_slot_t){.block = SIZE_MAX}; }
    return victim;
}
// 空格优先，否则淘汰一格。/ An empty slot first, otherwise evict one.
static img_slot_t* img_take_slot(void) {
    for (int i = 0; i < BOOK_IMG_SLOTS; ++i) if (!s_img[i].px && !s_img[i].failed) return &s_img[i];
    return img_evict();
}
// 只在主任务调用：解码第 block 块插图进缓存；内存不足先腾空其他格重试一次。
// Main task only: decode block's illustration into the cache; on out-of-memory free other slots and retry once.
static img_slot_t* img_decode(size_t block) {
    if (block >= s_block_count || !s_blocks[block].image_src) return NULL;
    // 给新图留出预算（单幅最大约 648 KB）。/ Leave budget for the new image (at most about 648 KB).
    while (img_bytes() > BOOK_IMG_BYTES / 2) if (!img_evict()) break;
    img_slot_t* slot = img_take_slot();
    if (!slot) return NULL;
    int64_t started = esp_timer_get_time();
    uint8_t* px = NULL; uint16_t w = 0, h = 0;
    // 直接解到版心大小（JPEG 用 1/2·1/4·1/8 缩放），画的时候不再大幅缩放。
    // Decode straight to the body size (JPEG uses 1/2, 1/4, 1/8 scaling) so drawing never scales much.
    const EpdRect body = body_rect();
    esp_err_t err = book_chapter_load_image_fit(s_chapter, s_blocks[block].image_src, (unsigned)body.width,
                                                (unsigned)body.height, &px, &w, &h);
    if (err == ESP_ERR_NO_MEM || err == ESP_ERR_NOT_SUPPORTED) {
        // 解码器失败也可能是 PSRAM 碎片；腾出别的格再试。/ Decoder failures may be PSRAM fragmentation; free other slots and retry.
        bool freed = false;
        for (int i = 0; i < BOOK_IMG_SLOTS; ++i) if (&s_img[i] != slot && s_img[i].px) {
            free(s_img[i].px); s_img[i] = (img_slot_t){.block = SIZE_MAX}; freed = true;
        }
        if (freed || err == ESP_ERR_NO_MEM)
            err = book_chapter_load_image_fit(s_chapter, s_blocks[block].image_src, (unsigned)body.width,
                                              (unsigned)body.height, &px, &w, &h);
    }
    *slot = (img_slot_t){.block = block, .px = err == ESP_OK ? px : NULL, .w = w, .h = h,
                         .failed = err != ESP_OK, .used = s_img_draw_stamp};
    if (err != ESP_OK) free(px);
    ESP_LOGI(TAG, "inline image block=%u %ux%u err=%s ms=%lld", (unsigned)block, w, h, esp_err_to_name(err),
             (long long)((esp_timer_get_time() - started) / 1000));
    if (err != ESP_OK) log_heap("image fail");
    return slot;
}
// 排版模块的尺寸回调：排到插图才读图头（主任务、持绘制锁）。/ Layout sizer: read the header only when pagination
// reaches the illustration (main task, under the draw lock).
void size_inline_image(blk_t* block, void* user) {
    (void)user;
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = book_probe_image(block);
    int64_t ms = (esp_timer_get_time() - t0) / 1000;
    if ((err != ESP_OK && err != ESP_ERR_NOT_FOUND) || ms >= 20)
        ESP_LOGI(TAG, "image probe %ux%u err=%s ms=%lld", block->image_width, block->image_height, esp_err_to_name(err), (long long)ms);
}
// 排版模块的画图回调；预渲染线程里缺图就记下，不解码。/ Layout drawer; in the preparation task a missing image is noted, not decoded.
bool draw_inline_image(uint8_t* fb, size_t block, EpdRect box, void* user) {
    (void)user;
    if (block >= s_block_count || !s_blocks[block].image_width || !s_blocks[block].image_height) return false;
    img_slot_t* e = img_find(block);
    if (!e) {
        if (s_prep_task && xTaskGetCurrentTaskHandle() == s_prep_task) { s_prep_missing = true; return false; }
        e = img_decode(block);
    }
    if (!e || !e->px) return false;
    e->used = s_img_draw_stamp;
    aj_rx_blit_image(fb, box, e->px, e->w, e->h);
    s_draw_gray = true;
    return true;
}
// 空闲时先把下一页的插图解好，翻过去就不用等。/ While idle, decode the next page's images so the turn does not wait.
bool predecode_next(void) {
    if (!s_text || s_page + 1 >= book_layout_page_count() || s_predecode_page == (int)s_page) return false;
    s_predecode_page = (int)s_page;
    size_t blocks[BOOK_IMG_SLOTS];
    bool any = false;
    lock_draw();
    size_t n = book_layout_page_images(s_page + 1, blocks, BOOK_IMG_SLOTS);
    s_img_draw_stamp = ++s_img_clock;
    // 当前页的图标记为在用，免得被下一页挤掉。/ Mark the current page's images in use so the next page cannot evict them.
    size_t cur[BOOK_IMG_SLOTS];
    size_t cn = book_layout_page_images(s_page, cur, BOOK_IMG_SLOTS);
    for (size_t i = 0; i < cn && i < BOOK_IMG_SLOTS; ++i) { img_slot_t* e = img_find(cur[i]); if (e) e->used = s_img_draw_stamp; }
    for (size_t i = 0; i < n && i < BOOK_IMG_SLOTS; ++i) {
        if (blocks[i] >= s_block_count || !s_blocks[blocks[i]].image_width || img_find(blocks[i])) continue;
        img_decode(blocks[i]);
        any = true;
    }
    unlock_draw();
    return any;
}

