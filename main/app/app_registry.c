/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 的页面清单（菜单顺序）。官方 demo 里的诊断页和睡眠页已删减；保留阅读器、传书、存储卡、字体、关于本机，
 * 以及开机断电续跑需要的设备自检。
 *
 * AJie page table. The official demo's diagnostic and sleep pages are trimmed; the reader,
 * transfer, storage, fonts and about pages stay, plus the device self-test that resumes after a power cut.
 */

#include "app_registry.h"

extern const app_desc_t app_ajie_home;
extern const app_desc_t app_ajie_shelf;
extern const app_desc_t app_ajie_weread;
extern const app_desc_t app_ajie_settings;
extern const app_desc_t app_ajie_panel;
extern const app_desc_t app_ajie_fonts;
extern const app_desc_t app_ajie_about;
extern const app_desc_t app_ajie_safe;    // AJie 诊断与恢复 / 安全模式 / Diagnostics / safe mode
extern const app_desc_t app_ajie_update;  // AJie 固件更新 / Firmware update
extern const app_desc_t app_ajie_stats;
extern const app_desc_t app_ajie_widgets;
extern const app_desc_t app_ajie_weather;
extern const app_desc_t app_ajie_album;
extern const app_desc_t app_ajie_apps;
extern const app_desc_t app_ajie_calendar;
extern const app_desc_t app_ajie_countdown;
extern const app_desc_t app_ajie_timer;
extern const app_desc_t app_ajie_todo;
extern const app_desc_t app_ajie_memo;
extern const app_desc_t app_ajie_remind;
extern const app_desc_t app_ajie_sudoku;
extern const app_desc_t app_ajie_2048;
extern const app_desc_t app_ajie_gomoku;
extern const app_desc_t app_ajie_transfer;
extern const app_desc_t app_ajie_standby;
extern const app_desc_t app_ajie_minesweeper;
extern const app_desc_t app_ajie_sokoban;
extern const app_desc_t app_ajie_woodfish;
extern const app_desc_t app_ajie_calculator;
extern const app_desc_t app_ajie_sync;
extern const app_desc_t app_ajie_fontstore;
extern const app_desc_t app_ajie_netdiag;
extern const app_desc_t app_ajie_graycal;  // AJie 灰阶条校准 / AJie gray-ramp calibration
extern const app_desc_t app_ajie_onboard;  // AJie 新手引导 / AJie first-run guide
extern const app_desc_t app_ajie_files;
extern const app_desc_t app_ajie_words;
extern const app_desc_t app_ajie_poems;
extern const app_desc_t app_ajie_hanzi;
extern const app_desc_t app_ajie_flashcards;
extern const app_desc_t app_ajie_formula;
extern const app_desc_t app_ajie_agenda;
extern const app_desc_t app_ajie_market;
extern const app_desc_t app_ajie_status;
extern const app_desc_t app_ajie_trmnl;
extern const app_desc_t app_ajie_ha;
extern const app_desc_t app_ajie_backup;
extern const app_desc_t app_ajie_klotski;
extern const app_desc_t app_ajie_24;
extern const app_desc_t app_ajie_tetris;
extern const app_desc_t app_ajie_idioms;
extern const app_desc_t app_ajie_subs;
extern const app_desc_t app_ajie_daily;
extern const app_desc_t app_home;
extern const app_desc_t app_sd;
extern const app_desc_t app_font_pick;
extern const app_desc_t app_selftest;
extern const app_desc_t app_ajie_frame;
extern const app_desc_t app_ajie_habits;
extern const app_desc_t app_ajie_stopwatch;
extern const app_desc_t app_ajie_counter;
extern const app_desc_t app_ajie_ledger;
extern const app_desc_t app_ajie_convert;
extern const app_desc_t app_ajie_score;
extern const app_desc_t app_ajie_sketch, app_ajie_xiangqi, app_ajie_solitaire, app_ajie_nonogram, app_ajie_dice,
    app_ajie_metronome;
extern const app_desc_t app_book;
extern const app_desc_t app_transfer;

static const app_desc_t* const s_apps[] = {
    &app_ajie_home,
    &app_ajie_shelf,
    &app_ajie_weread,
    &app_ajie_settings,
    &app_ajie_panel,
    &app_ajie_fonts,
    &app_ajie_about,
    &app_ajie_safe,
    &app_ajie_update,
    &app_ajie_stats,
    &app_ajie_widgets,
    &app_ajie_weather,
    &app_ajie_album,
    &app_ajie_apps,
    &app_ajie_calendar,
    &app_ajie_countdown,
    &app_ajie_timer,
    &app_ajie_todo,
    &app_ajie_memo,
    &app_ajie_remind,
    &app_ajie_sudoku,
    &app_ajie_2048,
    &app_ajie_gomoku,
    &app_ajie_transfer,
    &app_ajie_standby,
    &app_ajie_minesweeper,
    &app_ajie_sokoban,
    &app_ajie_woodfish,
    &app_ajie_calculator,
    &app_ajie_sync,
    &app_ajie_fontstore,
    &app_ajie_netdiag,
    &app_ajie_graycal,
    &app_ajie_onboard,
    &app_ajie_files,
    &app_ajie_words,
    &app_ajie_poems,
    &app_ajie_hanzi,
    &app_ajie_flashcards,
    &app_ajie_formula,
    &app_ajie_agenda,
    &app_ajie_market,
    &app_ajie_status,
    &app_ajie_trmnl,
    &app_ajie_ha,
    &app_ajie_backup,
    &app_ajie_klotski,
    &app_ajie_24,
    &app_ajie_tetris,
    &app_ajie_idioms,
    &app_ajie_subs,
    &app_ajie_daily,
    &app_ajie_frame,
    &app_ajie_habits,
    &app_ajie_stopwatch,
    &app_ajie_counter,
    &app_ajie_ledger,
    &app_ajie_convert,
    &app_ajie_score,
    &app_ajie_sketch,
    &app_ajie_xiangqi,
    &app_ajie_solitaire,
    &app_ajie_nonogram,
    &app_ajie_dice,
    &app_ajie_metronome,
    &app_book,
    &app_transfer,
    &app_font_pick,
    &app_sd,
    &app_home,
    &app_selftest,
};

#define APP_COUNT ((int)(sizeof(s_apps) / sizeof(s_apps[0])))

int app_count(void) {
    return APP_COUNT;
}

const app_desc_t* app_at(int index) {
    if (index < 0 || index >= APP_COUNT) return NULL;
    return s_apps[index];
}

int app_index_of(const app_desc_t* app) {
    for (int i = 0; i < APP_COUNT; i++) {
        if (s_apps[i] == app) return i;
    }
    return -1;
}

const app_desc_t* app_home_page(void) {
    return &app_ajie_home;
}

const app_desc_t* app_panel_page(void) {
    return &app_ajie_panel;
}

const app_desc_t* app_selftest_page(void) {
    return &app_selftest;
}
