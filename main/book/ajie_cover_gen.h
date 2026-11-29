/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 生成封面：书里没有封面图（TXT、没有封面的 EPUB / MOBI / FB2 / DOCX / Markdown 等）时，按书名和作者画一张
 * 方块风格的封面：粗黑边框、书名按宽度自动换行并居中，作者小字，底部三个小方块；书名的哈希决定三种版式之一和小方块的
 * 样子，同一本书永远是同一张。尺寸与书库封面一样（AJ_COVER_W × AJ_COVER_H，255 为白），所以能直接存进封面缓存、
 * 被书架、首页和屏保当成一张普通封面使用。
 *
 * AJie generated covers: when a book carries no cover image (TXT, EPUB / MOBI / FB2 / DOCX / Markdown without one...)
 * a block-style cover is drawn from the title and author: a heavy black frame, the title wrapped and centred by width,
 * the author in small type and three small squares at the bottom. A hash of the title picks one of three layouts and
 * the look of the squares, so a book always gets the same cover. The size equals the library cover (AJ_COVER_W x
 * AJ_COVER_H, 255 = white), so it goes straight into the cover cache and every screen treats it as an ordinary cover.
 *
 * 冻结：只在主循环里调用（用 UI 文字绘制，要 PSRAM 临时缓冲约 400 KB，画完即释放）；不刷屏。
 * Frozen: main loop only (uses the UI text drawing and a temporary PSRAM buffer of about 400 KB, freed at once); never draws on screen.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// 画一张封面到 out（AJ_COVER_W * AJ_COVER_H 字节，0 黑 255 白）。内存不足返回 false。作者可空。
/// Draw a cover into out (AJ_COVER_W * AJ_COVER_H bytes, 0 black, 255 white). False when out of memory. Author may be NULL.
bool ajie_cover_generate(const char* title, const char* author, uint8_t* out);

/// 书名的哈希（决定版式）。主机测试用。/ The title hash that picks the layout; for host tests.
uint32_t ajie_cover_hash(const char* title);

#ifdef __cplusplus
}
#endif
