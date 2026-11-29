/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读器增强（思路来自 CrossMux，MIT）：AJie 风格的工具栏、阅读设置面板、读完卡片、
 * 目录/书签列表、书签角标、状态行、阅读辅助线、提示条，以及截图和阅读偏好（NVS 命名空间 "ajread"）。
 * 这里只画 framebuffer、算命中区和读写偏好/截图文件；阅读状态由 app_book.c 持有并传进来。
 *
 * AJie reader extras (ideas from CrossMux, MIT): AJie-style toolbar, reading settings sheet,
 * end-of-book card, TOC/bookmark list, bookmark ribbon, status line, reading guide lines, toast,
 * plus screenshots and reader preferences (NVS namespace "ajread"). This file only paints the
 * framebuffer, computes hit areas and reads/writes preferences and screenshot files; app_book.c
 * owns the reading state and passes it in.
 *
 * 冻结：白底黑线，不用灰字和浅灰填充（墨水屏上看不见）；只在主循环或已加绘制锁的预渲染里调用。
 * Frozen: White background and black strokes, no gray text or light-gray fills (invisible on e-ink);
 * call from the main loop or from the locked preparation task only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epdiy.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 偏好 / Preferences ---- */

/// 状态行显示项（位掩码）。/ Status line items (bit mask).
#define AJ_RX_ST_CLOCK 0x01
#define AJ_RX_ST_BATTERY 0x02
#define AJ_RX_ST_CHAPTER 0x04
#define AJ_RX_ST_PAGE 0x08
#define AJ_RX_ST_PCT 0x10
#define AJ_RX_ST_BAR 0x20      ///< 页脚进度条 / Footer progress track
#define AJ_RX_ST_HEADER 0x40   ///< 页眉（书名 + 章节）/ Header (book title + chapter)
/// 页脚各项；全关即沉浸，正文向下多排一两行。/ Footer items; all off is immersive and the body gains a line or two.
#define AJ_RX_ST_FOOTER (AJ_RX_ST_CLOCK | AJ_RX_ST_BATTERY | AJ_RX_ST_CHAPTER | AJ_RX_ST_PAGE | AJ_RX_ST_PCT | AJ_RX_ST_BAR)
#define AJ_RX_ST_ALL (AJ_RX_ST_FOOTER | AJ_RX_ST_HEADER)
#define AJ_RX_ST_DEFAULT AJ_RX_ST_FOOTER

/// 页脚“剩余”提示：0 关，1 本章剩余页数，2 本章剩余分钟，3 全书剩余分钟（默认 1，随逐书排版）。
/// Footer "remaining" hint: 0 off, 1 pages left in the chapter, 2 minutes left in the chapter, 3 minutes left in the book.
int aj_rx_remain_mode(void);
/// 仅滑动翻页：点击左/右区不翻页，滑动、按键、电源键照常，中间区点击仍呼出工具栏（随逐书排版）。
/// Swipe-only turning: taps in the left/right zones do not turn; swipes, keys and the power key still do; the middle zone still opens the toolbar.
bool aj_rx_swipe_only(void);

/// 阅读辅助线样式。/ Reading guide line styles.
typedef enum { AJ_RX_GUIDE_OFF = 0, AJ_RX_GUIDE_SOLID, AJ_RX_GUIDE_DASHED, AJ_RX_GUIDE_DOTTED, AJ_RX_GUIDE_COUNT } aj_rx_guide_t;

/// 进入阅读器时读一次 NVS。/ Read NVS once when entering the reader.
void aj_rx_prefs_load(void);
/// 开机注册“删书时清按书数据”的钩子（书架里删书时阅读器还没加载过）。/ Register the "clear per-book data on delete" hook at boot (the reader has not loaded yet when a book is deleted from the shelf).
void aj_rx_register_forget_hook(void);
uint8_t aj_rx_status_mask(void);
void aj_rx_toggle_status(uint8_t bit);
aj_rx_guide_t aj_rx_guide(void);
void aj_rx_cycle_guide(void);
const char* aj_rx_guide_name(aj_rx_guide_t g);
/// 页脚有任何一项开着。/ Any footer item is on.
bool aj_rx_footer_on(void);
bool aj_rx_header_on(void);

/// 翻页动画：关（即时出页）/ 仿真翻页（默认：旧页从一侧卷起露出白背面、下面逐渐露出新页，点按自动播放，
/// 横向拖动时卷角跟手；连续快速翻页自动跳过动画）。旧的“跟手揭开”已并入仿真翻页的拖动。
/// Page-turn animation: off (the page appears at once) / curl (the default: the old page curls up from one side
/// showing its white back while the new page shows beneath; taps auto-play it, a sideways drag makes the corner
/// follow the finger; rapid turns skip it). The old "follow reveal" became the curl's drag.
/// 滑动（新默认）：旧页字迹整体向翻页方向滑出、新页字迹从另一侧滑入（页与页首尾相接，不画纸张阴影）。
/// Slide (the new default): the old page's ink slides out in the turn direction while the new page's ink slides in from the
/// other side (pages butt together; no paper shading).
typedef enum { AJ_RX_ANIM_OFF = 0, AJ_RX_ANIM_CURL, AJ_RX_ANIM_SLIDE, AJ_RX_ANIM_RIPPLE, AJ_RX_ANIM_WIPE, AJ_RX_ANIM_COUNT } aj_rx_anim_t;
aj_rx_anim_t aj_rx_anim(void);
/// 仿真翻页速度：快（默认：卷起约 30%、65% 两个关键帧后直接落定，点按到翻完约 0.45 s）/ 标准（8 帧，约 0.9 s）。
/// 设置面板里与开关合成一行三档：关 / 仿真翻页·快 / 仿真翻页·标准。
/// Curl speed: fast (default: two keyframes at about 30% and 65% curled, then the landing; about 0.45 s from tap to
/// done) / standard (8 frames, about 0.9 s). The sheet shows one three-step row: off / curl fast / curl standard.
bool aj_rx_anim_fast(void);
/// AJ_RX_ANIM_WIPE 时的样式序号 0..4（百叶窗/中心展开/逐行擦除/淡入淡出/上下推，对应 aj_wipe_t），否则 -1。/ The style index 0..4 for AJ_RX_ANIM_WIPE (an aj_wipe_t), else -1.
int aj_rx_wipe_kind(void);
/// 工具栏盖住的上下两条（逻辑坐标，全宽）；中间正文不变。/ The two bands the toolbar covers (logical coords, full width); the body between stays.
void aj_rx_toolbar_bands(EpdRect* top, EpdRect* bottom);
/// 阅读刷新方式（与系统“刷新方式”分开，按用户存）。每种都是“每页只变一次”：
///   清晰文字：正文按阈值成纯黑白，完整 DU 一步到位（约 230 ms，不模糊不闪）；有插图的页改走 GL16。
///   灰阶平滑（默认，rd4 起）：保留抗锯齿灰阶，一次 GL16 只换变化像素（约 430 ms，同 KOReader/Kindle 的 partial）。
///   每页全刷：每页 GC16（闪一下，最干净）。
///   极速：纯黑白 + 8 帧跟随 DU（约 100 ms，残影多些，整屏刷新间隔最多 4 页）。
/// Reader refresh mode (separate from the system refresh profile, stored per user). Each changes the page only once:
///   crisp text: the body is thresholded to pure black and white and one complete DU lands it (~230 ms,
///   no blur, no flash); pages with illustrations use GL16. smooth gray (the default since rd4): antialiased grays with one GL16 over the
///   changed pixels (~430 ms, like KOReader/Kindle partial). flash every page: GC16 per page. fast: black and white
///   with the 8-frame follow DU (~100 ms, more ghosting; full refresh at most every 4 pages).
typedef enum { AJ_RX_RF_TEXT = 0, AJ_RX_RF_GRAY, AJ_RX_RF_FLASH, AJ_RX_RF_FAST, AJ_RX_RF_QUICK, AJ_RX_RF_COUNT } aj_rx_refresh_t;
aj_rx_refresh_t aj_rx_refresh(void);
/// 循环到下一种并存 NVS（工具栏“刷新”按钮用）。/ Cycle to the next mode and persist it (the toolbar button).
void aj_rx_cycle_refresh(void);
/// 完整名（设置面板）与短名（工具栏格子）。/ Full name (settings sheet) and short name (toolbar tile).
const char* aj_rx_refresh_name(aj_rx_refresh_t m);
const char* aj_rx_refresh_short(aj_rx_refresh_t m);
/// 正文按纯黑白出图（清晰文字、极速）。/ The body is drawn pure black and white (crisp text, fast).
bool aj_rx_refresh_binary(void);
/// 极速（先黑白后细化，默认）：翻页先落黑白帧，停手约 1 秒后再灰阶细化。/ Quick (default): turns land a binary frame first, a gray refinement follows about a second after the reader stops.
bool aj_rx_refresh_quick(void);
/// 整屏刷新（GC16 闪一下清残影）间隔页数：1 / 3 / 6（默认）/ 10，0 表示从不；极速模式最多 4 页。
/// Pages between full flashing refreshes (GC16 clears ghosting): 1 / 3 / 6 (default) / 10; 0 means never; at most 4 in fast mode.
int aj_rx_flash_every(void);
/// 换章时整屏刷新一次（默认开，KOReader 也有类似选项）。/ Flash once on a chapter change (on by default, as KOReader offers).
bool aj_rx_chapter_flash(void);

/* ---- 页脚几何（页脚贴底，正文紧接其上）/ Footer geometry (footer hugs the bottom, body sits right above) ---- */

/// 页脚区上沿（32 对齐，供分区刷新）；页脚全关时为屏高。/ Footer band top (32-aligned for split refresh); screen height when off.
int aj_rx_footer_top(void);
/// 正文版心下沿：页脚开时紧贴页脚区上方，全关时距底约一个页边距。
/// Body bottom: right above the footer band when on, about one side margin from the bottom when off.
int aj_rx_body_bottom(void);
/// 状态行矩形（左右与正文页边对齐，距底约 14 px）。/ Status line rect (aligned with the body margins, ~14 px from the bottom).
EpdRect aj_rx_footer_line(void);
/// 进度条矩形：y 为粗条顶，章节刻度上下各伸 3 px。/ Progress track rect: y is the thick bar top; chapter ticks reach 3 px beyond.
EpdRect aj_rx_footer_track(void);

/// 排版：行距（字号百分比）、段间距（行距百分比）、页边距（像素）、首行缩进。
/// Typesetting: line pitch (percent of size), paragraph gap (percent of pitch), side margin (px), first-line indent.
int aj_rx_line_pct(void);
int aj_rx_para_pct(void);
int aj_rx_margin_px(void);
bool aj_rx_indent(void);
/// AJie 排版扩展 / AJie typesetting extras：首行缩进字数 0..3、上下边距额外像素、字距像素、阅读字体额外加粗（px×100）、各开关。
int aj_rx_indent_em(void);
int aj_rx_margin_tb_px(void);
int aj_rx_track_px(void);
int aj_rx_weight_add(void);
bool aj_rx_justify(void);
bool aj_rx_kinsoku(void);
/// 孤行寡行控制（页尾不留段首孤行、页首不留段末寡行、标题不落页尾），默认开。/ Widow-orphan control, default on.
bool aj_rx_widow(void);
bool aj_rx_hang(void);
bool aj_rx_autospace(void);
bool aj_rx_autofmt(void);

/* ---- 自动翻页 / Auto page turn ---- */

#define AJ_RX_AUTO_STEPS 4
/// 第 step 档每分钟页数（0 为关）。/ Pages per minute for a step (0 = off).
int aj_rx_auto_ppm(int step);

/* ---- 阅读状态（由 app_book 填）/ Reader state (filled by app_book) ---- */

typedef struct {
    const char* book_title;     ///< 书名（EPUB 书名或文件名）/ Book title (EPUB title or file name)
    const char* chapter_title;  ///< 当前章节名 / Current chapter title
    int page, pages;            ///< 本章第几页（从 0）与已排页数 / Page in chapter (0-based) and paginated pages
    bool pages_final;           ///< 本章排版是否完成 / Whether the chapter is fully paginated
    int pct;                    ///< 全书百分比 / Whole-book percent
    int px;                     ///< 正文字号 / Body font size
    bool bookmarked;            ///< 当前页有书签 / Current page has a bookmark
    int auto_step;              ///< 自动翻页档位 / Auto-turn step
    bool shake;                 ///< 晃动翻页开 / Shake turning on
    bool direct;                ///< 直开模式（书架项显示「返回」）/ Direct mode (shelf item reads "Back")
    bool save_failed;           ///< 进度未保存 / Progress not saved
    const char* plan;           ///< AJie：阅读计划今日进度（页脚左侧，代替章节名），NULL 无 / AJie: today's plan progress, NULL none
    int remain_pages;           ///< 本章剩余页数，-1 未知 / Pages left in the chapter, -1 unknown
    int remain_ch_min;          ///< 本章剩余分钟，-1 未知 / Minutes left in the chapter, -1 unknown
    int remain_book_min;        ///< 全书剩余分钟，-1 未知 / Minutes left in the book, -1 unknown
} aj_rx_state_t;

/* ---- 工具栏 / Toolbar ---- */

/// 按显示顺序排列（4 列 × 3 行）。/ In display order (4 columns by 3 rows).
typedef enum {
    AJ_RX_T_TOC = 0,    ///< 目录 / Contents
    AJ_RX_T_BOOKMARK,   ///< 加 / 删书签 / Add or remove bookmark
    AJ_RX_T_NOTES,      ///< 书摘列表 / Highlights and notes list
    AJ_RX_T_FIND,       ///< 全书搜索 / Full-book search
    AJ_RX_T_SMALLER,    ///< 字号减 / Smaller text
    AJ_RX_T_BIGGER,     ///< 字号加 / Bigger text
    AJ_RX_T_AUTO,       ///< 自动翻页档位 / Auto-turn step
    AJ_RX_T_SETTINGS,   ///< 阅读设置 / Reading settings
    AJ_RX_T_SHOT,       ///< 截图 / Screenshot
    AJ_RX_T_SHAKE,      ///< 晃动翻页 / Shake turning
    AJ_RX_T_REFRESH,    ///< 刷新方式（点一下换下一种并全刷一次）/ Refresh mode (a tap cycles it and flashes once)
    AJ_RX_T_SHELF,      ///< 书架 / 返回 / Shelf or back
    AJ_RX_T_COUNT,
} aj_rx_tool_t;

/// 顶部书名卡 + 底部图标格。/ Top title card plus the bottom icon grid.
void aj_rx_draw_toolbar(uint8_t* fb, const aj_rx_state_t* st);
/// 命中工具项返回 aj_rx_tool_t，否则 -1；落在工具栏卡片空白处返回 -2。/ Tool index on hit, -1 otherwise, -2 on blank toolbar card area.
int aj_rx_toolbar_hit(int x, int y, EpdRect* rect);

/* ---- 状态行 / Status line ---- */

/// 在 line 里按偏好画一行：左章节名，右页码/百分比/时间/电量和自动翻页标记。
/// Paint one line in `line` per preferences: chapter left; page, percent, clock, battery and the auto-turn mark right.
void aj_rx_draw_status(uint8_t* fb, EpdRect line, const aj_rx_state_t* st);

/// 页眉：左书名，右章节名。/ Header: book title left, chapter right.
void aj_rx_draw_header(uint8_t* fb, EpdRect line, const aj_rx_state_t* st);

/* ---- 阅读设置面板 / Reading settings sheet ---- */

/// AJie 刷新改版：四页——「显示」页眉页脚，「排版」行距边距缩进段距和辅助线，「翻页」刷新方式、翻页动画、
/// 整屏刷新间隔与换章全刷，「功能」见下。/ AJie refresh revision: four tabs - Display, Layout (pitch, margins, indent,
/// paragraph gap, guides), Turning (refresh mode, animation, full-refresh interval, chapter flash) and More.
/// 每页的行把卡片铺满（行高按行数均分）。/ Each tab's rows fill the card (row height shared out by row count).
/// AJie 阅读二期加第三页「功能」：竖排、简繁、生词释义、阅读计划、屏幕方向、锁定触摸（由 app_book 执行）。
/// AJie reading phase 2 adds a third tab "More": vertical text, Chinese conversion, glosses, reading plan,
/// orientation and touch lock (carried out by app_book).
typedef enum {
    AJ_RX_S_TAB_SHOW = 0, AJ_RX_S_TAB_TYPE, AJ_RX_S_TAB_FMT, AJ_RX_S_TAB_TURN, AJ_RX_S_TAB_MORE,
    AJ_RX_S_PRESET, AJ_RX_S_CHAPTER, AJ_RX_S_PAGE, AJ_RX_S_PCT, AJ_RX_S_CLOCK, AJ_RX_S_BATTERY, AJ_RX_S_BAR, AJ_RX_S_HEADER, AJ_RX_S_REMAIN,
    // 排版页：行距 页边距 上下边距 首行缩进 段间距 字距 字重 辅助线 / Layout tab
    AJ_RX_S_LINE, AJ_RX_S_MARGIN, AJ_RX_S_MTB, AJ_RX_S_INDENT, AJ_RX_S_PARA, AJ_RX_S_TRACK, AJ_RX_S_WEIGHT, AJ_RX_S_GUIDE,
    // 版式页：自动排版 两端对齐 避头尾 悬挂标点 中西文间距 + 逐书保存 / Format tab
    AJ_RX_S_AUTOFMT, AJ_RX_S_JUSTIFY, AJ_RX_S_KINSOKU, AJ_RX_S_HANG, AJ_RX_S_AUTOSPACE, AJ_RX_S_WIDOW,
    AJ_RX_S_BOOKSAVE, AJ_RX_S_BOOKDEF, AJ_RX_S_BOOKRESET,
    AJ_RX_S_REFRESH, AJ_RX_S_ANIM, AJ_RX_S_FLASH, AJ_RX_S_CHFLASH, AJ_RX_S_TAPZONE, AJ_RX_S_SWIPEONLY,
    AJ_RX_S_VERT, AJ_RX_S_ZH, AJ_RX_S_GLOSS, AJ_RX_S_PLAN, AJ_RX_S_ROT, AJ_RX_S_LOCK, AJ_RX_S_BG,
    AJ_RX_S_DONE,
    AJ_RX_S_COUNT,
} aj_rx_sheet_item_t;

/// aj_rx_sheet_apply 的结果位。/ Result bits of aj_rx_sheet_apply.
#define AJ_RX_SA_CLOSE 0x01   ///< 关面板 / Close the sheet
#define AJ_RX_SA_SHEET 0x02   ///< 整张面板要重画（换页签、套用预设）/ Redraw the whole sheet (tab switch, preset)
#define AJ_RX_SA_LAYOUT 0x04  ///< 排版变了，要重新分页 / Typesetting changed; repaginate
#define AJ_RX_SA_FOOTER 0x08  ///< 页眉页脚像素变了 / Header or footer pixels changed
#define AJ_RX_SA_APP 0x10     ///< 「功能」页的项，由 app_book 执行 / A "More" item that app_book carries out
#define AJ_RX_SA_REPAINT 0x20 ///< 刷新方式变了：关面板时整页按新方式重画 / Refresh mode changed: repaint the page on close
#define AJ_RX_SA_PAGE 0x40    ///< 阅读背景变了：整页重画，不重排 / Reading background changed: redraw the whole page without repaginating

/// 「功能」页显示当前这本书的计划天数（0 未设）。/ The "More" tab shows this book's planned days (0 none).
void aj_rx_sheet_set_plan(int days);

/// 每次打开面板先回到「显示」页。/ Each opening starts on the Display tab.
void aj_rx_sheet_reset(void);
void aj_rx_draw_sheet(uint8_t* fb);
EpdRect aj_rx_sheet_rect(void);
/// 命中项返回 aj_rx_sheet_item_t；卡片内空白 -1；卡片外 -2。/ Item on hit; -1 blank inside the card; -2 outside.
int aj_rx_sheet_hit(int x, int y, EpdRect* rect);
/// 点了某项就改偏好并存 NVS，返回 AJ_RX_SA_* 位。/ Apply a tapped item and persist it; returns AJ_RX_SA_* bits.
int aj_rx_sheet_apply(int item);

/* ---- 阅读背景 / Reading background ----
 * 白底 / 方格（稿纸式十字刻度）/ 图片边框（TF 卡 /sdcard/.ajie/borders/ 里的第一张图，没有就用内置方块边框），后两种各有浅中深三档。
 * 随“逐书排版”按书保存。全部纯黑白实现、不用灰色填充：方格的十字只画在周围完全是白底的地方，所以不碰字。
 * White / grid (manuscript-paper crosses) / image border (the first picture in /sdcard/.ajie/borders/ on the card, a built-in
 * block frame without one); the last two have light / medium / deep steps. Saved per book with the typesetting. Pure black and
 * white, no gray fills: grid crosses go only where everything around is white, so they never touch the text. */
/// 0 白底，1..3 方格 浅/中/深，4..6 边框 浅/中/深。/ 0 plain, 1..3 grid light/medium/deep, 4..6 border light/medium/deep.
int aj_rx_bg(void);
/// 正文之前画边框（w、h 是当前旋转后的页面尺寸）。/ Draw the border before the body (w, h are the current rotated page size).
void aj_rx_bg_pre(uint8_t* fb, int w, int h);
/// 正文、页眉页脚画完后画方格十字（只落在四周全白的地方）。/ After the body, header and footer: grid crosses (only where all around is white).
void aj_rx_bg_post(uint8_t* fb, int w, int h);
/// 退出阅读器时放掉边框缓存。/ Free the border cache when leaving the reader.
void aj_rx_bg_release(void);

/* ---- 逐书排版、点击分区、注释卡 / Per-book typesetting, tap zones, note card ---- */

/// 打开一本书时调用：先读全局偏好，再用这本书独立保存的排版（如果有）覆盖。
/// Call when a book opens: read the global prefs, then overlay the book's own saved typesetting if it has one.
void aj_rx_book_bind(const char* path);
/// 当前这本书有独立排版。/ This book has its own typesetting.
bool aj_rx_book_custom(void);

/// 点击分区：3 列 × 3 行，每格一个动作。/ Tap zones: 3 columns by 3 rows, one action per cell.
typedef enum { AJ_RX_TZ_NONE = 0, AJ_RX_TZ_PREV, AJ_RX_TZ_NEXT, AJ_RX_TZ_MENU, AJ_RX_TZ_COUNT } aj_rx_tz_t;
/// 第 row 行第 col 列的动作（均为 0..2，竖排从右往左时由调用方把列镜像）。/ Action of a cell (0..2 each; the caller mirrors columns for right-to-left text).
int aj_rx_tz_action(int col, int row);
/// 分区编辑卡：画、命中、套用。命中返回 0..8 格子，9 恢复默认，10 完成，卡内空白 -1，卡外 -2。
/// Zone editor card: draw, hit, apply. Hit returns cell 0..8, 9 reset, 10 done, -1 blank inside, -2 outside.
void aj_rx_tz_draw(uint8_t* fb);
EpdRect aj_rx_tz_rect(void);
int aj_rx_tz_hit(int x, int y, EpdRect* rect);
void aj_rx_tz_apply(int item);

/// 注释（脚注）卡：底部一张卡，显示注释文字，点任意处关闭。/ Footnote card: a card near the bottom showing the note text; any tap closes it.
void aj_rx_draw_note(uint8_t* fb, const char* text);
EpdRect aj_rx_note_rect(void);

/* ---- 读完卡片 / End-of-book card ---- */

typedef enum { AJ_RX_E_NEXT = 0, AJ_RX_E_SHELF, AJ_RX_E_STAY, AJ_RX_E_COUNT } aj_rx_end_item_t;

/// next_title 为 NULL 表示没有下一本。/ next_title NULL means no next book.
void aj_rx_draw_end(uint8_t* fb, const char* book_title, const char* next_title, bool direct);
int aj_rx_end_hit(int x, int y, bool has_next, EpdRect* rect);
/// 同步冲突卡：画法同读完卡片；命中仍用 aj_rx_end_hit(x, y, false, …)：AJ_RX_E_SHELF = 跳转，AJ_RX_E_STAY = 留在这里。
/// Sync conflict card: drawn like the end card; hits use aj_rx_end_hit(x, y, false, ...): AJ_RX_E_SHELF = jump, AJ_RX_E_STAY = stay.
void aj_rx_draw_sync(uint8_t* fb, const char* book_title, const char* device, int remote_pct, const char* when, int local_pct);

/* ---- 目录 / 书签列表 / Contents and bookmark list ---- */

/// 一屏行数：列表从标签下一直铺到底栏上方。/ Rows per screen: the list runs from below the tabs to just above the bottom bar.
#define AJ_RX_LIST_ROWS 11
/// 一行的文字：main 主文字，sub 第二行（可空），right 右侧小字。/ Row text: main, optional second line, small right note.
typedef void (*aj_rx_row_fn)(int index, char* main, size_t main_n, char* sub, size_t sub_n, char* right, size_t right_n, void* user);
typedef struct {
    const char* title;   ///< 书名 / Book title
    bool bookmarks;      ///< 当前是书签页 / Bookmarks tab active
    int bookmark_count;  ///< 书签数（标签上显示）/ Bookmark count shown on the tab
    bool notes;          ///< 当前是书摘页（优先于 bookmarks）/ Notes tab active (wins over bookmarks)
    int note_count;      ///< 书摘数（标签上显示）/ Note count shown on the tab
    bool book_font;      ///< 行文字用阅读字体画（书里摘出来的字）/ Draw row text with the reading font (text from the book)
    int count;           ///< 本列表条数 / Rows in this list
    int leaf;            ///< 第几屏 / Screen index
    int current;         ///< 高亮的条目（当前章），-1 无 / Highlighted index (current chapter), -1 none
    const char* empty;   ///< 空列表提示 / Empty-list note
} aj_rx_list_t;

void aj_rx_draw_list(uint8_t* fb, const aj_rx_list_t* list, aj_rx_row_fn row, void* user);
/// 与 app_book 目录行同一几何。/ Same geometry as app_book's TOC rows.
EpdRect aj_rx_list_row_rect(int row);
/// 0 目录，1 书签，2 书摘。/ 0 contents, 1 bookmarks, 2 notes.
#define AJ_RX_TABS 3
EpdRect aj_rx_tab_rect(int tab);

/* ---- 小部件 / Small pieces ---- */

/// 右上角书签角标（右页边里，不压正文）。/ Top-right bookmark ribbon (inside the right margin, clear of text).
void aj_rx_draw_ribbon(uint8_t* fb);
/// 扫描 body 里的正文行，在每行下面画辅助线。/ Scan text rows in body and draw a guide under each one.
void aj_rx_draw_guides(uint8_t* fb, EpdRect body, int px, aj_rx_guide_t style);
/// 灰度图（255 白）等比缩进 box（不放大）居中，4×4 有序抖动到 16 级画进正文。
/// Fit an 8-bit gray image (255 white) into box without upscaling, centered, Bayer-dithered to 16 levels.
void aj_rx_blit_image(uint8_t* fb, EpdRect box, const uint8_t* px, int w, int h);
EpdRect aj_rx_toast_rect(void);
/// 把矩形里的像素黑白反转（选词、搜索命中用）。/ Invert the pixels in a rectangle (selection and search hits).
void aj_rx_invert(uint8_t* fb, EpdRect r);
void aj_rx_draw_toast(uint8_t* fb, const char* msg);

/* ---- 截图 / Screenshot ---- */

/// 把竖屏 684x1216 的 framebuffer 存成 16 级灰度 BMP 到 /sdcard/screenshots/ajie-YYYYMMDD-HHMMSS.bmp。
/// Save the portrait 684x1216 framebuffer as a 16-gray BMP at /sdcard/screenshots/ajie-YYYYMMDD-HHMMSS.bmp.
esp_err_t aj_rx_screenshot(const uint8_t* fb, char* out_name, size_t n);

/* ---- app_book.c 提供 / Provided by app_book.c ---- */

/// 自动翻页正在进行（主循环可据此不计空闲休眠）。/ Auto turning is running (the loop may skip idle sleep).
bool app_book_auto_turn_active(void);
/// AJie：阅读时锁定了触摸（主循环据此把三键交给阅读器，好用按键翻页和长按中键解锁）。
/// AJie: touch is locked while reading (the loop then hands all three keys to the reader for turning and unlocking).
bool app_book_touch_locked(void);

#ifdef __cplusplus
}
#endif
