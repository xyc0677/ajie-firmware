/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 仿真翻页（书页卷曲）帧合成：纯黑白、只在竖屏（epdiy INVERTED_PORTRAIT）帧缓冲上工作。
 * 旧页从一侧卷起，卷起的部分露出纯白背面（靠折痕一侧用点阵表示圆柱的阴影，外缘一条 2 px 黑弧线），
 * 折痕外侧在新页上投一条点阵渐隐阴影，卷边在旧页上投一条稀疏阴影。折痕与卷边都是曲线：
 * 被拖的那个角卷得更多（抛物线），越到中段越弯、首尾变直。
 * 每帧只按列（= 面板原生行，内存连续）memcpy 旧页/新页、填白，再逐行画几十个像素的装饰，不做逐像素浮点；
 * 返回“上一帧到这一帧变化的列范围”，调用方只 DU 这段。
 *
 * AJie page curl frame composer: pure black and white, portrait (epdiy INVERTED_PORTRAIT) framebuffer only.
 * The old page curls up from one side; the curled part shows its plain white back (a dot-pattern cylinder shade
 * next to the fold and a 2 px black arc on its outer edge), the new page gets a fading dot shadow just past the
 * fold and the curl casts a sparse shadow on the old page. Fold and edge are curves: the dragged corner curls
 * more (a parabola), most in mid-turn and straight at both ends. Each frame memcpy's old/new page spans per
 * column (= a native panel row, contiguous memory), fills white, then paints a few dozen decoration pixels per
 * row; no per-pixel floating point. It returns the column span that changed since the previous frame so the
 * caller DUs only that span.
 *
 * 冻结：只读 old/new，写 fb；调用方保证三块缓冲都是 684x1216 竖屏 4bpp（原生 1216x684）。
 * Frozen: reads old/new and writes fb; the caller guarantees all three are 684x1216 portrait 4bpp (native 1216x684).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AJ_CURL_W 684    ///< 逻辑宽 = 原生行数 / Logical width = native rows
#define AJ_CURL_H 1216   ///< 逻辑高 = 原生每行像素 / Logical height = native pixels per row
#define AJ_CURL_ONE 1000 ///< 进度满值 / Full progress

typedef struct {
    int dir;           ///< +1 下一页（从右边卷起），-1 上一页（从左边）/ +1 next (curls from the right), -1 previous
    bool peel_bottom;  ///< 卷下角（否则上角）/ Peel the bottom corner (else the top)
    int16_t* fold;     ///< 每行折痕 x（虚拟坐标：总当作从右卷）/ Fold x per row (virtual coords: always curling from the right)
    int16_t* edge;     ///< 每行卷边外缘 x / Outer curl edge x per row
    int lo, hi;        ///< 上一帧动过的虚拟列 / Virtual columns the previous frame touched
    int q;             ///< 上一帧进度 / Previous frame progress
} aj_curl_t;

/// 分配每行表（PSRAM，约 5 KB）。/ Allocate the per-row tables (PSRAM, about 5 KB).
bool aj_curl_begin(aj_curl_t* c, int dir, bool peel_bottom);
void aj_curl_end(aj_curl_t* c);
/// 合成进度 q（0..AJ_CURL_ONE）的一帧到 fb：old 是旧页（原样），newp 是新页（建议二值）。
/// *x0..*x1 返回要推的逻辑列范围（本帧与上一帧变化部分的并集），空时 *x0 >= *x1。
/// Compose the frame at progress q (0..AJ_CURL_ONE) into fb: old is the old page (as is), newp the new page
/// (binary preferred). *x0..*x1 returns the logical columns to push (this frame's change united with the previous one);
/// empty when *x0 >= *x1.
void aj_curl_frame(aj_curl_t* c, int q, uint8_t* fb, const uint8_t* old, const uint8_t* newp, int* x0, int* x1);
/// 滑动翻页的一帧（沿用同一个 aj_curl_t 的方向与进度）：旧页与新页首尾相接成一条带子整体左移 q/ONE 个屏宽，
/// 每个原生行一次 memcpy，不画任何阴影。返回要推的逻辑列范围：与上一帧进度不同则整屏，相同则空。
/// One slide frame (same aj_curl_t for direction and progress): the old and new pages butt together into one strip that has
/// moved left by q/ONE of the screen width; one memcpy per native row, no shading. Returns the logical columns to push: the
/// whole screen when the progress differs from the previous frame, else empty.
void aj_slide_frame(aj_curl_t* c, int q, uint8_t* fb, const uint8_t* old, const uint8_t* newp, int* x0, int* x1);
/// AJie：五种低重影的“换页”样式（同一个 aj_curl_t 提供方向与上一帧进度）。每一帧都是旧页与新页的二值拼接，
/// 没有纸张、阴影或灰色，适合 DU 推屏；返回要推的逻辑列范围（与上一帧进度不同则整屏，相同则空）。
/// AJie: five low-ghosting "page change" styles (the same aj_curl_t gives direction and the previous progress). Each frame
/// is a binary splice of the old and new page, no paper, shading or gray, so it suits a DU push. Returns the logical
/// columns to push: the whole screen when the progress differs from the previous frame, else empty.
typedef enum {
    AJ_WIPE_BLIND = 0,  ///< 百叶窗：竖条带各自从一侧逐步换成新页 / Venetian blind: vertical strips each turn into the new page from one side
    AJ_WIPE_CENTER,     ///< 中心展开：新页从中线向两侧展开 / Centre open: the new page opens outward from the centre line
    AJ_WIPE_LINE,       ///< 逐行擦除：新页自上而下（上一页反向）擦出 / Line wipe: the new page is wiped in from the top (bottom for previous)
    AJ_WIPE_FADE,       ///< 淡入淡出：有序点阵逐步把旧页点换成新页点 / Fade: ordered dots gradually swap old for new
    AJ_WIPE_PUSH,       ///< 上下推：新页把旧页向上（上一页向下）推走 / Push: the new page pushes the old one up (down for previous)
    AJ_WIPE_COUNT,
} aj_wipe_t;
void aj_wipe_frame(aj_curl_t* c, aj_wipe_t kind, int q, uint8_t* fb, const uint8_t* old, const uint8_t* newp, int* x0, int* x1);
/// 自动播放第 i 帧（1..n）的进度：前快后慢的缓动，首帧就能看出卷角。
/// Progress of auto-play frame i (1..n): an ease that starts quick and lands softly, so the first frame already shows the curl.
int aj_curl_ease(int i, int n);

#ifdef __cplusplus
}
#endif
