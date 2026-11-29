/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 界面原语（第二版）：圆角卡片、浅灰层次、图标、封面、进度条、列表行、状态栏。
 * 只画 framebuffer，不刷屏、不碰硬件。整页用 GL16/GC16 推屏时灰阶才完整。
 *
 * AJie UI primitives (v2): rounded cards, light gray layers, icons, covers, progress bars,
 * list rows and the status bar. Paint the framebuffer only. Grays need a GL16/GC16 page push.
 *
 * 冻结：不做按下高亮和动画；页面靠图标、封面和字号层次表达，不写解释性长句。
 * Frozen: No press highlight or animation; pages rely on icons, covers and type hierarchy, not explanatory prose.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ajie_icons.h"
#include "epdiy.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AJ_W 684
#define AJ_H 1216
#define AJ_MARGIN 36

// 灰阶（8 位，只用高 4 位）。/ Grays (8-bit, high nibble only).
#define AJ_WHITE 0xFF
#define AJ_PAPER 0xFF   ///< 卡片底：墨水屏上浅灰看不清边界，一律白底 / Card fill: light gray is invisible on e-ink, so white
#define AJ_LINE 0x80    ///< 分隔线与投影（中灰，墨水屏上看得见）/ Hairlines and shadows (mid gray, visible on e-ink)
#define AJ_MUTED 0x50   ///< 次要元素 / Secondary marks
#define AJ_INK 0x00

// 文字灰度（4 位墨色：0 黑 15 白）。/ Text tones (4-bit: 0 black, 15 white).
#define AJ_T_INK 0
#define AJ_T_SUB 0   // 墨水屏上灰字发脏，一律纯黑，层次靠字号 / Gray text looks dirty on e-ink; pure black, hierarchy by size
#define AJ_T_HINT 0

#define AJ_PX_HERO 150
#define AJ_PX_H1 52
#define AJ_PX_H2 40
#define AJ_PX_BODY 32
#define AJ_PX_SMALL 28
#define AJ_PX_TINY 24

#define AJ_STATUS_H 52
#define AJ_HEADER_H 110
#define AJ_BODY_TOP (AJ_STATUS_H + AJ_HEADER_H)
#define AJ_RADIUS 20

/* ---- 文字 / Text ---- */

/// 按行上沿定位。tone 为 4 位墨色，bg 为底色墨色。/ Placed by line top; tone and bg are 4-bit inks.
void aj_text_t(uint8_t* fb, int x, int y_top, int px, const char* s, bool bold, int tone, int bg);
void aj_text(uint8_t* fb, int x, int y_top, int px, const char* s, bool bold, bool inv);
void aj_text_center(uint8_t* fb, int cx, int y_top, int px, const char* s, bool bold, bool inv);
void aj_text_right(uint8_t* fb, int xr, int y_top, int px, const char* s, bool bold, bool inv);
void aj_text_center_t(uint8_t* fb, int cx, int y_top, int px, const char* s, bool bold, int tone, int bg);
void aj_text_right_t(uint8_t* fb, int xr, int y_top, int px, const char* s, bool bold, int tone, int bg);
int aj_text_w(int px, const char* s, bool bold);
/// 太宽就逐步缩小字号（不低于 min_px），返回实际字号；设备名称这类用户可改的文字用它避免溢出。
/// Shrink the size step by step while wider than maxw (not below min_px); returns the size used. For user-editable text such as the device name.
int aj_fit_px(const char* s, int px, int min_px, int maxw, bool bold);
/// 按宽度折行（中文逐字、英文按词），最多 max_lines 行，溢出加省略号；返回下一行 y。
/// Wrap to width (per CJK char, per English word), up to max_lines with an ellipsis; returns next line y.
int aj_text_wrap_t(uint8_t* fb, int x, int y_top, int width, int px, int line_h,
                   const char* s, int max_lines, bool bold, int tone, int bg);
int aj_text_wrap(uint8_t* fb, int x, int y_top, int width, int px, int line_h,
                 const char* s, int max_lines, bool bold);
/// 单行放不下就截断加省略号。/ Truncate with an ellipsis when one line does not fit.
void aj_text_fit_t(uint8_t* fb, int x, int y_top, int width, int px, const char* s, bool bold, int tone, int bg);

/* ---- 形状 / Shapes ---- */

void aj_fill(uint8_t* fb, EpdRect r, uint8_t gray);
void aj_round_fill(uint8_t* fb, EpdRect r, int radius, uint8_t gray);
/// 圆角描边，width 像素宽。/ Rounded outline, width pixels wide.
void aj_round_stroke(uint8_t* fb, EpdRect r, int radius, int width, uint8_t gray);
void aj_hline(uint8_t* fb, int x, int y, int w, uint8_t gray);
/// 进度条：浅灰轨道 + 黑色已读部分，圆头。/ Progress bar: light track, black filled part, round ends.
void aj_progress(uint8_t* fb, EpdRect r, int pct, uint8_t track);
/// 翻页小圆点。/ Page indicator dots.
/// 45° 斜纹填充（step 间距，w 线宽）。/ 45-degree hatching (step spacing, w stroke).
void aj_hatch(uint8_t* fb, EpdRect r, int step, int w);
/// 右对齐的一排小方块。/ A right-aligned run of small squares.
void aj_squares(uint8_t* fb, int xr, int cy, int n, int size, uint8_t ink);
/// 装饰分隔线（标题下用）。/ Ornamental divider (under titles).
void aj_rule_deco(uint8_t* fb, int x, int y, int w);
/// 四角裁切标记。/ Corner crop marks.
void aj_corner_marks(uint8_t* fb, EpdRect r, int len, int w);
void aj_dots(uint8_t* fb, int cx, int y, int count, int active);

/* ---- 图标与图片 / Icons and images ---- */

/// size 为 64 或 40；ink 是图标颜色，bg 是所在底色（用于边缘过渡）。
/// size is 64 or 40; ink is the icon color and bg the color underneath (for edge blending).
void aj_icon(uint8_t* fb, int x, int y, aj_icon_t icon, int size, uint8_t ink, uint8_t bg);
/// 灰度图（255 白）按 4×4 有序抖动量化到 16 级后贴上。/ Blit 8-bit gray (255 white) with 4x4 ordered dithering to 16 levels.
void aj_blit_gray(uint8_t* fb, int x, int y, int w, int h, const uint8_t* px, int stride);
/// 图片抖动矩阵：0 Bayer 4x4（默认）1 Bayer 8x8 2 蓝噪声 64x64。/ Image dither matrix: 0 Bayer 4x4 (default), 1 Bayer 8x8, 2 blue noise 64x64.
void aj_set_img_dither(int mode);
int aj_img_dither(void);
/// 图片灰阶曲线档位（0 不改 1 g=1.2 默认 2 g=1.4 3 g=0.85 4 g=1.7），抖动前对 8 位灰度做 v'=255·(v/255)^g。
/// Image gray curve step (0 unchanged, 1 g=1.2 default, 2 g=1.4, 3 g=0.85, 4 g=1.7): v' = 255*(v/255)^g before dithering.
void aj_set_img_gamma(int idx);
int aj_img_gamma(void);
/// 8 位灰度过灰阶曲线（给自己做抖动的绘制，如漫画误差扩散）。/ Map an 8-bit gray through the gray curve (for draws with their own dither, e.g. comic error diffusion).
uint8_t aj_img_map(uint8_t v);
/// 当前抖动矩阵在 (x,y) 处的阈值 0..255；量化：level = (v8*3840 + t*255) / 65280。/ Threshold 0..255 of the current dither matrix at (x,y); level = (v8*3840 + t*255) / 65280.
int aj_img_threshold(int x, int y);
/// 生成封面：按书名哈希取深浅，书名竖排在中间，作者在下。/ Generated cover: tone from title hash, title centered, author below.
void aj_generated_cover(uint8_t* fb, EpdRect r, const char* title, const char* author);

/* ---- 主题 / Theme ---- */

/// 当前界面风格：0 方块，1 简约。/ Current UI style: 0 Blocks, 1 Simple.
int aj_style(void);
/// 白底卡片：方块 = 3px 黑框 + 右下实心投影；简约 = 2px 黑色圆角框。
/// White card: Blocks = 3px black frame + solid lower-right shadow; Simple = 2px black rounded frame.
void aj_card(uint8_t* fb, EpdRect r);
/// 黑底卡片（反白内容）。/ Black card for inverted content.
void aj_card_dark(uint8_t* fb, EpdRect r);
/// 分组标题：方块 = 黑底白字条；简约 = 粗体小字。返回占用高度。
/// Group title: Blocks = black bar with white text; Simple = small bold text. Returns its height.
int aj_group_title(uint8_t* fb, int x, int y, int w, const char* text);
/// 开关，右边缘对齐 xr、垂直居中 cy。/ Switch right-aligned at xr, centered on cy.
void aj_switch(uint8_t* fb, int xr, int cy, bool on);
/// 胶囊 / 方块按钮。primary 为黑底白字。/ Pill or block button; primary is white on black.
void aj_button(uint8_t* fb, EpdRect r, const char* label, bool primary);

/* ---- 组件 / Components ---- */

/// 顶部状态栏：左时间（show_time）或签名，右电量图标与百分比。/ Status bar: time (or name) left, battery right.
void aj_status_bar(uint8_t* fb, bool show_time);
/// 页头：左返回图标（back），大标题，右侧可选小字。/ Page header: optional back icon, big title, optional right note.
void aj_header(uint8_t* fb, const char* title, bool back, const char* right);
/// 返回图标的点击区。/ Hit area of the back icon.
EpdRect aj_header_back_rect(void);
/// 列表行：图标（可为 AJ_ICON_COUNT 表示无）、名称、右侧值、箭头。返回下一行 y。
/// List row: icon (AJ_ICON_COUNT for none), label, value, chevron. Returns next row y.
int aj_list_row(uint8_t* fb, int y, aj_icon_t icon, const char* label, const char* value, bool chevron,
                bool last, EpdRect* hit);
#define AJ_ROW_H 96
/// 分组小标题（灰色）。返回下一元素 y。/ Section label in gray; returns next y.
int aj_section(uint8_t* fb, int y, const char* text);
/// 圆角图标按钮：上图标下文字。/ Rounded icon tile: icon above label.
void aj_icon_tile(uint8_t* fb, EpdRect r, aj_icon_t icon, const char* label, bool dark);

/* ---- 数据 / Data ---- */

int aj_poem_count(void);
bool aj_poem_line(int index, char* out, size_t n);
int aj_poem_boot_index(void);
/// 今日诗文下标（按日期；未对时用开机随机）。/ Today's poem index (by date, or the boot pick).
int aj_poem_today(void);
bool aj_local_time(int* year, int* mon, int* day, int* wday, int* hour, int* min);
/// 电量百分比（-1 = 读不到）。充满时返回 100，放电时带迟滞、不来回跳；charging 只在真正充电中为 true。
/// / Battery percent (-1 = unknown). 100 when full; hysteresis while discharging so it does not flicker; charging is true only while really charging.
int aj_battery_percent(bool* charging);
/// 充电器在位且已充满（图标画满）。/ Charger present and the battery is full (the icon is drawn full).
bool aj_battery_full(void);
/// 电池电压（mV），读不到返回 0。/ Battery voltage in mV, 0 when unknown.
int aj_battery_mv(void);
extern const char* const aj_wday_names[7];

#ifdef __cplusplus
}
#endif
