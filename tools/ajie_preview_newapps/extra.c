/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 新应用预览的补充桩：跟随波形、底部提示条、宫格里引用到的其它应用地址。
 * Extra stubs for the new-apps preview: follow waveform, bottom notice bar and the addresses of the other
 * apps the grid references.
 */
#include <stdint.h>

#include "ajie_ui.h"
#include "app.h"
#include "display.h"

const EpdWaveform E0470_FOLLOW_WAVEFORM;

void ajie_toast_draw(uint8_t* fb, const char* msg) {
    if (!msg || !msg[0]) return;
    // 与 main/apps/ajie_common.c 相同。/ Same as main/apps/ajie_common.c.
    EpdRect r = { AJ_MARGIN, AJ_H - 150, AJ_W - 2 * AJ_MARGIN, 84 };
    aj_card_dark(fb, r);
    aj_text_fit_t(fb, r.x + 28, r.y + (r.height - AJ_PX_SMALL) / 2 - 6, r.width - 70, AJ_PX_SMALL, msg, true, 15, 0);
}
void ajie_toast_set(const char* msg) { (void)msg; }

#define A(n) const app_desc_t n = { .title = #n };
A(app_ajie_transfer) A(app_ajie_standby) A(app_ajie_minesweeper) A(app_ajie_sokoban) A(app_ajie_woodfish)
A(app_ajie_calculator) A(app_ajie_sync) A(app_ajie_files) A(app_ajie_words) A(app_ajie_poems) A(app_ajie_hanzi)
A(app_ajie_flashcards) A(app_ajie_formula) A(app_ajie_agenda) A(app_ajie_market) A(app_ajie_status) A(app_ajie_trmnl)
A(app_ajie_klotski) A(app_ajie_24) A(app_ajie_tetris) A(app_ajie_idioms) A(app_ajie_subs) A(app_ajie_todo)
A(app_ajie_memo) A(app_ajie_remind) A(app_ajie_ha) A(app_ajie_backup) A(app_ajie_calendar) A(app_ajie_countdown)
A(app_ajie_timer) A(app_ajie_sudoku) A(app_ajie_2048) A(app_ajie_gomoku) A(app_ajie_album) A(app_ajie_weather)
A(app_ajie_frame) A(app_ajie_habits) A(app_ajie_stopwatch) A(app_ajie_counter) A(app_ajie_ledger)
A(app_ajie_convert) A(app_ajie_score)
// 新应用还没编进来时的弱占位。/ Weak placeholders while a new app is not compiled in.
#define W(n) __attribute__((weak)) const app_desc_t n = { .title = #n };
W(app_ajie_sketch) W(app_ajie_xiangqi) W(app_ajie_solitaire) W(app_ajie_nonogram) W(app_ajie_dice) W(app_ajie_metronome)
__attribute__((weak)) void pv_sketch(void) {}
__attribute__((weak)) void pv_xiangqi(void) {}
__attribute__((weak)) void pv_solitaire(void) {}
__attribute__((weak)) void pv_nonogram(void) {}
__attribute__((weak)) void pv_dice(void) {}
__attribute__((weak)) void pv_metronome(void) {}
