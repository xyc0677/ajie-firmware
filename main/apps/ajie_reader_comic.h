/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 漫画 / 图片书阅读（CBZ、图片目录、纯图片 PDF，书源见 book_comic.h）：整页适配全屏、自动裁四边白边、
 * Floyd–Steinberg 抖动到 16 级灰；点中间进“九宫格”放大（半页大小的块按 3×3 位置、相邻重叠一半，即 2 倍），
 * 左右点或按键按阅读方向走块，走完进下一页；空闲时预解码下一页。漫画菜单：阅读方向（左→右 / 右→左日漫）、
 * 裁白边开关、跳页、回书架。思路参考 KOReader 的自动裁边和分格阅读（只看思路）。
 * AJie comic / picture-book reading (CBZ, image folders, image-only PDF; source in book_comic.h): pages fit the
 * screen, white borders are cropped automatically and pixels are Floyd-Steinberg dithered to 16 grays; tapping the
 * middle enters a "nine-grid" zoom (half-page tiles at 3x3 positions overlapping by half, i.e. 2x) where side taps or
 * keys step tiles in reading order and the last tile moves to the next page; the next page is predecoded while idle.
 * The comic menu has reading direction (left to right / right to left for manga), crop on/off, page jumps and the
 * shelf. Ideas from KOReader's auto crop and panel reading (ideas only).
 *
 * 冻结：只在主任务、持阅读器绘制锁时调用（解码器不可重入）；像素都在 PSRAM。
 * Frozen: main task only, under the reader draw lock (the decoders are not reentrant); all pixels live in PSRAM.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epdiy.h"

/// 打开图片书并解出 start 页；失败返回 false，aj_cm_error() 给原因。/ Open and decode page `start`; false with a reason.
bool aj_cm_open(const char* path, size_t start);
void aj_cm_close(void);
bool aj_cm_active(void);
const char* aj_cm_error(void);
size_t aj_cm_page(void);
size_t aj_cm_pages(void);
int aj_cm_pct(void);
/// 画当前页（或放大块）到整屏。/ Paint the current page (or zoom tile) full screen.
void aj_cm_draw(uint8_t* fb);
/// 按阅读顺序前进/后退（放大时走块）；返回 1 换了画面，0 已到头，-1 解码失败（画面显示原因）。
/// Step in reading order (tiles while zoomed); 1 when the picture changed, 0 at the end, -1 on decode failure.
int aj_cm_step(int dir);
/// 跳到某页（退出放大）。/ Jump to a page (leaving zoom).
bool aj_cm_goto(size_t page);
/// 放大开关；返回是否在放大。/ Toggle zoom; returns whether zoomed.
bool aj_cm_zoom_toggle(void);
bool aj_cm_zoomed(void);
/// 空闲时预解码下一页；做了事返回 true。/ Predecode the next page while idle; true when work was done.
bool aj_cm_idle(void);
/// 阅读方向：true 从右往左（日漫，左边点是下一页）。/ Direction: true right to left (manga; a left tap is next).
bool aj_cm_rtl(void);
/// 偏好改了（方向/裁边）：重新解当前页。/ Preferences changed (direction/crop): decode the current page again.
void aj_cm_reload(void);

/* ---- 漫画菜单 / Comic menu ---- */
typedef enum { AJ_CM_M_DIR = 0, AJ_CM_M_CROP, AJ_CM_M_BACK10, AJ_CM_M_FWD10, AJ_CM_M_LOCK, AJ_CM_M_SHELF, AJ_CM_M_CLOSE, AJ_CM_M_COUNT } aj_cm_menu_t;
void aj_cm_draw_menu(uint8_t* fb, const char* title);
/// 命中项返回 aj_cm_menu_t；卡片内空白 -1；卡片外 -2。/ Item on hit; -1 blank inside the card; -2 outside.
int aj_cm_menu_hit(int x, int y);

/* ---- 可在主机上测的图像步骤 / Host-testable image steps ---- */
/// 找四边白边：返回内容框（灰度图，255 白）。/ Find the white borders: returns the content box (8-bit gray, 255 white).
EpdRect aj_cm_content_box(const uint8_t* px, int w, int h);
/// 把 src 的 box 区域面积平均缩放到 dw×dh。/ Area-average the src box into dw x dh.
void aj_cm_resample(const uint8_t* src, int sw, EpdRect box, uint8_t* dst, int dw, int dh);
/// Floyd–Steinberg 抖动到 16 级，居中画进 fb 的 area。/ Floyd-Steinberg dither to 16 levels, centered in area.
void aj_cm_blit_dither(uint8_t* fb, EpdRect area, const uint8_t* px, int w, int h);
