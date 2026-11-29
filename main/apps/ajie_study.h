/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 学习工具共用：PSRAM 分配、整文件读入、UTF-8、SM-2 记录与进度文件、命中区表、方块风格小部件、
 * 生僻字字体（TF 卡阅读字体）、学习数据下载（xyc0677/ajie-words 仓库 study/ 目录，多线路）。
 * 诗词、描红、卡片盒、公式速查四个页面共用；同一时间只有一个页面在用，状态都是模块级的。只在主循环任务里调用
 * （下载工作任务由本模块自己建）。
 *
 * AJie study tools shared code: PSRAM allocation, whole-file reads, UTF-8, SM-2 records and progress files, the hit
 * table, Blocks-style widgets, the rare-glyph font (the TF reading font) and study data downloads (the study/ folder
 * of the xyc0677/ajie-words repository, several mirrors). Shared by the poems, tracing, flash card and formula pages;
 * only one page uses it at a time, so state is module level. Main-loop task only (the download worker is created here).
 *
 * 冻结：TF 卡布局 /sdcard/study/{poems,hanzi,formula}；进度文件每条 8 字节，与背单词同一 SM-2 整数实现。
 * Frozen: TF layout /sdcard/study/{poems,hanzi,formula}; progress records are 8 bytes, the same integer SM-2 as words.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ajie_ui.h"
#include "app.h"
#include "epdiy.h"
#include "ttf_font.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef AJS_DIR
#define AJS_DIR "/sdcard/study"
#endif
#define AJS_POEMS_DIR AJS_DIR "/poems"
#define AJS_HANZI_DIR AJS_DIR "/hanzi"
#define AJS_FORMULA_DIR AJS_DIR "/formula"

/* ---- 内存与文件 / Memory and files ---- */

/// 优先 PSRAM。/ PSRAM first.
void* ajs_alloc(size_t n);
/// 整个文件读进 PSRAM（末尾补 0），超过 max 字节失败。/ Read a whole file into PSRAM (NUL-terminated); fails above max.
char* ajs_read_file(const char* path, size_t max, size_t* len);
bool ajs_file_exists(const char* path);
/// 逐级建目录。/ Create directories level by level.
void ajs_mkdirs(const char* path);

/* ---- UTF-8 ---- */

/// 读一个码位并前进（坏字节返回 0xFFFD）。/ Decode one code point and advance (bad bytes give U+FFFD).
int ajs_u8_next(const char** p);
/// 写一个码位，返回字节数（out 至少 5 字节）。/ Encode one code point; returns its bytes (out needs 5 bytes).
int ajs_u8_put(char* out, int cp);
int ajs_u8_count(const char* s);
/// CJK 汉字（含扩展 A 与兼容区）。/ A CJK ideograph (incl. extension A and compatibility).
bool ajs_is_hanzi(int cp);

/* ---- SM-2 ---- */

typedef struct __attribute__((packed)) {
    uint16_t due;   ///< 到期天序号 / Due day number
    uint16_t ivl;   ///< 间隔天数 / Interval in days
    uint8_t ef;     ///< EF×100−100
    uint8_t st;     ///< 高位 = 学过，低 7 位 = 连续答对 / High bit = studied, low 7 bits = repetitions
    uint16_t hash;  ///< 条目哈希 / Item hash
} ajs_rec_t;

/// 进度文件头（32 字节）。/ Progress file header (32 bytes).
typedef struct {
    uint32_t magic;
    uint16_t ver;
    uint16_t rec_size;
    uint32_t count;
    uint16_t new_per_day;  ///< 每天新学几条 / New items per day
    uint16_t day;          ///< 下面两个计数所属那天 / Day the two counters belong to
    uint16_t new_today;
    uint16_t rev_today;
    uint16_t streak;
    uint16_t last_day;
    uint32_t reserved[3];
} ajs_prg_head_t;

/// 认识 = q4，模糊 = q3，不认识 = q1（与背单词一致）。/ Know = q4, Unsure = q3, Forgot = q1 (same as words).
void ajs_sm2(ajs_rec_t* r, int q, int today);
uint16_t ajs_hash(const char* s, size_t n);
/// 读进度：哈希对不上的条目当新条目；文件缺失或变了返回 true 表示需要重写。
/// Load progress; items whose hash differs become new. Returns true when the file is missing or stale.
bool ajs_prg_load(const char* path, ajs_prg_head_t* head, ajs_rec_t* recs, int n, const uint16_t* hashes);
bool ajs_prg_save(const char* path, const ajs_prg_head_t* head, const ajs_rec_t* recs, int n);
/// 只改一条（并写回文件头）。/ Rewrite one record (and the header).
void ajs_prg_save_one(const char* path, const ajs_prg_head_t* head, const ajs_rec_t* recs, int n, int idx);
/// 跨天清今日计数。/ Reset today's counters on a new day.
void ajs_prg_roll(ajs_prg_head_t* head, int today);
/// 记一次学习（新 / 复习），顺带更新连续天数。/ Count one study (new or review) and update the streak.
void ajs_prg_count(ajs_prg_head_t* head, bool is_new, int today);
/// 今天的天序号（同背单词）。/ Today's day number (same as words).
int ajs_today(void);

/* ---- 命中区 / Hit areas ---- */

/// 进页时分配（PSRAM），离页时释放。/ Allocate on enter (PSRAM), free on exit.
void ajs_hits_init(void);
void ajs_hits_free(void);
void ajs_hits_reset(void);
void ajs_hit(EpdRect r, int id);
/// 按下点和抬手点落在同一区才算。/ Both the press and the release point must hit the same area.
int ajs_hit_tap(int x0, int y0, int x1, int y1);

/* ---- 小部件（方块扁平，纯黑白）/ Widgets (Blocks style, black and white) ---- */

/// 卡片内边距的投影偏移（方块风格 6）。/ Card shadow offset (6 in Blocks style).
int ajs_shade(void);
void ajs_button(uint8_t* fb, EpdRect r, const char* label, bool primary, int id);
void ajs_center_note(uint8_t* fb, int cy, aj_icon_t icon, const char* title, const char* sub);
void ajs_meter(uint8_t* fb, EpdRect r, int num, int den, bool dark);
void ajs_tag(uint8_t* fb, int x, int y, const char* t, bool dark);
/// 1px 虚线（横或竖），dash 为段长。/ 1px dashed line, horizontal or vertical; dash is the segment length.
void ajs_dash_h(uint8_t* fb, int x, int y, int w, int dash);
void ajs_dash_v(uint8_t* fb, int x, int y, int h, int dash);
/// 步进器卡片：标签、值、“−/+”两个键（id_minus 与 id_minus+1）。/ Stepper card: label, value, minus/plus (id_minus, id_minus+1).
void ajs_stepper(uint8_t* fb, int y, const char* label, int value, int id_minus);

/* ---- 生僻字字体 / Rare-glyph font ---- */

/// 内置字库只有 GB2312 一级汉字：系统字体是内置而阅读字体在 TF 卡上时，改用阅读字体画（缺字它再回退内置）。
/// The built-in font has only GB2312 level-1 Hanzi: with a built-in system font and a TF reading font, draw with the
/// reading font (which itself falls back to built-in).
typedef struct { ttf_scope_t sc; bool on; } ajs_font_t;
void ajs_font_begin(ajs_font_t* f);
void ajs_font_end(ajs_font_t* f);

/* ---- 下载 / Downloads ---- */

typedef enum {
    AJS_DL_IDLE = 0,
    AJS_DL_NO_WIFI,     ///< 没存过 Wi-Fi / No saved Wi-Fi
    AJS_DL_CONNECTING,
    AJS_DL_RUNNING,
    AJS_DL_OK,
    AJS_DL_FAILED,
    AJS_DL_CANCELLED,
    AJS_DL_NO_SPACE,
} ajs_dl_state_t;

/// 开始下载一组文件：rel 是仓库 study/ 下的相对路径（如 "poems/tang300.tsv"），存到 AJS_DIR 下同名路径。
/// 失败（没卡、空间不足、Wi-Fi 起不来）返回 false 并在 msg 里写原因。kb 是总大小估计（进度条用）。
/// Start downloading files; rel is a path under the repository's study/ (e.g. "poems/tang300.tsv") saved to the same
/// path under AJS_DIR. Returns false with a reason in msg (no card, no space, Wi-Fi failed). kb estimates the size.
bool ajs_dl_begin(const char* const* rel, int n, int kb, char* msg, size_t msg_n);
/// 每轮调一次：推进连接、建工作任务；返回当前状态（OK/FAILED/... 只返回一次，之后回到 IDLE）。
/// Call every tick: advances the connection and starts the worker; returns the state (final states once, then IDLE).
ajs_dl_state_t ajs_dl_poll(int64_t now_ms);
/// 进度有明显变化、该重画了。/ Progress changed enough to redraw.
bool ajs_dl_should_redraw(int64_t now_ms);
void ajs_dl_cancel(void);
bool ajs_dl_cancelling(void);
/// 离页：取消并等工作任务收尾，再断网。/ Leaving: cancel, join the worker, then disconnect.
void ajs_dl_stop(void);
bool ajs_dl_active(void);
/// 画下载页（连接中 / 进度），取消键 id。/ Draw the download page (connecting / progress) with a cancel button id.
void ajs_dl_render(uint8_t* fb, const char* title, int cancel_id);
/// 下载结果的提示语。/ A notice for a final state.
const char* ajs_dl_message(ajs_dl_state_t st);

/* ---- 页面之间 / Between pages ---- */

/// 诗词页让描红页打开这段文字里的汉字（下次进入描红时生效）。/ The poems page asks tracing to open these Hanzi.
void ajs_hanzi_request(const char* title, const char* text);
/// 描红页取走请求（取后清空）。/ Tracing takes the request (cleared after).
bool ajs_hanzi_take(char* title, size_t tn, char** text);

extern const app_desc_t app_ajie_poems;
extern const app_desc_t app_ajie_hanzi;
extern const app_desc_t app_ajie_flashcards;
extern const app_desc_t app_ajie_formula;

#ifdef __cplusplus
}
#endif
