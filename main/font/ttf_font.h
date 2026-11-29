/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 可变 TTF 字形缓存：卡上字体或内置子集，按字重光栅化后画到 framebuffer。
 * 两个字体槽：系统槽（界面）和阅读槽（正文）。绘制/测量函数用调用任务的“当前槽”，
 * 默认系统槽；正文排版和绘制用 ttf_use_slot / ttf_scope_* 切到阅读槽。
 * 旧的单字体接口（ttf_font_open/path/is_builtin/display_name）指阅读槽。
 *
 * Variable TTF glyph cache: SD fonts or the built-in subset, rasterized
 * at the current weight onto the framebuffer.
 * Two font slots: system (UI) and reading (body text). Draw/measure calls use
 * the calling task's current slot, system by default; body layout and drawing
 * switch to the reading slot with ttf_use_slot / ttf_scope_*. The legacy
 * single-font calls (ttf_font_open/path/is_builtin/display_name) mean the reading slot.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "epdiy.h"
#include "esp_err.h"

#define TTF_SIZE_SMALL 0
#define TTF_SIZE_LARGE 1

#define TTF_FONT_MAX 24
#define TTF_FONT_NAME_MAX 64
#define TTF_FONT_PATH_MAX 160

/// 字体槽。/ Font slots.
#define TTF_SLOT_SYS 0
#define TTF_SLOT_READ 1
#define TTF_SLOT_COUNT 2
/// 系统字体文件上限：常驻内存，大字体留给阅读槽。/ System font file cap: it stays resident; big fonts are for reading.
#define TTF_SYS_MAX_BYTES (6u * 1024u * 1024u)

typedef struct {
    char name[TTF_FONT_NAME_MAX];
    char path[TTF_FONT_PATH_MAX];
    uint32_t size;  ///< 文件字节，0 = 未知 / File bytes, 0 = unknown
} ttf_font_item_t;

typedef struct {
    uint32_t glyphs;
    uint32_t hits;
    uint32_t misses;
    int64_t read_us;
    int64_t raster_us;
    int64_t total_us;
} ttf_bench_stats_t;

/// 一段代码里持续用某个槽并持有它的锁，内层 ttf_* 调用只做递归加锁。
/// Use a slot for a stretch of code holding its lock; inner ttf_* calls only re-enter it.
typedef struct {
    int prev_slot;
    void* face;
    void* prev_face;
} ttf_scope_t;

#define TTF_FONT_BUILTIN "builtin"

/* ---- 出字清晰度（色调曲线 + 加粗 + 二值）/ Text clarity (tone curve + embolden + binary) ----
 * SPDX-FileCopyrightText: 2026 ajie（本节 / this section）
 * stb_truetype 给的是 8 位覆盖率 c（0..255）。旧实现对所有字一律 ink = c^0.6，低覆盖率的“绒边”也被抬成
 * 可见的浅灰，在 16 级墨水屏（实际约 11 级可分辨）上就是一圈发虚的灰边，DU 之后还会被阈值推成锯齿。
 * 现在按槽配置：
 *   ink = clamp((c' - lo) / (hi - lo), 0, 1) ^ gamma，c' 是可选加粗后的覆盖率；
 *   低于 lo 的绒边直接变白、高于 hi 的直接满墨，中间段才是灰；量化到 16 级时四舍五入（旧实现截断，偏浅）。
 *   加粗：光栅化时做 0..0.6 px 的分数膨胀（c' = c + d·max(四邻)），给细笔画和非可变字体补重量，进字形缓存。
 *   二值：覆盖率（加粗后）≥ threshold 落前景色，否则不画；DU/A2 一步到位，没有“先糊后清”。
 * stb_truetype yields 8-bit coverage c. The old code mapped every glyph with ink = c^0.6, lifting the faint
 * fringe into visible light gray: on a 16-level panel (~11 distinguishable) that reads as a soft halo, and DU
 * then thresholds it into jaggies. Now per slot: ink = clamp((c' - lo)/(hi - lo))^gamma with c' the optionally
 * emboldened coverage; fringe below lo goes white, above hi goes solid, only the middle stays gray, and the
 * 16-level quantization rounds (the old code truncated toward the background). Embolden is a fractional
 * 0..0.6 px dilation at raster time (c' = c + d·max4(neighbors)), cached with the glyph. Binary inks fg where
 * c' >= threshold, nothing else, so a DU/A2 push is final in one step.
 */
typedef enum {
    TTF_RENDER_SOFT = 0,   ///< 柔和：接近旧观感，灰边多 / Soft: close to the old look, more gray edge
    TTF_RENDER_STANDARD,   ///< 标准：去掉最淡的绒边 / Standard: drops the faintest fringe
    TTF_RENDER_SHARP,      ///< 锐利：窄灰边 + 0.2 px 加粗（界面默认）/ Sharp: narrow gray edge + 0.2 px embolden (UI default)
    TTF_RENDER_BW,         ///< 纯黑白：阈值二值（DU 一步到位）/ Binary: thresholded (final in one DU)
    TTF_RENDER_COUNT,
} ttf_render_mode_t;

/// 一套出字参数。0..255 的覆盖率刻度。/ One set of render parameters, on the 0..255 coverage scale.
typedef struct {
    uint8_t lo;            ///< 覆盖率 ≤ lo → 不着墨 / Coverage <= lo inks nothing
    uint8_t hi;            ///< 覆盖率 ≥ hi → 满墨（须 > lo）/ Coverage >= hi is solid (must be > lo)
    uint8_t gamma_x100;    ///< 中段伽马 ×100（100 = 线性，<100 加深）/ Mid-ramp gamma x100 (100 linear, <100 darker)
    uint8_t embolden_x100; ///< 加粗 px×100（0..60）/ Embolden in px x100 (0..60)
    uint8_t threshold;     ///< 二值阈值（bw 或 *_bw 调用时用）/ Binary threshold (bw or the *_bw calls)
    bool bw;               ///< 整槽按二值出字 / The whole slot renders binary
} ttf_tone_t;

/// 预设参数。/ Preset parameters.
void ttf_tone_preset(ttf_render_mode_t mode, ttf_tone_t* out);
/// 给槽设预设模式（立即生效，只影响之后的绘制；加粗变化会自动换用对应缓存）。
/// 默认：系统槽 SHARP、阅读槽 STANDARD。阅读器做“清晰文字”时可临时设 BW，用完用 ttf_get_render_mode 记下的值恢复。
/// Set a slot's preset mode (takes effect for later draws; embolden changes key the glyph cache automatically).
/// Defaults: system SHARP, reading STANDARD. The reader may switch to BW for "crisp text" turns and restore after.
void ttf_set_render_mode(int slot, ttf_render_mode_t mode);
/// 当前预设；用 ttf_set_render_tone 设过自定义参数时返回 TTF_RENDER_COUNT。
/// The current preset; TTF_RENDER_COUNT after a custom ttf_set_render_tone.
ttf_render_mode_t ttf_get_render_mode(int slot);
/// 自定义参数（例：阅读器自己的“墨色深浅”滑块）。/ Custom parameters (e.g. a reader "ink darkness" slider).
void ttf_set_render_tone(int slot, const ttf_tone_t* tone);
void ttf_get_render_tone(int slot, ttf_tone_t* out);
/// 模式名（中文短名）。/ Mode short name (Chinese).
const char* ttf_render_mode_name(ttf_render_mode_t mode);

/// 按设置打开两个槽（阅读先开）；打不开的槽用内置。可重复调用。
/// Open both slots from settings (reading first); a slot that fails uses built-in. Safe to call again.
esp_err_t ttf_font_init(void);

/* ---- 槽 / Slots ---- */
/// 设本任务的当前槽，返回原来的。/ Set this task's current slot; returns the previous one.
int ttf_use_slot(int slot);
int ttf_current_slot(void);
void ttf_scope_begin(ttf_scope_t* scope, int slot);
void ttf_scope_end(ttf_scope_t* scope);
/// 给槽换字体（NULL/""/builtin = 内置），不写设置。系统槽只收内置或 ≤ 6 MB 的文件（否则 ESP_ERR_INVALID_SIZE）。
/// 同一文件两槽共享一份；失败先回原字体再回内置，返回错误码。
/// Switch a slot's font (NULL/""/builtin = built-in) without touching settings. The system slot takes only
/// built-in or files ≤ 6 MB (else ESP_ERR_INVALID_SIZE). Both slots share one copy of the same file; on failure
/// the slot returns to its old font, then built-in, and the error is returned.
esp_err_t ttf_slot_open(int slot, const char* path);
/// 同上，成功后写入该槽的设置。/ As above, and save the slot's setting on success.
esp_err_t ttf_slot_select(int slot, const char* path);
bool ttf_slot_ready(int slot);
bool ttf_slot_is_builtin(int slot);
const char* ttf_slot_path(int slot);
/// 内置返回“内置”，否则文件名去掉 .ttf。/ "内置" for built-in, else the file stem.
const char* ttf_slot_display_name(int slot);
/// 文件能否当系统字体（大小 ≤ TTF_SYS_MAX_BYTES）。/ Whether a file may be the system font (size ≤ TTF_SYS_MAX_BYTES).
bool ttf_font_sys_fits(const char* path);
/// 设置页一行：“阅读 xx · 系统 yy”，名字过长截短。/ One settings line, names clipped.
void ttf_font_summary(char* out, size_t n);
/// 任一槽在用卡上字体。/ Either slot uses a card font.
bool ttf_font_any_sd(void);
/// 设置里的卡上字体还没打开（且没被判定为坏文件）。/ A saved card font is not open yet (and not marked bad).
bool ttf_font_saved_pending(void);
/// 卡挂好后重开设置里的字体；有槽换上卡上字体返回 true。/ Reopen saved fonts once the card is up; true if a slot changed.
bool ttf_font_reload_saved(void);
/// 文件要删：用它的槽回内置并清设置。/ A file is going away: slots using it go built-in and their settings clear.
void ttf_font_forget_path(const char* path);

/* ---- 旧接口 = 阅读槽 / Legacy calls = reading slot ---- */
esp_err_t ttf_font_open(const char* path);
esp_err_t ttf_font_open_builtin(void);
/// 控制任务独占传字体时两槽都切内置并暂停 SD 打开；停服后解除，保留字体设置。/ Switch both slots to built-in and suspend SD opens on the owner task for font transfer; resume after stop without changing settings.
esp_err_t ttf_font_suspend_sd(bool suspend);
bool ttf_font_is_builtin(void);
bool ttf_font_path_is_builtin(const char* path);
/// 两槽都放掉卡上字体、回到内置（换卡/格式化前用）。/ Drop card fonts from both slots back to built-in (before remount/format).
esp_err_t ttf_font_unload(void);
int ttf_font_scan(void);
int ttf_font_count(void);
const ttf_font_item_t* ttf_font_item(int index);
const char* ttf_font_path(void);
const char* ttf_font_display_name(void);

/* ---- 按本任务当前槽 / On this task's current slot ---- */
bool ttf_font_ready(void);
int ttf_ascender(int size);
int ttf_ascender_px(int pixel_height);

void ttf_draw_text(
    uint8_t* framebuffer, int x, int y, int size, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
);

void ttf_draw_text_px(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
);
/// 覆盖率（含本槽加粗）≥ 本槽阈值才落墨，像素只有 fg。/ Ink only where coverage (with this slot's embolden)
/// reaches this slot's threshold; pixels are fg only.
void ttf_draw_text_px_bw(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
);

void ttf_measure_line(int size, const char* text, int* above, int* below);
void ttf_measure_line_px(int pixel_height, const char* text, int* above, int* below);
int ttf_text_width_px(int pixel_height, const char* text);
/// 字重按槽记；两槽共享字体时互不影响。/ Weight is per slot; slots sharing a font do not affect each other.
void ttf_set_weight(int wght);
int ttf_get_weight(void);

/// 清所有字体实例的字形缓存。/ Clear the glyph caches of every face.
void ttf_font_cache_clear(void);
/// AJie：缺字统计（卡上字体和内置字体都没有、只能画方框的非 ASCII 字数 / 画过的非 ASCII 字数）。/ AJie: missing-glyph statistics (non-ASCII glyphs drawn as the notdef box / non-ASCII glyphs drawn).
void ttf_miss_stats(uint32_t* missed, uint32_t* total);
void ttf_miss_reset(void);
/// AJie：直接读字体文件 cmap 估算对一段样本文字的覆盖率 0..100，失败或内置字体返回 -1。/ AJie: coverage 0..100 of a sample text from the file's cmap; -1 on failure or for the built-in font.
int ttf_font_file_coverage(const char* path, const char* sample_utf8);
void ttf_bench_begin(void);
void ttf_bench_end(ttf_bench_stats_t* out);
