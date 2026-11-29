/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 年度阅读报告的数据，见 ajie_year.h。
 * AJie year-in-reading data; see ajie_year.h.
 */
#include "ajie_year.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_stats.h"
#ifdef AJ_YEAR_HOST_TEST
#include "ajie_year_stubs.h"  // 主机测试：简化的书库与分类 / Host test: a minimal library and shelves
#define YEAR_ALLOC(n, sz) calloc((n), (sz))
#else
#include "ajie_shelves.h"
#include "esp_heap_caps.h"
#define YEAR_ALLOC(n, sz) heap_caps_calloc((n), (sz), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#endif

typedef struct {
    uint32_t hash;
    uint32_t sec;
} hb_t;

typedef struct {
    hb_t* v;
    int n, cap;
    uint32_t best_sec, best_hash;
    int32_t best_day;
} scan_t;

static void on_session(const aj_session_t* s, void* user) {
    scan_t* sc = user;
    if (s->sec > sc->best_sec) { sc->best_sec = s->sec; sc->best_hash = s->hash; sc->best_day = s->day; }
    for (int i = 0; i < sc->n; i++) {
        if (sc->v[i].hash == s->hash) { sc->v[i].sec += s->sec; return; }
    }
    if (sc->n < sc->cap) { sc->v[sc->n].hash = s->hash; sc->v[sc->n].sec = s->sec; sc->n++; }
}

void ajie_year_compute(aj_year_t* o) {
    memset(o, 0, sizeof(*o));
    o->longest_day = -1;
    o->goal = ajie_stats_year_goal();
    const int32_t today = ajie_stats_today();
    if (today < 0) return;
    o->dated = true;
    int year, mon;
    ajie_stats_civil(today, &year, &mon, NULL, NULL);
    o->year = year;
    const int32_t d0 = ajie_stats_day_from_civil(year, 1, 1);
    int run = 0;
    for (int32_t d = d0; d <= today; d++) {
        const int m = ajie_stats_minutes_on(d);
        int mo;
        ajie_stats_civil(d, NULL, &mo, NULL, NULL);
        if (m > 0) {
            o->total_min += m;
            if (mo >= 1 && mo <= 12) o->month_min[mo - 1] += m;
            o->read_days++;
            if (++run > o->best_streak) o->best_streak = run;
        } else run = 0;
    }
    const int f = ajie_stats_year_finished(year);
    o->finished = f > 0 ? f : 0;

    // 会话日志：最长一次、各书时长（再汇总到作者/分类）。/ Session log: the longest session and time per book (then per author/category).
    scan_t sc = { .cap = AJ_STATS_BOOKS_MAX, .best_day = -1 };
    sc.v = YEAR_ALLOC((size_t)sc.cap, sizeof(hb_t));
    if (!sc.v) return;
    ajie_stats_sessions_scan(d0, today, on_session, &sc);
    if (sc.best_sec >= 60) {
        o->longest_min = (int)(sc.best_sec / 60);
        o->longest_day = sc.best_day;
        const aj_book_stat_t* b = ajie_stats_book_find(sc.best_hash);
        if (b) snprintf(o->longest_title, sizeof(o->longest_title), "%s", b->title);
    }
    // 书 → 作者 / 分类：用书库里的路径哈希对上。/ Map books to author/category via the library path hashes.
    typedef struct { char name[64]; uint32_t sec; } acc_t;
    acc_t* au = YEAR_ALLOC(64, sizeof(acc_t));
    acc_t* ca = YEAR_ALLOC(32, sizeof(acc_t));
    int nau = 0, nca = 0;
    const int nb = ajie_library_count();
    for (int i = 0; au && ca && i < sc.n; i++) {
        for (int k = 0; k < nb; k++) {
            const aj_book_t* b = ajie_library_at(k);
            if (!b || ajie_stats_path_hash(b->path) != sc.v[i].hash) continue;
            if (b->author[0]) {
                int j = 0;
                while (j < nau && strcmp(au[j].name, b->author)) j++;
                if (j == nau && nau < 64) { snprintf(au[nau].name, sizeof(au[nau].name), "%s", b->author); nau++; }
                if (j < nau) au[j].sec += sc.v[i].sec;
            }
            const int c = ajie_shelves_of(b);
            if (c >= 0) {
                char nm[40];
                if (ajie_shelves_name(c, nm, sizeof(nm))) {
                    int j = 0;
                    while (j < nca && strcmp(ca[j].name, nm)) j++;
                    if (j == nca && nca < 32) { snprintf(ca[nca].name, sizeof(ca[nca].name), "%s", nm); nca++; }
                    if (j < nca) ca[j].sec += sc.v[i].sec;
                }
            }
            break;
        }
    }
    uint32_t best = 0;
    for (int j = 0; j < nau; j++) if (au[j].sec > best) { best = au[j].sec; snprintf(o->fav_author, sizeof(o->fav_author), "%s", au[j].name); o->fav_author_min = (int)(au[j].sec / 60); }
    best = 0;
    for (int j = 0; j < nca; j++) if (ca[j].sec > best) { best = ca[j].sec; snprintf(o->fav_cat, sizeof(o->fav_cat), "%s", ca[j].name); o->fav_cat_min = (int)(ca[j].sec / 60); }
    free(au);
    free(ca);
    free(sc.v);
}
