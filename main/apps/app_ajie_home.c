/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 首页：时钟（数字 / 表盘 / 日历三种样式）、继续阅读卡片、一个可选小组件（阅读概览 / 月历 /
 * 今日诗词 / 最近阅读）、底部四个入口。往右滑进小组件页，往左滑进书架。
 * 封面第一次要解码，先画占位，空闲时逐本处理，处理完整页刷新一次。
 *
 * AJie home: a clock (digital / dial / calendar), a continue-reading card, one selectable widget
 * (reading overview / calendar / poem / recent books) and four entries at the bottom. Swipe right
 * for the widgets page and left for the shelf. Covers are decoded lazily in idle ticks.
 *
 * 冻结：不写解释性文字；点按在抬手时生效；render 只画图并记命中区。
 * Frozen: No explanatory prose; taps act on release; render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_i18n.h"
#include "ajie_common.h"
#include "ajie_life.h"
#include "ajie_prefs.h"
#include "ajie_reader_more.h"
#include "ajie_reliability.h"
#include "ajie_lunar.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "ajie_widgets_extra.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "read_pico_pmu.h"
#include "read_pico_sd.h"
#include "ajie_weather.h"
#include "ajie_agenda.h"
#include "ajie_alarm.h"
#include "ajie_todo.h"
#include "ajie_ha.h"
#include "ajie_guard.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

// 版式（684×1216）：状态栏 52 · 连续阅读条 · 日期卡 + 大封面 · 在读书卡 · 底部四入口。
// Layout: status bar 52, streak strip, date card + big cover, current-book card, four entries at the bottom.
#define STRIP_Y 62
#define STRIP_H 46
#define ROWB_Y (STRIP_Y + STRIP_H + 12)
#define ROWB_H 330
#define DATE_W 316
#define BOOK_Y (ROWB_Y + ROWB_H + 16)
#define BOOK_H 500
#define DOCK_H 168
#define DOCK_Y (AJ_H - DOCK_H - 44)
#define COVER_W 248
#define COVER_H 330
#define PICK_MAX 3
#define DECK_MAX 24
#define DECK_DOT 16
#define DECK_DOT_Y (BOOK_Y + BOOK_H + 14)

extern const app_desc_t app_ajie_calendar;
extern const app_desc_t app_ajie_achievements;
extern const app_desc_t app_ajie_todo, app_ajie_memo;
extern const app_desc_t app_ajie_ha;
extern const app_desc_t app_ajie_habits;
void aj_w_habits(uint8_t* fb, EpdRect r);

typedef enum { H_APP = 0, H_BOOK, H_CYCLE, H_SEEK, H_DECK } hit_kind_t;
typedef struct { EpdRect r; const app_desc_t* app; int book; hit_kind_t kind; } hit_t;

static hit_t s_hits[40];
static int s_hit_n;
static bool s_scanned;
static char s_toast[96];
static bool s_covers_pending;
static int s_last_minute = -1, s_last_day = -1;
static int64_t s_last_tick_ms;
static EpdRect s_area;                        ///< 下一次局刷的区域 / Area of the next partial push
static const aj_book_t* s_pick_list[PICK_MAX];  ///< 首页“在读”可左右翻的最近几本 / Recent books the home card pages through
static int s_pick_n, s_pick;
static EpdRect s_seek_track;
// 首页卡片组：第 0 张是在读书卡，后面是小组件卡。-1 = 书卡，否则是 aj_home_widget_t。
// Home card deck: card 0 is the reading card, the rest are widget cards. -1 = book card, else an aj_home_widget_t.
static int8_t s_deck[DECK_MAX];
static int s_deck_n, s_card;

static void hit(EpdRect r, const app_desc_t* app, int book, hit_kind_t kind) {
    if (s_hit_n < (int)(sizeof(s_hits) / sizeof(s_hits[0]))) s_hits[s_hit_n++] = (hit_t){ r, app, book, kind };
}

// AJie 儿童模式：上次那本不在允许的分类里，就换成最近读过的一本允许的。/ AJie kid mode: fall back to an allowed recent book.
static const aj_book_t* last_book(void) {
    const aj_book_t* b = ajie_library_last();
    if (!b || ajie_guard_book_ok(b)) return b;
    for (int n = 0; n < ajie_library_count(); n++) {
        const aj_book_t* r = ajie_library_recent(n);
        if (!r) break;
        if (ajie_guard_book_ok(r)) return r;
    }
    return NULL;
}

// 最近三本：上次读的排第一，再补最近读过的。/ The last three books: the one read last first, then recents.
static void build_picks(void) {
    s_pick_n = 0;
    const aj_book_t* first = last_book();
    if (first) s_pick_list[s_pick_n++] = first;
    for (int n = 0; s_pick_n < PICK_MAX && n < ajie_library_count(); n++) {
        const aj_book_t* r = ajie_library_recent(n);
        if (!r) break;
        if (r == first || !ajie_guard_book_ok(r)) continue;
        s_pick_list[s_pick_n++] = r;
    }
    if (s_pick >= s_pick_n) s_pick = 0;
}

static int week_sum(int* avg) {
    const int32_t t = ajie_stats_today();
    int sum = 0;
    if (t >= 0)
        for (int i = 0; i < 7; i++) {
            int v = ajie_stats_minutes_on(t - 6 + i);
            if (v > 0) sum += v;
        }
    if (avg) *avg = sum / 7;
    return sum;
}

// 顶部连续阅读条：左边“连续阅读 N 天”，右边近 7 天的圆点（读了的实心）。点开统计。
// Top strip: "reading streak N days" at the left, the last 7 days as dots at the right (read = solid); opens the stats.
static void draw_strip(uint8_t* fb) {
    aj_stats_t st;
    ajie_stats_get(&st);
    char b[48];
    if (st.dated) snprintf(b, sizeof(b), aj_tr("连续阅读 %d 天"), st.streak);
    else snprintf(b, sizeof(b), "连续阅读 — 天");
    aj_text_t(fb, AJ_MARGIN, STRIP_Y + (STRIP_H - AJ_PX_SMALL) / 2 - 2, AJ_PX_SMALL, b, true, AJ_T_INK, 15);
    const int32_t t = ajie_stats_today();
    const int d = 22, gap = 10;
    int x = AJ_W - AJ_MARGIN - 7 * d - 6 * gap;
    for (int i = 0; i < 7; i++) {
        const int v = t >= 0 ? ajie_stats_minutes_on(t - 6 + i) : -1;
        EpdRect c = { x, STRIP_Y + (STRIP_H - d) / 2, d, d };
        if (v > 0) aj_round_fill(fb, c, d / 2, AJ_INK);
        else aj_round_stroke(fb, c, d / 2, 3, AJ_INK);
        x += d + gap;
    }
    hit((EpdRect){ 0, STRIP_Y, AJ_W, STRIP_H }, &app_ajie_stats, -1, H_APP);
}

static const char* const k_wk[7] = { "周日", "周一", "周二", "周三", "周四", "周五", "周六" };

// 日期卡：大号日期、月与星期、农历，下面今日阅读分钟和近 7 天迷你柱（今天实心）。
// Date card: big day, month and weekday, lunar date, then today's minutes and 7-day mini bars (today solid).
static void draw_date_card(uint8_t* fb, EpdRect r) {
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    const int x = r.x + 24, w = r.width - sh - 48;
    int y, mo, d, wd, h, mi;
    char b[48];
    if (aj_local_time(&y, &mo, &d, &wd, &h, &mi)) {
        snprintf(b, sizeof(b), "%d", d);
        aj_text_t(fb, x, r.y + 6, 120, b, true, AJ_T_INK, 15);
        static const char* const k_mon_en[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
        if (ajie_i18n_en()) snprintf(b, sizeof(b), "%s · %s", k_mon_en[(mo + 11) % 12], aj_tr(k_wk[wd % 7]));
        else snprintf(b, sizeof(b), "%d月 · %s", mo, k_wk[wd % 7]);
        aj_text_t(fb, x, r.y + 138, AJ_PX_BODY, b, true, AJ_T_INK, 15);
        aj_lunar_t l;
        if (!ajie_i18n_en() && ajie_lunar_from_solar(y, mo, d, &l)) {  // 农历在英文下隐藏 / the lunar date is hidden in English
            snprintf(b, sizeof(b), "%s年%s", l.gz_str, l.date_str);
            aj_text_fit_t(fb, x, r.y + 182, w, AJ_PX_TINY, b, false, AJ_T_INK, 15);
        }
    } else {
        aj_text_t(fb, x, r.y + 6, 120, "--", true, AJ_T_INK, 15);
        aj_text_t(fb, x, r.y + 138, AJ_PX_BODY, "时间未对", true, AJ_T_INK, 15);
    }
    aj_hline(fb, x, r.y + 222, w, AJ_LINE);
    aj_stats_t st;
    ajie_stats_get(&st);
    aj_text_t(fb, x, r.y + 236, AJ_PX_TINY, "今日阅读", false, AJ_T_INK, 15);
    snprintf(b, sizeof(b), aj_tr(st.dated ? "%d 分" : "— 分"), st.today_min);
    aj_text_t(fb, x, r.y + 264, 44, b, true, AJ_T_INK, 15);
    // 迷你柱：7 根，最后一根是今天。/ Mini bars: seven, the last is today.
    const int32_t t = ajie_stats_today();
    const int bw = 11, bgap = 5, bh = 60;
    const int bx0 = r.x + r.width - sh - 24 - (7 * bw + 6 * bgap), by = r.y + 238 + bh;
    int v[7], vmax = ajie_stats_goal_min() > 0 ? ajie_stats_goal_min() : 30;
    for (int i = 0; i < 7; i++) {
        v[i] = t >= 0 ? ajie_stats_minutes_on(t - 6 + i) : 0;
        if (v[i] < 0) v[i] = 0;
        if (v[i] > vmax) vmax = v[i];
    }
    for (int i = 0; i < 7; i++) {
        int hh = v[i] * bh / vmax;
        if (v[i] > 0 && hh < 6) hh = 6;
        EpdRect bar = { bx0 + i * (bw + bgap), by - hh, bw, hh };
        if (hh == 0) aj_fill(fb, (EpdRect){ bar.x, by - 3, bw, 3 }, AJ_INK);
        else if (i == 6) aj_fill(fb, bar, AJ_INK);
        else aj_round_stroke(fb, bar, 0, 3, AJ_INK);
    }
    hit(r, &app_ajie_stats, -1, H_APP);
}

// 在读书卡：书名与大号进度、作者，全书进度滑条（开卷 … 终章，点滑条按这个百分比打开），累计信息，续读与换书两键。
// Current-book card: title and a big percent, author, a whole-book slider (start ... end; tap it to open at that percent),
// the totals line, and the resume and switch buttons.
static void draw_book_card(uint8_t* fb, EpdRect card) {
    aj_card(fb, card);
    const int sh = aj_style() == 0 ? 6 : 0;
    const int ix = card.x + 24, iw = card.width - sh - 48;
    const aj_book_t* b = s_pick_n ? s_pick_list[s_pick] : NULL;
    const int idx = b ? ajie_library_index(b) : -1;
    if (idx < 0) {
        aj_icon(fb, card.x + 40, card.y + (card.height - 64) / 2, AJ_ICON_LIBRARY, 64, AJ_MUTED, AJ_WHITE);
        aj_text_t(fb, card.x + 130, card.y + card.height / 2 - 52, AJ_PX_H2, "书架还是空的", true, AJ_T_INK, 15);
        aj_text_t(fb, card.x + 130, card.y + card.height / 2 + 8, AJ_PX_SMALL, "用「传书」把书放进来", false, AJ_T_SUB, 15);
        hit(card, &app_ajie_transfer, -1, H_APP);
        return;
    }
    // 标签行：继续阅读 / 开始阅读，右边是第几本（三个小方块）。/ Label row, and three small squares for which book.
    aj_text_t(fb, ix, card.y + 22, AJ_PX_TINY, b->recent ? "继续上次阅读" : "开始阅读", false, AJ_T_INK, 15);
    if (s_pick_n > 1) {
        int sx = ix + iw - (s_pick_n * 18 + (s_pick_n - 1) * 8);
        for (int i = 0; i < s_pick_n; i++) {
            EpdRect q = { sx + i * 26, card.y + 26, 18, 18 };
            if (i == s_pick) aj_fill(fb, q, AJ_INK);
            else aj_round_stroke(fb, q, 0, 3, AJ_INK);
        }
    }
    // 书名（两行）与大号百分比。/ Title (two lines) and the big percent.
    char pct[12];
    snprintf(pct, sizeof(pct), "%d%%", b->pct);
    const int pw = aj_text_w(72, pct, true);
    int y = aj_text_wrap_t(fb, ix, card.y + 62, iw - pw - 20, AJ_PX_H2, AJ_PX_H2 + 12, b->title, 2, true, AJ_T_INK, 15);
    aj_text_right_t(fb, ix + iw, card.y + 62, 72, pct, true, AJ_T_INK, 15);
    if (b->author[0]) aj_text_fit_t(fb, ix, y + 2, iw - pw - 20, AJ_PX_SMALL, b->author, false, AJ_T_INK, 15);
    // 累计与剩余：来自逐书统计。/ Totals and time left, from the per-book stats.
    const aj_book_stat_t* bs = ajie_stats_book_find(ajie_stats_path_hash(b->path));
    char info[64] = "";
    if (bs) {
        const int eta = ajie_stats_book_eta_min(bs);
        if (eta > 0) snprintf(info, sizeof(info), aj_tr("累计 %d 分钟 · 约剩 %d 分钟"), (int)(bs->total_sec / 60), eta);
        else snprintf(info, sizeof(info), aj_tr("累计 %d 分钟"), (int)(bs->total_sec / 60));
    }
    aj_text_t(fb, ix, card.y + 214, AJ_PX_TINY, "全书进度", true, AJ_T_INK, 15);
    if (info[0]) aj_text_right_t(fb, ix + iw, card.y + 214, AJ_PX_TINY, info, false, AJ_T_INK, 15);
    // 滑条：左段黑实线，右段细线，方块滑钮；点按位置换算成百分比。
    // Slider: a solid left part, a hairline right part and a square knob; the tap position becomes the percent.
    const int sy = card.y + 252, kw = 30;
    const int kx = ix + kw / 2 + (iw - kw) * b->pct / 100;
    aj_hline(fb, ix, sy + kw / 2, iw, AJ_LINE);
    aj_fill(fb, (EpdRect){ ix, sy + kw / 2 - 3, kx - ix, 7 }, AJ_INK);
    aj_fill(fb, (EpdRect){ kx - kw / 2, sy, kw, kw }, AJ_INK);
    aj_fill(fb, (EpdRect){ kx - 6, sy + kw / 2 - 6, 12, 12 }, AJ_WHITE);
    aj_text_t(fb, ix, sy + kw + 10, AJ_PX_TINY, "开卷", false, AJ_T_INK, 15);
    aj_text_right_t(fb, ix + iw, sy + kw + 10, AJ_PX_TINY, "终章", false, AJ_T_INK, 15);
    s_seek_track = (EpdRect){ ix, sy - 14, iw, kw + 28 };
    hit(s_seek_track, NULL, idx, H_SEEK);
    // 阅读进度与近 7 天日均。/ Reading progress and the 7-day average.
    int avg = 0;
    week_sum(&avg);
    char l1[32], l2[40];
    snprintf(l1, sizeof(l1), aj_tr("当前阅读进度 %d%%"), b->pct);
    snprintf(l2, sizeof(l2), aj_tr("近 7 天日均 %d 分钟"), avg);
    aj_text_t(fb, ix, card.y + 350, AJ_PX_TINY, l1, false, AJ_T_INK, 15);
    aj_text_right_t(fb, ix + iw, card.y + 350, AJ_PX_TINY, l2, false, AJ_T_INK, 15);
    // 按钮：翻开续读 + 换书。/ Buttons: resume and switch.
    const int by = card.y + card.height - sh - 24 - 80;
    const bool two = s_pick_n > 1;
    EpdRect go = { ix, by, two ? iw - 170 : iw, 80 };
    aj_button(fb, go, "翻开续读", true);
    hit(go, NULL, idx, H_BOOK);
    if (two) {
        EpdRect sw = { ix + iw - 150, by, 150, 80 };
        aj_button(fb, sw, "换书", false);
        hit(sw, NULL, -1, H_CYCLE);
    }
}

static void build_deck(void) {
    s_deck_n = 0;
    s_deck[s_deck_n++] = -1;
    const int prim = (int)ajie_prefs_home_widget();
    const uint32_t m = ajie_prefs_home_cards();
    if (prim != AJ_HOME_RECENT) s_deck[s_deck_n++] = (int8_t)prim;
    for (int w = 0; w < AJ_HOME_COUNT && s_deck_n < DECK_MAX; w++) {
        if (w == prim || w == AJ_HOME_RECENT || !((m >> w) & 1)) continue;
        s_deck[s_deck_n++] = (int8_t)w;
    }
    if (s_card >= s_deck_n) s_card = 0;
}

// 小组件卡：用小组件页里同一批绘制函数，贴进卡片内。点卡片进对应页面。
// Widget card: the same painters as the widgets page, fitted into the card; a tap opens the matching page.
static void draw_widget_card(uint8_t* fb, EpdRect c, int w) {
    aj_card(fb, c);
    const EpdRect in = { c.x + 28, c.y + 24, c.width - 62, c.height - 52 };
    const app_desc_t* open = NULL;
    switch (w) {
        case AJ_HOME_STATS:
            aj_w_stats_strip(fb, (EpdRect){ c.x + 28, c.y + 26, c.width - 62, 110 }, AJ_WHITE);
            aj_w_heatmap(fb, (EpdRect){ c.x + 24, c.y + 160, c.width - 54, c.height - 190 }, 20, AJ_WHITE);
            open = &app_ajie_stats; break;
        case AJ_HOME_CALENDAR: aj_w_calendar(fb, in, AJ_WHITE); open = &app_ajie_calendar; break;
        case AJ_HOME_POEM: aj_w_poem(fb, (EpdRect){ in.x, in.y + 10, in.width, in.height - 10 }, AJ_WHITE); open = &app_ajie_poems; break;
        case AJ_HOME_WEATHER: aj_w_weather(fb, (EpdRect){ c.x + 24, c.y + 24, c.width - 54, c.height - 40 }); open = &app_ajie_weather; break;
        case AJ_HOME_COUNTDOWN: aj_w_countdown(fb, (EpdRect){ c.x + 28, c.y + 14, c.width - 62, c.height - 30 }); open = &app_ajie_countdown; break;
        case AJ_HOME_WORLD: aj_w_world_clock(fb, in); break;
        case AJ_HOME_PROGRESS: aj_w_time_progress(fb, in); open = &app_ajie_calendar; break;
        case AJ_HOME_MOON: aj_w_moon(fb, in); open = &app_ajie_calendar; break;
        case AJ_HOME_SUN: aj_w_sun(fb, in); open = &app_ajie_weather; break;
        case AJ_HOME_TERMS: aj_w_terms(fb, in); open = &app_ajie_calendar; break;
        case AJ_HOME_DEVICE: aj_w_device(fb, in); open = &app_sd; break;
        case AJ_HOME_ACHIEVE: aj_w_next_achievement(fb, in); open = &app_ajie_achievements; break;
        case AJ_HOME_TODO: aj_w_todo(fb, in); open = &app_ajie_todo; break;
        case AJ_HOME_MEMO: aj_w_memo(fb, in); open = &app_ajie_memo; break;
        case AJ_HOME_HA: aj_w_ha(fb, in); open = &app_ajie_ha; break;
        case AJ_HOME_DAILY: ajie_subs_draw_daily_widget(fb, in); open = &app_ajie_subs; break;
        case AJ_HOME_HABITS: aj_w_habits(fb, in); open = &app_ajie_habits; break;
        case AJ_HOME_AGENDA: aj_w_agenda(fb, in); open = &app_ajie_agenda; break;
        default: break;
    }
    if (open) hit(c, open, -1, H_APP);
}

// 卡片组：当前这一张 + 下面的方块页点（点页点跳到那一张）。
// The current card plus the square page dots below it (tapping a dot jumps to that card).
static void draw_deck(uint8_t* fb, EpdRect card) {
    build_deck();
    if (s_deck[s_card] < 0) draw_book_card(fb, card);
    else draw_widget_card(fb, card, s_deck[s_card]);
    if (s_deck_n < 2) return;
    const int gap = 10, total = s_deck_n * DECK_DOT + (s_deck_n - 1) * gap;
    int x = (AJ_W - total) / 2;
    for (int i = 0; i < s_deck_n; i++, x += DECK_DOT + gap) {
        EpdRect q = { x, DECK_DOT_Y, DECK_DOT, DECK_DOT };
        if (i == s_card) aj_fill(fb, q, AJ_INK);
        else aj_round_stroke(fb, q, 0, 3, AJ_INK);
        hit((EpdRect){ x - gap / 2, DECK_DOT_Y - 8, DECK_DOT + gap, DECK_DOT + 16 }, NULL, i, H_DECK);
    }
}

// 日期卡 + 大封面 + 书卡这一整块（换书时整块重画局刷）。/ The date card, big cover and book card as one zone (redrawn when switching).
static void draw_reading_zone(uint8_t* fb) {
    s_covers_pending = false;
    build_picks();
    draw_strip(fb);
    draw_date_card(fb, (EpdRect){ AJ_MARGIN, ROWB_Y, DATE_W, ROWB_H });
    const aj_book_t* b = s_pick_n ? s_pick_list[s_pick] : NULL;
    const int idx = ajie_library_index(b);
    const int cx = AJ_MARGIN + DATE_W + 22 + (AJ_W - AJ_MARGIN - (AJ_MARGIN + DATE_W + 22) - COVER_W) / 2;
    if (idx >= 0) {
        EpdRect cover = { cx - 6, ROWB_Y, COVER_W, COVER_H };
        aj_fill(fb, (EpdRect){ cover.x + 6, cover.y + 6, cover.width, cover.height }, AJ_LINE);
        if (ajie_draw_cover(fb, cover, idx) == AJ_COVER_PENDING) s_covers_pending = true;
        hit(cover, NULL, idx, H_BOOK);
    }
    draw_deck(fb, (EpdRect){ AJ_MARGIN, BOOK_Y, AJ_W - 2 * AJ_MARGIN, BOOK_H });
}

static void draw_dock(uint8_t* fb) {
    static const struct { aj_icon_t icon; const char* label; } k[4] = {
        { AJ_ICON_LIBRARY, "书架" }, { AJ_ICON_WEREAD, "微信读书" },
        { AJ_ICON_WIDGETS, "应用" }, { AJ_ICON_SETTINGS, "设置" },
    };
    const app_desc_t* apps[4] = { &app_ajie_shelf, &app_ajie_weread, &app_ajie_apps, &app_ajie_settings };
    // AJie 儿童模式：藏起不能进的入口，其余均分。/ AJie kid mode: hide blocked entries and spread the rest.
    int vis[4], nv = 0;
    for (int i = 0; i < 4; i++) if (!ajie_guard_kid_blocked(apps[i])) vis[nv++] = i;
    const int gap = 20;
    const int w = (AJ_W - 2 * AJ_MARGIN - (nv - 1) * gap) / (nv ? nv : 1);
    for (int j = 0; j < nv; j++) {
        const int i = vis[j];
        EpdRect r = { AJ_MARGIN + j * (w + gap), DOCK_Y, w, DOCK_H };
        aj_icon_tile(fb, r, k[i].icon, k[i].label, false);
        hit(r, apps[i], -1, H_APP);
    }
}

static void home_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    ajie_rel_home_banner(fb);  // AJie：安全模式 / 新固件横幅 / AJie: safe-mode or update banner
    s_hit_n = 0;
    draw_reading_zone(fb);
    draw_dock(fb);
    ajie_toast_draw(fb, s_toast);
    aj_dots(fb, AJ_W / 2, AJ_H - 22, 3, 1);  // 小组件页 · 首页 · 书架 / widgets · home · shelf
}

static void scan(void) {
    read_pico_sd_info_t info = {0};
    if (read_pico_sd_get_info(&info) == ESP_ERR_NOT_FINISHED) return;
    ajie_library_scan();
    ajie_stats_books_load();  // 书卡的累计时长与剩余时间；加载过就不再读卡 / Totals for the book card; loaded once
    s_scanned = true;
}

static void home_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (read_pico_pmu_ready()) read_pico_pmu_refresh();
    s_scanned = false;
    s_pick = 0;
    if (!ajie_toast_take(s_toast, sizeof(s_toast))) s_toast[0] = 0;
    scan();
    s_last_tick_ms = 0;
    s_last_minute = -1;
    s_last_day = -1;
    s_area = (EpdRect){ 0, 0, AJ_W, ROWB_Y - 6 };
}

static void home_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

// 在读区（日期卡到书卡）里的左右滑翻最近三本；别处的滑动照旧进书架/小组件页。
// A swipe inside the reading zone pages through the recent three; elsewhere swipes still go to the shelf / widgets.
static app_redraw_t cycle_pick(int dir) {
    if (s_pick_n < 2) return APP_REDRAW_NONE;
    s_pick = (s_pick + dir + s_pick_n) % s_pick_n;
    return APP_REDRAW_AREA;
}

// 换书后重画“在读”整块并登记命中区（底部入口的命中区一并重登，画面不变）。
// Redraw the reading zone after switching and re-register the hit areas (the dock's too; its pixels do not change).
static void redraw_zone(app_ctx_t* ctx) {
    const EpdRect z = { 0, ROWB_Y - 4, AJ_W, DECK_DOT_Y + DECK_DOT + 12 - (ROWB_Y - 4) };
    ui_clear_rect_fast(ctx->fb, z);
    s_hit_n = 0;
    draw_reading_zone(ctx->fb);
    draw_dock(ctx->fb);
    s_area = z;
}

// 只换卡片组这一块：整块重画进 fb（顶部像素不变），只推卡片和页点的区域，局部刷新。
// Switch only the deck: repaint the zone into fb (the top rows come out identical) but push just the card and dots.
static app_redraw_t redraw_deck(app_ctx_t* ctx) {
    redraw_zone(ctx);
    s_area = (EpdRect){ 0, BOOK_Y - 4, AJ_W, DECK_DOT_Y + DECK_DOT + 12 - (BOOK_Y - 4) };
    return APP_REDRAW_AREA;
}

static app_redraw_t step_deck(app_ctx_t* ctx, int dir) {
    build_deck();
    if (s_deck_n < 2) return APP_REDRAW_NONE;
    s_card = (s_card + dir + s_deck_n) % s_deck_n;
    return redraw_deck(ctx);
}

static app_redraw_t home_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_toast[0] && ev->type == UI_GESTURE_TAP) { s_toast[0] = 0; return APP_REDRAW_PAGE; }
    // 卡片组区域里左右滑 = 换卡；只有一张卡时照旧进书架/小组件页。
    // Swipes over the deck switch cards; with a single card they still go to the shelf / widgets page.
    if ((ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R) && ev->y0 >= BOOK_Y &&
        ev->y0 < DECK_DOT_Y + DECK_DOT + 12) {
        build_deck();
        if (s_deck_n > 1) return step_deck(ctx, ev->type == UI_GESTURE_SWIPE_L ? 1 : -1);
    }
    if ((ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R) && s_pick_n > 1 &&
        ev->y0 >= ROWB_Y && ev->y0 < BOOK_Y) {
        app_redraw_t r = cycle_pick(ev->type == UI_GESTURE_SWIPE_L ? 1 : -1);
        if (r == APP_REDRAW_AREA) redraw_zone(ctx);
        return r;
    }
    if (ev->type == UI_GESTURE_SWIPE_L) { ctx->request_app = &app_ajie_shelf; return APP_REDRAW_NONE; }
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_app = &app_ajie_widgets; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const app_desc_t* banner = ajie_rel_home_banner_hit(ev->x0, ev->y0);
    if (banner) { ctx->request_app = banner; return APP_REDRAW_NONE; }
    // 后画的先命中（按钮、滑条压在书卡上面）。/ Later entries win (buttons and the slider sit on top of the card).
    for (int i = s_hit_n - 1; i >= 0; i--) {
        if (!ui_rect_hit_pad(s_hits[i].r, ev->x0, ev->y0) || !ui_rect_hit_pad(s_hits[i].r, ev->x, ev->y)) continue;
        switch (s_hits[i].kind) {
            case H_DECK:
                s_card = s_hits[i].book;
                return redraw_deck(ctx);
            case H_CYCLE: {
                cycle_pick(1);
                redraw_zone(ctx);
                return APP_REDRAW_AREA;
            }
            case H_SEEK: {
                const aj_book_t* bk = ajie_library_at(s_hits[i].book);
                int pct = (ev->x0 - s_seek_track.x) * 100 / (s_seek_track.width > 0 ? s_seek_track.width : 1);
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                ajie_open_book_at(ctx, bk, s_hits[i].r, pct);
                return APP_REDRAW_NONE;
            }
            case H_BOOK:
                ajie_open_book_from(ctx, ajie_library_at(s_hits[i].book), s_hits[i].r);
                return APP_REDRAW_NONE;
            default:
                if (s_hits[i].app) ctx->request_app = s_hits[i].app;
                return APP_REDRAW_NONE;
        }
    }
    return APP_REDRAW_NONE;
}

// 状态栏的时间每分钟局部更新；日期跨天整页重画；TF 卡探测完成后补扫一次；封面在空闲时逐本处理。
// The status-bar time updates once a minute; a new day redraws the page; rescan when the card probe finishes; covers
// are processed in idle ticks.
static app_redraw_t home_tick(app_ctx_t* ctx) {
    if (ctx->touch && ctx->touch->touched) return APP_REDRAW_NONE;
    if (!s_scanned) {
        scan();
        return s_scanned ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    }
    if (s_covers_pending) {
        for (int i = 0; i < s_pick_n; i++) {
            if (ajie_cover_prepare(ajie_library_index(s_pick_list[i]))) return APP_REDRAW_NONE;
        }
        return APP_REDRAW_PAGE;
    }
    if (ctx->now_ms - s_last_tick_ms < 2000) return APP_REDRAW_NONE;
    s_last_tick_ms = ctx->now_ms;
    int y, mo, d, wd, h, mi;
    int minute = aj_local_time(&y, &mo, &d, &wd, &h, &mi) ? h * 60 + mi : -1;
    if (minute == s_last_minute) return APP_REDRAW_NONE;
    bool first = s_last_minute == -1 && minute != -1;
    s_last_minute = minute;
    if (first) { s_last_day = d; return APP_REDRAW_NONE; }
    // 夜间勿扰：时钟不每分钟局刷。/ Night DND: the clock does not tick every minute.
    if (ajie_dnd_active()) return APP_REDRAW_NONE;
    if (d != s_last_day) { s_last_day = d; return APP_REDRAW_PAGE; }
    if (read_pico_pmu_ready()) read_pico_pmu_poll();
    ui_clear_rect_fast(ctx->fb, (EpdRect){ 0, 0, AJ_W, STRIP_Y - 4 });
    aj_status_bar(ctx->fb, true);
    ajie_rel_home_banner(ctx->fb);
    s_area = (EpdRect){ 0, 0, AJ_W, STRIP_Y - 4 };
    return APP_REDRAW_AREA;
}

static EpdRect home_area(app_ctx_t* ctx) {
    (void)ctx;
    return s_area;
}

// 局刷用 GL16，灰边的封面与大字不变锯齿。/ GL16 for partial pushes so cover and big-glyph edges stay smooth.
static bool home_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_GL16, home_area(ctx)));
    return true;
}

const app_desc_t app_ajie_home = {
    .title = "首页 Home",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = home_enter,
    .on_exit = home_exit,
    .render = home_render,
    .on_gesture = home_gesture,
    .on_tick = home_tick,
    .area_hint = home_area,
    .present = home_present,
};
