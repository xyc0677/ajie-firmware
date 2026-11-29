/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：借用章节 UTF-8 文本，生成分页并绘制正文。
 * English: Paginate borrowed chapter UTF-8 text and draw its body.
 *
 * 冻结：不释放原文、不刷新屏幕；调用方持有字体绘制互斥锁。
 * Frozen: Never free source text or present the display; caller holds the font draw lock.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "epdiy.h"
#include "html_text.h"

/// 段首缩进：保留原文空白 / 去空白后缩进两字 / 去空白顶格。/ Paragraph indent: keep source blanks / strip and indent two ems / strip and start flush.
typedef enum { BOOK_INDENT_KEEP = 0, BOOK_INDENT_ON, BOOK_INDENT_OFF } book_indent_t;
/// 排版样式；下一次建版生效。/ Layout style; takes effect at the next build.
typedef struct {
    uint8_t line_pct;   ///< 行距，字号的百分比（100..250，默认 150）/ Line pitch as a percent of the size (100..250, default 150)
    uint8_t para_pct;   ///< 段间距，行距的百分比（0..100，默认 33）/ Paragraph gap as a percent of the pitch (0..100, default 33)
    uint8_t indent;     ///< book_indent_t
    uint8_t vertical;   ///< AJie：竖排（从右往左）/ AJie: vertical text, columns right to left
    uint8_t gloss;      ///< AJie：段落下方生词释义（只横排）/ AJie: glosses under paragraphs (horizontal only)
    /// 以下是 AJie 排版选项；全 0（旧调用方的聚合初始化）= 旧行为。/ AJie typesetting options; all zero (old aggregate
    /// initializers) keeps the old behavior.
    int8_t track;       ///< 字距：每个字额外像素（-2..4，横排）/ Letter spacing in extra pixels per glyph (-2..4, horizontal)
    uint8_t justify;    ///< 两端对齐（横排）/ Justified lines (horizontal)
    uint8_t no_kinsoku; ///< 1 = 关闭避头尾 / 1 turns line-break prohibition off
    uint8_t hang;       ///< 悬挂标点：行尾的逗号句号等可挂出版心 / Hanging punctuation: closing marks may hang past the body edge
    uint8_t autospace;  ///< 中西文之间自动留空 / Automatic gap between CJK and Latin
    uint8_t autofmt;    ///< TXT 自动排版（无块表时）：软换行合并成段、吞掉连续空行 / TXT auto-format (no block table): soft newlines join, blank runs absorbed
    uint8_t indent_em;  ///< 首行缩进字数 + 1（0 = 默认 2 字；1..4 = 0..3 字），仅 indent 为 ON / First-line indent in ems plus 1 (0 = default 2; 1..4 = 0..3), ON only
    uint8_t no_widow;   ///< 1 = 关闭孤行寡行控制 / 1 turns widow-orphan control off
} book_layout_style_t;
#define BOOK_LAYOUT_STYLE_DEFAULT ((book_layout_style_t){ 150, 33, BOOK_INDENT_KEEP, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 })
/// AJie 生词释义回调：给本段 [lo,hi) 写一行释义（UTF-8，"word 释义 · word 释义"），返回字节数，0 表示没有。
/// 排版和绘制都会调用，同一段必须每次给出同样的结果；在调用方的绘制锁里执行（主任务或预渲染线程）。
/// AJie gloss provider: write one gloss line for paragraph [lo,hi) (UTF-8, "word meaning · word meaning") and return
/// its bytes, 0 for none. Pagination and drawing both call it, so it must be deterministic; runs under the caller's
/// draw lock (main task or the preparation task).
typedef size_t (*book_layout_gloss_fn)(const char* text, size_t lo, size_t hi, char* out, size_t cap, void* user);
void book_layout_set_gloss(book_layout_gloss_fn fn, void* user);
/// AJie：竖排时 span 回调的 baseline 为此值（划线改画在字列左侧）。/ AJie: span baseline in vertical mode (marks go beside the column).
#define BOOK_SPAN_VERTICAL INT32_MIN
/// AJie：当前版面是竖排。/ AJie: the current layout is vertical.
bool book_layout_vertical(void);
/// 设置下一次建版的样式；NULL 恢复默认。/ Set the style for the next build; NULL restores the default.
void book_layout_set_style(const book_layout_style_t* style);
/// 插图画图回调：在 box 里按比例画第 block 块的图，画了返回 true，否则本模块画占位框。
/// Illustration drawer: paint block's image fitted into box and return true, or the module draws the placeholder.
typedef bool (*book_layout_image_fn)(uint8_t* fb, size_t block, EpdRect box, void* user);
/// 注册画图回调（NULL 只画占位）；回调在调用方的绘制锁里执行。/ Register the drawer (NULL draws placeholders); it runs under the caller's draw lock.
void book_layout_set_image_drawer(book_layout_image_fn fn, void* user);
/// AJie：插图尺寸回调：排版排到 image_probed 为假的插图块时调用一次，回调应写入原图宽高并置 image_probed。
/// 块表须由调用方可写地分配；回调在调用方的绘制锁里执行（主任务）。
/// AJie: illustration sizer, called once when pagination reaches an image block whose image_probed is false; it should
/// write the source size and set image_probed. Blocks must be caller-allocated and writable; runs under the caller's draw lock.
typedef void (*book_layout_size_fn)(blk_t* block, void* user);
void book_layout_set_image_sizer(book_layout_size_fn fn, void* user);
/// 列出本页的图片块索引，返回总数（可能大于 max）。/ List image block indices on a page; returns the total (may exceed max).
size_t book_layout_page_images(size_t page, size_t* out, size_t max);

/// 重排借用文本；空文一页，失败清空布局，超过 4096 页返回 false。/ Borrow and paginate; empty text has one page, failure clears layout, over 4096 pages fails.
bool book_layout_build(const char* utf8, size_t len, EpdRect rect, int px);
/// 借用块表；标题字号加8；有 image_src 且宽高非零的块按比例占位（宽高为原图尺寸），块间单换行；原文与块表须存活至free。/ Borrow blocks; headings add 8 px, with one newline between blocks; text and blocks must outlive layout.
bool book_layout_build_blocks(const char* utf8, size_t len, const blk_t* blocks, size_t count, EpdRect rect, int px);
/// 初始化并只排前两页；后续由调用方分批推进，原文继续借用。/ Initialize the first two pages; caller advances later batches while retaining source ownership.
bool book_layout_begin_blocks(const char* utf8, size_t len, const blk_t* blocks, size_t count, EpdRect rect, int px);
/// 最多增加指定页数；失败清空布局，调用方必须停止阅读。/ Add at most the requested pages; failure clears layout and requires ending reading.
bool book_layout_extend(size_t pages);
/// AJie：后台排版线程用（调用方须持排版/绘制锁）。返回 1 有进展或已完成，0 遇到插图/释义行需要主线程处理，-1 出错（不释放排版）。
/// / AJie: for the background layout task (the caller holds the layout/draw lock). 1 progress or done, 0 needs the main task (illustration or gloss rows), -1 error (the layout is kept).
int book_layout_extend_bg(size_t pages);
/// 是否完成整章分页。/ Whether the whole chapter has been paginated.
bool book_layout_complete(void);
/// 释放页表，不释放原文。/ Free layout storage, never the borrowed text.
void book_layout_free(void);
/// 返回已完成页数；未建立布局时为零，分批排版时不是整章总页数。/ Return completed pages, zero without a layout; incremental counts are not the chapter total.
size_t book_layout_page_count(void);
/// 使用建立布局时的宽高与字号绘图；不匹配或越界时不绘制。/ Draw with the built dimensions and size; mismatches or invalid pages do nothing.
void book_layout_draw_page(uint8_t* fb, size_t page, EpdRect rect, int px);
/// 命中本页未加载图片占位，返回块索引及可选矩形；未命中为 SIZE_MAX；与绘制使用相同锁。
/// Hit an unloaded image placeholder, returning its block index and optional bounds; SIZE_MAX if absent; use the drawing lock.
size_t book_layout_image_at(size_t page, EpdRect rect, int x, int y, EpdRect* hit);
/// 查找字节偏移所属页，越界偏移夹到末页。/ Find page containing a byte offset; excessive offsets clamp to the last page.
size_t book_layout_page_for_offset(size_t off);
/// 返回页首偏移；已完成页数索引是待排页起点（完成后为文本末尾），更大索引返回文本长度。
/// Return a page start; index equal to completed count marks the pending page (EOF when complete), larger indexes return text length.
size_t book_layout_page_start_offset(size_t page);

/// AJie：命中本页文字，返回手指下（同一行最近）那个字的章内字节偏移；点在两行之间取较近的行，没有文字返回 SIZE_MAX。
/// 与绘制使用相同锁。
/// AJie: hit the page text and return the in-chapter byte offset of the glyph under the finger (nearest on its row;
/// between rows the nearer row); SIZE_MAX when there is no text. Use the drawing lock.
size_t book_layout_text_at(size_t page, EpdRect rect, int x, int y);
/// AJie：本页 [lo,hi) 的文字每行回调一次：span 为该行被覆盖的字（x 到右沿，y 为行顶，高约 1.25 倍字号），
/// baseline 为基线，px 为该行字号。与绘制使用相同锁。
/// AJie: call back once per row for the page text inside [lo,hi): span covers that row's glyphs (x to the right edge,
/// y at the row top, about 1.25 em tall), baseline is the baseline and px the row size. Use the drawing lock.
typedef void (*book_layout_span_fn)(EpdRect span, int baseline, int px, void* user);
void book_layout_text_spans(size_t page, EpdRect rect, size_t lo, size_t hi, book_layout_span_fn fn, void* user);
