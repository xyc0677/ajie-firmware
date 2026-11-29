/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 墨水屏刷新、HV 轨空闲超时、pclk 回退。
 *
 * EPD present, HV-rail idle timeout, and pclk fallback.
 */

#pragma once

#include <stdint.h>

#include "epd_highlevel.h"
#include "epdiy.h"
#include "read_pico_epd_timing.h"

#ifdef __cplusplus
extern "C" {
#endif

// LCD 像素时钟：只决定有效像素段占一行的多少，剩下的由行结束段补足——行周期被锁在
// 波形标定的帧周期上，所以调 pclk 不会让刷新变快，只影响 DMA 的供数余量。12MHz 是
// epdiy 的保守默认值，18MHz 实测稳定（前提是 PSRAM 跑在 120MHz，80MHz 下 16MHz
// 就喂不满 DMA），开机锁 18MHz 留足余量。
// LCD pixel clock: it only sets how much of the line the active pixels occupy;
// the line-end pad fills the rest. The line period is locked to the waveform
// frame time, so pclk does not make refresh faster — it only changes DMA slack.
// 12 MHz is epdiy's conservative default; 18 MHz is stable here when PSRAM runs
// at 120 MHz (at 80 MHz even 16 MHz starves DMA). Boot locks 18 MHz for margin.
#define DISPLAY_PCLK_DEFAULT_MHZ 18
// 出现供数不足（EPD_DRAW_EMPTY_LINE_QUEUE）时退回这个确定安全的频率。
// Fall back to this known-safe clock on underrun (EPD_DRAW_EMPTY_LINE_QUEUE).
#define DISPLAY_PCLK_SAFE_MHZ READ_PICO_EPD_PCLK_MIN_MHZ
// 工程页上还能继续往上试。行消隐与 CKV 宽度会跟着频率重解。
// The lab page can still step higher. Line blanking and CKV width re-solve with the clock.
#define DISPLAY_PCLK_MIN_MHZ READ_PICO_EPD_PCLK_MIN_MHZ
#define DISPLAY_PCLK_MAX_MHZ READ_PICO_EPD_PCLK_MAX_MHZ
#define DISPLAY_PCLK_STEP_MHZ 1

void rails_keepalive(void);
void rails_idle_check(int64_t now_ms);
/// AJie：非用户触发的定时刷新后调用，300 ms 后就断 HV 轨（只提前不延后）。
/// AJie: call after a timed, non-user refresh; drop the HV rails in 300 ms (only ever earlier).
void display_rails_idle_soon(void);

/// 大量文件I/O期间增加扫描预填，调用方离开时恢复。/ Increase scan prefill during bulk file I/O; caller restores on exit.
void display_set_bulk_io(bool active);

enum EpdDrawError update_display_mode(EpdiyHighlevelState* hl, enum EpdDrawMode mode);
enum EpdDrawError update_display_from_white(EpdiyHighlevelState* hl);
enum EpdDrawError update_display_from_white_with(
    EpdiyHighlevelState* hl, const EpdWaveform* waveform, enum EpdDrawMode mode
);
/// 把前缓冲铺白再 GC16 全刷，物理屏回到白底。
/// Paint the front buffer white and GC16 the panel back to white.
enum EpdDrawError update_display_white(EpdiyHighlevelState* hl);
enum EpdDrawError update_display_full(EpdiyHighlevelState* hl);
/// 残影超过 3 倍预算时是否允许把单次差分刷强制升为 GC16（默认开；阅读器阅读时关）。
/// Whether a single soft push may be forced to GC16 past 3x the ghost budget (default on; the reader turns it off).
void display_set_auto_promote(bool on);
/// 自上次 GC16 以来的差分刷次数（兼容旧接口）。/ Soft updates since the last GC16 (legacy).
int display_soft_refreshes(void);

/* ---- AJie 残影预算、自动波形、温度 / AJie ghost budget, auto waveform, temperature ---- */
/// 累计残影，单位千分之一整屏（DU 1.0 / 跟随 DU 0.5 / GL16 0.25 × 面积，低温加权；GC16 清零）。
/// Accumulated ghost in 1/1000 screens (DU 1.0 / FOLLOW 0.5 / GL16 0.25 x area, cold-weighted; GC16 resets).
int display_ghost_milli(void);
/// AJie：下一次页面级推屏强制整屏 GC16 清残影（离开阅读器等大面积换内容时用）。/ AJie: force a GC16 on the next page-level push (leaving the reader etc.).
void display_force_cleanup(void);
/// AJie：当前页含大图（占屏 area_milli/1000）。下一次非 GC16 推屏会多记残影，更早触发整屏清理。/ AJie: the page holds a large image (area_milli/1000 of the screen); the next non-GC16 push is charged extra ghost so cleanup comes sooner.
void display_note_image_page(int area_milli);
/// 页面级清屏阈值（千分之一整屏，最小 500）。主循环按刷新档位设置。/ Page-level cleanup threshold (1/1000 screens, min 500).
void display_set_cleanup_budget(int milli_screens);
/// 残影到了阈值：下一次页面级刷新该用 GC16。/ Ghost reached the threshold: the next page-level present should be GC16.
bool display_cleanup_due(void);
/// 连续 DU 上限（软：页面级换 GC16；硬：这次 DU 升为整屏 GL16；0 = 不限）与当前计数（DU=2，跟随 DU=1）。
/// / Consecutive-DU caps (soft: page-level becomes GC16; hard: this DU becomes a full GL16; 0 = off) and the current count.
void display_set_du_streak_limits(int soft, int hard);
int display_du_streak(void);
/// 自动波形整屏刷：变化像素里没有中间灰 → DU，否则 GL16。一次到位。
/// Auto-waveform full present: DU when no changed pixel targets a mid gray, else GL16. Final in one push.
enum EpdDrawError update_display_auto(EpdiyHighlevelState* hl);
/// AJie 智能刷新（页面级重画用）：按变化量选 DU / GL16、变化小就只推外接矩形，没变化就跳过或整理；allow_du=false 时只用 GL16。
/// / AJie smart present (page-level repaints): DU or GL16 by what changed, only the bounding box when the change is small, skip or settle when nothing changed; allow_du=false means GL16 only.
enum EpdDrawError update_display_page_smart(EpdiyHighlevelState* hl, bool allow_du);
/// AJie 低电量省电：开启后不做借机整屏 GL16 整理与静置整理。/ AJie low-battery lean mode: no opportunistic whole-screen GL16 settle and no idle settle.
void display_set_lean(bool on);
bool display_lean(void);
/// AJie 静置整理：整屏 GL16 + 全屏反推，收回静置后的灰度漂移，不黑闪；夜间模式不做。/ AJie idle settle: whole-screen GL16 with a full far start, pulls back drift without the black flash; no-op in night mode.
enum EpdDrawError display_settle(EpdiyHighlevelState* hl);
/// 同上，只推一块区域。/ The same for one area.
enum EpdDrawError update_display_area_auto(EpdiyHighlevelState* hl, EpdRect area);
/// 最近一次上电读到的面板温度（°C，夹到 0..50；读不到为 25）。/ Panel temperature from the last power-up (C, 0..50; 25 if unknown).
int display_temperature_c(void);
/// HV 轨断电截止时间（ms），0 = 已断电。主循环据此算等待时长。/ HV-rail power-off deadline (ms), 0 = off.
int64_t display_rails_deadline_ms(void);
enum EpdDrawError update_display_with(
    EpdiyHighlevelState* hl, const EpdWaveform* waveform, enum EpdDrawMode mode
);
/// 灰阶图还在屏上时置位：菜单盖上来或离页先刷白，避免从中间灰差分。
/// Set while a gray image is still on panel: wipe to white before the menu or leave so the next update is not a mid-gray differential.
void display_hold_white_exit(bool hold);
bool display_take_white_exit(void);
enum EpdDrawError update_display_area_with(
    EpdiyHighlevelState* hl, const EpdWaveform* waveform, enum EpdDrawMode mode,
    EpdRect area
);

/// 当前像素时钟。/ Current pixel clock.
int display_pclk_mhz(void);
/// 出现供数不足就退回安全频率并整屏重刷，其它错误码原样忽略。
/// On underrun, drop to the safe clock and full-refresh; other error bits are ignored.
void guard_draw_result(EpdiyHighlevelState* hl, enum EpdDrawError result);

/// AJie 夜间模式（全局反色）：应用照常画“白底黑字”，推屏时由 display.c 取反。切换后调用方要整屏刷新一次（request_full / GC16）。
/// / AJie night mode (global invert): apps draw black on white as usual and display.c inverts at push time. After switching, the caller must refresh the whole screen once (request_full / GC16).
/// AJie 去残影（整屏 DU/GL16 推屏前墨迹附近反推）：0 关 1 墨迹附近（默认）2 整屏。/ AJie deghost (near-ink far start before whole-screen DU/GL16 pushes): 0 off, 1 near ink (default), 2 whole screen.
void display_set_deghost(int level);
int display_deghost(void);
bool display_invert(void);
/// 只读：一次推屏正在进行（hl_update / 从白底整屏推期间为 true）。/ Read-only: a push is in flight.
bool display_push_busy(void);
/// 只读：夜间模式下 front_fb 此刻是反相的（只发生在推屏的那一小段，由 display.c 成对恢复）。读 front_fb 的任务（网页镜像、
/// 远程截屏、后台预渲染拷贝）必须在它为 false 时读，或改读应用自己的缓冲。
/// Read-only: in night mode front_fb is inverted right now (only inside a push; display.c restores it in pairs). A task that reads
/// front_fb (web mirror, remote screenshot, background copies) must read it only while this is false, or read the app's own buffer.
bool display_front_is_inverted(void);
void display_set_invert(bool on);
/// 绕过 display.c 其他封装直接从白底整屏推（含反色）。/ Whole-screen push from white (with inversion) for callers that bypass the other wrappers.
enum EpdDrawError display_raw_from_white(EpdiyHighlevelState* hl, enum EpdDrawMode mode, int temperature);

#ifdef __cplusplus
}
#endif
