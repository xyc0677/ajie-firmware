/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 小游戏规则的主机单元测试：扫雷（首挖安全、连片展开、双击翻开、胜负、最佳用时存取）、
 * 推箱子（全部关卡可解析、已知解能过关、撤销还原、存档）、电子木鱼（计数饱和、闲置存盘、局刷）、
 * 计算器（连续运算、百分号、除零、输入上限、C / AC）。每个游戏单独编译一次，直接包含页面源文件。
 * 用法：tools/run_ajie_games_host_test.sh
 *
 * Host unit tests for the AJie game rules: minesweeper (safe first dig, flood, chord, win/lose, best
 * time persistence), sokoban (every level parses, known solutions win, undo restores, persistence),
 * woodfish (saturating count, idle checkpoint, partial update) and calculator (chained operations,
 * percent, divide by zero, input limit, C / AC). Each game is compiled on its own and includes its
 * page source directly. Usage: tools/run_ajie_games_host_test.sh
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

static int s_fail, s_pass;
#define CHECK(cond) do { if (cond) s_pass++; else { s_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_STR(a, b) do { if (!strcmp((a), (b))) s_pass++; else { s_fail++; printf("FAIL %s:%d  \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); } } while (0)

#include "ui_gesture.h"

static app_redraw_t send(const app_desc_t* app, app_ctx_t* ctx, ui_gesture_type_t t, int x, int y) {
    ui_gesture_event_t ev = { .type = t, .x0 = (uint16_t)x, .y0 = (uint16_t)y, .x = (uint16_t)x, .y = (uint16_t)y };
    return app->on_gesture(ctx, &ev);
}

#if defined(GAME_MINES)
/* ======================= 扫雷 / Minesweeper ======================= */
#include "app_ajie_minesweeper.c"

// 手工布雷并算邻数。/ Place mines by hand and compute neighbour counts.
static void set_mines(ms_board_t* b, int level, const int* rc, int n) {
    ms_init(b, level);
    b->mines = (uint16_t)n;
    for (int k = 0; k < n; k++) b->cell[rc[2 * k] * b->cols + rc[2 * k + 1]] |= MS_MINE;
    for (int r = 0; r < b->rows; r++)
        for (int c = 0; c < b->cols; c++) {
            int m = 0;
            for (int dr = -1; dr <= 1; dr++)
                for (int dc = -1; dc <= 1; dc++)
                    if ((dr || dc) && ms_in(b, r + dr, c + dc) && (b->cell[(r + dr) * b->cols + c + dc] & MS_MINE)) m++;
            if (!(b->cell[r * b->cols + c] & MS_MINE)) b->cell[r * b->cols + c] |= (uint8_t)m;
        }
    b->placed = true;
}

static int count(const ms_board_t* b, uint8_t bit) {
    int n = 0;
    for (int i = 0; i < b->rows * b->cols; i++) n += (b->cell[i] & bit) != 0;
    return n;
}

static void test(void) {
    ms_board_t b;
    // 首挖必安全，3×3 内无雷，雷数正确。/ The first dig is safe, its 3x3 has no mine and the count is right.
    for (int level = 0; level < 3; level++)
        for (int seed = 1; seed <= 300; seed++) {
            host_rng_seed((uint32_t)seed * 7919u);
            ms_init(&b, level);
            const int r = seed % b.rows, c = (seed * 5) % b.cols;
            const bool boom = ms_dig(&b, r, c);
            if (boom || count(&b, MS_MINE) != b.mines) { CHECK(!boom); CHECK(count(&b, MS_MINE) == b.mines); break; }
            for (int dr = -1; dr <= 1; dr++)
                for (int dc = -1; dc <= 1; dc++)
                    if (ms_in(&b, r + dr, c + dc) && (b.cell[(r + dr) * b.cols + c + dc] & MS_MINE)) { CHECK(!"mine in safe zone"); return; }
            // 第一下点的必是零格，连同邻格至少翻开 4 格（角上）。/ The first cell is a zero, so at least 4 cells open (corner).
            if (b.opened < 4 || (b.cell[r * b.cols + c] & MS_N_MASK)) { CHECK(b.opened >= 4); CHECK(!(b.cell[r * b.cols + c] & MS_N_MASK)); break; }
        }
    CHECK(b.rows == 16 && b.mines == 50);

    // 单雷角落：从对角挖开一次就赢。/ One corner mine: one dig from the far corner wins.
    const int one[] = { 0, 0 };
    set_mines(&b, 0, one, 1);
    CHECK(!ms_dig(&b, 8, 8));
    CHECK(b.opened == 80);
    CHECK(ms_won(&b));

    // 展开会停在数字边上。/ The flood stops at numbers.
    const int wall[] = { 0, 4, 1, 4, 2, 4, 3, 4, 4, 4, 5, 4, 6, 4, 7, 4, 8, 4 };
    set_mines(&b, 0, wall, 9);
    CHECK(!ms_dig(&b, 4, 0));
    CHECK(b.opened == 36);  // 左边 4 列 / The four left columns
    CHECK((b.cell[4 * 9 + 3] & MS_OPEN) && (b.cell[4 * 9 + 3] & MS_N_MASK) == 3);
    CHECK(!(b.cell[4 * 9 + 5] & MS_OPEN));
    CHECK(!ms_won(&b));

    // 双击翻开：旗数对上才翻；插错旗会炸。/ Chord: opens only when flags match; a wrong flag explodes.
    const int two[] = { 0, 0, 0, 2 };
    set_mines(&b, 0, two, 2);
    CHECK(!ms_dig(&b, 1, 1));
    CHECK((b.cell[1 * 9 + 1] & MS_N_MASK) == 2);
    CHECK(!ms_chord(&b, 1, 1));
    CHECK(!(b.cell[0 * 9 + 1] & MS_OPEN));
    ms_flag(&b, 0, 0);
    ms_flag(&b, 0, 2);
    CHECK(b.flags == 2);
    CHECK(!ms_chord(&b, 1, 1));
    CHECK((b.cell[0 * 9 + 1] & MS_OPEN) && (b.cell[2 * 9 + 2] & MS_OPEN));
    CHECK(!b.exploded);
    set_mines(&b, 0, two, 2);
    ms_dig(&b, 1, 1);
    ms_flag(&b, 0, 0);
    ms_flag(&b, 0, 1);  // 插错 / wrong flag
    CHECK(ms_chord(&b, 1, 1));
    CHECK(b.exploded && (b.cell[2] & MS_BOOM));

    // 旗：开关计数；翻开的格不能插；有旗的格挖不开。/ Flags toggle the count; open cells refuse flags; flagged cells refuse digs.
    set_mines(&b, 0, one, 1);
    ms_flag(&b, 0, 0);
    CHECK(b.flags == 1);
    CHECK(!ms_dig(&b, 0, 0) && !(b.cell[0] & MS_OPEN));
    ms_flag(&b, 0, 0);
    CHECK(b.flags == 0);
    CHECK(ms_dig(&b, 0, 0));
    CHECK(b.exploded);
    ms_flag(&b, 0, 0);
    CHECK(b.flags == 0);

    // 页面流程：踩雷亮雷；赢了全插旗、记最佳并存 NVS。/ Page flow: a loss shows mines; a win flags all, records the best time in NVS.
    app_ctx_t ctx = { .fb = host_fb, .now_ms = 1000 };
    host_rng_seed(42);
    app_ajie_minesweeper.on_enter(&ctx);
    app_ajie_minesweeper.render(&ctx, host_fb);
    new_game(0);
    const int s = cell_px();
    CHECK(send(&app_ajie_minesweeper, &ctx, UI_GESTURE_TAP, board_x() + 4 * s + s / 2, BOARD_Y + 4 * s + s / 2) == APP_REDRAW_PAGE);
    CHECK(s_state == G_PLAY);
    ctx.now_ms += 61500;
    for (int i = 0; i < 81 && s_state == G_PLAY; i++)
        if (!(s_b.cell[i] & (MS_MINE | MS_OPEN))) act_cell(&ctx, i / 9, i % 9, false);
    CHECK(s_state == G_WON);
    CHECK(s_best[0] == 61);
    CHECK(count(&s_b, MS_FLAG) == 10 && s_b.flags == 10);
    s_best[0] = 0;
    load_best();
    CHECK(s_best[0] == 61);
    // 计时局刷：玩着时每秒一次。/ Clock partial update: once a second while playing.
    new_game(0);
    act_cell(&ctx, 4, 4, false);
    CHECK(app_ajie_minesweeper.on_tick(&ctx) == APP_REDRAW_AREA);
    CHECK(app_ajie_minesweeper.on_tick(&ctx) == APP_REDRAW_NONE);
    ctx.now_ms += 1000;
    CHECK(app_ajie_minesweeper.on_tick(&ctx) == APP_REDRAW_AREA);
    // 离页暂停计时。/ Leaving pauses the clock.
    const int before = elapsed_sec(ctx.now_ms);
    app_ajie_minesweeper.on_exit(&ctx);
    ctx.now_ms += 500000;
    app_ajie_minesweeper.on_enter(&ctx);
    CHECK(elapsed_sec(ctx.now_ms) == before);
    for (int i = 0; i < 81; i++)
        if (s_b.cell[i] & MS_MINE) { act_cell(&ctx, i / 9, i % 9, false); break; }
    CHECK(s_state == G_LOST);
    CHECK(count(&s_b, MS_MINE | 0) == count(&s_b, MS_MINE));
    int shown = 0;
    for (int i = 0; i < 81; i++) shown += (s_b.cell[i] & MS_MINE) && (s_b.cell[i] & MS_OPEN);
    CHECK(shown == 10);
    CHECK(s_best[0] == 61);
}

#elif defined(GAME_SOKOBAN)
/* ======================= 推箱子 / Sokoban ======================= */
#include "app_ajie_sokoban.c"

// 广度优先求出的最少步解。/ Minimum-move solutions found by breadth-first search.
static const char* const k_solutions[4] = {
    "dlurrrdlullddruluruuldrddrruldluu",
    "rddlruulduullddr",
    "ruullluldrrrrddlurulllddllluurrdrdluuurdd",
    "ulldldruurrdllrrddlurul",
};

static int dir_of(char ch) { return ch == 'u' ? 0 : ch == 'd' ? 1 : ch == 'l' ? 2 : 3; }

static void test(void) {
    static sk_board_t b, start;
    CHECK(SK_LEVELS == 155);
    int maxcells = 0;
    for (int i = 0; i < SK_LEVELS; i++) {
        if (!sk_load(&b, i)) { printf("level %d failed to load\n", i + 1); CHECK(0); continue; }
        int boxes = 0, goals = 0;
        for (int k = 0; k < b.rows * b.cols; k++) {
            boxes += (b.cell[k] & SK_BOX) != 0;
            goals += (b.cell[k] & SK_GOAL) != 0;
            // 墙里嵌着的“箱在目标”只是装饰，其余箱子必须在内部。/ Boxes on goals set in walls are decoration; other boxes must be inside.
            if ((b.cell[k] & SK_BOX) && !(b.cell[k] & (SK_IN | SK_GOAL))) { printf("level %d box outside\n", i + 1); CHECK(0); }
        }
        if (boxes != goals || !boxes || sk_won(&b)) { printf("level %d boxes %d goals %d\n", i + 1, boxes, goals); CHECK(0); }
        if (b.rows * b.cols > maxcells) maxcells = b.rows * b.cols;
    }
    CHECK(maxcells == 510);
    printf("sokoban: %d levels, largest %d cells, board %zu bytes\n", SK_LEVELS, maxcells, sizeof(sk_board_t));
    CHECK(sizeof(sk_board_t) < 1024);

    for (int i = 0; i < 4; i++) {
        sk_load(&b, i);
        start = b;
        const char* m = k_solutions[i];
        int pushes = 0;
        for (const char* p = m; *p; p++) {
            const int r = sk_move(&b, dir_of(*p));
            CHECK(r > 0);
            pushes += r == 2;
        }
        CHECK(sk_won(&b));
        CHECK(b.moves == strlen(m) && b.pushes == pushes);
        // 全部撤销回到开局。/ Undoing everything returns to the start.
        while (sk_undo(&b)) {}
        CHECK(!memcmp(b.cell, start.cell, sizeof(b.cell)));
        CHECK(b.pr == start.pr && b.pc == start.pc && b.moves == 0 && b.pushes == 0);
    }

    // 撞墙不动、不记历史；箱子后面是墙推不动。/ Walls block without history; a box backed by a wall does not move.
    sk_load(&b, 0);  // "####|# .#|#  ###|#*@  #|#  $ #|#  ###|####"
    CHECK(b.pr == 3 && b.pc == 2);
    CHECK(sk_move(&b, 2) == 0);  // 左边是箱在目标、再左是墙 / Box on goal to the left, then a wall
    CHECK(sk_move(&b, 0) == 1 && sk_move(&b, 0) == 1);
    CHECK(sk_move(&b, 0) == 0);
    CHECK(b.hist_n == 2 && b.moves == 2);

    // 历史满 400 步丢最旧的。/ History drops the oldest steps past 400.
    sk_load(&b, 1);
    for (int k = 0; k < 450; k++) CHECK(sk_move(&b, k % 2 ? 2 : 3) == 1);
    CHECK(b.hist_n == SK_HIST && b.moves == 450);
    int undone = 0;
    while (sk_undo(&b)) undone++;
    CHECK(undone == SK_HIST && b.moves == 50);

    // 页面：过关记入位图并存 NVS，重读还在。/ Page: a solve sets the bitmap in NVS and survives a reload.
    app_ctx_t ctx = { .fb = host_fb, .now_ms = 1000 };
    app_ajie_sokoban.on_enter(&ctx);
    open_level(1);
    for (const char* p = k_solutions[1]; *p; p++) step(dir_of(*p));
    CHECK(sk_won(&s_b) && solved(1));
    CHECK(step(0) == APP_REDRAW_NONE);  // 过关后不再走 / No moves after a solve
    app_ajie_sokoban.render(&ctx, host_fb);
    CHECK(s_next_btn.width > 0);
    send(&app_ajie_sokoban, &ctx, UI_GESTURE_TAP, s_next_btn.x + 10, s_next_btn.y + 10);
    CHECK(s_cur == 2 && s_b.moves == 0);
    memset(s_solved, 0, sizeof(s_solved));
    s_cur = 0;
    load_state();
    CHECK(solved(1) && !solved(0) && s_cur == 2);
    // 滑动与点格子都能走。/ Swipes and board taps both move.
    CHECK(send(&app_ajie_sokoban, &ctx, UI_GESTURE_SWIPE_R, 300, 600) == APP_REDRAW_PAGE);  // 第 3 关第一步是 r / Level 3 starts with r
    CHECK(s_b.moves == 1);
    app_ajie_sokoban.render(&ctx, host_fb);
    send(&app_ajie_sokoban, &ctx, UI_GESTURE_TAP, s_undo_btn.x + 10, s_undo_btn.y + 10);
    CHECK(s_b.moves == 0);
    // 选关翻页。/ Level picker paging.
    send(&app_ajie_sokoban, &ctx, UI_GESTURE_TAP, s_pick_btn.x + 10, s_pick_btn.y + 10);
    CHECK(s_view == V_PICK && s_page == 0);
    app_ajie_sokoban.render(&ctx, host_fb);
    send(&app_ajie_sokoban, &ctx, UI_GESTURE_SWIPE_R, 300, 600);
    CHECK(s_page == 5);
    app_ajie_sokoban.render(&ctx, host_fb);
    send(&app_ajie_sokoban, &ctx, UI_GESTURE_TAP, s_tile[4].x + 10, s_tile[4].y + 10);
    CHECK(s_view == V_PLAY && s_cur == 154);
}

#elif defined(GAME_WOODFISH)
/* ======================= 电子木鱼 / Woodfish ======================= */
#include "app_ajie_woodfish.c"

static void test(void) {
    app_ctx_t ctx = { .fb = host_fb, .now_ms = 5000 };
    app_ajie_woodfish.on_enter(&ctx);
    CHECK(s_total == 0 && s_sound);
    app_ajie_woodfish.render(&ctx, host_fb);
    // 空白处按下不算。/ A press on whitespace does not count.
    CHECK(send(&app_ajie_woodfish, &ctx, UI_GESTURE_PRESS, 20, 1000) == APP_REDRAW_NONE);
    CHECK(s_total == 0);
    host_area_pushes = 0;
    for (int i = 0; i < 5; i++) {
        ctx.now_ms += 150;
        CHECK(send(&app_ajie_woodfish, &ctx, UI_GESTURE_PRESS, FISH_CX, FISH_CY) == APP_REDRAW_AREA);
        app_ajie_woodfish.present(&ctx, APP_REDRAW_AREA);
    }
    CHECK(s_total == 5 && s_dirty && s_combo == 4);
    CHECK(host_area_pushes == 5);
    // 抬手的轻点不重复计数。/ The release tap does not count again.
    CHECK(send(&app_ajie_woodfish, &ctx, UI_GESTURE_TAP, FISH_CX, FISH_CY) == APP_REDRAW_NONE && s_total == 5);
    // 停手后一次定稿，再无动作。/ One settle after the taps stop, then nothing.
    ctx.now_ms += WF_SETTLE_MS;
    CHECK(app_ajie_woodfish.on_tick(&ctx) == APP_REDRAW_AREA && s_settle);
    app_ajie_woodfish.present(&ctx, APP_REDRAW_AREA);
    CHECK(!s_settle && !s_float);
    CHECK(app_ajie_woodfish.on_tick(&ctx) == APP_REDRAW_NONE);
    // 闲置不满 60 秒不写盘，满了写。/ No write before 60 s idle, a write after.
    ctx.now_ms = s_last_ms + WF_IDLE_SAVE_MS - 1;
    app_ajie_woodfish.on_tick(&ctx);
    CHECK(s_dirty);
    ctx.now_ms += 1;
    app_ajie_woodfish.on_tick(&ctx);
    CHECK(!s_dirty);
    s_total = 0;
    wf_load();
    CHECK(s_total == 5);
    // 饱和不回绕。/ Saturates instead of wrapping.
    s_total = UINT32_MAX - 1;
    wf_knock(ctx.now_ms);
    wf_knock(ctx.now_ms);
    CHECK(s_total == UINT32_MAX);
    app_ajie_woodfish.on_exit(&ctx);
    s_total = 0;
    wf_load();
    CHECK(s_total == UINT32_MAX);
    // 反码不配对的记录当作没有。/ A record with a bad complement reads as none.
    nvs_handle_t h;
    nvs_open(WF_NS, NVS_READWRITE, &h);
    const uint32_t bad[2] = { 77, 77 };
    nvs_set_blob(h, "merit", bad, sizeof(bad));
    nvs_close(h);
    s_total = 0;
    wf_load();
    CHECK(s_total == 0);
    // 声音开关存盘。/ The sound switch is saved.
    app_ajie_woodfish.render(&ctx, host_fb);
    send(&app_ajie_woodfish, &ctx, UI_GESTURE_TAP, s_sound_btn.x + 10, s_sound_btn.y + 10);
    CHECK(!s_sound);
    s_sound = true;
    wf_load();
    CHECK(!s_sound);
}

#elif defined(GAME_CALC)
/* ======================= 计算器 / Calculator ======================= */
#include "app_ajie_calculator.c"

// 按键串：数字 . + - * / % n(±) b(退格) c(清) =。/ Key string: digits . + - * / % n(±) b(backspace) c(clear) =.
static calc_t run(const char* keys) {
    calc_t c;
    calc_reset(&c);
    for (const char* p = keys; *p; p++) {
        calc_key_t k;
        switch (*p) {
            case '.': k = CK_DOT; break;
            case '+': k = CK_ADD; break;
            case '-': k = CK_SUB; break;
            case '*': k = CK_MUL; break;
            case '/': k = CK_DIV; break;
            case '%': k = CK_PCT; break;
            case 'n': k = CK_NEG; break;
            case 'b': k = CK_BACK; break;
            case 'c': k = CK_CLEAR; break;
            case '=': k = CK_EQ; break;
            case ' ': continue;
            default: k = (calc_key_t)(*p - '0'); break;
        }
        calc_press(&c, k);
    }
    return c;
}

static const char* shown(const char* keys) {
    static char out[CALC_NUM];
    calc_t c = run(keys);
    snprintf(out, sizeof(out), "%s", c.error ? "ERR" : c.input);
    return out;
}

static void test(void) {
    CHECK_STR(shown(""), "0");
    CHECK_STR(shown("2+3*4="), "20");  // 逐步算 / Left to right
    CHECK_STR(shown("1/3="), "0.333333333333");
    CHECK_STR(shown("0.1+0.2="), "0.3");
    CHECK_STR(shown("5/0="), "ERR");
    CHECK_STR(shown("5/0=7"), "7");  // 出错后按数字重来 / A digit after an error starts over
    CHECK_STR(shown("200+10%"), "20");
    CHECK_STR(shown("200+10%="), "220");
    CHECK_STR(shown("200-15%="), "170");
    CHECK_STR(shown("50%"), "0.5");
    CHECK_STR(shown("8*50%="), "4");
    CHECK_STR(shown("5n"), "-5");
    CHECK_STR(shown("5nn"), "5");
    CHECK_STR(shown("3-5n="), "8");
    CHECK_STR(shown("1..5"), "1.5");
    CHECK_STR(shown(".5"), "0.5");
    CHECK_STR(shown("00007"), "7");
    CHECK_STR(shown("12345678901234"), "123456789012");
    CHECK_STR(shown("0.000000000001234"), "0.000000000001234");  // 只数有效位 / Only significant digits count
    CHECK_STR(shown("0.0000000000012345678901234"), "0.00000000000123456789012");
    CHECK_STR(shown("123b"), "12");
    CHECK_STR(shown("5bb"), "0");
    CHECK_STR(shown("2+*3="), "6");  // 连按运算符换符号 / Consecutive operators swap
    CHECK_STR(shown("2+3=+4="), "9");  // 结果接着算 / Continue from a result
    CHECK_STR(shown("2+3=7"), "7");
    CHECK_STR(shown("2+3+"), "5");  // 连算出中间结果 / Chaining shows the running result
    CHECK_STR(shown("9*="), "9");  // 没有右数等号不动 / = without a right operand does nothing
    CHECK_STR(shown("99999999*99999999="), "9.9999998e+15");
    CHECK_STR(shown("1/7*7="), "1");
    CHECK_STR(shown("5+3c4="), "9");  // C 只清当前输入 / C clears the entry only
    CHECK_STR(shown("5+3cc4="), "4");  // 再按是 AC / Pressed again it is AC
    CHECK_STR(shown("0n"), "-0");
    CHECK_STR(shown("0n5"), "-5");

    calc_t c = run("12+3");
    CHECK_STR(c.expr, "12 + 3");
    c = run("12+3=");
    CHECK_STR(c.expr, "12 + 3 =");
    c = run("12/");
    CHECK_STR(c.expr, "12 /");
    c = run("200+10%");
    CHECK_STR(c.expr, "200 + 10%");
    c = run("5+3");
    CHECK(calc_shows_c(&c));
    c = run("5+");
    CHECK(!calc_shows_c(&c));
    c = run("5+3=");
    CHECK(!calc_shows_c(&c));

    // 页面：点键盘出结果，等号键高亮不影响命中。/ Page: tapping keys computes; highlights do not affect hits.
    app_ctx_t ctx = { .fb = host_fb };
    app_ajie_calculator.on_enter(&ctx);
    app_ajie_calculator.render(&ctx, host_fb);
    const int seq[] = { 12, 15, 4, 19 };  // 1 + 7 = 的格位 / Grid slots of 1 + 7 =
    for (int i = 0; i < 4; i++)
        CHECK(send(&app_ajie_calculator, &ctx, UI_GESTURE_TAP, s_key_rect[seq[i]].x + 20, s_key_rect[seq[i]].y + 20) == APP_REDRAW_PAGE);
    CHECK_STR(s_c.input, "8");
    CHECK(KEY_H >= 80 && KEY_W >= 80);
    CHECK(sizeof(calc_t) < 1024);
}
#elif defined(GAME_DEVNAME)
/* ======================= 设备名称 / Device name ======================= */
#include "ajie_prefs.h"

static void test(void) {
    char ini[16];
    CHECK_STR(ajie_prefs_device_name(), "AJie");  // 默认 / default
    ajie_prefs_device_initials(ini, sizeof(ini)); CHECK_STR(ini, "AJ");
    ajie_prefs_set_device_name("小明的书房");
    CHECK_STR(ajie_prefs_device_name(), "小明的书房");
    ajie_prefs_device_initials(ini, sizeof(ini)); CHECK_STR(ini, "小明");
    ajie_prefs_set_device_name("MyReader");
    ajie_prefs_device_initials(ini, sizeof(ini)); CHECK_STR(ini, "MY");
    ajie_prefs_set_device_name("  My Reader  ");      // 首尾空格去掉 / surrounding spaces dropped
    CHECK_STR(ajie_prefs_device_name(), "My Reader");
    ajie_prefs_set_device_name("a\tb\nc");              // 控制字符丢掉 / control characters dropped
    CHECK_STR(ajie_prefs_device_name(), "abc");
    ajie_prefs_set_device_name("一二三四五六七八九十一二三四五六七八");  // 最多 16 个字符，不在字中间截断 / 16 characters, never cut inside one
    CHECK_STR(ajie_prefs_device_name(), "一二三四五六七八九十一二三四五六");
    ajie_prefs_set_device_name("ab\xE4\xB8");            // 残缺 UTF-8 丢掉 / truncated UTF-8 dropped
    CHECK_STR(ajie_prefs_device_name(), "ab");
    ajie_prefs_set_device_name("");                    // 空串回到默认 / empty restores the default
    CHECK_STR(ajie_prefs_device_name(), "AJie");
    ajie_prefs_set_device_name("小明");
    char out[64];
    ajie_prefs_brand(out, sizeof(out), "欢迎使用 AJie");   // 整句里的品牌名换成设备名称 / the brand in a sentence becomes the device name
    CHECK_STR(out, "欢迎使用 小明");
    ajie_prefs_brand(out, 8, "欢迎使用 AJie");             // 缓冲不够也不越界 / a small buffer is never overrun
    CHECK(strlen(out) < 8);
}
#endif

int main(void) {
    test();
    printf("%s: %d passed, %d failed\n", GAME_NAME, s_pass, s_fail);
    return s_fail ? 1 : 0;
}
