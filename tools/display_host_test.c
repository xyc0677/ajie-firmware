/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 真实 display.c 欠载恢复回归；仅模拟硬件与高层 framebuffer 边界。
 * Regression for real display.c underrun recovery, mocking hardware and high-level framebuffer boundaries only.
 * 冻结：目标画面不得丢失；白色基准只作用于后缓冲。
 * Frozen: Preserve the requested picture; the white baseline affects only the back buffer.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "read_pico_board.h"

#define FB_BYTES 2048
const EpdWaveform E0470_WAVEFORM = {0}, E0470_FOLLOW_WAVEFORM = {1};
static uint8_t target[FB_BYTES], presented[FB_BYTES];
static int clocks, powerons, clears, draws, full_draws, safe_clock, prefill;
static bool white_baseline, correct_target_at_draw;

void read_pico_epd_set_pclk(int mhz) { ++clocks; safe_clock = mhz; }
void read_pico_epd_use_scan(read_pico_epd_scan_t scan) { assert(scan == READ_PICO_EPD_SCAN_FULL); }
void epd_lcd_set_prefill_lines(int lines) { prefill = lines; }
void epd_poweron(void) { ++powerons; }
void epd_poweroff(void) {}
void epd_clear(void) { assert(powerons > 0); ++clears; }
int64_t esp_timer_get_time(void) { return 1000000; }
// AJie：温度与尺寸边界（无 SY7636A 状态 → 25 °C）。/ AJie: temperature and size boundaries (no SY7636A status -> 25 C).
sy7636a_handle_t read_pico_sy7636a(void) { return NULL; }
const sy7636a_status_t* sy7636a_last(sy7636a_handle_t h) { (void)h; return NULL; }
static int s_w = 16, s_h = 16;  // 智能刷新测试里改成更大的屏 / the smart-present test uses a bigger panel
static enum EpdRotation s_rot = EPD_ROT_LANDSCAPE;
int epd_width(void) { return s_w; }
int epd_height(void) { return s_h; }
enum EpdRotation epd_get_rotation(void) { return s_rot; }
static EpdRect last_area;
static bool last_was_area;

// 与 highlevel.c:307 相同：该 API 清前缓冲，而不是参考后缓冲。
// Match highlevel.c:307: this API clears the front buffer, not the reference back buffer.
void epd_hl_set_all_white(EpdiyHighlevelState* hl) { memset(hl->front_fb, 255, FB_BYTES); }
void epd_hl_waveform(EpdiyHighlevelState* hl, const EpdWaveform* waveform) { hl->waveform = waveform; }
static bool guard_phase = true;
static enum EpdDrawMode last_mode;
static enum EpdDrawError draw(EpdiyHighlevelState* hl, enum EpdDrawMode mode, int temperature, bool full) {
    last_mode = mode;
    assert(temperature == 25);
    if (guard_phase) assert(mode == MODE_GC16 && clears > 0);
    ++draws;
    full_draws += full;
    white_baseline = true;
    for (size_t i = 0; i < FB_BYTES; ++i) if (hl->back_fb[i] != 255) white_baseline = false;
    correct_target_at_draw = memcmp(hl->front_fb, target, FB_BYTES) == 0;
    memcpy(presented, hl->front_fb, FB_BYTES);
    memcpy(hl->back_fb, hl->front_fb, FB_BYTES);
    return EPD_DRAW_SUCCESS;
}
enum EpdDrawError epd_hl_update_screen(EpdiyHighlevelState* hl, enum EpdDrawMode mode, int temperature) {
    last_was_area = false;
    return draw(hl, mode, temperature, false);
}
enum EpdDrawError epd_hl_update_screen_full(EpdiyHighlevelState* hl, enum EpdDrawMode mode, int temperature) {
    last_was_area = false;
    return draw(hl, mode, temperature, true);
}
// 与 highlevel.c:142 相同：白后缓冲后，强制整屏推目标前缓冲。
// Match highlevel.c:142: whiten the back buffer, then force a full update from the target front buffer.
enum EpdDrawError epd_hl_update_area(EpdiyHighlevelState* hl, enum EpdDrawMode mode, int temperature, EpdRect a) {
    last_area = a;
    last_was_area = true;
    return draw(hl, mode, temperature, false);
}
enum EpdDrawError epd_hl_update_area_full(EpdiyHighlevelState* hl, enum EpdDrawMode mode, int temperature, EpdRect a) {
    last_area = a;
    last_was_area = true;
    return draw(hl, mode, temperature, true);
}
enum EpdDrawError epd_hl_update_screen_from_white(EpdiyHighlevelState* hl, enum EpdDrawMode mode, int temperature) {
    memset(hl->back_fb, 255, FB_BYTES);
    return epd_hl_update_screen_full(hl, mode, temperature);
}

int main(void) {
    uint8_t front[FB_BYTES], back[FB_BYTES];
    for (size_t i = 0; i < FB_BYTES; ++i) target[i] = (uint8_t)(i * 37U + 3U);
    memcpy(front, target, FB_BYTES);
    memset(back, 0x55, FB_BYTES);
    EpdiyHighlevelState hl = {.front_fb = front, .back_fb = back, .waveform = &E0470_WAVEFORM};
    guard_draw_result(&hl, EPD_DRAW_SUCCESS);
    guard_draw_result(&hl, EPD_DRAW_OTHER_ERROR);
    assert(!clocks && !clears && !draws && !memcmp(front, target, FB_BYTES));
    for (int bulk = 0; bulk < 2; ++bulk) {
        memcpy(front, target, FB_BYTES);
        memset(back, 0x55, FB_BYTES);
        clocks = powerons = clears = draws = full_draws = 0;
        display_set_bulk_io(bulk != 0);
        guard_draw_result(&hl, EPD_DRAW_EMPTY_LINE_QUEUE | EPD_DRAW_OTHER_ERROR);
        if (memcmp(front, target, FB_BYTES)) {
            fputs("FAIL: underrun recovery erased target front_fb (white screen regression)\n", stderr);
            return 1;
        }
        assert(correct_target_at_draw && !memcmp(presented, target, FB_BYTES));
        assert(white_baseline && full_draws == 1 && draws == 1);
        assert(!memcmp(back, target, FB_BYTES));
        assert(clocks == 1 && safe_clock == DISPLAY_PCLK_SAFE_MHZ && display_pclk_mhz() == DISPLAY_PCLK_SAFE_MHZ);
        assert(powerons == 1 && clears == 1 && prefill == (bulk ? 127 : 32));
    }
    puts("display underrun: front retained, white back baseline, full GC16 recovery and bulk prefill passed");

    // AJie：自动波形——只有黑白变化走 DU，任何变成中间灰的像素走 GL16。
    // AJie: auto waveform, DU for black/white-only changes, GL16 when any changed pixel targets a mid gray.
    guard_phase = false;
    memset(front, 0xFF, FB_BYTES);
    memset(back, 0xFF, FB_BYTES);
    front[5] = 0x00;
    front[77] = 0xF0;
    update_display_auto(&hl);
    assert(last_mode == MODE_DU);
    front[9] = 0x7F;  // 一个像素变成灰 7 / one pixel becomes gray 7
    update_display_auto(&hl);
    assert(last_mode == MODE_GL16);
    memcpy(back, front, FB_BYTES);  // 灰像素已在屏上且没变化 → DU 也行 / Unchanged gray already on panel: DU is fine
    front[3] = 0x0F;
    update_display_auto(&hl);
    assert(last_mode == MODE_DU);
    // 残影预算：整屏 GC16 清零，整屏 DU 记 1 屏，阈值 0.5 屏时到期；超过 3 倍时单次差分升 GC16。
    // Ghost budget: full GC16 resets, a full DU adds one screen, due at 0.5; past 3x a soft push is promoted.
    update_display_full(&hl);
    assert(display_ghost_milli() == 0 && !display_cleanup_due());
    display_set_cleanup_budget(500);
    update_display_mode(&hl, MODE_DU);
    assert(display_ghost_milli() == 1000 && display_cleanup_due() && last_mode == MODE_DU);
    update_display_mode(&hl, MODE_DU);
    assert(last_mode == MODE_DU && display_ghost_milli() == 2000);
    update_display_mode(&hl, MODE_DU);  // 2000 ≥ 1500 → 升级 / promoted
    assert(last_mode == MODE_GC16 && display_ghost_milli() == 0);
    display_set_auto_promote(false);
    for (int i = 0; i < 4; ++i) update_display_mode(&hl, MODE_GL16);
    // GL16 的残影权重现在是 3（原来 1），4 次整屏 GL16 记 3 屏。/ GL16 ghost weight is now 3 (was 1): four full GL16 pushes add 3 screens.
    assert(last_mode == MODE_GL16 && display_ghost_milli() == 3000);
    assert(display_temperature_c() == 25);
    puts("display auto waveform and ghost budget passed");
    // AJie：智能刷新——按变化量选 DU/GL16、小变化只推外接矩形、没变化跳过、旋转换算、静置整理。
    // AJie: smart present, DU/GL16 by what changed, only the bounding box for small changes, skip when nothing changed,
    // rotation mapping, idle settle.
    display_set_auto_promote(false);
    s_w = 128; s_h = 32;  // 每行 64 字节、16 个字，共 32 行 = 2048 字节 / 64 bytes (16 words) per row, 32 rows = 2048 bytes
    memset(front, 0xFF, FB_BYTES);
    memset(back, 0xFF, FB_BYTES);
    update_display_full(&hl);  // 残影账清零 / ledger reset
    int before = draws;
    update_display_page_smart(&hl, true);  // 一点没变 → 跳过 / no change: skipped
    assert(draws == before);
    // 第 16 行第 8 个字（字节 16*64+8*4）里一个像素变黑：物理像素 x 64..72、y 16..17。
    // One pixel turns black in word 8 of row 16: physical x 64..72, y 16..17.
    front[16 * 64 + 8 * 4] = 0x0F;
    update_display_page_smart(&hl, true);
    assert(draws == before + 1 && last_mode == MODE_DU && last_was_area);
    // 横屏：逻辑矩形 = 物理矩形外扩 24 并裁到 128×32。/ Landscape: logical rect = physical rect grown by 24, clipped to 128x32.
    assert(last_area.x == 40 && last_area.y == 0 && last_area.width == 56 && last_area.height == 32);
    // 竖屏：逻辑 x = 物理 y、逻辑 y = 宽 - 物理 x（逻辑尺寸 32×128），与 epdiy 的 _inverse_rotated_area 互逆。
    // Portrait: logical x = physical y, logical y = width - physical x (logical size 32x128); inverse of epdiy's _inverse_rotated_area.
    s_rot = EPD_ROT_PORTRAIT;
    front[16 * 64 + 8 * 4] = 0xFF;
    update_display_page_smart(&hl, true);  // 变回白（又一次变化）/ back to white (another change)
    assert(last_was_area && last_area.x == 0 && last_area.y == 32 && last_area.width == 32 && last_area.height == 56);
    s_rot = EPD_ROT_LANDSCAPE;
    // 中间灰 → GL16（区域，全像素）。/ A mid gray -> GL16 (region, full-pixel).
    front[3 * 64 + 20] = 0x77;
    update_display_page_smart(&hl, true);
    assert(last_mode == MODE_GL16 && last_was_area);
    // allow_du=false：只黑白变化也用 GL16。/ allow_du false: GL16 even for black/white-only changes.
    front[5 * 64 + 40] = 0x00;
    update_display_page_smart(&hl, false);
    assert(last_mode == MODE_GL16);
    // 大面积变化（超过 45%）→ 整屏。/ A large change (over 45%) -> whole screen.
    for (size_t i = 0; i < FB_BYTES; i += 4) front[i] = (i / 4) & 1 ? 0x00 : 0xFF;
    update_display_page_smart(&hl, true);
    assert(!last_was_area && last_mode == MODE_DU);
    // 夜间模式：front 是正常极性、back 是屏上极性，扫描要按极性对账；front==back 取反后才算“没变”。
    // Night mode: front is the normal polarity and back the panel's; the scan compares across the polarity.
    display_set_invert(true);
    memcpy(front, front, FB_BYTES);
    for (size_t i = 0; i < FB_BYTES; i++) back[i] = (uint8_t)~front[i];
    before = draws;
    update_display_page_smart(&hl, true);
    assert(draws == before);  // 按极性对账没有变化 / no change across the polarity
    display_set_invert(false);
    // 静置整理：整屏 GL16，残影账减半，夜间模式不做。/ Idle settle: whole-screen GL16, ledger halved, not in night mode.
    memcpy(back, front, FB_BYTES);
    update_display_full(&hl);
    update_display_mode(&hl, MODE_DU);
    update_display_mode(&hl, MODE_DU);
    const int g0 = display_ghost_milli();
    assert(g0 >= 1500);
    before = draws;
    display_settle(&hl);
    assert(draws == before + 1 && last_mode == MODE_GL16 && !last_was_area);
    assert(display_ghost_milli() == g0 / 2);
    display_set_invert(true);
    before = draws;
    display_settle(&hl);
    assert(draws == before);
    display_set_invert(false);
    s_w = 16; s_h = 16;
    puts("display smart present: skip, DU/GL16 choice, region rect (landscape and portrait), night polarity and idle settle passed");

}
