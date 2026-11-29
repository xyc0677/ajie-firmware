/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读统计。见 ajie_stats.h。/ AJie reading statistics. See ajie_stats.h.
 * 目标连续、会话门槛与剩余时间估算移植自 CrossMux ReadingStatsStore（MIT）。
 * Goal streaks, the session threshold and the time-left estimate are ported from CrossMux ReadingStatsStore (MIT).
 */
#include "ajie_stats.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ajie_achievements.h"
#include "ajie_ui.h"
#include "ajie_userdata.h"  // AJie：按用户分命名空间与目录 / AJie: per-user namespace and folder
#include "esp_heap_caps.h"
#include "nvs.h"

#define NS "ajstat"
#define FINISHED_MAX 64
#define GAP_MAX_MS (3 * 60 * 1000)
#define GAP_LONG_SEC 30
#define FLUSH_MS (60 * 1000)

#ifndef AJ_STATS_DIR
#define AJ_STATS_DIR "/sdcard/.ajie/stats"
#endif
// AJie 多用户：统计目录跟着用户走（默认用户仍是 AJ_STATS_DIR）。/ AJie users: the folder follows the user (default: AJ_STATS_DIR).
static const char* st_dir(void) {
#if defined(ESP_PLATFORM) && !defined(AJ_STATS_TEST_HOOKS)
    static char d[64];
    snprintf(d, sizeof(d), "%s/stats", ajie_user_dir());
    return d;
#else
    return AJ_STATS_DIR;
#endif
}
static const char* st_file(int k) {
    static char b[4][160];
    static const char* const name[4] = { "books.bin", "books.tmp", "days.log", "days.tmp" };
    snprintf(b[k], sizeof(b[k]), "%s/%s", st_dir(), name[k]);
    return b[k];
}
#define ST_BOOKS_FILE st_file(0)
#define ST_BOOKS_TMP st_file(1)
#define ST_LOG_FILE st_file(2)
#define ST_LOG_TMP st_file(3)
#define ST_BOOKS_MAGIC 0x4B42534Au  // "JSBK"
#define ST_EXT_VERSION 1
#define ST_RING 256
#define ST_LOG_COMPACT_BYTES (96 * 1024)
#define ST_SYNCED 0x80000000u       // 只在内存里：已写到卡上 / RAM only: already on the card
#define ST_CHUNK 256                // 读日志一次的条数 / Log entries per read

// 第一版布局，不要改字段。/ Version-1 layout; do not change fields.
typedef struct {
    uint32_t version;
    int32_t last_day;              ///< 最近记录那天（自 1970-01-01 的天数）/ Last recorded day (days since 1970-01-01)
    uint16_t min[AJ_STATS_DAYS];   ///< 按 day % N 存 / Indexed by day % N
    uint32_t total_sec;
    uint32_t pages;
    uint32_t pending_sec;          ///< 未对时攒下的秒数 / Seconds held while undated
    uint16_t best_streak;
    uint16_t finished_n;
    uint32_t finished[FINISHED_MAX];  ///< 读完的书（路径哈希）/ Finished books (path hashes)
    uint16_t sec_carry;            ///< 不足一分钟的余数 / Sub-minute remainder
} blob_t;

// 第二版计数（键 "x"）。/ Version-2 counters (key "x").
typedef struct {
    uint32_t version;
    uint32_t sessions;
    uint32_t max_session_sec;
    uint32_t books_started;
    int32_t goal_last_day;         ///< 最近一次计入达标的那天 / Last day counted as goal-met
    uint16_t goal_days;
    uint16_t best_goal_streak;
    uint8_t goal_min;
    uint8_t year_goal;             ///< 年度读书目标（本数），0 = 默认 12 / Year goal in books, 0 = default 12
    uint8_t pad[2];
} ext_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t rec_size;
    uint32_t count;
} books_hdr_t;

_Static_assert(sizeof(aj_book_stat_t) == 108, "books.bin record layout");
_Static_assert(sizeof(aj_session_t) == 16, "days.log record layout");

static blob_t s_b;
static ext_t s_x;
static bool s_stat_loaded, s_stat_dirty;
static int64_t s_last_page_ms = -1, s_last_flush_ms;

// 当前会话。/ Current session.
static struct {
    bool active;
    uint32_t hash;
    uint32_t sec;
    int start_pct, pct;
    char title[AJ_STATS_TITLE_MAX];
} s_ses;

// 逐书记录与最近会话都放 PSRAM。/ Book records and recent sessions live in PSRAM.
static aj_book_stat_t* s_bk;
static int s_bk_n;
static bool s_bk_synced;          ///< 内存里已含卡上文件内容 / RAM already holds the card file
static aj_session_t* s_ring;
static int s_ring_head, s_ring_n;
static uint32_t s_focus_book;
static int32_t s_focus_day = -1;

static int32_t days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static int32_t today(void) {
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) return -1;
    return days_from_civil(y, mo, d);
}

// 推进到 day：中间没读的日子清零。/ Advance to `day`, zeroing the days in between.
static void roll_to(int32_t day) {
    if (day <= s_b.last_day) return;
    int32_t gap = day - s_b.last_day;
    if (s_b.last_day < 0 || gap >= AJ_STATS_DAYS) memset(s_b.min, 0, sizeof(s_b.min));
    else for (int32_t k = 1; k <= gap; k++) s_b.min[(s_b.last_day + k) % AJ_STATS_DAYS] = 0;
    s_b.last_day = day;
}

// 环里 day 那天的分钟；超出 [last_day-370, last_day] 返回 0。/ Minutes of `day` in the ring; 0 outside the window.
static int ring_min(int32_t day) {
    if (day < 0 || s_b.last_day < 0 || day > s_b.last_day || day <= s_b.last_day - AJ_STATS_DAYS) return 0;
    return s_b.min[day % AJ_STATS_DAYS];
}

static int goal_min(void) {
    int g = s_x.goal_min;
    return g == 15 || g == 30 || g == 45 || g == 60 ? g : 30;
}

// 以 ref 结尾的最长达标连续与全窗口最长。/ Goal run ending at ref and the longest run in the window.
static void goal_runs(int32_t ref, int* ending, int* best) {
    const int g = goal_min();
    int run = 0, b = 0;
    for (int32_t d = ref - AJ_STATS_DAYS + 1; d <= ref; d++) {
        if (ring_min(d) >= g) { if (++run > b) b = run; }
        else run = 0;
    }
    if (ending) *ending = run;
    if (best) *best = b;
}

static void ext_defaults(void) {
    memset(&s_x, 0, sizeof(s_x));
    s_x.version = ST_EXT_VERSION;
    s_x.goal_last_day = -1;
    s_x.goal_min = 30;
}

// 第一版数据没有 "x"：从环里补出达标天数、最长目标连续，开始的书至少等于读完的书。
// Version-1 data has no "x": derive goal days and the best goal streak from the ring; started books are at least the finished ones.
static void migrate_ext(void) {
    uint8_t keep_goal = s_x.goal_min, keep_year = s_x.year_goal;
    ext_defaults();
    if (keep_goal) s_x.goal_min = keep_goal;
    s_x.year_goal = keep_year;
    s_x.books_started = s_b.finished_n;
    if (s_b.last_day >= 0) {
        const int g = goal_min();
        for (int32_t d = s_b.last_day - AJ_STATS_DAYS + 1; d <= s_b.last_day; d++)
            if (ring_min(d) >= g) { s_x.goal_days++; s_x.goal_last_day = d; }
        int best = 0;
        goal_runs(s_b.last_day, NULL, &best);
        s_x.best_goal_streak = (uint16_t)best;
    }
}

static bool alloc_buffers(void) {
    if (!s_bk) s_bk = heap_caps_calloc(AJ_STATS_BOOKS_MAX, sizeof(aj_book_stat_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_ring) s_ring = heap_caps_calloc(ST_RING, sizeof(aj_session_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_bk && s_ring;
}

void ajie_stats_init(void) {
    memset(&s_b, 0, sizeof(s_b));
    s_b.version = 1;
    s_b.last_day = -1;
    ext_defaults();
    bool have_x = false;
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_b);
        blob_t tmp;
        if (nvs_get_blob(h, "b", &tmp, &n) == ESP_OK && n == sizeof(tmp) && tmp.version == 1) s_b = tmp;
        ext_t x;
        n = sizeof(x);
        if (nvs_get_blob(h, "x", &x, &n) == ESP_OK && n == sizeof(x) && x.version == ST_EXT_VERSION) {
            s_x = x;
            have_x = true;
        }
        nvs_close(h);
    }
    if (!have_x) {
        migrate_ext();
        s_stat_dirty = true;
    }
    s_stat_loaded = true;
    alloc_buffers();
    ajie_achievements_init();
}

void ajie_stats_flush(void) {
    if (!s_stat_loaded || !s_stat_dirty) return;
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "b", &s_b, sizeof(s_b)) == ESP_OK && nvs_set_blob(h, "x", &s_x, sizeof(s_x)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
    s_stat_dirty = false;
}

static uint32_t hash(const char* s) {
    uint32_t h = 2166136261u;
    for (; s && *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

uint32_t ajie_stats_path_hash(const char* path) { return hash(path); }

static bool is_finished(uint32_t k) {
    for (int i = 0; i < s_b.finished_n && i < FINISHED_MAX; i++) if (s_b.finished[i] == k) return true;
    return false;
}

static void mark_finished(uint32_t k) {
    if (is_finished(k)) return;
    s_b.finished[s_b.finished_n % FINISHED_MAX] = k;
    s_b.finished_n++;
}

// 今天跨过目标时记一次达标天并查成就。/ Count a goal day when today crosses the goal, then check achievements.
static void goal_check(int32_t day) {
    if (day < 0 || s_x.goal_last_day == day || ring_min(day) < goal_min()) return;
    s_x.goal_days++;
    s_x.goal_last_day = day;
    int ending = 0;
    goal_runs(day, &ending, NULL);
    if (ending > s_x.best_goal_streak) s_x.best_goal_streak = (uint16_t)ending;
    s_stat_dirty = true;
    ajie_achievements_check();
}

static void add_seconds(uint32_t sec) {
    s_b.total_sec += sec;
    int32_t day = today();
    if (day < 0) { s_b.pending_sec += sec; return; }
    roll_to(day);
    sec += s_b.pending_sec + s_b.sec_carry;
    s_b.pending_sec = 0;
    uint32_t add = sec / 60;
    s_b.sec_carry = (uint16_t)(sec % 60);
    uint32_t v = s_b.min[day % AJ_STATS_DAYS] + add;
    s_b.min[day % AJ_STATS_DAYS] = (uint16_t)(v > 1440 ? 1440 : v);
    goal_check(day);
}

void ajie_stats_on_page(int64_t now_ms, const char* path, int pct) {
    if (!s_stat_loaded) return;
    uint32_t sec = GAP_LONG_SEC;
    if (s_last_page_ms >= 0 && now_ms > s_last_page_ms && now_ms - s_last_page_ms <= GAP_MAX_MS) {
        sec = (uint32_t)((now_ms - s_last_page_ms) / 1000);
    }
    s_last_page_ms = now_ms;
    add_seconds(sec);
    s_b.pages++;
    if (s_ses.active) {
        s_ses.sec += sec;
        if (pct >= 0) s_ses.pct = pct;
    }
    if (pct >= 100 && path) mark_finished(hash(path));
    s_stat_dirty = true;
    if (now_ms - s_last_flush_ms >= FLUSH_MS) {
        s_last_flush_ms = now_ms;
        ajie_stats_flush();
    }
}

int32_t ajie_stats_today(void) { return today(); }

int ajie_stats_day(int days_ago) {
    int32_t day = today();
    if (day < 0) return -1;
    roll_to(day);
    if (days_ago < 0 || days_ago >= AJ_STATS_DAYS) return 0;
    int32_t d = day - days_ago;
    if (d < 0) return 0;
    return s_b.min[d % AJ_STATS_DAYS];
}

int ajie_stats_minutes_on(int32_t day) {
    int32_t t = today();
    if (t < 0 || day > t || day <= t - AJ_STATS_DAYS) return -1;
    roll_to(t);
    return ring_min(day);
}

bool ajie_stats_goal_met_on(int32_t day) { return ajie_stats_minutes_on(day) >= goal_min(); }

int32_t ajie_stats_day_from_civil(int year, int mon, int mday) { return days_from_civil(year, mon, mday); }

void ajie_stats_civil(int32_t z, int* year, int* mon, int* mday, int* wday) {
    if (wday) *wday = (int)(((z % 7) + 11) % 7);  // 1970-01-01 是周四 / 1970-01-01 was a Thursday
    z += 719468;
    const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int32_t doe = z - era * 146097;
    const int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int32_t mp = (5 * doy + 2) / 153;
    const int d = (int)(doy - (153 * mp + 2) / 5 + 1);
    const int m = (int)(mp < 10 ? mp + 3 : mp - 9);
    if (year) *year = (int)(yoe + era * 400 + (m <= 2));
    if (mon) *mon = m;
    if (mday) *mday = d;
}

int ajie_stats_weekday(void) {
    int y, mo, d, wd, h, mi;
    return aj_local_time(&y, &mo, &d, &wd, &h, &mi) ? wd : -1;
}

void ajie_stats_get(aj_stats_t* o) {
    memset(o, 0, sizeof(*o));
    o->total_min = s_b.total_sec / 60;
    o->pages = s_b.pages;
    o->finished = s_b.finished_n;
    o->goal_min = goal_min();
    o->goal_days = s_x.goal_days;
    o->sessions = s_x.sessions;
    o->max_session_min = (int)(s_x.max_session_sec / 60);
    o->books_started = (int)(s_x.books_started > s_b.finished_n ? s_x.books_started : s_b.finished_n);
    o->best_goal_streak = s_x.best_goal_streak;
    int32_t t = today();
    if (t < 0) return;
    roll_to(t);
    o->dated = true;
    int y, mo, d, wd;
    ajie_stats_civil(t, &y, &mo, &d, &wd);
    o->today_min = ring_min(t);
    int since_monday = (wd + 6) % 7;
    for (int i = 0; i <= since_monday; i++) o->week_min += ring_min(t - i);
    for (int i = 0; i < d; i++) o->month_min += ring_min(t - i);
    // 连续天数：今天没读就从昨天算起。/ Streak: start from yesterday if nothing today.
    int start = o->today_min > 0 ? 0 : 1, run = 0, best = 0;
    for (int i = start; i < AJ_STATS_DAYS && ring_min(t - i) > 0; i++) run++;
    o->streak = run;
    run = 0;
    for (int i = AJ_STATS_DAYS - 1; i >= 0; i--) {
        if (ring_min(t - i) > 0) { run++; o->days_read++; if (run > best) best = run; }
        else run = 0;
    }
    if (best > s_b.best_streak) { s_b.best_streak = (uint16_t)best; s_stat_dirty = true; }
    o->best_streak = s_b.best_streak;
    // 目标连续：今天没达标就从昨天算起。/ Goal streak: start from yesterday if today is not met yet.
    const int g = goal_min();
    o->goal_met = o->today_min >= g;
    int gs = 0;
    for (int i = o->goal_met ? 0 : 1; i < AJ_STATS_DAYS && ring_min(t - i) >= g; i++) gs++;
    o->goal_streak = gs;
    int gbest = 0;
    goal_runs(t, NULL, &gbest);
    if (gbest > s_x.best_goal_streak) { s_x.best_goal_streak = (uint16_t)gbest; s_stat_dirty = true; }
    o->best_goal_streak = s_x.best_goal_streak;
}

/* ---- 每日目标 / Daily goal ---- */

int ajie_stats_goal_min(void) { return goal_min(); }

bool ajie_stats_set_goal_min(int m) {
    if (m != 15 && m != 30 && m != 45 && m != 60) return false;
    if (s_x.goal_min == m) return true;
    s_x.goal_min = (uint8_t)m;
    s_stat_dirty = true;
    int32_t t = today();
    if (t >= 0) { roll_to(t); goal_check(t); }
    ajie_stats_flush();
    return true;
}

void ajie_stats_cycle_goal(void) { ajie_stats_set_goal_min(goal_min() >= 60 ? 15 : goal_min() + 15); }

/* ---- 年度读书目标与逐书曲线 / Year goal and per-book curve ---- */

int ajie_stats_year_goal(void) {
    const int g = s_x.year_goal;
    return g >= 1 && g <= 99 ? g : 12;
}

bool ajie_stats_set_year_goal(int n) {
    if (n < 1 || n > 99) return false;
    if (s_x.year_goal == n) return true;
    s_x.year_goal = (uint8_t)n;
    s_stat_dirty = true;
    ajie_stats_flush();
    return true;
}

// 6 → 12 → 24 → 36 → 52 → 6 循环。/ Cycle 6, 12, 24, 36, 52.
void ajie_stats_cycle_year_goal(void) {
    static const int k[] = { 6, 12, 24, 36, 52 };
    const int cur = ajie_stats_year_goal();
    int next = k[0];
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (k[i] > cur) { next = k[i]; break; }
    ajie_stats_set_year_goal(next);
}

typedef struct { uint32_t hash; int32_t from; int days; uint32_t sec[64]; } curve_t;

static void curve_cb(const aj_session_t* e, void* user) {
    curve_t* c = user;
    if (e->hash != c->hash) return;
    const int i = (int)(e->day - c->from);
    if (i >= 0 && i < c->days) c->sec[i] += e->sec;
}

int ajie_stats_book_days(uint32_t hash, int days, uint16_t* out) {
    if (!out || days < 1 || days > 64) return -1;
    const int32_t t = today();
    if (t < 0) return -1;
    curve_t* c = heap_caps_calloc(1, sizeof(curve_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!c) return -1;
    c->hash = hash;
    c->days = days;
    c->from = t - days + 1;
    ajie_stats_sessions_scan(c->from, t, curve_cb, c);
    int total = 0;
    for (int i = 0; i < days; i++) {
        const uint32_t m = (c->sec[i] + 30) / 60;
        out[i] = (uint16_t)(m > 0xFFFF ? 0xFFFF : m);
        total += (int)out[i];
    }
    free(c);
    return total;
}

int ajie_stats_year_finished(int year) {
    if (today() < 0) return -1;
    ajie_stats_books_load();
    int n = 0;
    for (int i = 0; i < s_bk_n; i++) {
        const aj_book_stat_t* b = &s_bk[i];
        if (!b->finished || b->last_day < 0) continue;
        int y;
        ajie_stats_civil(b->last_day, &y, NULL, NULL, NULL);
        if (y == year) n++;
    }
    return n;
}

/* ---- TF 卡文件 / Card files ---- */

// 建好统计目录；没卡时失败。/ Create the stats directory; fails without a card.
#ifdef AJ_STATS_TEST_HOOKS
static bool s_test_no_card;  // 主机测试模拟拔卡 / Host test: simulate a removed card
#endif

static bool dir_ready(void) {
#ifdef AJ_STATS_TEST_HOOKS
    if (s_test_no_card) return false;
#endif
    char p[160];
    snprintf(p, sizeof(p), "%s", st_dir());
    for (char* c = p + 1; *c; c++) {
        if (*c != '/') continue;
        *c = 0;
        mkdir(p, 0775);
        *c = '/';
    }
    mkdir(p, 0775);
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static void books_save(void) {
    if (!s_bk || !dir_ready()) return;
    // 还没读过卡上的文件就先合并（读完会回来存），免得盖掉卡上的历史。
    // Merge the card file first if it was never read (the load saves back), so its history is not overwritten.
    if (!s_bk_synced) { ajie_stats_books_load(); return; }
    FILE* f = fopen(ST_BOOKS_TMP, "wb");
    if (!f) return;
    books_hdr_t hd = { ST_BOOKS_MAGIC, 1, (uint16_t)sizeof(aj_book_stat_t), (uint32_t)s_bk_n };
    bool ok = fwrite(&hd, sizeof(hd), 1, f) == 1 &&
              (s_bk_n == 0 || fwrite(s_bk, sizeof(aj_book_stat_t), (size_t)s_bk_n, f) == (size_t)s_bk_n);
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(ST_BOOKS_TMP); return; }
    remove(ST_BOOKS_FILE);
    if (rename(ST_BOOKS_TMP, ST_BOOKS_FILE) == 0) s_bk_synced = true;
}

static int book_index(uint32_t k) {
    for (int i = 0; i < s_bk_n; i++) if (s_bk[i].hash == k) return i;
    return -1;
}

// 合并一条记录（卡上读到的 + 没卡时内存里攒的）。/ Merge two records (from the card and from RAM while the card was out).
static void book_merge(aj_book_stat_t* dst, const aj_book_stat_t* add) {
    dst->total_sec += add->total_sec;
    dst->sessions = (uint16_t)(dst->sessions + add->sessions);
    if (add->last_day >= dst->last_day) {
        dst->last_day = add->last_day;
        dst->last_pct = add->last_pct;
        dst->last_session_sec = add->last_session_sec;
    }
    if (dst->first_day < 0 || (add->first_day >= 0 && add->first_day < dst->first_day)) dst->first_day = add->first_day;
    dst->finished |= add->finished;
    if (!dst->title[0]) memcpy(dst->title, add->title, sizeof(dst->title));
}

void ajie_stats_books_load(void) {
    if (s_bk_synced || !alloc_buffers() || !dir_ready()) return;
    FILE* f = fopen(ST_BOOKS_FILE, "rb");
    aj_book_stat_t* disk = NULL;
    int dn = 0;
    if (f) {
        books_hdr_t hd;
        if (fread(&hd, sizeof(hd), 1, f) == 1 && hd.magic == ST_BOOKS_MAGIC && hd.rec_size == sizeof(aj_book_stat_t)) {
            disk = heap_caps_calloc(AJ_STATS_BOOKS_MAX, sizeof(aj_book_stat_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (disk) {
                int want = hd.count > AJ_STATS_BOOKS_MAX ? AJ_STATS_BOOKS_MAX : (int)hd.count;
                dn = (int)fread(disk, sizeof(aj_book_stat_t), (size_t)want, f);
            }
        }
        fclose(f);
    }
    const int ram_n = s_bk_n;
    if (disk) {
        // 内存里的（没卡时攒的）排前面，再接卡上的。/ RAM records (read without the card) first, then the card's.
        for (int i = 0; i < dn && s_bk_n < AJ_STATS_BOOKS_MAX; i++) {
            disk[i].title[AJ_STATS_TITLE_MAX - 1] = 0;
            int k = book_index(disk[i].hash);
            if (k >= 0) {
                aj_book_stat_t mine = s_bk[k];
                s_bk[k] = disk[i];
                book_merge(&s_bk[k], &mine);
            } else {
                s_bk[s_bk_n++] = disk[i];
            }
        }
        free(disk);
    }
    s_bk_synced = true;
    if (ram_n) books_save();
}

int ajie_stats_book_count(void) { return s_bk ? s_bk_n : 0; }

const aj_book_stat_t* ajie_stats_book_at(int i) { return s_bk && i >= 0 && i < s_bk_n ? &s_bk[i] : NULL; }

const aj_book_stat_t* ajie_stats_book_find(uint32_t k) {
    int i = s_bk ? book_index(k) : -1;
    return i >= 0 ? &s_bk[i] : NULL;
}

int ajie_stats_book_eta_min(const aj_book_stat_t* b) {
    if (!b) return -1;
    if (b->finished || b->last_pct >= 100) return 0;
    int span = (int)b->last_pct - (b->start_pct < b->last_pct ? b->start_pct : 0);
    if (b->total_sec < 5 * 60 || span < 1) return -1;
    uint64_t left = (uint64_t)(100 - b->last_pct) * b->total_sec / (uint32_t)span;
    return (int)((left + 59) / 60);
}

/* ---- 会话日志 / Session log ---- */

static void log_compact(int32_t t) {
    FILE* in = fopen(ST_LOG_FILE, "rb");
    if (!in) return;
    FILE* out = fopen(ST_LOG_TMP, "wb");
    aj_session_t* buf = heap_caps_malloc(ST_CHUNK * sizeof(aj_session_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool ok = out && buf;
    size_t n;
    while (ok && (n = fread(buf, sizeof(aj_session_t), ST_CHUNK, in)) > 0) {
        size_t k = 0;
        for (size_t i = 0; i < n; i++) if (buf[i].day > t - AJ_STATS_DAYS) buf[k++] = buf[i];
        if (k && fwrite(buf, sizeof(aj_session_t), k, out) != k) ok = false;
    }
    fclose(in);
    free(buf);
    if (out) ok = fclose(out) == 0 && ok;
    if (!ok) { remove(ST_LOG_TMP); return; }
    remove(ST_LOG_FILE);
    rename(ST_LOG_TMP, ST_LOG_FILE);
}

// 把内存里没落卡的会话追加到卡上。/ Append RAM sessions that are not on the card yet.
static void log_sync(void) {
    if (!s_ring || !s_ring_n || !dir_ready()) return;
    FILE* f = fopen(ST_LOG_FILE, "ab");
    if (!f) return;
    for (int i = 0; i < s_ring_n; i++) {
        aj_session_t* e = &s_ring[(s_ring_head - s_ring_n + i + ST_RING) % ST_RING];
        if (e->flags & ST_SYNCED) continue;
        aj_session_t w = *e;
        w.flags &= ~ST_SYNCED;
        if (fwrite(&w, sizeof(w), 1, f) != 1) break;
        e->flags |= ST_SYNCED;
    }
    long size = ftell(f);
    fclose(f);
    int32_t t = today();
    if (size > ST_LOG_COMPACT_BYTES && t >= 0) log_compact(t);
}

static void log_add(const aj_session_t* e) {
    if (!s_ring) return;
    s_ring[s_ring_head] = *e;
    s_ring[s_ring_head].flags &= ~ST_SYNCED;
    s_ring_head = (s_ring_head + 1) % ST_RING;
    if (s_ring_n < ST_RING) s_ring_n++;
    log_sync();
}

int ajie_stats_sessions_scan(int32_t from, int32_t to, void (*cb)(const aj_session_t*, void*), void* user) {
    int count = 0;
    bool file_ok = false;
    FILE* f = dir_ready() ? fopen(ST_LOG_FILE, "rb") : NULL;
    if (f) {
        aj_session_t* buf = heap_caps_malloc(ST_CHUNK * sizeof(aj_session_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (buf) {
            file_ok = true;
            size_t n;
            while ((n = fread(buf, sizeof(aj_session_t), ST_CHUNK, f)) > 0)
                for (size_t i = 0; i < n; i++)
                    if (buf[i].day >= from && buf[i].day <= to) { cb(&buf[i], user); count++; }
            free(buf);
        }
        fclose(f);
    } else if (dir_ready()) {
        file_ok = true;  // 卡在但还没有日志 / Card present but no log yet
    }
    for (int i = 0; s_ring && i < s_ring_n; i++) {
        const aj_session_t* e = &s_ring[(s_ring_head - s_ring_n + i + ST_RING) % ST_RING];
        if (file_ok && (e->flags & ST_SYNCED)) continue;
        if (e->day < from || e->day > to) continue;
        aj_session_t c = *e;
        c.flags &= ~ST_SYNCED;
        cb(&c, user);
        count++;
    }
    return count;
}

/* ---- 会话 / Sessions ---- */

void ajie_stats_book_open(const char* path, const char* title, int pct) {
    if (!s_stat_loaded || !path) return;
    if (s_ses.active) ajie_stats_book_close(s_last_page_ms >= 0 ? s_last_page_ms : 0, s_ses.pct);
    memset(&s_ses, 0, sizeof(s_ses));
    s_ses.active = true;
    s_ses.hash = hash(path);
    s_ses.start_pct = s_ses.pct = pct;
    const char* t = title && title[0] ? title : path;
    if (t == path) {
        const char* slash = strrchr(path, '/');
        if (slash) t = slash + 1;
    }
    snprintf(s_ses.title, sizeof(s_ses.title), "%s", t);
    ajie_stats_books_load();
}

void ajie_stats_book_close(int64_t now_ms, int pct) {
    if (!s_stat_loaded || !s_ses.active) return;
    // 最后一页也算进去（不超过 3 分钟）。/ Count the last page too (up to 3 minutes).
    if (s_last_page_ms >= 0 && now_ms > s_last_page_ms && now_ms - s_last_page_ms <= GAP_MAX_MS) {
        uint32_t tail = (uint32_t)((now_ms - s_last_page_ms) / 1000);
        add_seconds(tail);
        s_ses.sec += tail;
    }
    // 下次开书第一次翻页按长间隔算，别把书架上的时间算成阅读。/ The next first page turn counts as a long gap; shelf time is not reading.
    s_last_page_ms = -1;
    s_ses.active = false;
    if (pct < 0) pct = s_ses.pct;
    if (pct > 100) pct = 100;
    if (pct >= 100) mark_finished(s_ses.hash);
    const uint32_t sec = s_ses.sec;
    const bool counted = sec >= AJ_STATS_SESSION_MIN_SEC;
    const int32_t day = today();
    alloc_buffers();
    int k = s_bk ? book_index(s_ses.hash) : -1;
    if (s_bk && k < 0 && sec > 0) {
        // 新书：放最前，满了丢最久没读的。/ New book: put it first, dropping the least recent when full.
        if (s_bk_n == AJ_STATS_BOOKS_MAX) s_bk_n--;
        memmove(&s_bk[1], &s_bk[0], sizeof(aj_book_stat_t) * (size_t)s_bk_n);
        s_bk_n++;
        k = 0;
        memset(&s_bk[0], 0, sizeof(s_bk[0]));
        s_bk[0].hash = s_ses.hash;
        s_bk[0].first_day = day;
        s_bk[0].last_day = day;
        s_bk[0].start_pct = (uint8_t)(s_ses.start_pct < 0 ? 0 : s_ses.start_pct > 100 ? 100 : s_ses.start_pct);
        s_x.books_started++;
    }
    if (k >= 0) {
        aj_book_stat_t r = s_bk[k];
        memmove(&s_bk[1], &s_bk[0], sizeof(aj_book_stat_t) * (size_t)k);
        r.total_sec += sec;
        if (counted) {
            r.sessions++;
            r.last_session_sec = sec;
        }
        if (pct >= 0) r.last_pct = (uint8_t)pct;
        if (pct >= 100 || is_finished(r.hash)) r.finished = 1;
        if (day >= 0) {
            if (r.first_day < 0) r.first_day = day;
            r.last_day = day;
        }
        snprintf(r.title, sizeof(r.title), "%s", s_ses.title);
        s_bk[0] = r;
        books_save();
    }
    if (counted) {
        s_x.sessions++;
        if (sec > s_x.max_session_sec) s_x.max_session_sec = sec;
    }
    if (sec > 0 && day >= 0) {
        aj_session_t e = { day, s_ses.hash, sec, counted ? 1u : 0u };
        log_add(&e);
    }
    s_stat_dirty = true;
    ajie_stats_flush();
    ajie_achievements_check();
}

/* ---- 其它 / Misc ---- */

void ajie_stats_set_focus_book(uint32_t k) { s_focus_book = k; }
uint32_t ajie_stats_focus_book(void) { return s_focus_book; }
void ajie_stats_set_focus_day(int32_t d) { s_focus_day = d; }
int32_t ajie_stats_focus_day(void) { return s_focus_day; }

void ajie_stats_reset(void) {
    uint8_t keep_goal = s_x.goal_min, keep_year = s_x.year_goal;
    memset(&s_b, 0, sizeof(s_b));
    s_b.version = 1;
    s_b.last_day = -1;
    ext_defaults();
    s_x.goal_min = keep_goal ? keep_goal : 30;
    s_x.year_goal = keep_year;
    memset(&s_ses, 0, sizeof(s_ses));
    s_last_page_ms = -1;
    s_bk_n = 0;
    s_ring_n = s_ring_head = 0;
    s_bk_synced = false;
    if (dir_ready()) {
        remove(ST_BOOKS_FILE);
        remove(ST_LOG_FILE);
        s_bk_synced = true;
    }
    s_stat_dirty = true;
    ajie_stats_flush();
}

/* ---- AJie 多用户 / AJie users ---- */

void ajie_stats_user_flush(void) {
    ajie_stats_flush();
    if (s_bk_synced) books_save();
    log_sync();
}

void ajie_stats_reload(void) {
    memset(&s_ses, 0, sizeof(s_ses));
    s_last_page_ms = -1;
    s_bk_n = 0;
    s_ring_n = s_ring_head = 0;
    s_bk_synced = false;
    s_stat_dirty = false;
    s_focus_book = 0;
    s_focus_day = -1;
    ajie_stats_init();
}
