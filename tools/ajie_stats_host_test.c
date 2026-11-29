/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读统计与成就主机测试：第一版数据迁移、目标连续、会话门槛、逐书记录与日志、成就解锁和弹窗队列、无卡回退。
 * 直接包含 ajie_stats.c，好构造第一版 NVS 数据。
 *
 * AJie stats and achievements host test: version-1 migration, goal streaks, the session threshold,
 * book records and the log, achievement unlocks and the popup queue, and the no-card fallback.
 * Includes ajie_stats.c directly to build version-1 NVS data.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvs.h"

fake_nvs_entry_t g_fake_nvs[16];
const char* g_fake_ns[8];
int g_fake_nvs_writes;

#include "../main/ajie_stats.c"
#include "../main/ajie_achievements.c"

// 年度报告：书库与分类用测试里的小表。/ Year report: a small table stands in for the library and shelves.
#define AJ_YEAR_HOST_TEST 1
#include "ajie_year_stubs.h"
#include "../main/ajie_year.c"
static aj_book_t g_lib[4];
static int g_nlib;
int ajie_library_count(void) { return g_nlib; }
const aj_book_t* ajie_library_at(int i) { return i >= 0 && i < g_nlib ? &g_lib[i] : NULL; }
int ajie_shelves_of(const aj_book_t* b) { return b->cat; }
bool ajie_shelves_name(int i, char* out, size_t cap) { snprintf(out, cap, i == 0 ? "小说" : "历史"); return true; }

static int g_y = 2026, g_m = 11, g_d = 28;
static bool g_dated = true;

bool aj_local_time(int* year, int* mon, int* day, int* wday, int* hour, int* min) {
    if (!g_dated) return false;
    *year = g_y; *mon = g_m; *day = g_d; *hour = 21; *min = 0;
    int32_t z = days_from_civil(g_y, g_m, g_d);
    *wday = (int)(((z % 7) + 11) % 7);
    return true;
}

static int g_fail;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static void set_day(int32_t z) { ajie_stats_civil(z, &g_y, &g_m, &g_d, NULL); }

static void put_blob(const char* ns, const char* key, const void* v, size_t n) {
    nvs_handle_t h;
    nvs_open(ns, NVS_READWRITE, &h);
    nvs_set_blob(h, key, v, n);
}

static int count_cb_n;
static uint32_t count_cb_sec;
static void count_cb(const aj_session_t* s, void* u) { (void)u; count_cb_n++; count_cb_sec += s->sec; }

// 一次会话：开书，按 step 秒间隔翻 turns 页，关书。/ One session: open, turn `turns` pages `step` s apart, close.
static int64_t g_ms = 1000000;
static void session(const char* path, const char* title, int turns, int step, int pct0, int pct1) {
    ajie_stats_book_open(path, title, pct0);
    for (int i = 0; i < turns; i++) {
        g_ms += step * 1000;
        ajie_stats_on_page(g_ms, path, pct0 + (pct1 - pct0) * (i + 1) / (turns ? turns : 1));
    }
    g_ms += step * 1000;
    ajie_stats_book_close(g_ms, pct1);
    g_ms += 3600 * 1000;  // 两次会话间隔一小时 / An hour between sessions
}

int main(void) {
    const int32_t D = days_from_civil(2026, 11, 28);
    // 1. 第一版数据：D-10..D-4 每天 35 分钟，D-2..D 每天 40 分钟，读完 3 本，累计 20 小时。
    // 1. Version-1 data: 35 min on D-10..D-4, 40 min on D-2..D, 3 finished, 20 hours in total.
    blob_t v1;
    memset(&v1, 0, sizeof(v1));
    v1.version = 1;
    v1.last_day = D;
    for (int k = 4; k <= 10; k++) v1.min[(D - k) % AJ_STATS_DAYS] = 35;
    for (int k = 0; k <= 2; k++) v1.min[(D - k) % AJ_STATS_DAYS] = 40;
    v1.min[(D - 3) % AJ_STATS_DAYS] = 5;
    v1.total_sec = 20 * 3600;
    v1.finished_n = 3;
    v1.finished[0] = 11; v1.finished[1] = 22; v1.finished[2] = 33;
    v1.best_streak = 11;
    put_blob(NS, "b", &v1, sizeof(v1));
    set_day(D);
    ajie_stats_init();
    aj_stats_t st;
    ajie_stats_get(&st);
    printf("migrate: goal=%d goal_days=%d best_goal=%d goal_streak=%d started=%d finished=%d total=%u\n",
           st.goal_min, st.goal_days, st.best_goal_streak, st.goal_streak, st.books_started, st.finished, (unsigned)st.total_min);
    CHECK(st.goal_min == 30);
    CHECK(st.goal_days == 10);
    CHECK(st.best_goal_streak == 7);
    CHECK(st.goal_streak == 3);
    CHECK(st.goal_met);
    CHECK(st.books_started == 3);
    CHECK(st.today_min == 40);
    CHECK(st.streak == 11);
    // 迁移后 "b" 保持第一版布局，内容不变。/ After migration "b" keeps the v1 layout and content.
    ajie_stats_flush();
    {
        nvs_handle_t h; nvs_open(NS, NVS_READONLY, &h);
        blob_t back; size_t n = sizeof(back);
        CHECK(nvs_get_blob(h, "b", &back, &n) == ESP_OK && n == sizeof(blob_t) && memcmp(&back, &v1, sizeof(v1)) == 0);
        ext_t x; n = sizeof(x);
        CHECK(nvs_get_blob(h, "x", &x, &n) == ESP_OK && x.version == ST_EXT_VERSION && x.goal_days == 10);
    }
    // 第一次初始化成就：已达成的静默解锁、不弹窗。/ First achievements init: met ones unlock silently.
    int unlocked = ajie_achievements_unlocked_count();
    printf("bootstrap unlocked %d (pending=%d)\n", unlocked, ajie_achievement_popup_pending());
    CHECK(!ajie_achievement_popup_pending());
    CHECK(ajie_achievement_unlocked(0));    // 开卷有益 / first started
    CHECK(ajie_achievement_unlocked(13));   // 三部曲 / three finished
    CHECK(!ajie_achievement_unlocked(14));  // 小有所成 5 本 / five finished
    CHECK(ajie_achievement_unlocked(37));   // 10 小时 / ten hours
    CHECK(!ajie_achievement_unlocked(38));  // 24 小时 / one day
    CHECK(ajie_achievement_unlocked(43));   // 七日王国 / 7 goal days
    CHECK(ajie_achievement_unlocked(48));   // 白兔先生 7 连 / 7-day goal streak
    CHECK(!ajie_achievement_unlocked(49));
    CHECK(!ajie_achievement_unlocked(5));   // 还没有会话 / no sessions yet
    CHECK(unlocked == 1 + 3 + 3 + 2 + 2);

    // 2. 目标换档影响连续。/ Changing the goal changes the streak.
    CHECK(ajie_stats_set_goal_min(45));
    ajie_stats_get(&st);
    CHECK(!st.goal_met && st.goal_streak == 0 && st.best_goal_streak == 7);
    CHECK(!ajie_stats_set_goal_min(20));
    ajie_stats_cycle_goal();
    CHECK(ajie_stats_goal_min() == 60);
    ajie_stats_cycle_goal();
    CHECK(ajie_stats_goal_min() == 15);
    ajie_stats_get(&st);
    printf("goal 15: streak=%d best=%d\n", st.goal_streak, st.best_goal_streak);
    CHECK(st.goal_streak == 3);  // D-3 只有 5 分钟 / D-3 has only 5 minutes
    ajie_stats_set_goal_min(30);

    // 3. 会话：200 秒算一次，50 秒不算；时间都记。/ Sessions: 200 s counts, 50 s does not; both add time.
    set_day(D + 1);
    session("/sdcard/books/a.epub", "活着", 9, 20, 10, 14);
    session("/sdcard/books/b.epub", "围城", 2, 10, 0, 1);
    ajie_stats_get(&st);
    printf("sessions=%u started=%d today=%d max=%d\n", (unsigned)st.sessions, st.books_started, st.today_min, st.max_session_min);
    CHECK(st.sessions == 1);
    CHECK(st.books_started == 5);
    CHECK(st.today_min == 4);  // 30+8*20+20 秒 + 30+10+10 秒 = 260 秒 / 260 s
    CHECK(ajie_stats_book_count() == 2);
    const aj_book_stat_t* a = ajie_stats_book_find(ajie_stats_path_hash("/sdcard/books/a.epub"));
    CHECK(a && a->sessions == 1 && a->total_sec == 210 && a->last_pct == 14 && a->start_pct == 10 && a->first_day == D + 1);
    CHECK(a && strcmp(a->title, "活着") == 0);
    CHECK(ajie_stats_book_at(0)->hash == ajie_stats_path_hash("/sdcard/books/b.epub"));
    // 第一次有效阅读解锁并进弹窗队列。/ The first counted session unlocks and queues a popup.
    CHECK(ajie_achievement_unlocked(5));
    CHECK(ajie_achievement_popup_pending());
    CHECK(ajie_achievement_popup_take());
    int items[4];
    int n = ajie_achievement_popup_items(items, 4);
    printf("popup items %d first=%s\n", n, n ? ajie_achievement_title(items[0]) : "-");
    CHECK(n == 2 && items[0] == 1 && items[1] == 5);  // 初探书海 + 很久很久以前
    CHECK(ajie_achievement_popup_showing() && !ajie_achievement_popup_pending());
    ajie_achievement_popup_dismiss();
    CHECK(!ajie_achievement_popup_showing());
    // 日志：两条会话都在今天。/ Log: both sessions are today.
    count_cb_n = 0; count_cb_sec = 0;
    CHECK(ajie_stats_sessions_scan(D + 1, D + 1, count_cb, NULL) == 2);
    CHECK(count_cb_n == 2 && count_cb_sec == 260);
    // 剩余时间：4% 用了 210 秒 → 数据不够（少于 5 分钟）。/ ETA: 210 s is below the 5-minute minimum.
    CHECK(ajie_stats_book_eta_min(a) == -1);

    // 4. 一天读够 30 分钟：达标天 +1、目标连续接上。/ 30 minutes in a day: one more goal day and the streak continues.
    set_day(D + 2);
    session("/sdcard/books/a.epub", "活着", 100, 20, 14, 40);
    ajie_stats_get(&st);
    printf("day+2: today=%d goal_met=%d goal_days=%d goal_streak=%d sessions=%u max=%d\n",
           st.today_min, st.goal_met, st.goal_days, st.goal_streak, (unsigned)st.sessions, st.max_session_min);
    CHECK(st.today_min >= 30 && st.goal_met);
    CHECK(st.goal_days == 11);
    CHECK(st.goal_streak == 1);  // D+1 只读 4 分钟 / D+1 had 4 minutes
    CHECK(st.max_session_min == 33);
    a = ajie_stats_book_find(ajie_stats_path_hash("/sdcard/books/a.epub"));
    CHECK(a && a->sessions == 2 && a->last_day == D + 2);
    int eta = ajie_stats_book_eta_min(a);
    printf("eta %d min (pct %d start %d total %us)\n", eta, a->last_pct, a->start_pct, (unsigned)a->total_sec);
    CHECK(eta > 0 && eta == (int)(((uint64_t)60 * a->total_sec / 30 + 59) / 60));
    CHECK(ajie_achievement_unlocked(52) && ajie_achievement_unlocked(53));  // 15/30 分钟单次 / 15 and 30 min sessions
    CHECK(!ajie_achievement_unlocked(54));
    CHECK(ajie_achievement_popup_take());
    n = ajie_achievement_popup_items(items, 4);
    CHECK(n == 2);

    // 5. 读完一本：书标记读完、读完数 +1。/ Finishing a book marks it and counts it.
    session("/sdcard/books/b.epub", "围城", 10, 20, 90, 100);
    ajie_stats_get(&st);
    const aj_book_stat_t* b = ajie_stats_book_find(ajie_stats_path_hash("/sdcard/books/b.epub"));
    CHECK(b && b->finished && st.finished == 4 && ajie_stats_book_eta_min(b) == 0);

#ifndef AJ_TEST_NO_CARD
    // 6. 卡上文件：books.bin 有 2 条，日志 4 条。/ Card files: books.bin has 2 records, the log has 4.
    {
        FILE* f = fopen(ST_BOOKS_FILE, "rb");
        CHECK(f != NULL);
        if (f) {
            books_hdr_t hd;
            CHECK(fread(&hd, sizeof(hd), 1, f) == 1 && hd.magic == ST_BOOKS_MAGIC && hd.count == 2);
            fclose(f);
        }
        count_cb_n = 0;
        ajie_stats_sessions_scan(D, D + 5, count_cb, NULL);
        printf("log sessions %d\n", count_cb_n);
        CHECK(count_cb_n == 4);
    }
    // 7. 断电重启：书记录从卡上读回。/ Reboot: book records come back from the card.
    s_bk_n = 0; s_bk_synced = false; s_ring_n = 0; s_ring_head = 0;
    ajie_stats_init();
    ajie_stats_books_load();
    CHECK(ajie_stats_book_count() == 2);
    ajie_stats_get(&st);
    CHECK(st.sessions == 3 && st.goal_days == 11);
    count_cb_n = 0;
    ajie_stats_sessions_scan(D, D + 5, count_cb, NULL);
    CHECK(count_cb_n == 4);
#else
    // 6. 没卡：记录留在内存，日志从内存环里查。/ No card: records stay in RAM and the log comes from the RAM ring.
    CHECK(ajie_stats_book_count() == 2);
    count_cb_n = 0;
    ajie_stats_sessions_scan(D, D + 5, count_cb, NULL);
    printf("no card: log sessions %d\n", count_cb_n);
    CHECK(count_cb_n == 4);
#endif

    // 8. 未对时：时长先攒着，对时后记到当天。/ Undated: time is held, then added to the day the clock is set.
    g_dated = false;
    session("/sdcard/books/c.epub", "红楼梦", 10, 30, 0, 2);
    g_dated = true;
    set_day(D + 3);
    ajie_stats_on_page(g_ms, "/sdcard/books/c.epub", 2);
    ajie_stats_get(&st);
    printf("undated then dated: today=%d\n", st.today_min);
    CHECK(st.today_min == 6);  // 330 秒未对时 + 30 秒 / 330 s undated + 30 s

    // 9. 关弹窗：之后解锁不进队列。/ Popups off: later unlocks are not queued.
    ajie_achievements_set_popup_enabled(false);
    for (int k = 0; k < 8; k++) session("/sdcard/books/d.epub", "百年孤独", 8, 20, k, k + 1);
    CHECK(ajie_achievement_unlocked(6));  // 10 次 / ten sessions
    CHECK(!ajie_achievement_popup_pending());
    ajie_achievements_set_popup_enabled(true);

    // 10. 清空统计：目标保留、成就不撤回、文件删掉。/ Reset: goal kept, achievements kept, files removed.
    ajie_stats_set_goal_min(45);
    int before = ajie_achievements_unlocked_count();
    ajie_stats_reset();
    ajie_stats_get(&st);
    CHECK(st.goal_min == 45 && st.sessions == 0 && st.total_min == 0 && ajie_stats_book_count() == 0);
    CHECK(ajie_achievements_unlocked_count() == before);
    FILE* f = fopen(ST_BOOKS_FILE, "rb");
    CHECK(f == NULL);
    if (f) fclose(f);
    count_cb_n = 0;
    ajie_stats_sessions_scan(0, D + 10, count_cb, NULL);
    CHECK(count_cb_n == 0);

#ifndef AJ_TEST_NO_CARD
    // 12. 没卡时读的书，插卡后并回卡上记录。/ Books read without the card merge into the card records once it is back.
    session("/sdcard/books/a.epub", "活着", 9, 20, 10, 14);
    s_bk_n = 0; s_bk_synced = false;   // 重启 / reboot
    s_test_no_card = true;
    session("/sdcard/books/a.epub", "活着", 9, 20, 14, 18);
    session("/sdcard/books/e.epub", "飞鸟集", 9, 20, 0, 5);
    CHECK(ajie_stats_book_count() == 2);
    s_test_no_card = false;
    ajie_stats_books_load();
    a = ajie_stats_book_find(ajie_stats_path_hash("/sdcard/books/a.epub"));
    printf("merge: count=%d a.total=%u a.sessions=%u a.pct=%u\n", ajie_stats_book_count(),
           a ? (unsigned)a->total_sec : 0, a ? (unsigned)a->sessions : 0, a ? (unsigned)a->last_pct : 0);
    CHECK(ajie_stats_book_count() == 2 && a && a->total_sec == 420 && a->sessions == 2 && a->last_pct == 18);
    CHECK(ajie_stats_book_at(0)->hash == ajie_stats_path_hash("/sdcard/books/e.epub"));
    f = fopen(ST_BOOKS_FILE, "rb");
    CHECK(f != NULL);
    if (f) {
        books_hdr_t hd;
        CHECK(fread(&hd, sizeof(hd), 1, f) == 1 && hd.count == 2);
        fclose(f);
    }
    // 拔卡期间的会话插卡后补写进日志。/ Sessions logged while the card was out are appended once it is back.
    session("/sdcard/books/e.epub", "飞鸟集", 9, 20, 5, 9);
    count_cb_n = 0;
    s_ring_n = 0; s_ring_head = 0;  // 只看卡上 / card only
    ajie_stats_sessions_scan(0, D + 10, count_cb, NULL);
    printf("merge: log on card %d\n", count_cb_n);
    CHECK(count_cb_n == 4);
#endif


    // 12. 年度报告、年度目标、逐书 30 天曲线。/ Year report, year goal and the per-book 30-day curve.
    CHECK(ajie_stats_year_goal() == 12);
    CHECK(ajie_stats_set_year_goal(24) && ajie_stats_year_goal() == 24);
    CHECK(!ajie_stats_set_year_goal(0) && !ajie_stats_set_year_goal(100) && ajie_stats_year_goal() == 24);
    ajie_stats_cycle_year_goal();
    CHECK(ajie_stats_year_goal() == 36);
    ajie_stats_cycle_year_goal();
    ajie_stats_cycle_year_goal();
    CHECK(ajie_stats_year_goal() == 6);  // 52 → 6 回绕 / wraps
    ajie_stats_set_year_goal(12);
    ajie_stats_reset();
    CHECK(ajie_stats_year_goal() == 12);  // 重置保留年度目标 / reset keeps the year goal
    ajie_stats_books_load();
    const char* pa = "/sdcard/books/a.epub";
    const char* pb = "/sdcard/books/b.epub";
    const char* pc = "/sdcard/books/c.epub";
    snprintf(g_lib[0].path, sizeof(g_lib[0].path), "%s", pa); snprintf(g_lib[0].author, sizeof(g_lib[0].author), "甲"); g_lib[0].cat = 0;
    snprintf(g_lib[1].path, sizeof(g_lib[1].path), "%s", pb); snprintf(g_lib[1].author, sizeof(g_lib[1].author), "乙"); g_lib[1].cat = 0;
    snprintf(g_lib[2].path, sizeof(g_lib[2].path), "%s", pc); snprintf(g_lib[2].author, sizeof(g_lib[2].author), "乙"); g_lib[2].cat = 1;
    g_nlib = 3;
    set_day(days_from_civil(2026, 3, 5));
    session(pa, "甲书", 30, 100, 0, 100);   // 50 分钟，读完 / 50 min, finished
    set_day(days_from_civil(2026, 3, 6));
    session(pb, "乙书", 20, 90, 0, 40);    // 30 分钟 / 30 min
    set_day(days_from_civil(2026, 11, 20));
    session(pc, "丙书", 20, 90, 0, 100);   // 30 分钟，读完 / 30 min, finished
    set_day(days_from_civil(2026, 11, 28));
    session(pb, "乙书", 12, 60, 40, 55);   // 12 分钟 / 12 min
    aj_year_t yr;
    ajie_year_compute(&yr);
    printf("year: %d finished=%d total=%d days=%d streak=%d mar=%d nov=%d longest=%d/%s author=%s(%d) cat=%s(%d)\n", yr.year, yr.finished,
           yr.total_min, yr.read_days, yr.best_streak, yr.month_min[2], yr.month_min[10], yr.longest_min, yr.longest_title,
           yr.fav_author, yr.fav_author_min, yr.fav_cat, yr.fav_cat_min);
    CHECK(yr.dated && yr.year == 2026 && yr.goal == 12);
    CHECK(yr.finished == 2);
    CHECK(yr.read_days == 4 && yr.best_streak == 2);
    CHECK(yr.total_min >= 120 && yr.total_min <= 125);
    CHECK(yr.month_min[2] >= 78 && yr.month_min[2] <= 82 && yr.month_min[10] >= 40 && yr.month_min[10] <= 43);
    CHECK(yr.month_min[0] == 0 && yr.month_min[11] == 0);
    CHECK(yr.longest_min >= 49 && yr.longest_min <= 51 && !strcmp(yr.longest_title, "甲书") && yr.longest_day == days_from_civil(2026, 3, 5));
    CHECK(!strcmp(yr.fav_author, "乙") && yr.fav_author_min >= 70);  // 乙 30+30+12 > 甲 50
    CHECK(!strcmp(yr.fav_cat, "小说"));                              // 小说 50+30+12 > 历史 30
    // 逐书 30 天曲线：乙书今天 12 分钟，11 月 20 日之前的不在窗口外。/ Per-book curve: 乙's 12 minutes today.
    uint16_t cv[30];
    const int tot = ajie_stats_book_days(ajie_stats_path_hash(pb), 30, cv);
    printf("curve: total=%d today=%d d-8=%d\n", tot, cv[29], cv[21]);
    CHECK(tot >= 11 && tot <= 13 && cv[29] >= 11 && cv[29] <= 13 && cv[0] == 0);
    CHECK(ajie_stats_book_days(ajie_stats_path_hash(pa), 30, cv) == 0);  // 甲书不在这 30 天里 / not in the window
    CHECK(ajie_stats_book_days(1, 65, cv) == -1);
    // 未对时：报告不生成，曲线返回 -1。/ Undated: no report, curve -1.
    g_dated = false;
    ajie_year_compute(&yr);
    CHECK(!yr.dated && yr.finished == 0 && ajie_stats_book_days(ajie_stats_path_hash(pb), 30, cv) == -1);
    g_dated = true;
    set_day(days_from_civil(2026, 11, 28));

    // 11. 日期换算。/ Date conversion.
    int y, m, d, wd;
    ajie_stats_civil(days_from_civil(2024, 2, 29), &y, &m, &d, &wd);
    CHECK(y == 2024 && m == 2 && d == 29 && wd == 4);
    ajie_stats_civil(0, &y, &m, &d, &wd);
    CHECK(y == 1970 && m == 1 && d == 1 && wd == 4);

    if (g_fail) { fprintf(stderr, "%d failures\n", g_fail); return 1; }
    printf("ajie stats host test: all passed\n");
    return 0;
}
