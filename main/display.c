/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 刷屏出口：按模式推屏、HV 轨空闲下电、pclk 欠载回退。
 * AJie：自动波形（只有黑白变化才 DU，否则 GL16，一次到位）、按“累计残影面积”而不是次数决定何时 GC16、
 * 面板温度（SY7636A）传给波形并参与清屏节奏。原理与出处见 docs/DISPLAY-NOTES.md。
 *
 * Present path: push by mode, drop HV rails on idle, fall back pclk on underrun.
 * AJie: auto waveform (DU only when every changed pixel targets black/white, else GL16, final in one push),
 * GC16 cleanup by accumulated ghost area instead of a raw count, and the panel temperature (SY7636A) fed to
 * the waveform lookup and the cleanup budget. Background and sources: docs/DISPLAY-NOTES.md.
 */

#include "display.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ajie_perf.h"
#include "app_config.h"
#include "e0470_epaper_waveform.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "read_pico_board.h"

static const char* TAG = "read_pico";

/* ---- AJie 刷屏计时（A14）/ AJie push timing (A14) ----
 * 每个推屏出口从上电算到刷完，连同最终模式（升级后的）交给 ajie_perf。
 * Each push path is timed from power-on to completion and handed to ajie_perf with the final (promoted) mode. */
static const char* s_push_mode = "?";

static const char* mode_label(const EpdWaveform* waveform, enum EpdDrawMode mode, bool area) {
    if (waveform == &E0470_FOLLOW_WAVEFORM) return area ? "FOLLOW/area" : "FOLLOW";
    switch (mode & 0xF) {
        case MODE_GC16: return area ? "GC16/area" : "GC16";
        case MODE_GL16: return area ? "GL16/area" : "GL16";
        case MODE_DU: return area ? "DU/area" : "DU";
        default: return area ? "other/area" : "other";
    }
}

static inline void perf_done(int64_t t0_us) { ajie_perf_push(s_push_mode, esp_timer_get_time() - t0_us); }
static bool s_bulk_io;

void display_set_bulk_io(bool active) {
    s_bulk_io = active;
    ESP_LOGI(TAG, "bulk I/O scan margin %s", active ? "on" : "off");
}

// HV 轨道空闲多久才断电。断电要等 500ms 放电，再上电又要几十毫秒，
// 所以连续操作期间一直保持常开，只有真的没人动才关掉省电并卸掉 VCOM。
// How long HV rails stay up when idle. Power-off waits 500 ms to discharge,
// and power-on takes tens of ms, so keep them on during a burst of work and
// drop them — and VCOM — only when nothing is happening.
#define RAILS_IDLE_TIMEOUT_MS 8000

// 0 表示轨道已断电；否则是到期时间（ms），到点后主循环断电。
// 0 means the rails are off; otherwise a deadline (ms) after which the loop powers them down.
static int64_t rails_deadline_ms;

void rails_keepalive(void) {
    rails_deadline_ms = esp_timer_get_time() / 1000 + RAILS_IDLE_TIMEOUT_MS;
}

// AJie（A12）：定时类刷新（时钟、待机页）没人在操作，刷完 300 ms 就断轨，不空挂 8 s。
// 只会把截止时间提前，不会延后；轨道已断时什么也不做。下次刷新照常上电（几十毫秒）。
// AJie (A12): timed refreshes (clock, standby) have no user waiting; drop the rails 300 ms after, not 8 s.
// Only moves the deadline earlier, never later; no-op when the rails are off. The next push powers up as usual.
#define RAILS_IDLE_HINT_MS 300

void display_rails_idle_soon(void) {
    if (rails_deadline_ms == 0) return;
    const int64_t soon = esp_timer_get_time() / 1000 + RAILS_IDLE_HINT_MS;
    if (soon < rails_deadline_ms) rails_deadline_ms = soon;
}

void rails_idle_check(int64_t now_ms) {
    if (rails_deadline_ms != 0 && now_ms >= rails_deadline_ms) {
        rails_deadline_ms = 0;
        epd_poweroff();
    }
}

int64_t display_rails_deadline_ms(void) { return rails_deadline_ms; }

/* ---- AJie 面板温度 / AJie panel temperature ----
 * SY7636A 每次上电（board_poweron）都会读一次状态寄存器，温度就在里面；这里只取缓存值（sy7636a_last），
 * 不额外走 I2C。E0470 波形目前只有一个 0–50 °C 温度档，所以传真实温度不会换表，但：
 *   1) 以后换成多温度档的厂商波形时自动生效（epdiy 按温度挑档）；
 *   2) 低温下墨粒变慢、残影更重，清屏预算按温度收紧（见 ghost_weight_scale）。
 * 读不到时按 25 °C（与旧行为一致）。
 * The SY7636A status (with temperature) is read on every power-on (board_poweron); use the cached value
 * (sy7636a_last), no extra I2C. E0470 has a single 0-50 C range, so the real value does not switch tables
 * today, but it is right for multi-range vendor waveforms and it tightens the cleanup budget when cold.
 * Falls back to 25 C (the old constant). */
#define TEMP_DEFAULT_C 25
static int s_temp_c = TEMP_DEFAULT_C;

static void temp_refresh(void) {
    const sy7636a_status_t* st = sy7636a_last(read_pico_sy7636a());
    if (st == NULL) return;
    int t = st->temperature_c;
    // 波形只覆盖 0–50 °C，越界按边界档。/ The waveform covers 0-50 C; clamp out-of-range readings.
    if (t < 0) t = 0;
    if (t > 50) t = 50;
    s_temp_c = t;
}

int display_temperature_c(void) { return s_temp_c; }

static void power_up(void) {
    epd_poweron();
    temp_refresh();
}

// 20 相完整/原厂 DU 按厂家时序走 FULL；只有触摸笔迹用的 8 帧跟随 DU 走 FAST。
// 20-phase full / vendor DU uses FULL timing; the 8-frame FOLLOW DU used for ink trails uses FAST.
static void use_scan_for(const EpdWaveform* waveform, enum EpdDrawMode mode) {
    const bool fast = (mode & 0xF) == MODE_DU && waveform == &E0470_FOLLOW_WAVEFORM;
    read_pico_epd_use_scan(fast ? READ_PICO_EPD_SCAN_FAST : READ_PICO_EPD_SCAN_FULL);
    // 高层刷新保持整屏扫描；两条63行可用队列在第127行入队前启动。
    // High-level updates scan the full panel; two 63-slot queues start before line 127 is enqueued.
    epd_lcd_set_prefill_lines(s_bulk_io ? 127 : (fast ? 64 : 32));
}

/* ---- AJie 残影预算 / AJie ghost budget ----
 * 旧做法：差分刷（DU/GL16）满 APP_GC16_EVERY=14 次就把下一次升成 GC16，不管每次刷了多大一块——
 * 秒表每秒刷一小格，14 秒就闪一次。现在按“屏幕面积 × 波形残影权重”累计（单位：千分之一整屏）：
 *   DU 1.0、跟随 DU 0.5、GL16 0.25；GC16 整屏清零、GC16 局部按面积扣除。
 * 低于 15 °C 权重 ×1.5，低于 8 °C ×2（低温墨粒迁移不完全，残影更重）。
 * 主循环在“页面级”刷新（切页/整页重画）时用 display_cleanup_due() 决定是否换成 GC16（同 Kindle/Kobo/KOReader
 * 的“每 N 页全刷一次”，只是 N 按面积算）；任何刷新本身只在超过 3 倍预算（硬上限）时才被强制升级，
 * 避免交互中途闪屏。
 * Old: after APP_GC16_EVERY=14 differential pushes the next became GC16 regardless of size, so a stopwatch
 * ticking one small cell flashed every 14 s. Now ghost accumulates as screen area x waveform weight (in
 * thousandths of a screen): DU 1.0, FOLLOW 0.5, GL16 0.25; a full GC16 resets, an area GC16 subtracts its area.
 * Below 15 C weights x1.5, below 8 C x2. The loop asks display_cleanup_due() on page-level presents (like the
 * "full refresh every N pages" of Kindle/Kobo/KOReader, N by area); a single push is only forced to GC16 past
 * 3x the budget, so interactions do not flash midway. */
static int s_soft_refreshes;          // 兼容旧接口：自上次 GC16 的差分次数 / Legacy: soft pushes since GC16
static int s_ghost_milli;             // 累计残影（千分之一整屏）/ Accumulated ghost (1/1000 screen)
static int s_cleanup_milli = 6000;    // 页面级清屏阈值 / Page-level cleanup threshold
static bool s_auto_promote = true;

/* ---- AJie 连续 DU 上限 / AJie consecutive-DU cap ----
 * DU 只推黑白、满程但不做直流平衡；一连串 DU（输入法、游戏、秒表、跟随 DU）之后，即使面积预算还没到，
 * 浅灰残影和停留时间造成的偏差也会累积。这里单独数“自上次 GL16/GC16 整屏以来的 DU 次数”（DU=2，跟随 DU=1）：
 *   软上限（默认 24 = 12 次 DU）：display_cleanup_due() 变 true，页面级刷新会换成 GC16；
 *   硬上限（默认 64 = 32 次 DU）：允许自动升级时，这一次 DU 直接换成整屏 GL16（不闪，一次到位）并减半计数。
 * 全屏 GC16 清零；全屏 GL16 减半。上限可用 display_set_du_streak_limits() 调（0 = 不限制）。
 * DU pushes only black/white at full travel and is not DC balanced; after a run of them (keyboard, games,
 * stopwatch, FOLLOW DU) light-gray residue and dwell-time error build up even before the area budget is hit.
 * Count DU pushes since the last full GL16/GC16 (DU = 2, FOLLOW DU = 1). Soft cap (24 = 12 DUs) makes
 * display_cleanup_due() true so page-level presents become GC16; hard cap (64) turns this DU into a full-screen
 * GL16 (no flash, one push) when auto promotion is allowed, and halves the count. Full GC16 resets; full GL16
 * halves. Tunable with display_set_du_streak_limits() (0 = no limit). */
#ifndef DISPLAY_DU_STREAK_SOFT
#define DISPLAY_DU_STREAK_SOFT 24
#endif
#ifndef DISPLAY_DU_STREAK_HARD
#define DISPLAY_DU_STREAK_HARD 64
#endif
static int s_du_streak;
static int s_du_soft = DISPLAY_DU_STREAK_SOFT;
static int s_du_hard = DISPLAY_DU_STREAK_HARD;

void display_set_du_streak_limits(int soft, int hard) {
    s_du_soft = soft < 0 ? 0 : soft;
    s_du_hard = hard < 0 ? 0 : hard;
}
int display_du_streak(void) { return s_du_streak; }

void display_set_auto_promote(bool on) { s_auto_promote = on; }
int display_soft_refreshes(void) { return s_soft_refreshes; }
int display_ghost_milli(void) { return s_ghost_milli; }
void display_set_cleanup_budget(int milli_screens) { s_cleanup_milli = milli_screens > 500 ? milli_screens : 500; }

static int ghost_weight_scale_x2(void) {
    // 返回 2 倍的倍率（2 = ×1）。/ Returns the multiplier x2 (2 = x1).
    return s_temp_c < 8 ? 4 : s_temp_c < 15 ? 3 : 2;
}

static int effective_budget(void) {
    return s_cleanup_milli;
}

static bool s_force_clean;
void display_force_cleanup(void) { s_force_clean = true; }

bool display_cleanup_due(void) {
    return s_force_clean || s_ghost_milli >= effective_budget() || (s_du_soft > 0 && s_du_streak >= s_du_soft);
}

static int area_milli(const EpdRect* area) {
    if (area == NULL) return 1000;
    const long total = (long)epd_width() * epd_height();
    long a = (long)(area->width > 0 ? area->width : 0) * (area->height > 0 ? area->height : 0);
    if (total <= 0) return 1000;
    if (a > total) a = total;
    return (int)(a * 1000 / total);
}

// 含大图的页面（封面墙、漫画、相册、正文插图）：灰阶抖动图推屏后残影比文字页重，下一次非 GC16 推屏额外记账，更早触发整屏清理。
// Image-heavy pages (cover wall, comics, album, inline illustrations): a dithered gray image leaves heavier ghosts than text, so the next non-GC16 push
// is charged extra and the cleanup comes sooner.
static int s_img_extra_milli;
void display_note_image_page(int area_milli) {
    if (area_milli < 0) area_milli = 0;
    if (area_milli > 1000) area_milli = 1000;
    s_img_extra_milli = area_milli * 3 / 2;  // 满屏图 +1500 / a full-screen image adds 1500
}

static void ghost_add(const EpdWaveform* waveform, enum EpdDrawMode mode, int milli) {
    const int m = mode & 0xF;
    if (m == MODE_GC16) {
        if (milli >= 800) { s_force_clean = false; s_img_extra_milli = 0; }
        s_ghost_milli = milli >= 1000 ? 0 : (s_ghost_milli > milli ? s_ghost_milli - milli : 0);
        if (milli >= 800) s_du_streak = 0;
        return;
    }
    // 整屏级 GL16 把计数减半；DU 按次数记。/ A near-full GL16 halves the count; DU counts by push.
    if (m == MODE_GL16 && milli >= 800) s_du_streak /= 2;
    else if (m == MODE_DU) s_du_streak += waveform == &E0470_FOLLOW_WAVEFORM ? 1 : 2;
    if (s_du_streak > 1000) s_du_streak = 1000;
    int w4 = waveform == &E0470_FOLLOW_WAVEFORM ? 2 : m == MODE_DU ? 4 : 3;  // 权重 ×4 / weight x4
    long add = (long)milli * w4 * ghost_weight_scale_x2() / 8;
    s_ghost_milli += (int)(add > 0 ? add : (milli > 0 ? 1 : 0));
    if (milli >= 100) { s_ghost_milli += s_img_extra_milli; s_img_extra_milli = 0; }  // 只在较大面积的推屏上结算 / settle on a sizeable push only
    if (s_ghost_milli > 1000000) s_ghost_milli = 1000000;
}

/* ---- AJie 全局反色（夜间模式）/ AJie global invert (night mode) ----
 * 应用永远按“正常”极性画 front_fb（白底黑字）。推屏前把整个 front_fb 按位取反，推完立刻取回，所以：
 *   back_fb 永远是“屏上实际极性”的内容，epdiy 的差分/残影逻辑一点都不用改；
 *   推屏失败、区域为空等任何出口都在同一函数内成对还原；
 *   截屏等读 front_fb 的地方看到的永远是正常极性。
 * 代价：每次推屏多两遍 406 KB 的 64 位宽取反（PSRAM 约 8~15 ms/遍，估），只在夜间模式开着时发生。
 * Apps always draw front_fb in the "normal" polarity (black text on white). Before a push the whole front_fb is
 * bitwise inverted and restored right after, so back_fb is always in the panel's real polarity and epdiy's diff and
 * ghost logic stay untouched; every exit (failure, empty area) restores in the same function; screenshots reading
 * front_fb always see the normal polarity. Cost: two extra 64-bit-wide passes over 406 KB per push (est. 8-15 ms
 * each from PSRAM), only while night mode is on. */
static bool s_invert;
// 推屏进行中（含夜间模式下 front_fb 暂时反相的那一段）。只读查询，别的任务据此避免读 front_fb。
// A push is in flight (includes the stretch where, in night mode, front_fb is temporarily inverted). Read-only query so other tasks avoid reading front_fb.
static volatile bool s_push_busy;
static volatile bool s_front_flipped;
bool display_invert(void) { return s_invert; }
bool display_push_busy(void) { return s_push_busy; }
bool display_front_is_inverted(void) { return s_front_flipped; }
void display_set_invert(bool on) {
    if (s_invert == on) return;
    s_invert = on;
    // 极性变了，残影账清零；屏上物理内容没变，back_fb 保持，下一次整屏推会把全部像素翻过去。
    // The polarity changed: clear the ghost ledger. The panel content did not change and back_fb stays, so the next
    // whole-screen push flips every pixel.
    s_ghost_milli = 0;
    s_du_streak = 0;
    s_soft_refreshes = 0;
}

static void fb_invert(uint8_t* fb) {
    const size_t n = (size_t)epd_width() / 2 * epd_height();
    uint64_t* p = (uint64_t*)fb;
    const size_t w = n / 8;
    for (size_t i = 0; i < w; i++) p[i] = ~p[i];
    for (size_t i = w * 8; i < n; i++) fb[i] = (uint8_t)~fb[i];
}

// 供 display.c 之外直接从白底整屏推（锁屏深度清屏路径）：同样包住反色。/ Whole-screen push from white for callers outside display.c (the lock deep-clear path); wraps the inversion too.
enum EpdDrawError display_raw_from_white(EpdiyHighlevelState* hl, enum EpdDrawMode mode, int temperature) {
    s_push_busy = true;
    if (s_invert) { fb_invert(hl->front_fb); s_front_flipped = true; }
    enum EpdDrawError err = epd_hl_update_screen_from_white(hl, mode, temperature);
    if (s_invert) { fb_invert(hl->front_fb); s_front_flipped = false; }
    s_push_busy = false;
    return err;
}

/* ---- AJie 去残影：墨迹附近“反推”清洁 / AJie deghost: near-ink far start ----
 * 残影从哪来：DU/GL16 差分刷只驱动“变了”的像素。旧字消失处，粒子没有被推到位的那一点点残余（浅灰）
 * 若目标仍是“白→白”就不会再被驱动，于是留下影子；字出现处同理。厂商的整屏 GC16 靠先整屏反色闪一下
 * 把它们全部重新推一遍（黑刷）。这里不闪：整屏 DU/GL16 推屏前，把 back_fb 里“墨迹附近”的纯黑白目标像素
 * 记成相反的颜色（目标白 → back 记黑；目标黑 → back 记白），于是这些像素按满程被驱动一遍：
 * 本来就是目标色的像素肉眼看不到任何变化，只有残影里的浅灰被推回纯白/纯黑。
 * 只处理“旧页或新页有墨迹的 32 位字及其左右相邻字”，纯空白区不动（少一次不必要的单向过驱动，直流更平衡）。
 * 这是社区里 REGAL/“重推相邻像素”思路的最简版本：不改波形表，只改喂给波形的 back/front 差分。
 * Where ghosts come from: DU/GL16 differential pushes drive only pixels that changed. The small residue (light gray)
 * left where old text vanished is never driven again when the target is "white to white", so a shadow remains; the
 * same where text appears. The vendor whole-screen GC16 re-drives everything by flashing inverted first (the black
 * flash). Here, before a whole-screen DU/GL16 push, back_fb pixels near ink with a pure black/white target are
 * recorded as the opposite colour (white target -> back says black; black target -> back says white), so they are
 * driven over the full travel: a pixel already at its target colour shows no visible change, only the light-gray
 * residue is pushed back to pure white/black. Only 32-bit words with ink in the old or new page and their left and
 * right neighbours are touched; blank areas are left alone (fewer needless one-way overdrives, better DC balance).
 * The simplest form of the community "re-drive neighbouring pixels" (REGAL-like) idea: no waveform change. */
static int s_deghost = 0;  // 0 关 1 墨迹附近 2 整屏 / 0 off, 1 near ink, 2 whole screen

void display_set_deghost(int level) { s_deghost = level < 0 ? 0 : level > 2 ? 2 : level; }
int display_deghost(void) { return s_deghost; }

static inline bool word_has_ink(const uint32_t* f, const uint32_t* b, size_t i) {
    return (((~f[i]) | (~b[i])) & 0x88888888u) != 0;  // 某个像素的高位为 0，即 < 8（偏黑）/ some pixel < 8 (dark)
}

static void deghost_far_start(EpdiyHighlevelState* hl) {
    const size_t words = (size_t)epd_width() / 2 * epd_height() / 4;
    const uint32_t* f = (const uint32_t*)hl->front_fb;
    uint32_t* b = (uint32_t*)hl->back_fb;
    const bool all = s_deghost >= 2;
    bool prev = false, cur = words ? word_has_ink(f, b, 0) : false;
    for (size_t i = 0; i < words; i++) {
        const bool next = i + 1 < words ? word_has_ink(f, b, i + 1) : false;
        if (all || prev || cur || next) {
            const uint32_t w = f[i];
            const uint32_t ones = w & (w >> 1) & (w >> 2) & (w >> 3) & 0x11111111u;      // 目标 15 / target 15
            const uint32_t zeros = ~(w | (w >> 1) | (w >> 2) | (w >> 3)) & 0x11111111u;  // 目标 0 / target 0
            const uint32_t m15 = ones * 0xFu, m0 = zeros * 0xFu;
            b[i] = (b[i] & ~(m15 | m0)) | m0;
        }
        prev = cur;
        cur = next;
    }
}

// 所有按 fb 刷屏的出口都经这里。GL16 必须全像素（白底补 1 帧靠它打到）。
// 超过 3 倍残影预算（且调用方允许）时这一次升为全像素 GC16：区域、fb 都不变，只换模式。
// 跟随 DU 波形只有 DU 一张表，不升级。
// Every fb present goes through here. GL16 must be full-pixel (the extra white frame depends on that).
// Past 3x the ghost budget (when allowed) this push becomes a full-pixel GC16: area and fb unchanged, only the
// mode. FOLLOW DU has only a DU table and is never promoted.
static enum EpdDrawError hl_update_milli(
    EpdiyHighlevelState* hl, const EpdWaveform* waveform, enum EpdDrawMode mode, bool full,
    const EpdRect* area, int milli
) {
    // GL16 要全像素（15→15 补白推靠它）。夜间模式下屏上大片是黑底：GL16 表里 0→0 是 18 黑 + 18 白的整套抖动，
    // 全像素推会让整块黑底闪一下，所以夜间模式的 GL16 只推变化的像素。
    // GL16 must be full-pixel (the 15->15 white push depends on it). In night mode the panel is mostly black, and the
    // GL16 table drives 0->0 with a full 18 dark + 18 erase shake, so a full-pixel push flashes the whole black
    // background; in night mode GL16 pushes changed pixels only.
    full = full || ((mode & 0xF) == MODE_GL16 && !s_invert);
    if (waveform != &E0470_FOLLOW_WAVEFORM) {
        if ((mode & 0xF) == MODE_GC16) {
            s_soft_refreshes = 0;
        } else {
            ++s_soft_refreshes;
            if (s_auto_promote && s_ghost_milli >= 3 * effective_budget()) {
                s_soft_refreshes = 0;
                mode = (enum EpdDrawMode)((mode & ~0xF) | MODE_GC16);
                full = true;
                ESP_LOGI(TAG, "promote to GC16: ghost %d milli-screens", s_ghost_milli);
            } else if (s_auto_promote && s_du_hard > 0 && (mode & 0xF) == MODE_DU && s_du_streak >= s_du_hard) {
                // 连续 DU 过多：这一次换成整屏 GL16（不闪、一次到位），顺带把浅灰残影推正。
                // Too many DUs in a row: make this one a full-screen GL16 (no flash, one push) to settle light-gray residue.
                mode = (enum EpdDrawMode)((mode & ~0xF) | MODE_GL16);
                full = true;
                area = NULL;
                milli = 1000;
                ESP_LOGI(TAG, "promote DU to GL16: du streak %d", s_du_streak);
            }
        }
    }
    s_push_mode = mode_label(waveform, mode, area != NULL);
    ghost_add(waveform, mode, (mode & 0xF) == MODE_GC16 ? area_milli(area) : milli);
    s_push_busy = true;
    if (s_invert) { fb_invert(hl->front_fb); s_front_flipped = true; }
    // 整屏 DU/GL16（非 GC16、非跟随 DU）：墨迹附近反推清洁，去残影且不黑闪。/ Whole-screen DU/GL16 (not GC16, not follow DU): near-ink far start.
    if (s_deghost > 0 && waveform != &E0470_FOLLOW_WAVEFORM && ((mode & 0xF) == MODE_DU || (mode & 0xF) == MODE_GL16) &&
        (area == NULL || area_milli(area) >= 900)) {
        deghost_far_start(hl);
    }
    enum EpdDrawError err;
    if (area != NULL) {
        err = full ? epd_hl_update_area_full(hl, mode, s_temp_c, *area)
                   : epd_hl_update_area(hl, mode, s_temp_c, *area);
    } else {
        err = full ? epd_hl_update_screen_full(hl, mode, s_temp_c) : epd_hl_update_screen(hl, mode, s_temp_c);
    }
    if (s_invert) { fb_invert(hl->front_fb); s_front_flipped = false; }
    s_push_busy = false;
    return err;
}

static enum EpdDrawError hl_update(
    EpdiyHighlevelState* hl, const EpdWaveform* waveform, enum EpdDrawMode mode, bool full,
    const EpdRect* area
) {
    return hl_update_milli(hl, waveform, mode, full, area, area_milli(area));
}

enum EpdDrawError update_display_mode(
    EpdiyHighlevelState* hl, enum EpdDrawMode mode
) {
    const int64_t t0 = esp_timer_get_time();
    use_scan_for(&E0470_WAVEFORM, mode);
    power_up();
    enum EpdDrawError result = hl_update(hl, &E0470_WAVEFORM, mode, false, NULL);
    rails_keepalive();
    perf_done(t0);
    return result;
}

/* ---- AJie 自动波形 / AJie auto waveform ----
 * 仿 i.MX EPDC 的 WAVEFORM_MODE_AUTO（PxP 直方图：更新区里只有黑白就用 DU，否则 GC16/GL16）：
 * 扫 front/back 两块 4bpp 缓冲，找“变化了且目标是中间灰（1..14）”的像素。没有 → DU（约 220 ms，一步到位，
 * 因为 DU 只能产生纯黑/纯白，而目标本来就只有黑白）；有 → GL16（约 410 ms，不闪，同样一步到位）。
 * 两种情况屏幕都只变一次，不再“DU 先糊、停手 1 秒后 GL16 再变清楚”。
 * 每 32 位字 8 个像素一起判：nibble 是灰 ⇔ 4 位不全相同；nibble 变了 ⇔ front^back 的该 nibble 非零。
 * 整屏 2×406 KB PSRAM 读，ESP32-S3 上约 5–10 ms（估），找到第一个灰变化就提前结束。
 * Modeled on i.MX EPDC WAVEFORM_MODE_AUTO (PxP histogram: DU if the update holds only black/white, else a
 * gray mode): scan front/back 4bpp buffers for pixels that changed and target a mid gray (1..14). None: DU
 * (~220 ms, exact since DU can only produce black/white and that is all the target holds). Some: GL16
 * (~410 ms, no flash, also final). Either way the panel changes once. Eight pixels per 32-bit word: a nibble is
 * gray iff its bits are not all equal; it changed iff the front^back nibble is non-zero. A full scan reads
 * 2 x 406 KB of PSRAM, est. 5-10 ms on the S3, and stops at the first gray change. */
static bool gray_change_scan(const EpdiyHighlevelState* hl, int* changed_milli) {
    const size_t words = (size_t)epd_width() / 2 * epd_height() / 4;
    const uint32_t* f = (const uint32_t*)hl->front_fb;
    const uint32_t* b = (const uint32_t*)hl->back_fb;
    size_t changed = 0;
    const uint32_t inv = s_invert ? 0xFFFFFFFFu : 0u;
    for (size_t i = 0; i < words; i++) {
        const uint32_t d = f[i] ^ b[i] ^ inv;  // 夜间模式：front 是正常极性，back 是屏上极性 / night mode: front is normal polarity, back is the panel's
        if (d == 0) continue;
        changed++;
        const uint32_t w = f[i];
        const uint32_t t = (w ^ (w >> 1)) & 0x77777777u;
        const uint32_t gray = (t | (t >> 1) | (t >> 2)) & 0x11111111u;
        const uint32_t chg = (d | (d >> 1) | (d >> 2) | (d >> 3)) & 0x11111111u;
        if (gray & chg) {
            if (changed_milli) *changed_milli = 1000;
            return true;
        }
    }
    if (changed_milli) *changed_milli = words ? (int)((changed * 1000 + words - 1) / words) : 0;
    return false;
}

enum EpdDrawError update_display_auto(EpdiyHighlevelState* hl) {
    int milli = 1000;
    const bool gray = gray_change_scan(hl, &milli);
    const enum EpdDrawMode mode = gray ? MODE_GL16 : MODE_DU;
    const int64_t t0 = esp_timer_get_time();
    use_scan_for(&E0470_WAVEFORM, mode);
    power_up();
    enum EpdDrawError result = hl_update_milli(hl, &E0470_WAVEFORM, mode, false, NULL, gray ? 1000 : milli);
    // 没被升成 GC16 时标成 AUTO，方便在性能页区分。/ Tag as AUTO unless promoted, for the perf page.
    if (strcmp(s_push_mode, "DU") == 0) s_push_mode = "AUTO/DU";
    else if (strcmp(s_push_mode, "GL16") == 0) s_push_mode = "AUTO/GL16";
    rails_keepalive();
    perf_done(t0);
    return result;
}

enum EpdDrawError update_display_area_auto(EpdiyHighlevelState* hl, EpdRect area) {
    // 区域外通常没有待推的变化；即使有，也只会让判断偏向更稳的 GL16。
    // Outside the area there are usually no pending changes; if there are, they only bias toward the safer GL16.
    const bool gray = gray_change_scan(hl, NULL);
    const enum EpdDrawMode mode = gray ? MODE_GL16 : MODE_DU;
    return update_display_area_with(hl, &E0470_WAVEFORM, mode, area);
}

/* ---- AJie 智能刷新：按“这次变了多少”选刷法与区域 / AJie smart present: pick the mode and region by how much changed ----
 * 页面级重画（切页、整页重画）原来一律整屏 GL16（约 0.47 s，全像素推一遍，黑块/大图会抖）。这里先扫 front/back：
 *   - 变化的 32 位字数（占整屏的千分比）、变化像素里有没有中间灰、变化的外接矩形；
 *   - 完全没变：残影账很低就不推（少一次无谓刷新），否则整屏 GL16 整理一次；
 *   - 变化里没有灰 → DU（约 0.22 s，只驱动变了的像素，不闪）；有灰 → GL16；
 *   - 外接矩形（外扩 SMART_MARGIN 像素）占屏不到 65% 且变化不到 45%：只推这块（GL16 全像素只发生在这块里，
 *     块外没变的黑底/大图不再被整套抖一遍），否则整屏。
 * 注意：推屏时长与面积基本无关（帧周期锁在 11.09 ms，实测 GL16/area 465 ms ≈ 整屏 468 ms），所以区域推屏省的是
 * “闪”和残影账，不是时间；DU 比 GL16 快是因为相位少。日志：smart present: ... reason=。
 * Page-level redraws (page change, full page repaint) used to be a whole-screen GL16 (~0.47 s, every pixel driven;
 * black blocks and big images shimmer). Now front/back are scanned first: the fraction of changed words, whether any
 * changed pixel targets a mid gray, and the bounding box of the change. No change: skip when the ghost ledger is
 * low, else one whole-screen GL16 settle. No gray among the changes: DU (~0.22 s, drives only changed pixels, no
 * flash); gray: GL16. A bounding box (grown by SMART_MARGIN px) under 65% of the screen with under 45% changed is
 * pushed alone, so unchanged black blocks/images outside are not shaken by GL16's full-pixel drive. Push time barely
 * depends on area (frame period locked to 11.09 ms; measured GL16/area 465 ms vs whole screen 468 ms), so a region
 * saves flicker and ghost accounting, not time; DU is faster because it has fewer phases. */
#define SMART_MARGIN 24
#define SMART_WHOLE_RECT_MILLI 650
#define SMART_WHOLE_CHANGED_MILLI 450

typedef struct {
    size_t changed, words;
    bool gray;
    int px0, py0, px1, py1;  // 物理像素外接矩形 [x0,x1) × [y0,y1) / physical bounding box
    bool bbox_ok;
} chg_scan_t;

static void change_scan(const EpdiyHighlevelState* hl, chg_scan_t* r) {
    const size_t stride = (size_t)epd_width() / 2;  // 每物理行字节数 / bytes per physical row
    const size_t words = stride * (size_t)epd_height() / 4;
    const uint32_t* f = (const uint32_t*)hl->front_fb;
    const uint32_t* b = (const uint32_t*)hl->back_fb;
    const uint32_t inv = s_invert ? 0xFFFFFFFFu : 0u;
    memset(r, 0, sizeof(*r));
    r->words = words;
    r->bbox_ok = (stride % 4) == 0;  // 字不跨行才能算外接矩形 / the bbox needs words that do not straddle rows
    const size_t wpr = stride / 4 ? stride / 4 : 1;
    size_t row = 0, col = 0;
    int minr = 0x7fffffff, maxr = -1, minc = 0x7fffffff, maxc = -1;
    for (size_t i = 0; i < words; i++) {
        const uint32_t d = f[i] ^ b[i] ^ inv;
        if (d) {
            r->changed++;
            const uint32_t w = f[i];
            const uint32_t t = (w ^ (w >> 1)) & 0x77777777u;
            const uint32_t gray = (t | (t >> 1) | (t >> 2)) & 0x11111111u;
            const uint32_t chg = (d | (d >> 1) | (d >> 2) | (d >> 3)) & 0x11111111u;
            if (gray & chg) r->gray = true;
            if ((int)row < minr) minr = (int)row;
            if ((int)row > maxr) maxr = (int)row;
            if ((int)col < minc) minc = (int)col;
            if ((int)col > maxc) maxc = (int)col;
        }
        if (++col == wpr) { col = 0; row++; }
    }
    if (r->changed && r->bbox_ok) {
        r->px0 = minc * 8;
        r->px1 = (maxc + 1) * 8;  // 每字 8 像素 / 8 pixels per word
        r->py0 = minr;
        r->py1 = maxr + 1;
    }
}

// 物理像素矩形 → 逻辑矩形（与 epd_hl 的 _inverse_rotated_area 互逆），外扩 margin。
// Physical pixel rect -> logical rect (the inverse of epd_hl's _inverse_rotated_area), grown by margin.
static EpdRect phys_to_logical_rect(int px0, int py0, int px1, int py1, int margin) {
    const int pw = epd_width(), ph = epd_height();
    int lx0, ly0, lx1, ly1, lw, lh;
    switch (epd_get_rotation()) {
        case EPD_ROT_PORTRAIT:
            lx0 = py0; lx1 = py1; ly0 = pw - px1; ly1 = pw - px0; lw = ph; lh = pw; break;
        case EPD_ROT_INVERTED_LANDSCAPE:
            lx0 = pw - px1; lx1 = pw - px0; ly0 = ph - py1; ly1 = ph - py0; lw = pw; lh = ph; break;
        case EPD_ROT_INVERTED_PORTRAIT:
            lx0 = ph - py1; lx1 = ph - py0; ly0 = px0; ly1 = px1; lw = ph; lh = pw; break;
        case EPD_ROT_LANDSCAPE:
        default:
            lx0 = px0; lx1 = px1; ly0 = py0; ly1 = py1; lw = pw; lh = ph; break;
    }
    lx0 -= margin; ly0 -= margin; lx1 += margin; ly1 += margin;
    if (lx0 < 0) lx0 = 0;
    if (ly0 < 0) ly0 = 0;
    if (lx1 > lw) lx1 = lw;
    if (ly1 > lh) ly1 = lh;
    EpdRect r = { lx0, ly0, lx1 - lx0, ly1 - ly0 };
    return r;
}

// 低电量省电（电量 ≤20% 且没在充电）：不做“借机整屏 GL16 整理”和静置整理，这两项每次要多驱动一整屏约 0.4 s。
// Low-battery lean mode (<=20% and not charging): skip the opportunistic whole-screen GL16 settle and the idle settle,
// each of which drives the whole panel for about 0.4 s.
static volatile bool s_lean;
void display_set_lean(bool on) { s_lean = on; }
bool display_lean(void) { return s_lean; }

enum EpdDrawError update_display_page_smart(EpdiyHighlevelState* hl, bool allow_du) {
    chg_scan_t sc;
    change_scan(hl, &sc);
    const int frac = sc.words ? (int)((sc.changed * 1000 + sc.words - 1) / sc.words) : 0;
    if (sc.changed == 0) {
        if (s_ghost_milli < 300 || s_lean) {
            ESP_LOGI(TAG, "smart present: skip, no change (ghost %d, %dC%s)", s_ghost_milli, s_temp_c, s_lean ? ", lean" : "");
            return EPD_DRAW_SUCCESS;
        }
        // 没变化但残影账不低：借这次整屏 GL16 把它整理一下。/ No change but the ledger is not low: settle it with one whole-screen GL16.
        const int64_t t0 = esp_timer_get_time();
        use_scan_for(&E0470_WAVEFORM, MODE_GL16);
        power_up();
        enum EpdDrawError e = hl_update_milli(hl, &E0470_WAVEFORM, MODE_GL16, false, NULL, 1000);
        ESP_LOGI(TAG, "smart present: GL16 whole, no change, settle ghost (%dC)", s_temp_c);
        rails_keepalive();
        perf_done(t0);
        return e;
    }
    const enum EpdDrawMode mode = (sc.gray || !allow_du) ? MODE_GL16 : MODE_DU;
    EpdRect lr = { 0, 0, 0, 0 };
    int rect_milli = 1000;
    bool region = false;
    if (sc.bbox_ok) {
        lr = phys_to_logical_rect(sc.px0, sc.py0, sc.px1, sc.py1, SMART_MARGIN);
        rect_milli = area_milli(&lr);
        region = rect_milli < SMART_WHOLE_RECT_MILLI && frac < SMART_WHOLE_CHANGED_MILLI && lr.width > 0 && lr.height > 0;
    }
    const char* const reason = sc.gray ? (region ? "gray change, small region" : "gray change, large") :
             allow_du ? (region ? "black/white change, small region" : "black/white change, large") : "gray mode only";
    const int64_t t0 = esp_timer_get_time();
    use_scan_for(&E0470_WAVEFORM, mode);
    power_up();
    enum EpdDrawError err;
    if (region) err = hl_update_milli(hl, &E0470_WAVEFORM, mode, false, &lr, rect_milli);
    else err = hl_update_milli(hl, &E0470_WAVEFORM, mode, false, NULL, mode == MODE_GL16 ? 1000 : frac);
    ESP_LOGI(TAG, "smart present: %s %s changed=%d permille rect=%d permille gray=%d ghost=%d %dC reason=%s",
             (mode & 0xF) == MODE_DU ? "DU" : "GL16", region ? "region" : "whole", frac, rect_milli, sc.gray ? 1 : 0,
             s_ghost_milli, s_temp_c, reason);
    (void)reason;  // 只在日志里用 / used by the log line only
    if (strcmp(s_push_mode, "DU") == 0) s_push_mode = "SMART/DU";
    else if (strcmp(s_push_mode, "DU/area") == 0) s_push_mode = "SMART/DU-area";
    else if (strcmp(s_push_mode, "GL16") == 0) s_push_mode = "SMART/GL16";
    else if (strcmp(s_push_mode, "GL16/area") == 0) s_push_mode = "SMART/GL16-area";
    rails_keepalive();
    perf_done(t0);
    return err;
}

/* ---- AJie 静置整理 / AJie idle settle ----
 * 页面静止一阵后（用户开着才会调用）做一次整屏 GL16：全像素按目标色重新推一遍，把“放一会变灰”的深色漂移和浅灰残余收回来，
 * 比 GC16 少一轮黑白闪。夜间模式不做（黑底 GL16 会整块抖）。做完残影账减半。
 * After the page has been still for a while (called only when the user enabled it) one whole-screen GL16 re-drives
 * every pixel toward its target, pulling back dark-state drift and light-gray residue without GC16's black-white
 * flash. Not in night mode (GL16 on a black ground shimmers). The ghost ledger is halved afterwards. */
enum EpdDrawError display_settle(EpdiyHighlevelState* hl) {
    if (s_invert || s_lean) return EPD_DRAW_SUCCESS;
    const int64_t t0 = esp_timer_get_time();
    const int saved = s_deghost;
    const int before = s_ghost_milli;
    s_deghost = 2;
    use_scan_for(&E0470_WAVEFORM, MODE_GL16);
    power_up();
    enum EpdDrawError err = hl_update_milli(hl, &E0470_WAVEFORM, MODE_GL16, true, NULL, 1000);
    s_deghost = saved;
    s_ghost_milli = before / 2;
    s_push_mode = "SETTLE";
    ESP_LOGI(TAG, "settle: GL16 whole screen, ghost %d -> %d, %dC", before, s_ghost_milli, s_temp_c);
    rails_keepalive();
    perf_done(t0);
    return err;
}

enum EpdDrawError update_display_from_white_with(
    EpdiyHighlevelState* hl, const EpdWaveform* waveform, enum EpdDrawMode mode
) {
    const int64_t t0 = esp_timer_get_time();
    use_scan_for(waveform, mode);
    power_up();
    epd_hl_waveform(hl, waveform);
    s_push_mode = (mode & 0xF) == MODE_GC16 ? "GC16/white" : "white";
    enum EpdDrawError result = display_raw_from_white(hl, mode, s_temp_c);
    epd_hl_waveform(hl, &E0470_WAVEFORM);
    s_soft_refreshes = 0;
    if ((mode & 0xF) == MODE_GC16) { s_ghost_milli = 0; s_du_streak = 0; }
    rails_keepalive();
    perf_done(t0);
    return result;
}

enum EpdDrawError update_display_from_white(EpdiyHighlevelState* hl) {
    return update_display_from_white_with(hl, &E0470_WAVEFORM, MODE_GC16);
}

enum EpdDrawError update_display_white(EpdiyHighlevelState* hl) {
    epd_hl_set_all_white(hl);
    return update_display_full(hl);
}

static bool s_white_exit;

void display_hold_white_exit(bool hold) {
    s_white_exit = hold;
}

bool display_take_white_exit(void) {
    const bool hold = s_white_exit;
    s_white_exit = false;
    return hold;
}

// 低温整屏 GC16 改用未裁剪的厂商 48 相表（多约 130 ms，饱和更充分）。默认关：需冷箱实测残影后再开。
// Cold full GC16 uses the untrimmed 48-phase vendor table (~130 ms more, fuller saturation). Off by default
// until verified in a cold box.
#ifndef DISPLAY_COLD_FULL_GC16
#define DISPLAY_COLD_FULL_GC16 0
#endif
#define DISPLAY_COLD_C 10

enum EpdDrawError update_display_full(EpdiyHighlevelState* hl) {
    const int64_t t0 = esp_timer_get_time();
    use_scan_for(&E0470_WAVEFORM, MODE_GC16);
    power_up();
#if DISPLAY_COLD_FULL_GC16
    const bool cold = s_temp_c < DISPLAY_COLD_C;
    if (cold) epd_hl_waveform(hl, &E0470_FULL_WAVEFORM);
    enum EpdDrawError result = hl_update(hl, cold ? &E0470_FULL_WAVEFORM : &E0470_WAVEFORM, MODE_GC16, true, NULL);
    if (cold) epd_hl_waveform(hl, &E0470_WAVEFORM);
#else
    enum EpdDrawError result = hl_update(hl, &E0470_WAVEFORM, MODE_GC16, true, NULL);
#endif
    rails_keepalive();
    perf_done(t0);
    return result;
}

// 指定波形整屏刷一次，刷完把默认波形装回去。用来 A/B 两条灰阶表。
// Present the whole screen with a given waveform, then restore the default. Used to A/B two gray tables.
enum EpdDrawError update_display_with(
    EpdiyHighlevelState* hl, const EpdWaveform* waveform, enum EpdDrawMode mode
) {
    const int64_t t0 = esp_timer_get_time();
    use_scan_for(waveform, mode);
    power_up();
    epd_hl_waveform(hl, waveform);
    enum EpdDrawError result = hl_update(hl, waveform, mode, false, NULL);
    epd_hl_waveform(hl, &E0470_WAVEFORM);
    rails_keepalive();
    perf_done(t0);
    return result;
}

enum EpdDrawError update_display_area_with(
    EpdiyHighlevelState* hl, const EpdWaveform* waveform, enum EpdDrawMode mode,
    EpdRect area
) {
    const int64_t t0 = esp_timer_get_time();
    use_scan_for(waveform, mode);
    power_up();
    epd_hl_waveform(hl, waveform);
    enum EpdDrawError result = hl_update(hl, waveform, mode, false, &area);
    epd_hl_waveform(hl, &E0470_WAVEFORM);
    rails_keepalive();
    perf_done(t0);
    return result;
}

// 供数不足时的兜底：把频率退回安全值，整屏白一次，让后面的差分刷有干净参考帧。
// Underrun fallback: drop to the safe clock and wipe the panel white so later differentials have a clean reference.
static int s_pclk_mhz = DISPLAY_PCLK_DEFAULT_MHZ;

int display_pclk_mhz(void) { return s_pclk_mhz; }

void guard_draw_result(EpdiyHighlevelState* hl, enum EpdDrawError result) {
    if (!(result & EPD_DRAW_EMPTY_LINE_QUEUE)) return;
    s_pclk_mhz = DISPLAY_PCLK_SAFE_MHZ;
    read_pico_epd_set_pclk(DISPLAY_PCLK_SAFE_MHZ);
    use_scan_for(&E0470_WAVEFORM, MODE_GC16);
    power_up();
    epd_clear();
    // 清物理屏后仅重置旧帧基准，保留目标页；否则局部刷新会留下整页白屏。
    // Reset only the old-frame baseline after clearing; preserving the target prevents blank pages after partial updates.
    display_raw_from_white(hl, MODE_GC16, s_temp_c);
    s_soft_refreshes = 0;
    s_ghost_milli = 0;
    s_du_streak = 0;
    rails_keepalive();
    ESP_LOGW(TAG, "line queue underrun, pclk back to %d MHz", DISPLAY_PCLK_SAFE_MHZ);
}
