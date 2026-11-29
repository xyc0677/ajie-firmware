/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 应用：小应用宫格，按分类分组。顶部一排方块分类标签（常用 / 阅读 / 学习 / 效率 / 生活 / 信息 / 游戏 / 工具），
 * 点标签或左右滑切换分类；分类内 4 列 5 行，超出上下滑分页。
 * “常用”= 固定的应用在前，其余按打开次数排（次数相同按最近打开），记在当前用户的 NVS（命名空间 "ajapps"）。
 * 长按图标：固定到常用 / 取消固定。儿童模式下被拦的应用不显示。
 *
 * AJie apps: the small-app grid grouped by category. A row of block tabs at the top (Frequent / Read / Study /
 * Focus / Life / Info / Games / Tools); tap a tab or swipe left/right to switch, 4 x 5 tiles per page, swipe
 * up/down to page within a category. "Frequent" = pinned apps first, then the rest by open count (ties by
 * recency), kept in the current user's NVS (namespace "ajapps"). Long-press a tile to pin / unpin it.
 * Apps blocked in kid mode are hidden.
 *
 * 冻结：不写解释性文字；点按在抬手时生效；render 只画图并记命中区。
 * Frozen: No explanatory prose; taps act on release; render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_guard.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "ajie_userdata.h"
#include "app.h"
#include "nvs.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

extern const app_desc_t app_ajie_transfer, app_ajie_standby, app_ajie_minesweeper, app_ajie_sokoban, app_ajie_woodfish,
    app_ajie_calculator, app_ajie_sync, app_ajie_files, app_ajie_words, app_ajie_poems, app_ajie_hanzi,
    app_ajie_flashcards, app_ajie_formula, app_ajie_agenda, app_ajie_market, app_ajie_status, app_ajie_trmnl,
    app_ajie_klotski, app_ajie_24, app_ajie_tetris, app_ajie_idioms, app_ajie_subs, app_ajie_todo, app_ajie_memo,
    app_ajie_remind, app_ajie_ha, app_ajie_backup, app_ajie_calendar, app_ajie_countdown, app_ajie_timer,
    app_ajie_sudoku, app_ajie_2048, app_ajie_gomoku, app_ajie_album, app_ajie_weather, app_ajie_frame,
    app_ajie_habits, app_ajie_stopwatch, app_ajie_counter, app_ajie_ledger, app_ajie_convert, app_ajie_score;
// 新应用（本批）。/ New apps (this batch).
extern const app_desc_t app_ajie_sketch, app_ajie_xiangqi, app_ajie_solitaire, app_ajie_nonogram, app_ajie_dice,
    app_ajie_metronome;

/* ---- 分类 / Categories ---- */

enum { CAT_FREQ, CAT_READ, CAT_STUDY, CAT_FOCUS, CAT_LIFE, CAT_INFO, CAT_GAME, CAT_TOOL, CAT_COUNT };
static const char* const k_cat_names[CAT_COUNT] = { "常用", "阅读", "学习", "效率", "生活", "信息", "游戏", "工具" };

typedef struct {
    aj_icon_t icon;
    const char* label;
    const app_desc_t* app;
    uint8_t cat;
} tile_t;

static const tile_t k_tiles[] = {
    // 阅读 / Reading
    { AJ_ICON_TRANSFER, "传书", &app_ajie_transfer, CAT_READ },
    { AJ_ICON_REFRESH, "同步书源", &app_ajie_sync, CAT_READ },
    { AJ_ICON_LIBRARY, "订阅", &app_ajie_subs, CAT_READ },
    { AJ_ICON_WEREAD, "诗词", &app_ajie_poems, CAT_READ },
    // 学习 / Study
    { AJ_ICON_TEXTSIZE, "背单词", &app_ajie_words, CAT_STUDY },
    { AJ_ICON_FONT, "描红", &app_ajie_hanzi, CAT_STUDY },
    { AJ_ICON_WIDGETS, "卡片盒", &app_ajie_flashcards, CAT_STUDY },
    { AJ_ICON_CALCULATOR, "公式速查", &app_ajie_formula, CAT_STUDY },
    { AJ_ICON_LIBRARY, "成语接龙", &app_ajie_idioms, CAT_STUDY },
    { AJ_ICON_LIBRARY, "乐谱", &app_ajie_score, CAT_STUDY },
    // 效率 / Focus
    { AJ_ICON_TIMER, "番茄钟", &app_ajie_timer, CAT_FOCUS },
    { AJ_ICON_CHECK, "待办", &app_ajie_todo, CAT_FOCUS },
    { AJ_ICON_FONT, "便签", &app_ajie_memo, CAT_FOCUS },
    { AJ_ICON_DIAL, "提醒", &app_ajie_remind, CAT_FOCUS },
    { AJ_ICON_CALENDAR, "日程", &app_ajie_agenda, CAT_FOCUS },
    { AJ_ICON_CHECK, "习惯打卡", &app_ajie_habits, CAT_FOCUS },
    { AJ_ICON_COUNTDOWN, "倒数日", &app_ajie_countdown, CAT_FOCUS },
    { AJ_ICON_TIMER, "秒表", &app_ajie_stopwatch, CAT_FOCUS },
    { AJ_ICON_DIAL, "计数器", &app_ajie_counter, CAT_FOCUS },
    // 生活 / Life
    { AJ_ICON_CALENDAR, "万年历", &app_ajie_calendar, CAT_LIFE },
    { AJ_ICON_PHOTO, "相册", &app_ajie_album, CAT_LIFE },
    { AJ_ICON_SCREENSAVER, "相框", &app_ajie_frame, CAT_LIFE },
    { AJ_ICON_CLOCK, "待机", &app_ajie_standby, CAT_LIFE },
    { AJ_ICON_CHART, "记账本", &app_ajie_ledger, CAT_LIFE },
    { AJ_ICON_WOODFISH, "电子木鱼", &app_ajie_woodfish, CAT_LIFE },
    { AJ_ICON_FONT, "画板", &app_ajie_sketch, CAT_LIFE },
    { AJ_ICON_SHAKE, "摇骰子", &app_ajie_dice, CAT_LIFE },
    // 信息 / Info
    { AJ_ICON_WEATHER, "天气", &app_ajie_weather, CAT_INFO },
    { AJ_ICON_CHART, "行情", &app_ajie_market, CAT_INFO },
    { AJ_ICON_INFO, "状态卡片", &app_ajie_status, CAT_INFO },
    { AJ_ICON_SCREENSAVER, "TRMNL", &app_ajie_trmnl, CAT_INFO },
    { AJ_ICON_HOME, "家居", &app_ajie_ha, CAT_INFO },
    // 游戏 / Games
    { AJ_ICON_SUDOKU, "数独", &app_ajie_sudoku, CAT_GAME },
    { AJ_ICON_GAME2048, "2048", &app_ajie_2048, CAT_GAME },
    { AJ_ICON_GOMOKU, "五子棋", &app_ajie_gomoku, CAT_GAME },
    { AJ_ICON_GOMOKU, "象棋", &app_ajie_xiangqi, CAT_GAME },
    { AJ_ICON_WIDGETS, "纸牌接龙", &app_ajie_solitaire, CAT_GAME },
    { AJ_ICON_SUDOKU, "数织", &app_ajie_nonogram, CAT_GAME },
    { AJ_ICON_MINESWEEPER, "扫雷", &app_ajie_minesweeper, CAT_GAME },
    { AJ_ICON_SOKOBAN, "推箱子", &app_ajie_sokoban, CAT_GAME },
    { AJ_ICON_SOKOBAN, "华容道", &app_ajie_klotski, CAT_GAME },
    { AJ_ICON_CALCULATOR, "24 点", &app_ajie_24, CAT_GAME },
    { AJ_ICON_GAME2048, "俄罗斯方块", &app_ajie_tetris, CAT_GAME },
    // 工具 / Tools
    { AJ_ICON_CALCULATOR, "计算器", &app_ajie_calculator, CAT_TOOL },
    { AJ_ICON_CALCULATOR, "单位换算", &app_ajie_convert, CAT_TOOL },
    { AJ_ICON_PLAY, "节拍器", &app_ajie_metronome, CAT_TOOL },
    { AJ_ICON_STORAGE, "文件", &app_ajie_files, CAT_TOOL },
    { AJ_ICON_LOCK, "备份", &app_ajie_backup, CAT_TOOL },
    // 新应用加在所属分类里（每个分类每页 20 个，自动分页）。/ Add new apps inside their category (20 per page, paged).
};
#define TILES ((int)(sizeof(k_tiles) / sizeof(k_tiles[0])))

/* ---- 布局 / Layout ---- */

#define COLS 4
#define ROWS 5
#define PER_PAGE (COLS * ROWS)
#define TAB_Y (AJ_BODY_TOP + 2)
#define TAB_H 64
#define TAB_GAP 6
#define GRID_Y (TAB_Y + TAB_H + 22)
#define TILE_H 160
#define GAP 14
#define FREQ_MAX PER_PAGE
#define PIN_MAX 8
#define USE_MAX 32

/* ---- 使用记录 / Usage record ----
 * 每个应用用标签的 16 位哈希当键（不随宫格顺序变化）；条目按最近打开排在前面。
 * Each app is keyed by a 16-bit hash of its label (independent of grid order); entries are kept most recent first. */

#define NS "ajapps"
typedef struct { uint16_t id, n; } use_t;
static use_t s_use[USE_MAX];
static uint16_t s_pins[PIN_MAX];
static bool s_loaded;

static uint16_t tile_id(int i) {
    uint32_t h = 2166136261u;
    for (const char* p = k_tiles[i].label; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return (uint16_t)(h ^ (h >> 16)) | 1;  // 0 留作空位 / 0 marks an empty slot
}

static void usage_load(void) {
    s_loaded = true;
    memset(s_use, 0, sizeof(s_use));
    memset(s_pins, 0, sizeof(s_pins));
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(s_use);
    if (nvs_get_blob(h, "use", s_use, &n) != ESP_OK || n != sizeof(s_use)) memset(s_use, 0, sizeof(s_use));
    n = sizeof(s_pins);
    if (nvs_get_blob(h, "pins", s_pins, &n) != ESP_OK || n != sizeof(s_pins)) memset(s_pins, 0, sizeof(s_pins));
    nvs_close(h);
}

static void usage_save(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "use", s_use, sizeof(s_use)) == ESP_OK && nvs_set_blob(h, "pins", s_pins, sizeof(s_pins)) == ESP_OK)
        nvs_commit(h);
    nvs_close(h);
}

static int use_count(uint16_t id) {
    for (int i = 0; i < USE_MAX; i++) if (s_use[i].id == id) return s_use[i].n;
    return 0;
}

static int use_rank(uint16_t id) {
    for (int i = 0; i < USE_MAX; i++) if (s_use[i].id == id) return i;
    return USE_MAX;
}

// 打开一次：挪到最前、次数 +1；次数快满时全体减半（老的习惯慢慢淡出）。
// One open: move to front and add one; halve everyone near the cap (old habits fade).
static void usage_bump(uint16_t id) {
    int at = USE_MAX - 1;
    for (int i = 0; i < USE_MAX; i++) if (s_use[i].id == id) { at = i; break; }
    use_t e = s_use[at].id == id ? s_use[at] : (use_t){ id, 0 };
    memmove(&s_use[1], &s_use[0], sizeof(use_t) * (size_t)at);
    e.n++;
    s_use[0] = e;
    if (e.n >= 60000) for (int i = 0; i < USE_MAX; i++) s_use[i].n /= 2;
    usage_save();
}

static int pin_index(uint16_t id) {
    for (int i = 0; i < PIN_MAX; i++) if (s_pins[i] == id) return i;
    return -1;
}

// 返回固定后的状态；满了返回 -1。/ Returns the new pinned state; -1 when full.
static int pin_toggle(uint16_t id) {
    const int at = pin_index(id);
    if (at >= 0) {
        memmove(&s_pins[at], &s_pins[at + 1], sizeof(uint16_t) * (size_t)(PIN_MAX - 1 - at));
        s_pins[PIN_MAX - 1] = 0;
        usage_save();
        return 0;
    }
    for (int i = 0; i < PIN_MAX; i++)
        if (!s_pins[i]) {
            s_pins[i] = id;
            usage_save();
            return 1;
        }
    return -1;
}

/* ---- 当前分类的可见列表 / Visible list of the current category ---- */

static int s_cat = -1, s_page;
static const char* s_note;  // 长按后的一行提示，下一次操作清掉 / One-line note after a long press, cleared on the next action
static uint8_t s_vis[TILES];
static int s_nvis;

// 精简模式：只留 阅读 / 学习 / 工具 三类（再去掉“订阅”），游戏、生活、信息、效率都收起来。
// Lean mode keeps only Read / Study / Tool (minus "Subscriptions"); games, life, info and focus tabs are hidden.
static bool cat_visible(int c) {
    return !ajie_prefs_lean() || c == CAT_FREQ || c == CAT_READ || c == CAT_STUDY || c == CAT_TOOL;
}
static bool lean_tile_ok(int i) {
    if (!ajie_prefs_lean()) return true;
    return cat_visible(k_tiles[i].cat) && k_tiles[i].app != &app_ajie_subs;
}
static bool tile_ok(int i) { return !ajie_guard_kid_blocked(k_tiles[i].app) && lean_tile_ok(i); }

// 常用：固定的按固定顺序，其余按次数降序、最近优先；还没有记录时给一组默认。
// Frequent: pins in pin order, then by count (desc) and recency; a default set before any record exists.
static void build_freq(void) {
    for (int p = 0; p < PIN_MAX && s_pins[p]; p++)
        for (int i = 0; i < TILES; i++)
            if (tile_id(i) == s_pins[p] && tile_ok(i)) { s_vis[s_nvis++] = (uint8_t)i; break; }
    int cand[TILES], nc = 0;
    for (int i = 0; i < TILES; i++) {
        const uint16_t id = tile_id(i);
        if (pin_index(id) < 0 && use_count(id) > 0 && tile_ok(i)) cand[nc++] = i;
    }
    for (int a = 1; a < nc; a++) {  // 插入排序，最多几十个 / Insertion sort over a few dozen
        const int v = cand[a], cv = use_count(tile_id(v)), rv = use_rank(tile_id(v));
        int b = a - 1;
        while (b >= 0) {
            const int cb = use_count(tile_id(cand[b])), rb = use_rank(tile_id(cand[b]));
            if (cb > cv || (cb == cv && rb < rv)) break;
            cand[b + 1] = cand[b];
            b--;
        }
        cand[b + 1] = v;
    }
    for (int k = 0; k < nc && s_nvis < FREQ_MAX; k++) s_vis[s_nvis++] = (uint8_t)cand[k];
    if (s_nvis) return;
    static const char* const k_default[] = { "传书", "背单词", "诗词", "文件", "番茄钟", "待办", "万年历", "天气" };
    for (unsigned d = 0; d < sizeof(k_default) / sizeof(k_default[0]); d++)
        for (int i = 0; i < TILES; i++)
            if (!strcmp(k_tiles[i].label, k_default[d]) && tile_ok(i)) { s_vis[s_nvis++] = (uint8_t)i; break; }
}

static void build_visible(void) {
    if (!s_loaded) usage_load();
    s_nvis = 0;
    if (s_cat == CAT_FREQ) build_freq();
    else
        for (int i = 0; i < TILES; i++)
            if (k_tiles[i].cat == s_cat && tile_ok(i)) s_vis[s_nvis++] = (uint8_t)i;
}

static int pages(void) { return s_nvis ? (s_nvis + PER_PAGE - 1) / PER_PAGE : 1; }

static EpdRect tab_rect(int c) {
    const int w = (AJ_W - 2 * AJ_MARGIN - (CAT_COUNT - 1) * TAB_GAP) / CAT_COUNT;
    return (EpdRect){ AJ_MARGIN + c * (w + TAB_GAP), TAB_Y, w, TAB_H };
}

static EpdRect tile_rect(int i) {
    i %= PER_PAGE;
    const int w = (AJ_W - 2 * AJ_MARGIN - (COLS - 1) * GAP) / COLS;
    return (EpdRect){ AJ_MARGIN + (i % COLS) * (w + GAP), GRID_Y + (i / COLS) * (TILE_H + GAP), w, TILE_H };
}

/* ---- 绘制 / Drawing ---- */

static void draw_tab(uint8_t* fb, int c) {
    const EpdRect r = tab_rect(c);
    const bool on = c == s_cat;
    if (on) aj_fill(fb, r, AJ_INK);
    else aj_round_stroke(fb, r, 0, 3, AJ_INK);
    aj_text_center_t(fb, r.x + r.width / 2, r.y + (r.height - AJ_PX_SMALL) / 2 - 3, AJ_PX_SMALL, k_cat_names[c], true,
                     on ? 15 : AJ_T_INK, on ? 0 : 15);
}

// 左上角的黑三角：已固定到常用。/ Black corner triangle: pinned to Frequent.
static void draw_pin_mark(uint8_t* fb, EpdRect r) {
    for (int k = 0; k < 26; k++) aj_fill(fb, (EpdRect){ r.x + 3, r.y + 3 + k, 26 - k, 1 }, AJ_INK);
}

static void apps_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    build_visible();
    if (s_page >= pages()) s_page = pages() - 1;
    char note[32] = "";
    if (pages() > 1) snprintf(note, sizeof(note), "%d / %d", s_page + 1, pages());
    aj_header(fb, "应用", true, note[0] ? note : NULL);
    for (int c = 0; c < CAT_COUNT; c++) if (cat_visible(c)) draw_tab(fb, c);
    for (int i = s_page * PER_PAGE; i < s_nvis && i < (s_page + 1) * PER_PAGE; i++) {
        const EpdRect r = tile_rect(i);
        aj_icon_tile(fb, r, k_tiles[s_vis[i]].icon, k_tiles[s_vis[i]].label, false);
        if (pin_index(tile_id(s_vis[i])) >= 0) draw_pin_mark(fb, r);
    }
    if (!s_nvis) aj_text_center_t(fb, AJ_W / 2, GRID_Y + 200, AJ_PX_BODY, "—", true, AJ_T_INK, 15);
    if (pages() > 1) aj_dots(fb, AJ_W / 2, AJ_H - 30, pages(), s_page);
    if (s_note) ajie_toast_draw(fb, s_note);
}

/* ---- 操作 / Actions ---- */

static void set_cat(int c) {
    s_cat = (c + CAT_COUNT) % CAT_COUNT;
    s_page = 0;
    build_visible();
}

// 左右滑换分类时跳过被精简模式收起的分类。/ Swiping between categories skips those hidden by lean mode.
static int step_cat(int from, int dir) {
    int c = from;
    for (int k = 0; k < CAT_COUNT; k++) {
        c = (c + dir + CAT_COUNT) % CAT_COUNT;
        if (cat_visible(c)) return c;
    }
    return from;
}

static void apps_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    usage_load();  // 换了用户要重读 / Re-read in case the user changed
    if (s_cat >= 0 && !cat_visible(s_cat)) s_cat = -1;  // 精简模式刚打开：当前分类被收起了 / lean mode just turned on: the current tab is hidden
    if (s_cat < 0) {
        s_cat = CAT_FREQ;
        build_visible();
        // 常用里什么都没有（全被儿童模式拦了）就从第一个有内容的分类开始。/ Start at the first non-empty category if Frequent is empty.
        for (int c = 0; c < CAT_COUNT && !s_nvis; c++) if (cat_visible(c)) set_cat(c);
    }
    build_visible();
}

static void apps_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static int tile_at(int x, int y) {
    for (int i = s_page * PER_PAGE; i < s_nvis && i < (s_page + 1) * PER_PAGE; i++)
        if (ui_rect_hit(tile_rect(i), (uint16_t)x, (uint16_t)y)) return i;
    return -1;
}

static app_redraw_t apps_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    // 提示在任何一次操作后收掉；点按落空时也重画一次把它擦掉。/ Any action clears the note; a missed tap repaints to erase it.
    const bool had_note = s_note && ev->type != UI_GESTURE_PRESS && ev->type != UI_GESTURE_CANCEL;
    if (had_note) s_note = NULL;
    switch (ev->type) {
    case UI_GESTURE_SWIPE_L: set_cat(step_cat(s_cat, 1)); return APP_REDRAW_PAGE;
    case UI_GESTURE_SWIPE_R:
        if (s_cat == 0) { ctx->request_return = true; return APP_REDRAW_NONE; }
        set_cat(step_cat(s_cat, -1));
        return APP_REDRAW_PAGE;
    case UI_GESTURE_SWIPE_U:
        if (s_page + 1 < pages()) { s_page++; return APP_REDRAW_PAGE; }
        return had_note ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    case UI_GESTURE_SWIPE_D:
        if (s_page > 0) { s_page--; return APP_REDRAW_PAGE; }
        return had_note ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    case UI_GESTURE_LONG_PRESS: {
        const int i = tile_at(ev->x0, ev->y0);
        if (i < 0) return APP_REDRAW_NONE;
        const int r = pin_toggle(tile_id(s_vis[i]));
        s_note = r > 0 ? "已固定到常用" : r == 0 ? "已取消固定" : "常用最多固定 8 个";
        build_visible();
        if (s_page >= pages()) s_page = pages() - 1;
        return APP_REDRAW_PAGE;
    }
    case UI_GESTURE_TAP: break;
    default: return APP_REDRAW_NONE;
    }
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int c = 0; c < CAT_COUNT; c++)
        if (cat_visible(c) && ui_rect_hit(tab_rect(c), ev->x0, ev->y0)) {
            if (c == s_cat) return had_note ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
            set_cat(c);
            return APP_REDRAW_PAGE;
        }
    const int i = tile_at(ev->x0, ev->y0);
    if (i >= 0 && ui_rect_hit(tile_rect(i), ev->x, ev->y)) {
        usage_bump(tile_id(s_vis[i]));
        ctx->request_app = k_tiles[s_vis[i]].app;
        return APP_REDRAW_NONE;
    }
    return had_note ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
}

const app_desc_t app_ajie_apps = {
    .title = "应用 Apps",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = apps_enter,
    .on_exit = apps_exit,
    .render = apps_render,
    .on_gesture = apps_gesture,
};
