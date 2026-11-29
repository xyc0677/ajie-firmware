/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读手帐：三个页签——手记、月历、书摘。
 *   手记：2×2 数据卡（今日阅读与目标、连续阅读天数、近 7 天分钟、已存书摘条数）、近 7 天柱状图（今天实心黑）、
 *         “继续读本书”卡；往上滑接旧的入口页（热力图、更多统计、阅读档案、成就、专注、开始的书籍列表，点一本看详情）。
 *   月历：当月的格子，按当天时长用线框粗细和实心表示（纯黑白，没有灰色），点某天看当天读了哪些书；左右滑或点箭头换月。
 *   书摘：按书看划线与批注，左右滑或点箭头换书，上下滑翻页，点一条打开这本书。
 * 页码记在 ctx->leaf（手记第 0 页是总览，后面是入口与列表）。版式参考 CrossMux ReadingStatsActivity（MIT）。
 *
 * AJie reading journal: three tabs - Notes (journal), Calendar and Highlights.
 *   Journal: a 2x2 grid of numbers (today and goal, streak, last 7 days, saved highlights), a 7-day bar chart (today is
 *            solid black), a "continue this book" card; swipe up for the older entry page (heatmap, more stats, profile,
 *            achievements, focus and the started-books list).
 *   Calendar: this month's grid, shaded by minutes with frame weight and fill (pure black and white, no gray); tap a day for
 *             the books read that day; swipe left/right or tap the arrows to change month.
 *   Highlights: per-book highlights and notes; swipe left/right or tap the arrows to change book, up/down to page, tap one
 *               to open the book.
 * The page lives in ctx->leaf (journal page 0 is the overview, the rest are the entries and the list).
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_i18n.h"
#include "ajie_common.h"
#include "ajie_focus.h"
#include "ajie_highlights.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

extern const app_desc_t app_ajie_year, app_ajie_stats_book, app_ajie_heatmap, app_ajie_stats_more, app_ajie_profile, app_ajie_achievements;
extern const app_desc_t app_ajie_timer, app_ajie_day;

#define GAP 14
#define TAB_Y (AJ_BODY_TOP + 10)
#define TAB_H 64
#define CONTENT_Y (TAB_Y + TAB_H + 14)
#define CARD_H 140
#define TILE_H 132
#define ROW_H 118
#define COVER_W 64
#define COVER_H 90
#define FIRST_ROWS 4  // 入口页第一页让出入口与专注卡后能放的书 / Books that fit on the first entry page
#define FOCUS_H 100
#define MORE_ROWS 7
#define TILES 4
#define CHART_H 270
#define CONT_H 190
#define NOTE_ROW_H 150
#define NOTES_TOP (CONTENT_Y + 108)  // 书摘列表上沿，上面是书名行与“阅读曲线”键 / Top of the notes list, below the title row and the curve button
#define CAL_CELL_W 84
#define CAL_CELL_H 80
#define CAL_GAP 4

typedef enum { TAB_JOURNAL = 0, TAB_CAL, TAB_NOTES, TAB_COUNT } tab_t;

static bool s_cover_pending;
static tab_t s_tab;
static int s_moff;            ///< 月历：往前几个月 / Calendar: months back
static int s_nbook;           ///< 书摘：当前书在逐书记录里的下标 / Highlights: index of the shown book in the per-book records
static uint32_t s_notes_hash; ///< 书摘当前已装载的书 / The book whose notes are loaded
static bool s_notes_ok;
static int s_notes_total = -1;

/* ---- 数据 / Data ---- */

// 数所有书的书摘条数：每个 JSON 里 "text" 出现的次数（文件小，读前 256 KB）。进页时算一次。
// Count the highlights of all books: occurrences of "text" in each JSON (files are small; the first 256 KB). Once per entry.
static int count_notes(void) {
    DIR* d = opendir(ajie_hl_dir());
    if (!d) return 0;
    int total = 0;
    struct dirent* e;
    char path[320];
    while ((e = readdir(d)) != NULL) {
        const char* x = strrchr(e->d_name, '.');
        if (!x || strcmp(x, ".json")) continue;
        snprintf(path, sizeof(path), "%s/%s", ajie_hl_dir(), e->d_name);
        FILE* f = fopen(path, "r");
        if (!f) continue;
        char* buf = malloc(4096);
        if (!buf) { fclose(f); break; }
        size_t n, got = 0;
        // 跨块边界的匹配：每块保留末尾 8 字节重叠。/ Matches across chunk edges: keep an 8-byte overlap.
        size_t keep = 0;
        while (got < 256 * 1024 && (n = fread(buf + keep, 1, 4096 - 8 - keep, f)) > 0) {
            got += n;
            const size_t len = keep + n;
            buf[len] = 0;
            for (const char* p = buf; (p = strstr(p, "\"text\":")) != NULL; p += 7) total++;
            keep = len > 8 ? 8 : len;
            memmove(buf, buf + len - keep, keep);
        }
        free(buf);
        fclose(f);
    }
    closedir(d);
    return total;
}

static int week_total(void) {
    const int32_t t = ajie_stats_today();
    int sum = 0;
    if (t >= 0)
        for (int i = 0; i < 7; i++) {
            int v = ajie_stats_minutes_on(t - 6 + i);
            if (v > 0) sum += v;
        }
    return sum;
}

/* ---- 页面几何 / Page geometry ---- */

static EpdRect tab_rect(int i) {
    const int w = (AJ_W - 2 * AJ_MARGIN - 2 * GAP) / TAB_COUNT;
    return (EpdRect){ AJ_MARGIN + i * (w + GAP), TAB_Y, w, TAB_H };
}

static int old_page_count(void) {
    int n = ajie_stats_book_count();
    if (n <= FIRST_ROWS) return 1;
    return 1 + (n - FIRST_ROWS + MORE_ROWS - 1) / MORE_ROWS;
}

static int notes_page_count(void) {
    const int rows = (AJ_H - 70 - (NOTES_TOP)) / NOTE_ROW_H;
    const int n = s_notes_ok ? ajie_hl_count() : 0;
    return n <= rows ? 1 : (n + rows - 1) / rows;
}

static int notes_rows(void) { return (AJ_H - 70 - (NOTES_TOP)) / NOTE_ROW_H; }

static int page_count(void) {
    if (s_tab == TAB_JOURNAL) return 1 + old_page_count();
    if (s_tab == TAB_NOTES) return notes_page_count();
    return 1;
}

static int clamp_page(app_ctx_t* ctx) {
    int pages = page_count();
    if (ctx->leaf < 0 || ctx->leaf >= pages) ctx->leaf = 0;
    return ctx->leaf;
}

// 入口页（手记第 1 页起）的几何。/ Geometry of the entry pages (journal page 1 onwards).
static EpdRect tile_rect(int i) {
    const int w = (AJ_W - 2 * AJ_MARGIN - (TILES - 1) * 12) / TILES;
    return (EpdRect){ AJ_MARGIN + i * (w + 12), CONTENT_Y, w, TILE_H };
}

static EpdRect focus_rect(void) { return (EpdRect){ AJ_MARGIN, CONTENT_Y + TILE_H + 20, AJ_W - 2 * AJ_MARGIN, FOCUS_H }; }

// 列表第一行的 y 与本页显示的书的范围；old 是入口页序号（0 起）。/ First row y and the range of books; old is the entry page (0-based).
static int list_top(int old) { return old == 0 ? focus_rect().y + FOCUS_H + 20 : CONTENT_Y; }

static void page_range(int old, int* first, int* count) {
    *first = old == 0 ? 0 : FIRST_ROWS + (old - 1) * MORE_ROWS;
    *count = old == 0 ? FIRST_ROWS : MORE_ROWS;
}

/* ---- 绘制：公共 / Drawing: shared ---- */

static void draw_tabs(uint8_t* fb) {
    static const char* const names[TAB_COUNT] = { "手记", "月历", "书摘" };
    for (int i = 0; i < TAB_COUNT; i++) aj_button(fb, tab_rect(i), names[i], i == (int)s_tab);
}

static void goal_card(uint8_t* fb, EpdRect r, const aj_stats_t* st) {
    char v[16], unit[24];
    if (st->dated) snprintf(v, sizeof(v), "%d", st->today_min);
    else snprintf(v, sizeof(v), "—");
    snprintf(unit, sizeof(unit), "/ %d 分钟", st->goal_min);
    aj_st_metric(fb, r, "今日阅读", v, unit, NULL);
    const int sh = aj_style() == 0 ? 6 : 0;
    int pct = st->dated ? st->today_min * 100 / (st->goal_min > 0 ? st->goal_min : 30) : 0;
    EpdRect bar = { r.x + 20, r.y + r.height - sh - 30, r.width - sh - 40, 12 };
    aj_progress(fb, bar, pct, AJ_LINE);
    if (st->goal_met) aj_st_check(fb, r.x + r.width - sh - 34, r.y + 30, 16, false);
}

/* ---- 手记 / Journal ---- */

static EpdRect chart_rect(void) { return (EpdRect){ AJ_MARGIN, CONTENT_Y + 2 * (CARD_H + GAP), AJ_W - 2 * AJ_MARGIN, CHART_H }; }
static EpdRect cont_rect(void) { return (EpdRect){ AJ_MARGIN, chart_rect().y + CHART_H + GAP, AJ_W - 2 * AJ_MARGIN, CONT_H }; }

static void draw_week_chart(uint8_t* fb, EpdRect r) {
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    aj_text_t(fb, r.x + 24, r.y + 18, AJ_PX_TINY, "近 7 天", true, AJ_T_INK, 15);
    const int32_t t = ajie_stats_today();
    if (t < 0) {
        aj_text_center_t(fb, r.x + r.width / 2, r.y + r.height / 2 - 14, AJ_PX_SMALL, "联网对时后按天统计", false, AJ_T_INK, 15);
        return;
    }
    const int goal = ajie_stats_goal_min();
    int v[7], vmax = goal > 0 ? goal + goal / 4 : 40;
    for (int i = 0; i < 7; i++) {
        v[i] = ajie_stats_minutes_on(t - 6 + i);
        if (v[i] < 0) v[i] = 0;
        if (v[i] > vmax) vmax = v[i];
    }
    const int ix = r.x + 24, iw = r.width - sh - 48;
    const int base = r.y + r.height - sh - 44, hmax = base - (r.y + 78);
    const int cw = iw / 7, bw = cw * 11 / 20;
    aj_fill(fb, (EpdRect){ ix, base, iw, 3 }, AJ_INK);
    // 每日目标虚线。/ Dashed daily goal line.
    if (goal > 0) {
        const int gy = base - goal * hmax / vmax;
        for (int k = 0; k < iw; k += 16) aj_fill(fb, (EpdRect){ ix + k, gy, k + 9 > iw ? iw - k : 9, 3 }, AJ_INK);
    }
    for (int i = 0; i < 7; i++) {
        const int x = ix + i * cw + (cw - bw) / 2;
        int h = v[i] * hmax / vmax;
        if (v[i] > 0 && h < 8) h = 8;
        if (h > 0) {
            EpdRect bar = { x, base - h, bw, h };
            if (i == 6) aj_fill(fb, bar, AJ_INK);                    // 今天实心黑 / Today solid black
            else aj_round_stroke(fb, bar, 0, 3, AJ_INK);             // 其他天线框 / Other days framed
        }
        char s[12];
        snprintf(s, sizeof(s), "%d", v[i]);
        if (v[i] > 0) aj_text_center_t(fb, x + bw / 2, base - h - 30, AJ_PX_TINY, s, i == 6, AJ_T_INK, 15);
        int wd;
        ajie_stats_civil(t - 6 + i, NULL, NULL, NULL, &wd);
        static const char* const w[7] = { "日", "一", "二", "三", "四", "五", "六" };
        aj_text_center_t(fb, x + bw / 2, base + 10, AJ_PX_TINY, w[wd % 7], i == 6, AJ_T_INK, 15);
    }
}

static const aj_book_t* last_book(void) { return ajie_library_last(); }

// 年度读书目标卡：今年读完几本 / 目标，点进年度阅读报告。/ Year goal card: books finished this year vs the goal; tap for the year report.
static EpdRect year_rect(void) { return (EpdRect){ AJ_MARGIN, cont_rect().y + CONT_H + GAP, AJ_W - 2 * AJ_MARGIN, 104 }; }

static void draw_year_card(uint8_t* fb) {
    const EpdRect r = year_rect();
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    const int32_t t = ajie_stats_today();
    int y = 0;
    if (t >= 0) ajie_stats_civil(t, &y, NULL, NULL, NULL);
    const int fin = t >= 0 ? ajie_stats_year_finished(y) : -1, goal = ajie_stats_year_goal();
    char line[64];
    if (fin < 0) snprintf(line, sizeof(line), "%s", aj_tr("年度读书目标"));
    else snprintf(line, sizeof(line), aj_tr("%d 年读书目标"), y);
    aj_text_t(fb, r.x + 24, r.y + 10, AJ_PX_TINY, line, true, AJ_T_INK, 15);
    if (fin < 0) snprintf(line, sizeof(line), aj_tr("联网对时后统计 · 目标 %d 本"), goal);
    else snprintf(line, sizeof(line), aj_tr("已读完 %d / %d 本"), fin, goal);
    aj_text_fit_t(fb, r.x + 24, r.y + 34, r.width - sh - 130, AJ_PX_BODY, line, true, AJ_T_INK, 15);
    // 纯黑白进度条。/ Pure black-and-white progress bar.
    const EpdRect bar = { r.x + 24, r.y + r.height - sh - 20, r.width - sh - 130, 14 };
    aj_fill(fb, bar, AJ_INK);
    aj_fill(fb, (EpdRect){ bar.x + 3, bar.y + 3, bar.width - 6, bar.height - 6 }, AJ_WHITE);
    const int pct = fin > 0 && goal > 0 ? (fin * 100 / goal > 100 ? 100 : fin * 100 / goal) : 0;
    if (pct > 0) aj_fill(fb, (EpdRect){ bar.x + 5, bar.y + 5, (bar.width - 10) * pct / 100, bar.height - 10 }, AJ_INK);
    aj_text_right_t(fb, r.x + r.width - sh - 24, r.y + (r.height - sh) / 2 - AJ_PX_SMALL / 2 - 2, AJ_PX_SMALL, "年度报告", true, AJ_T_INK, 15);
}

static void draw_continue(uint8_t* fb, EpdRect r) {
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    const aj_book_t* b = last_book();
    const int idx = ajie_library_index(b);
    if (idx < 0) {
        aj_text_center_t(fb, r.x + r.width / 2, r.y + r.height / 2 - 16, AJ_PX_BODY, "还没有在读的书", false, AJ_T_INK, 15);
        return;
    }
    aj_text_t(fb, r.x + 24, r.y + 14, AJ_PX_TINY, "继续读本书", true, AJ_T_INK, 15);
    EpdRect cover = { r.x + 24, r.y + 48, 88, r.height - sh - 48 - 18 };
    aj_fill(fb, (EpdRect){ cover.x + 4, cover.y + 4, cover.width, cover.height }, AJ_LINE);
    if (ajie_draw_cover(fb, cover, idx) == AJ_COVER_PENDING) s_cover_pending = true;
    const int tx = cover.x + cover.width + 24, tw = r.x + r.width - sh - 24 - tx;
    int y = aj_text_wrap_t(fb, tx, r.y + 46, tw, AJ_PX_BODY, AJ_PX_BODY + 8, b->title, 2, true, AJ_T_INK, 15);
    char line[64];
    const aj_book_stat_t* bs = ajie_stats_book_find(ajie_stats_path_hash(b->path));
    const int eta = bs ? ajie_stats_book_eta_min(bs) : -1;
    if (eta > 0) snprintf(line, sizeof(line), "已读 %d%% · 约剩 %d 分钟", b->pct, eta);
    else snprintf(line, sizeof(line), "已读 %d%%", b->pct);
    aj_text_fit_t(fb, tx, y + 4, tw, AJ_PX_TINY, line, false, AJ_T_INK, 15);
    aj_progress(fb, (EpdRect){ tx, r.y + r.height - sh - 42, tw, 10 }, b->pct, AJ_LINE);
}

static void render_journal_summary(uint8_t* fb) {
    aj_stats_t st;
    ajie_stats_get(&st);
    const int cw = (AJ_W - 2 * AJ_MARGIN - GAP) / 2;
    int y = CONTENT_Y;
    char v[16];
    const char* unit;
    goal_card(fb, (EpdRect){ AJ_MARGIN, y, cw, CARD_H }, &st);
    snprintf(v, sizeof(v), "%d", st.streak);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN + cw + GAP, y, cw, CARD_H }, "连续阅读", st.dated ? v : "—", "天", NULL);
    y += CARD_H + GAP;
    aj_st_minutes(st.dated ? week_total() : -1, v, sizeof(v), &unit);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN, y, cw, CARD_H }, "近 7 天", v, unit, NULL);
    snprintf(v, sizeof(v), "%d", s_notes_total < 0 ? 0 : s_notes_total);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN + cw + GAP, y, cw, CARD_H }, "已存书摘", v, "条", NULL);
    draw_week_chart(fb, chart_rect());
    draw_continue(fb, cont_rect());
    draw_year_card(fb);
}

/* ---- 手记：入口与书籍列表（原统计首页）/ Journal: entries and the book list (the old stats home) ---- */

static void focus_card(uint8_t* fb) {
    const EpdRect r = focus_rect();
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0, cy = r.y + (r.height - sh) / 2;
    aj_round_fill(fb, (EpdRect){ r.x + 20, cy - 28, 56, 56 }, 14, AJ_INK);
    aj_icon(fb, r.x + 28, cy - 20, AJ_ICON_TIMER, 40, AJ_WHITE, AJ_INK);
    aj_text_t(fb, r.x + 96, cy - AJ_PX_BODY / 2 - 3, AJ_PX_BODY, "专注", true, AJ_T_INK, 15);
    char line[64], wk[24];
    aj_fmt_minutes(wk, sizeof(wk), ajie_focus_week_min());
    snprintf(line, sizeof(line), "今日 %d 个 · %d 分钟  ·  近 7 天 %s", ajie_focus_today_count(), ajie_focus_today_min(), wk);
    const int x = r.x + 96 + aj_text_w(AJ_PX_BODY, "专注", true) + 24, xr = r.x + r.width - sh - 60;
    aj_text_fit_t(fb, x, cy - AJ_PX_SMALL / 2 - 2, xr - x, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    aj_icon(fb, r.x + r.width - sh - 50, cy - 20, AJ_ICON_CHEVRON, 40, AJ_INK, AJ_WHITE);
}

static void book_row(uint8_t* fb, int y, const aj_book_stat_t* b, bool last) {
    EpdRect cover = { AJ_MARGIN, y + (ROW_H - COVER_H) / 2, COVER_W, COVER_H };
    if (aj_st_cover(fb, cover, b->hash, b->title)) s_cover_pending = true;
    const int x = AJ_MARGIN + COVER_W + 22, w = AJ_W - AJ_MARGIN - 40 - x;
    aj_text_fit_t(fb, x, y + 16, w, AJ_PX_BODY, b->title, true, AJ_T_INK, 15);
    char line[64], t[32];
    aj_fmt_minutes(t, sizeof(t), (int)(b->total_sec / 60));
    if (b->finished) snprintf(line, sizeof(line), "已读完  ·  %s", t);
    else snprintf(line, sizeof(line), "%d%%  ·  %s", b->last_pct, t);
    aj_text_t(fb, x, y + 58, AJ_PX_TINY, line, false, AJ_T_INK, 15);
    aj_progress(fb, (EpdRect){ x, y + 92, w, 10 }, b->finished ? 100 : b->last_pct, AJ_LINE);
    aj_icon(fb, AJ_W - AJ_MARGIN - 30, y + ROW_H / 2 - 20, AJ_ICON_CHEVRON, 40, AJ_INK, AJ_WHITE);
    if (!last) aj_fill(fb, (EpdRect){ x, y + ROW_H - 1, AJ_W - AJ_MARGIN - x, 2 }, AJ_INK);
}

static void render_journal_entries(uint8_t* fb, int old) {
    const int n = ajie_stats_book_count();
    if (old == 0) {
        static const aj_icon_t icons[TILES] = { AJ_ICON_CALENDAR, AJ_ICON_CHART, AJ_ICON_USER, AJ_ICON_CHECK };
        static const char* const labels[TILES] = { "热力图", "更多统计", "阅读档案", "成就" };
        for (int i = 0; i < TILES; i++) aj_icon_tile(fb, tile_rect(i), icons[i], labels[i], false);
        focus_card(fb);
    }
    int y = list_top(old);
    char title[48];
    snprintf(title, sizeof(title), "开始的书籍（%d）", n);
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, title);
    if (n == 0) {
        aj_text_center_t(fb, AJ_W / 2, y + 60, AJ_PX_BODY, "还没有阅读记录", false, AJ_T_INK, 15);
        return;
    }
    int first, count;
    page_range(old, &first, &count);
    for (int i = 0; i < count && first + i < n; i++)
        book_row(fb, y + i * ROW_H, ajie_stats_book_at(first + i), i == count - 1 || first + i == n - 1);
}

/* ---- 月历 / Calendar ---- */

static int days_in_month(int y, int m) {
    static const int md[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return md[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
}

static void month_of(int off, int* y, int* m) {
    int ty, tm;
    ajie_stats_civil(ajie_stats_today(), &ty, &tm, NULL, NULL);
    int k = ty * 12 + (tm - 1) - off;
    *y = k / 12;
    *m = k % 12 + 1;
}

static int first_col_of(int y, int m) {
    int wd;
    ajie_stats_civil(ajie_stats_day_from_civil(y, m, 1), NULL, NULL, NULL, &wd);
    return (wd + 6) % 7;  // 周一为第一列 / Monday first
}

#define CAL_NAV_H 64
#define CAL_HEAD_Y (CONTENT_Y + CAL_NAV_H + 14)
#define CAL_GRID_Y (CAL_HEAD_Y + 38)
#define CAL_MAX_OFF 12

static EpdRect cal_prev(void) { return (EpdRect){ AJ_MARGIN, CONTENT_Y, 84, CAL_NAV_H }; }
static EpdRect cal_next(void) { return (EpdRect){ AJ_W - AJ_MARGIN - 84, CONTENT_Y, 84, CAL_NAV_H }; }

static EpdRect cal_cell(int first_col, int d) {
    const int idx = first_col + d - 1;
    return (EpdRect){ AJ_MARGIN + (idx % 7) * (CAL_CELL_W + CAL_GAP), CAL_GRID_Y + (idx / 7) * (CAL_CELL_H + CAL_GAP), CAL_CELL_W, CAL_CELL_H };
}

// 纯黑白的深浅：没读 = 空；读了 = 细框加右下小方块；过半目标 = 粗框；达标 = 实心黑。今天在下沿加一道粗线。
// Black-and-white shading: none = empty; read = thin frame plus a small square; half the goal = thick frame; goal met = solid.
static void cal_cell_draw(uint8_t* fb, EpdRect c, int day, int minutes, bool today) {
    const int goal = ajie_stats_goal_min() > 0 ? ajie_stats_goal_min() : 30;
    char s[12];
    snprintf(s, sizeof(s), "%d", day);
    const bool solid = minutes >= goal;
    if (solid) aj_fill(fb, c, AJ_INK);
    else if (minutes >= goal / 2) aj_round_stroke(fb, c, 0, 5, AJ_INK);
    else if (minutes > 0) {
        aj_round_stroke(fb, c, 0, 2, AJ_INK);
        aj_fill(fb, (EpdRect){ c.x + c.width - 22, c.y + c.height - 22, 14, 14 }, AJ_INK);
    } else aj_round_stroke(fb, c, 0, 1, AJ_LINE);
    aj_text_center_t(fb, c.x + c.width / 2, c.y + (c.height - AJ_PX_SMALL) / 2 - 4, AJ_PX_SMALL, s, today || solid,
                     solid ? 15 : AJ_T_INK, solid ? 0 : 15);
    if (today) aj_fill(fb, (EpdRect){ c.x + 14, c.y + c.height - 10, c.width - 28, 4 }, solid ? AJ_WHITE : AJ_INK);
}

static void render_calendar(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    const int32_t t = ajie_stats_today();
    if (t < 0) {
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 40, AJ_PX_BODY, "联网对时后按天统计", false, AJ_T_INK, 15);
        return;
    }
    if (s_moff < 0) s_moff = 0;
    if (s_moff > CAL_MAX_OFF) s_moff = CAL_MAX_OFF;
    int y, m;
    month_of(s_moff, &y, &m);
    char title[32];
    snprintf(title, sizeof(title), "%d 年 %d 月", y, m);
    aj_st_arrow(fb, cal_prev(), -1, s_moff >= CAL_MAX_OFF);
    aj_st_arrow(fb, cal_next(), 1, s_moff == 0);
    aj_text_center_t(fb, AJ_W / 2, CONTENT_Y + (CAL_NAV_H - AJ_PX_H2) / 2 - 4, AJ_PX_H2, title, true, AJ_T_INK, 15);
    static const char* const heads[7] = { "一", "二", "三", "四", "五", "六", "日" };
    for (int i = 0; i < 7; i++)
        aj_text_center_t(fb, AJ_MARGIN + i * (CAL_CELL_W + CAL_GAP) + CAL_CELL_W / 2, CAL_HEAD_Y, AJ_PX_TINY, heads[i], true, AJ_T_INK, 15);
    const int fc = first_col_of(y, m), nd = days_in_month(y, m);
    const int32_t d1 = ajie_stats_day_from_civil(y, m, 1);
    int total = 0, days = 0;
    for (int d = 1; d <= nd; d++) {
        const int32_t day = d1 + d - 1;
        int v = day > t ? -1 : ajie_stats_minutes_on(day);
        if (v > 0) { total += v; days++; }
        if (day > t) continue;  // 还没到的日子不画 / Future days are not drawn
        cal_cell_draw(fb, cal_cell(fc, d), d, v < 0 ? 0 : v, day == t);
    }
    // 图例与本月合计。/ Legend and the month totals.
    const int ly = CAL_GRID_Y + 6 * (CAL_CELL_H + CAL_GAP) + 6;
    aj_round_stroke(fb, (EpdRect){ AJ_MARGIN, ly, 26, 26 }, 0, 2, AJ_INK);
    aj_text_t(fb, AJ_MARGIN + 34, ly, AJ_PX_TINY, "读过", false, AJ_T_INK, 15);
    aj_round_stroke(fb, (EpdRect){ AJ_MARGIN + 110, ly, 26, 26 }, 0, 5, AJ_INK);
    aj_text_t(fb, AJ_MARGIN + 144, ly, AJ_PX_TINY, "过半", false, AJ_T_INK, 15);
    aj_fill(fb, (EpdRect){ AJ_MARGIN + 220, ly, 26, 26 }, AJ_INK);
    char g[32];
    snprintf(g, sizeof(g), "达标 %d 分钟", ajie_stats_goal_min());
    aj_text_t(fb, AJ_MARGIN + 254, ly, AJ_PX_TINY, g, false, AJ_T_INK, 15);
    const int cw = (AJ_W - 2 * AJ_MARGIN - GAP) / 2, cy = ly + 44;
    char v[16];
    const char* unit;
    aj_st_minutes(total, v, sizeof(v), &unit);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN, cy, cw, 124 }, "本月合计", v, unit, NULL);
    snprintf(v, sizeof(v), "%d", days);
    aj_st_metric(fb, (EpdRect){ AJ_MARGIN + cw + GAP, cy, cw, 124 }, "阅读天数", v, "天", NULL);
}

/* ---- 书摘 / Highlights ---- */

static EpdRect nb_prev(void) { return (EpdRect){ AJ_MARGIN, CONTENT_Y, 84, 64 }; }
static EpdRect nb_curve(void) { return (EpdRect){ AJ_W - AJ_MARGIN - 190, CONTENT_Y + 70, 190, 36 }; }
static EpdRect nb_next(void) { return (EpdRect){ AJ_W - AJ_MARGIN - 84, CONTENT_Y, 84, 64 }; }

// 装载 s_nbook 这本书的书摘（读 TF 卡的 JSON），书不在书架就当没有。进页和换书时调用，不在 render 里。
// Load the notes of book s_nbook (reads the card's JSON); a book no longer on the shelf has none. Called on entering and
// switching, never from render.
static void load_notes(void) {
    s_notes_ok = false;
    const aj_book_stat_t* b = ajie_stats_book_at(s_nbook);
    if (!b) { ajie_hl_unload(); return; }
    const int idx = aj_st_library_index(b->hash);
    const aj_book_t* bk = idx >= 0 ? ajie_library_at(idx) : NULL;
    if (!bk) { ajie_hl_unload(); return; }
    s_notes_ok = ajie_hl_load(bk->path, bk->size, bk->title);
    s_notes_hash = b->hash;
}

static void render_notes(app_ctx_t* ctx, uint8_t* fb) {
    const int n = ajie_stats_book_count();
    if (n == 0) {
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 40, AJ_PX_BODY, "还没有阅读记录", false, AJ_T_INK, 15);
        return;
    }
    if (s_nbook < 0 || s_nbook >= n) s_nbook = 0;
    const aj_book_stat_t* b = ajie_stats_book_at(s_nbook);
    aj_st_arrow(fb, nb_prev(), -1, s_nbook == 0);
    aj_st_arrow(fb, nb_next(), 1, s_nbook + 1 >= n);
    aj_text_fit_t(fb, AJ_MARGIN + 100, CONTENT_Y + (64 - AJ_PX_BODY) / 2 - 3, AJ_W - 2 * AJ_MARGIN - 200, AJ_PX_BODY, b->title, true, AJ_T_INK, 15);
    const int cnt = s_notes_ok ? ajie_hl_count() : 0;
    char line[48];
    snprintf(line, sizeof(line), "共 %d 条书摘", cnt);
    aj_text_t(fb, AJ_MARGIN, CONTENT_Y + 74, AJ_PX_TINY, line, false, AJ_T_INK, 15);
    aj_button(fb, nb_curve(), "阅读曲线", false);  // 进这本书的近 30 天曲线 / this book's 30-day curve
    if (cnt == 0) {
        aj_text_center_t(fb, AJ_W / 2, CONTENT_Y + 240, AJ_PX_BODY, s_notes_ok ? "这本书还没有书摘" : "这本书不在书架里", false, AJ_T_INK, 15);
        return;
    }
    const int rows = notes_rows(), page = clamp_page(ctx);
    const int top = NOTES_TOP;
    for (int i = 0; i < rows; i++) {
        const int k = page * rows + i;
        if (k >= cnt) break;
        const aj_hl_t* h = ajie_hl_at(k);
        if (!h) break;
        const int y = top + i * NOTE_ROW_H;
        char head[AJ_HL_CHAP + 24];
        snprintf(head, sizeof(head), "%s · %d%%", h->chap[0] ? h->chap : "正文", h->pct);
        aj_text_fit_t(fb, AJ_MARGIN, y + 10, AJ_W - 2 * AJ_MARGIN, AJ_PX_TINY, head, true, AJ_T_INK, 15);
        // 划线原文左边一道粗竖线。/ A thick bar at the left of the quoted text.
        aj_fill(fb, (EpdRect){ AJ_MARGIN, y + 46, 6, h->note[0] ? 66 : 76 }, AJ_INK);
        aj_text_wrap_t(fb, AJ_MARGIN + 20, y + 44, AJ_W - 2 * AJ_MARGIN - 20, AJ_PX_SMALL, AJ_PX_SMALL + 10, h->text, h->note[0] ? 1 : 2, false, AJ_T_INK, 15);
        if (h->note[0]) aj_text_fit_t(fb, AJ_MARGIN + 20, y + 88, AJ_W - 2 * AJ_MARGIN - 20, AJ_PX_TINY, h->note, true, AJ_T_INK, 15);
        if (i + 1 < rows && k + 1 < cnt) aj_fill(fb, (EpdRect){ AJ_MARGIN, y + NOTE_ROW_H - 4, AJ_W - 2 * AJ_MARGIN, 2 }, AJ_INK);
    }
}

/* ---- 页面入口 / Page entry points ---- */

static void stats_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "阅读手帐", true, NULL);
    s_cover_pending = false;
    draw_tabs(fb);
    const int page = clamp_page(ctx);
    if (s_tab == TAB_JOURNAL) {
        if (page == 0) render_journal_summary(fb);
        else render_journal_entries(fb, page - 1);
    } else if (s_tab == TAB_CAL) {
        render_calendar(ctx, fb);
    } else {
        render_notes(ctx, fb);
    }
    if (page_count() > 1) aj_dots(fb, AJ_W / 2, AJ_H - 46, page_count(), page);
}

static void stats_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    ajie_stats_books_load();
    s_notes_total = count_notes();
    s_notes_ok = false;
    s_notes_hash = 0;
    if (s_tab == TAB_NOTES) load_notes();
    ctx->leaf = 0;
}

static void stats_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t switch_tab(app_ctx_t* ctx, tab_t t) {
    if (t == s_tab) return APP_REDRAW_NONE;
    s_tab = t;
    ctx->leaf = 0;
    if (t == TAB_NOTES) load_notes();
    return APP_REDRAW_PAGE;
}

static app_redraw_t step_book(app_ctx_t* ctx, int dir) {
    const int n = ajie_stats_book_count(), next = s_nbook + dir;
    if (next < 0 || next >= n) return APP_REDRAW_NONE;
    s_nbook = next;
    ctx->leaf = 0;
    load_notes();
    return APP_REDRAW_PAGE;
}

static app_redraw_t step_month(int dir) {  // dir > 0：更近的月 / dir > 0: a more recent month
    const int next = s_moff - dir;
    if (next < 0 || next > CAL_MAX_OFF) return APP_REDRAW_NONE;
    s_moff = next;
    return APP_REDRAW_PAGE;
}

static app_redraw_t stats_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int page = clamp_page(ctx);
    // 手记页保持原来的右滑返回；月历、书摘里左右滑是换月、换书。/ Journal keeps swipe-right to return; calendar and highlights use it to step.
    if (ev->type == UI_GESTURE_SWIPE_R || ev->type == UI_GESTURE_SWIPE_L) {
        const int dir = ev->type == UI_GESTURE_SWIPE_L ? 1 : -1;
        if (s_tab == TAB_CAL) return step_month(dir);
        if (s_tab == TAB_NOTES) return step_book(ctx, dir);
        if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
        return APP_REDRAW_NONE;
    }
    if (ev->type == UI_GESTURE_SWIPE_U) {
        if (s_tab == TAB_CAL) return step_month(1);
        if (page + 1 < page_count()) { ctx->leaf++; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ev->type == UI_GESTURE_SWIPE_D) {
        if (s_tab == TAB_CAL) return step_month(-1);
        if (page > 0) { ctx->leaf--; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int i = 0; i < TAB_COUNT; i++)
        if (ui_rect_hit_pad(tab_rect(i), ev->x0, ev->y0)) return switch_tab(ctx, (tab_t)i);

    if (s_tab == TAB_JOURNAL) {
        if (page == 0) {
            if (ui_rect_hit(cont_rect(), ev->x0, ev->y0)) {
                const aj_book_t* b = last_book();
                if (b) ajie_open_book_from(ctx, b, cont_rect());
                return APP_REDRAW_NONE;
            }
            if (ui_rect_hit(year_rect(), ev->x0, ev->y0)) { ctx->request_app = &app_ajie_year; return APP_REDRAW_NONE; }
            if (ui_rect_hit(chart_rect(), ev->x0, ev->y0)) { ctx->leaf = 1; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        }
        const int old = page - 1;
        if (old == 0 && ui_rect_hit(focus_rect(), ev->x0, ev->y0)) { ctx->request_app = &app_ajie_timer; return APP_REDRAW_NONE; }
        if (old == 0) {
            static const app_desc_t* const dest[TILES] = { &app_ajie_heatmap, &app_ajie_stats_more, &app_ajie_profile, &app_ajie_achievements };
            for (int i = 0; i < TILES; i++)
                if (ui_rect_hit(tile_rect(i), ev->x0, ev->y0)) {
                    if (i == 0) ajie_stats_set_focus_day(-1);
                    ctx->request_app = dest[i];
                    return APP_REDRAW_NONE;
                }
        }
        int y = list_top(old) + (aj_style() == 0 ? 54 : AJ_PX_SMALL + 20);
        int first, count;
        page_range(old, &first, &count);
        if (ev->y0 >= y && ev->y0 < y + count * ROW_H) {
            const aj_book_stat_t* b = ajie_stats_book_at(first + (ev->y0 - y) / ROW_H);
            if (b) {
                ajie_stats_set_focus_book(b->hash);
                ctx->request_app = &app_ajie_stats_book;
            }
        }
        return APP_REDRAW_NONE;
    }

    if (s_tab == TAB_CAL) {
        if (ui_rect_hit_pad(cal_prev(), ev->x0, ev->y0)) return step_month(-1);
        if (ui_rect_hit_pad(cal_next(), ev->x0, ev->y0)) return step_month(1);
        const int32_t t = ajie_stats_today();
        if (t < 0) return APP_REDRAW_NONE;
        int y, m;
        month_of(s_moff, &y, &m);
        const int fc = first_col_of(y, m), nd = days_in_month(y, m);
        const int32_t d1 = ajie_stats_day_from_civil(y, m, 1);
        for (int d = 1; d <= nd; d++) {
            if (d1 + d - 1 > t) break;
            if (ui_rect_hit(cal_cell(fc, d), ev->x0, ev->y0)) {
                ajie_stats_set_focus_day(d1 + d - 1);
                ctx->request_app = &app_ajie_day;
                return APP_REDRAW_NONE;
            }
        }
        return APP_REDRAW_NONE;
    }

    // 书摘：箭头换书，点一条打开这本书。/ Highlights: arrows change book, a tap opens the book.
    if (ui_rect_hit_pad(nb_prev(), ev->x0, ev->y0)) return step_book(ctx, -1);
    if (ui_rect_hit_pad(nb_next(), ev->x0, ev->y0)) return step_book(ctx, 1);
    if (ui_rect_hit_pad(nb_curve(), ev->x0, ev->y0)) {
        const aj_book_stat_t* cb = ajie_stats_book_at(s_nbook);
        if (cb) { ajie_stats_set_focus_book(cb->hash); ctx->request_app = &app_ajie_stats_book; }
        return APP_REDRAW_NONE;
    }
    if (ev->y0 >= NOTES_TOP) {
        const aj_book_stat_t* b = ajie_stats_book_at(s_nbook);
        const int idx = b ? aj_st_library_index(b->hash) : -1;
        if (idx >= 0) ajie_open_book(ctx, ajie_library_at(idx));
    }
    return APP_REDRAW_NONE;
}

// 封面还没处理的，一轮处理一本。/ Prepare one pending cover per tick.
static app_redraw_t stats_tick(app_ctx_t* ctx) {
    if (!s_cover_pending) return APP_REDRAW_NONE;
    if (s_tab == TAB_JOURNAL && clamp_page(ctx) == 0) {
        const aj_book_t* b = last_book();
        const int idx = ajie_library_index(b);
        if (idx >= 0 && ajie_cover_prepare(idx)) return APP_REDRAW_PAGE;
        s_cover_pending = false;
        return APP_REDRAW_NONE;
    }
    if (s_tab != TAB_JOURNAL) { s_cover_pending = false; return APP_REDRAW_NONE; }
    int first, count;
    page_range(clamp_page(ctx) - 1, &first, &count);
    for (int i = 0; i < count; i++) {
        const aj_book_stat_t* b = ajie_stats_book_at(first + i);
        if (!b) break;
        int idx = aj_st_library_index(b->hash);
        if (idx >= 0 && ajie_cover_prepare(idx)) return APP_REDRAW_PAGE;
    }
    s_cover_pending = false;
    return APP_REDRAW_NONE;
}

AJ_NAV_KEYS_V(stats, stats_gesture)
AJ_NAV_POWER_V(stats, stats_gesture, page_count() > 1 || s_tab == TAB_CAL)

const app_desc_t app_ajie_stats = {
    .nav_keys = true,
    .on_key = stats_key,
    .wants_power_clicks = stats_pwant,
    .on_power_click = stats_pclick,
    .title = "统计 Stats",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = stats_enter,
    .on_exit = stats_exit,
    .render = stats_render,
    .on_gesture = stats_gesture,
    .on_tick = stats_tick,
};
