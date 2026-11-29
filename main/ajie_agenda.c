/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 日程数据与首页组件。见 ajie_agenda.h。/ AJie agenda data and home widget. See ajie_agenda.h.
 */
#include "ajie_agenda.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ajie_info_ui.h"
#include "ajie_ui.h"
#include "esp_heap_caps.h"

#define CACHE AJ_INFO_DIR "/agenda.bin"
#define MAGIC 0x47414A41u  // "AJAG"
#define DAY 86400LL

typedef struct { uint32_t magic, version, n, updated, overflow; } head_t;

static aj_ics_event_t* s_ev;
static int s_n;
static uint32_t s_updated;
static bool s_overflow, s_loaded;
// 工作任务交来的新结果 / Results handed over by the worker
static aj_ics_event_t* volatile s_pend_ev;
static volatile int s_pend_n;
static volatile uint32_t s_pend_updated;
static volatile bool s_pend_overflow, s_pend;

void ajie_info_mkdir(void) { mkdir(AJ_INFO_DIR, 0775); }

static void load(void) {
    s_loaded = true;
    FILE* f = fopen(CACHE, "rb");
    if (!f) return;
    head_t h;
    if (fread(&h, sizeof(h), 1, f) == 1 && h.magic == MAGIC && h.version == 1 && h.n <= AJ_AGENDA_CAP &&
        h.version == 1) {
        aj_ics_event_t* ev = heap_caps_malloc(sizeof(*ev) * (h.n ? h.n : 1), MALLOC_CAP_SPIRAM);
        if (ev && fread(ev, sizeof(*ev), h.n, f) == h.n) {
            for (uint32_t i = 0; i < h.n; i++) {
                ev[i].summary[sizeof(ev[i].summary) - 1] = 0;
                ev[i].location[sizeof(ev[i].location) - 1] = 0;
            }
            free(s_ev);
            s_ev = ev;
            s_n = (int)h.n;
            s_updated = h.updated;
            s_overflow = h.overflow != 0;
        } else free(ev);
    }
    fclose(f);
}

static void take_pending(void) {
    if (!s_pend) return;
    free(s_ev);
    s_ev = s_pend_ev;
    s_n = s_pend_n;
    s_updated = s_pend_updated;
    s_overflow = s_pend_overflow;
    s_pend_ev = NULL;
    s_pend = false;
    s_loaded = true;
}

const aj_ics_event_t* ajie_agenda_events(int* n) {
    if (!s_loaded) load();
    take_pending();
    *n = s_n;
    return s_ev;
}

const aj_ics_event_t* ajie_agenda_current(int* n) {
    *n = s_n;
    return s_ev;
}

uint32_t ajie_agenda_updated(void) {
    int n;
    ajie_agenda_events(&n);
    return s_updated;
}

bool ajie_agenda_overflow(void) { return s_overflow; }

void ajie_agenda_replace(aj_ics_event_t* ev, int n, bool overflow, uint32_t updated) {
    ajie_info_mkdir();
    FILE* f = fopen(AJ_INFO_DIR "/agenda.tmp", "wb");
    if (f) {
        const head_t h = { MAGIC, 1, (uint32_t)n, updated, overflow };
        bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && (n == 0 || fwrite(ev, sizeof(*ev), (size_t)n, f) == (size_t)n);
        ok = fclose(f) == 0 && ok;
        if (ok) { remove(CACHE); rename(AJ_INFO_DIR "/agenda.tmp", CACHE); }
        else remove(AJ_INFO_DIR "/agenda.tmp");
    }
    // 上一份还没被取走就丢掉。/ Drop an earlier hand-over that was never taken.
    if (s_pend) { s_pend = false; free(s_pend_ev); }
    s_pend_ev = ev;
    s_pend_n = n;
    s_pend_updated = updated;
    s_pend_overflow = overflow;
    s_pend = true;
}

int ajie_agenda_on_day(int64_t day, int* idx, int max) {
    int n;
    const aj_ics_event_t* ev = ajie_agenda_events(&n);
    int k = 0;
    const int64_t lo = day * DAY, hi = lo + DAY;
    for (int i = 0; i < n; i++) {
        if (ev[i].start < hi && ev[i].end > lo) {
            if (k < max && idx) idx[k] = i;
            k++;
        }
    }
    // 当天：全天和跨天的排前面，其余按开始时间（列表本身已排序）。/ Already sorted overall; good enough per day.
    return k;
}

void ajie_agenda_time_text(const aj_ics_event_t* e, int64_t day, bool range, char* out, size_t cap) {
    const int64_t lo = day * DAY;
    if (e->all_day || (e->start <= lo && e->end >= lo + DAY)) { snprintf(out, cap, "全天"); return; }
    if (e->start < lo) {
        const int64_t t = e->end - lo;
        snprintf(out, cap, "至 %02d:%02d", (int)(t / 3600), (int)(t % 3600 / 60));
        return;
    }
    const int64_t s = e->start - lo;
    if (!range || e->end <= e->start) { snprintf(out, cap, "%02d:%02d", (int)(s / 3600), (int)(s % 3600 / 60)); return; }
    const int64_t t = e->end - lo;
    if (t > DAY) snprintf(out, cap, "%02d:%02d 起", (int)(s / 3600), (int)(s % 3600 / 60));
    else snprintf(out, cap, "%02d:%02d-%02d:%02d", (int)(s / 3600), (int)(s % 3600 / 60), (int)(t / 3600), (int)(t % 3600 / 60));
}

/* ---- 首页组件 / Home widget ---- */

static int draw_rows(uint8_t* fb, EpdRect r, int y, int64_t day, int64_t now, int* left) {
    int idx[24];
    const int total = ajie_agenda_on_day(day, idx, 24);
    int n;
    const aj_ics_event_t* ev = ajie_agenda_events(&n);
    const int row = 46;
    int shown = 0;
    for (int i = 0; i < total && i < 24; i++) {
        const aj_ics_event_t* e = &ev[idx[i]];
        if (now && e->end <= now && !e->all_day) continue;  // 今天已结束的不显示 / Skip events already over today
        if (y + row > r.y + r.height) { (*left)++; continue; }
        char t[24];
        ajie_agenda_time_text(e, day, false, t, sizeof(t));
        aj_text_t(fb, r.x, y, AJ_PX_SMALL, t, true, AJ_T_INK, 15);
        aj_text_fit_t(fb, r.x + 120, y, r.width - 120, AJ_PX_SMALL, e->summary[0] ? e->summary : "（无标题）", false, AJ_T_INK, 15);
        y += row;
        shown++;
    }
    return shown ? y : -y;
}

void aj_w_agenda(uint8_t* fb, EpdRect r) {
    int64_t now;
    aj_text_t(fb, r.x, r.y, AJ_PX_TINY, "日程", true, AJ_T_INK, 15);
    if (!aj_info_now_local(&now)) {
        aj_text_t(fb, r.x, r.y + 50, AJ_PX_SMALL, "联网对时后显示", false, AJ_T_INK, 15);
        return;
    }
    int n;
    ajie_agenda_events(&n);
    if (!s_updated) {
        aj_text_t(fb, r.x, r.y + 50, AJ_PX_SMALL, "在传书网页填日历订阅链接", false, AJ_T_INK, 15);
        return;
    }
    const int64_t today = aj_ics_floordiv(now, DAY);
    int left = 0;
    int y = r.y + 44;
    int got = draw_rows(fb, r, y, today, now, &left);
    if (got < 0) {
        aj_text_t(fb, r.x, -got, AJ_PX_SMALL, "今天没有日程了", false, AJ_T_INK, 15);
        y = -got + 46;
    } else y = got;
    if (y + 46 * 2 <= r.y + r.height) {
        aj_hline(fb, r.x, y + 6, r.width, AJ_INK);
        aj_text_t(fb, r.x, y + 14, AJ_PX_TINY, "明天", true, AJ_T_INK, 15);
        const int g2 = draw_rows(fb, r, y + 50, today + 1, 0, &left);
        if (g2 < 0) aj_text_t(fb, r.x + 120, y + 50, AJ_PX_SMALL, "暂无", false, AJ_T_INK, 15);
    }
    if (left) {
        char t[24];
        snprintf(t, sizeof(t), "还有 %d 项", left);
        aj_text_right_t(fb, r.x + r.width, r.y, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    }
}
