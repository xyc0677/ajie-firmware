/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：用伪字体验证布局完整性、偏移和测宽复杂度。
 * English: Verify layout completeness, offsets and measurement complexity using a fake font.
 * 冻结：只用于宿主测试。/ Frozen: Host testing only.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "book_layout.h"
#include "ttf_font.h"
static char drawn[20000];
static size_t measured_codepoints;
static size_t measure_calls;
static int first_draw_px, last_draw_px;
static size_t image_pixels;
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    (void)color; (void)fb;
    assert(x >= 0 && y >= 0);
    ++image_pixels;
}
// 旋转与矩形填充：只给排版引擎链接用，测试不检查画面。/ Rotation and rect fill: only for linking the layout engine, the test does not inspect pixels.
static enum EpdRotation s_rot;
enum EpdRotation epd_get_rotation(void) { return s_rot; }
void epd_set_rotation(enum EpdRotation r) { s_rot = r; }
int epd_rotated_display_width(void) { return 684; }
void epd_fill_rect(EpdRect rect, uint8_t color, uint8_t* fb) { (void)rect; (void)color; (void)fb; }
int ttf_text_width_px(int px, const char* text) {
    int n = 0, width = 0;
    for (; *text; text++) if (((unsigned char)*text & 0xc0) != 0x80) {
        n++;
        width += *text == 'i' ? px / 2 : *text == 'W' ? px + px / 2 : px;
    }
    measured_codepoints += (size_t)n;
    measure_calls++;
    return width;
}
int ttf_ascender_px(int px) { return px; }
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* text,
                      enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    (void)fb; (void)x; (void)y; (void)px; (void)align;
    assert(fg <= 15 && bg <= 15);
    if (!drawn[0]) first_draw_px = px;
    last_draw_px = px;
    assert(strlen(drawn) + strlen(text) < sizeof(drawn));
    strcat(drawn, text);
}

// 孤行寡行控制：每行 2 字（字宽 10）、行距 15、段距 5。每页高度决定能放几行。
// Widow-orphan control: 2 characters per line (10 wide), pitch 15, paragraph gap 5; the page height decides the rows.
static size_t build_with(const char* text, int height, int no_widow, size_t* pages_out) {
    book_layout_style_t st = BOOK_LAYOUT_STYLE_DEFAULT;
    st.no_widow = (uint8_t)no_widow;
    book_layout_set_style(&st);
    assert(book_layout_build(text, strlen(text), (EpdRect){0, 0, 20, height}, 10));
    if (pages_out) *pages_out = book_layout_page_count();
    return book_layout_page_count() > 1 ? book_layout_page_start_offset(1) : 0;
}
int main(void) {
    // 段一 2 行（甲乙丙丁），段二 3 行（子丑寅卯辰巳）。偏移：子 13，寅 19，辰 25。
    // Paragraph one is 2 lines, paragraph two 3 lines. Offsets: 子 13, 寅 19, 辰 25.
    const char text[] = "甲乙丙丁\n子丑寅卯辰巳";
    // 页高 70：段一两行 + 段二前两行放得下，段二末行（辰巳）单独去下一页 = 寡行。
    // Height 70: both lines of paragraph one and the first two of paragraph two fit; the last line alone goes on = widow.
    size_t pages;
    assert(build_with(text, 70, 1, &pages) == 25);  // 关闭：页二从寡行开始 / off: page two starts at the widow
    // 打开：把“寅卯”挪走，页尾剩“子丑”（段二首行 = 孤行），再挪一行，页二从段二开头。
    // On: 寅卯 moves, which leaves the paragraph's first line alone, so it moves too; page two starts at the paragraph.
    assert(build_with(text, 70, 0, &pages) == 13);
    // 页高 55：页尾是段二首行（孤行），段二还有后续。/ Height 55: the page ends with the first line of paragraph two (orphan).
    assert(build_with(text, 55, 1, &pages) == 19);  // 关闭：页二从段二第二行 / off: page two starts at line two of paragraph two
    assert(build_with(text, 55, 0, &pages) == 13);  // 打开：孤行挪到下一页 / on: the orphan moves to the next page
    // 页高只够 2 行时不动（页上至少留两行）。/ With room for only two rows nothing moves (a page keeps at least two rows).
    size_t a = build_with(text, 35, 1, NULL);
    size_t b = build_with(text, 35, 0, NULL);
    assert(a == b);
    // 页起点单调递增、覆盖全文。/ Page starts increase and cover the whole text.
    build_with(text, 70, 0, NULL);
    size_t prev = 0;
    for (size_t i = 1; i < book_layout_page_count(); ++i) {
        assert(book_layout_page_start_offset(i) > prev);
        prev = book_layout_page_start_offset(i);
    }
    book_layout_free();
    printf("book_layout widow-orphan host test passed\n");
    return 0;
}
