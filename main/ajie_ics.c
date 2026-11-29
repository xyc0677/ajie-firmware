/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 极简 ICS 解析与重复事件展开。见 ajie_ics.h。按 RFC 5545 自己实现，没有抄任何库。
 * AJie minimal ICS parsing and recurrence expansion. See ajie_ics.h. Written from RFC 5545; no library code copied.
 */
#include "ajie_ics.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

#define LOGICAL_MAX 2048
#define PHYS_MAX 1024
#define TZ_MAX 10
#define REC_MAX 512
#define OVR_MAX 256
#define EXD_MAX 12
#define DAY 86400LL

enum { T_DATE = 1, T_UTC = 2, T_VALID = 4 };

// 墙上时间：y/mo/d/h/mi/s + 时区名哈希（0 = 无时区，浮动）。/ Wall time plus a TZID hash (0 = floating).
typedef struct {
    int16_t y;
    int8_t mo, d, h, mi, s;
    uint8_t flags;
    uint32_t tz;
} ictime_t;

typedef struct {
    uint32_t uid;
    ictime_t ds, de, until;
    int32_t dur;          // DURATION 秒 / DURATION seconds
    uint8_t has_de, has_dur, has_until, cancelled;
    uint8_t freq;         // 0 无，1 日，2 周，3 月，4 年 / 0 none, 1 daily, 2 weekly, 3 monthly, 4 yearly
    uint16_t interval, count;
    uint8_t nbyday, nbymd, nbymon, nex;
    int8_t byday_n[7], byday_w[7];
    int8_t bymd[4], bymon[4];
    ictime_t ex[EXD_MAX];
    char summary[AJ_ICS_SUMMARY_MAX];
    char location[AJ_ICS_LOCATION_MAX];
} rec_t;

typedef struct { int8_t month, nth, wday; int32_t secs; } tzrule_t;

typedef struct {
    uint32_t hash;
    int16_t std_off, dst_off;   // 分钟 / Minutes
    uint8_t has_dst;
    tzrule_t to_std, to_dst;
} tz_t;

typedef struct { uint32_t uid; ictime_t rid; } ovr_t;

struct aj_ics_parser {
    aj_ics_out_t* out;
    char logical[LOGICAL_MAX];
    int lnum;
    char phys[PHYS_MAX];
    int pnum;
    // 组件状态 / Component state
    bool in_event, in_tz;
    int skip_depth;                  // VEVENT 里的 VALARM 等 / VALARM etc. inside a VEVENT
    int tz_sub;                      // 0 无，1 STANDARD，2 DAYLIGHT / 0 none, 1 standard, 2 daylight
    rec_t cur;
    bool cur_has_rid;
    ictime_t cur_rid;
    // VTIMEZONE 里正在读的子块 / Sub-block being read inside VTIMEZONE
    tz_t tzcur;
    int64_t sub_from, std_from, dst_from;
    int16_t sub_off;
    tzrule_t sub_rule;
    bool sub_has_rule, std_rule, dst_rule;
    int16_t std_only_off, dst_only_off;
    tz_t tz[TZ_MAX];
    int ntz;
    rec_t* rec;
    int nrec;
    ovr_t* ovr;
    int novr;
    int events;
};

/* ---- 日期运算 / Date math ---- */

int64_t aj_ics_floordiv(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }

int64_t aj_ics_days(int y, int m, int d) {
    y -= m <= 2;
    const int64_t era = aj_ics_floordiv(y, 400);
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void aj_ics_civil(int64_t z, int* y, int* m, int* d) {
    z += 719468;
    const int64_t era = aj_ics_floordiv(z, 146097);
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2));
}

int aj_ics_wday(int64_t days) { return (int)(((days + 4) % 7 + 7) % 7); }

static int mdays(int y, int m) {
    static const int8_t k[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return k[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
}

// 某月第 nth 个星期 wd（nth<0 从月底数）；没有返回 INT64_MIN。/ nth weekday of a month (negative from the end).
static int64_t nth_wday(int y, int m, int nth, int wd) {
    if (nth > 0) {
        const int64_t d1 = aj_ics_days(y, m, 1);
        const int64_t d = d1 + (wd - aj_ics_wday(d1) + 7) % 7 + (int64_t)(nth - 1) * 7;
        return d - d1 < mdays(y, m) ? d : INT64_MIN;
    }
    const int64_t dl = aj_ics_days(y, m, mdays(y, m));
    const int64_t d = dl - (aj_ics_wday(dl) - wd + 7) % 7 + (int64_t)(nth + 1) * 7;
    return d >= aj_ics_days(y, m, 1) ? d : INT64_MIN;
}

static uint32_t hash_str(const char* s, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n && s[i]; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
    return h ? h : 1;
}

static int64_t wall_secs(const ictime_t* t) {
    return aj_ics_days(t->y, t->mo, t->d) * DAY + t->h * 3600 + t->mi * 60 + t->s;
}

/* ---- 时区 / Time zones ---- */

// 没带 VTIMEZONE 时认得的几个常用时区。/ A few common zones known without a VTIMEZONE.
typedef struct { const char* name; int16_t std, dst; int8_t dm, dn, dw; int8_t sm, sn, sw; int32_t dsec, ssec; } builtin_tz_t;
static const builtin_tz_t k_builtin[] = {
    { "Asia/Shanghai", 480, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "Asia/Chongqing", 480, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "Asia/Hong_Kong", 480, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "Asia/Taipei", 480, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "Asia/Singapore", 480, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "China Standard Time", 480, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "Asia/Tokyo", 540, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "Tokyo Standard Time", 540, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "Asia/Seoul", 540, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "Asia/Kolkata", 330, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "UTC", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "Etc/UTC", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "GMT", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    // 美国：三月第二个周日 2:00 起，十一月第一个周日 2:00 止。/ US: 2nd Sun Mar 02:00 to 1st Sun Nov 02:00.
    { "America/New_York", -300, -240, 3, 2, 0, 11, 1, 0, 7200, 7200 },
    { "America/Chicago", -360, -300, 3, 2, 0, 11, 1, 0, 7200, 7200 },
    { "America/Denver", -420, -360, 3, 2, 0, 11, 1, 0, 7200, 7200 },
    { "America/Los_Angeles", -480, -420, 3, 2, 0, 11, 1, 0, 7200, 7200 },
    // 欧洲：三月、十月最后一个周日，UTC 1:00 切换。/ EU: last Sun of Mar/Oct at 01:00 UTC.
    { "Europe/London", 0, 60, 3, -1, 0, 10, -1, 0, 3600, 7200 },
    { "Europe/Berlin", 60, 120, 3, -1, 0, 10, -1, 0, 7200, 10800 },
    { "Europe/Paris", 60, 120, 3, -1, 0, 10, -1, 0, 7200, 10800 },
    { "Europe/Amsterdam", 60, 120, 3, -1, 0, 10, -1, 0, 7200, 10800 },
    { "Europe/Madrid", 60, 120, 3, -1, 0, 10, -1, 0, 7200, 10800 },
    { "Europe/Rome", 60, 120, 3, -1, 0, 10, -1, 0, 7200, 10800 },
    // 南半球：十月第一个周日起，四月第一个周日 3:00 止。/ Southern: 1st Sun Oct to 1st Sun Apr 03:00.
    { "Australia/Sydney", 600, 660, 10, 1, 0, 4, 1, 0, 7200, 10800 },
    { "Australia/Melbourne", 600, 660, 10, 1, 0, 4, 1, 0, 7200, 10800 },
};

static int tz_offset(const tz_t* z, int64_t wall) {
    if (!z->has_dst) return z->std_off;
    int y, m, d;
    aj_ics_civil(aj_ics_floordiv(wall, DAY), &y, &m, &d);
    const int64_t a = nth_wday(y, z->to_dst.month, z->to_dst.nth, z->to_dst.wday);
    const int64_t b = nth_wday(y, z->to_std.month, z->to_std.nth, z->to_std.wday);
    if (a == INT64_MIN || b == INT64_MIN) return z->std_off;
    const int64_t ds = a * DAY + z->to_dst.secs, ss = b * DAY + z->to_std.secs;
    const bool in_dst = ds < ss ? (wall >= ds && wall < ss) : (wall >= ds || wall < ss);
    return in_dst ? z->dst_off : z->std_off;
}

static bool find_tz(const aj_ics_parser_t* p, uint32_t hash, tz_t* out) {
    for (int i = 0; i < p->ntz; i++) if (p->tz[i].hash == hash) { *out = p->tz[i]; return true; }
    for (unsigned i = 0; i < sizeof(k_builtin) / sizeof(k_builtin[0]); i++) {
        const builtin_tz_t* b = &k_builtin[i];
        if (hash_str(b->name, 64) != hash) continue;
        *out = (tz_t){ .hash = hash, .std_off = b->std, .dst_off = b->dst, .has_dst = b->dm != 0,
                       .to_dst = { b->dm, b->dn, b->dw, b->dsec }, .to_std = { b->sm, b->sn, b->sw, b->ssec } };
        return true;
    }
    return false;
}

// 墙上时间转设备本地秒。全天日期按日期本身；浮动或认不得的时区按设备本地。
// Wall time to device-local seconds. Dates stay as dates; floating or unknown zones count as device-local.
static int64_t to_local(const aj_ics_parser_t* p, const ictime_t* t) {
    if (t->flags & T_DATE) return aj_ics_days(t->y, t->mo, t->d) * DAY;
    const int64_t w = wall_secs(t);
    const int64_t dev = (int64_t)p->out->dev_off_min * 60;
    if (t->flags & T_UTC) return w + dev;
    tz_t z;
    if (!t->tz || !find_tz(p, t->tz, &z)) return w;
    return w - (int64_t)tz_offset(&z, w) * 60 + dev;
}

/* ---- 文本解析 / Text parsing ---- */

static int digits(const char* s, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

static bool parse_time(const char* v, bool date_param, uint32_t tz, ictime_t* t) {
    memset(t, 0, sizeof(*t));
    const int y = digits(v, 4), mo = digits(v + 4, 2), d = digits(v + 6, 2);
    if (y < 1900 || mo < 1 || mo > 12 || d < 1 || d > 31) return false;
    t->y = (int16_t)y; t->mo = (int8_t)mo; t->d = (int8_t)d;
    if (v[8] != 'T' || date_param) {
        t->flags = T_DATE | T_VALID;
        return true;
    }
    const int h = digits(v + 9, 2), mi = digits(v + 11, 2), s = digits(v + 13, 2);
    if (h < 0 || h > 23 || mi < 0 || mi > 59 || s < 0 || s > 60) return false;
    t->h = (int8_t)h; t->mi = (int8_t)mi; t->s = (int8_t)(s > 59 ? 59 : s);
    t->flags = T_VALID | (v[15] == 'Z' ? T_UTC : 0);
    t->tz = v[15] == 'Z' ? 0 : tz;
    return true;
}

static bool parse_duration(const char* v, int32_t* out) {
    int sign = 1;
    if (*v == '-') { sign = -1; v++; } else if (*v == '+') v++;
    if (*v++ != 'P') return false;
    int64_t total = 0;
    bool time = false;
    while (*v) {
        if (*v == 'T') { time = true; v++; continue; }
        int64_t n = 0;
        if (*v < '0' || *v > '9') return false;
        while (*v >= '0' && *v <= '9') n = n * 10 + (*v++ - '0');
        switch (*v++) {
            case 'W': total += n * 7 * DAY; break;
            case 'D': total += n * DAY; break;
            case 'H': total += n * 3600; break;
            case 'M': total += time ? n * 60 : 0; break;
            case 'S': total += n; break;
            default: return false;
        }
    }
    *out = (int32_t)(sign * total);
    return true;
}

static void unescape(const char* v, char* out, int cap) {
    int k = 0;
    const char* p = v;
    for (; *p && k + 1 < cap; p++) {
        char c = *p;
        if (c == '\\' && p[1]) {
            p++;
            c = (*p == 'n' || *p == 'N') ? ' ' : *p;
        }
        out[k++] = c;
    }
    if (*p) {
        // 截断时别留下半个 UTF-8 字符。/ Do not leave half a UTF-8 character when truncated.
        int j = k;
        while (j > 0 && ((uint8_t)out[j - 1] & 0xC0) == 0x80) j--;
        if (j > 0 && (uint8_t)out[j - 1] >= 0xC0) {
            const uint8_t b = (uint8_t)out[j - 1];
            const int need = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : 2;
            if (k - (j - 1) < need) k = j - 1;
        }
    }
    out[k] = 0;
}

static int wday_code(const char* s) {
    static const char* const k[7] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" };
    for (int i = 0; i < 7; i++) if (s[0] == k[i][0] && s[1] == k[i][1]) return i;
    return -1;
}

// "2SU" / "-1FR" / "MO" -> nth, wday。/ Parse a BYDAY entry.
static bool parse_byday(const char* s, int* nth, int* wd) {
    int sign = 1, n = 0;
    if (*s == '-') { sign = -1; s++; } else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') n = n * 10 + (*s++ - '0');
    *nth = sign * n;
    *wd = wday_code(s);
    return *wd >= 0;
}

typedef void (*kv_fn)(void* u, const char* k, const char* v);

// RRULE 形式的 K=V;K=V，原地切开。/ Split K=V;K=V in place.
static void each_kv(char* s, kv_fn fn, void* u) {
    while (s && *s) {
        char* semi = strchr(s, ';');
        if (semi) *semi = 0;
        char* eq = strchr(s, '=');
        if (eq) { *eq = 0; fn(u, s, eq + 1); }
        s = semi ? semi + 1 : NULL;
    }
}

typedef struct { aj_ics_parser_t* p; rec_t* r; } rr_ctx_t;

static void rrule_kv(void* u, const char* k, const char* v) {
    rr_ctx_t* c = u;
    rec_t* r = c->r;
    if (!strcmp(k, "FREQ")) {
        r->freq = !strcmp(v, "DAILY") ? 1 : !strcmp(v, "WEEKLY") ? 2 : !strcmp(v, "MONTHLY") ? 3 : !strcmp(v, "YEARLY") ? 4 : 0;
    } else if (!strcmp(k, "INTERVAL")) {
        const int n = atoi(v);
        r->interval = (uint16_t)(n > 0 && n < 1000 ? n : 1);
    } else if (!strcmp(k, "COUNT")) {
        const int n = atoi(v);
        r->count = (uint16_t)(n > 0 && n < 60000 ? n : 0);
    } else if (!strcmp(k, "UNTIL")) {
        r->has_until = parse_time(v, false, r->ds.tz, &r->until);
    } else if (!strcmp(k, "BYDAY")) {
        r->nbyday = 0;
        for (const char* s = v; *s && r->nbyday < 7;) {
            int n, w;
            if (parse_byday(s, &n, &w)) { r->byday_n[r->nbyday] = (int8_t)n; r->byday_w[r->nbyday] = (int8_t)w; r->nbyday++; }
            const char* comma = strchr(s, ',');
            if (!comma) break;
            s = comma + 1;
        }
    } else if (!strcmp(k, "BYMONTHDAY") || !strcmp(k, "BYMONTH")) {
        const bool md = k[7] == 'D';
        int8_t* dst = md ? r->bymd : r->bymon;
        uint8_t* n = md ? &r->nbymd : &r->nbymon;
        *n = 0;
        for (const char* s = v; *s && *n < 4;) {
            const int x = atoi(s);
            if (x) dst[(*n)++] = (int8_t)x;
            const char* comma = strchr(s, ',');
            if (!comma) break;
            s = comma + 1;
        }
    }
}

typedef struct { tzrule_t* rule; bool* has; } tzr_ctx_t;

static void tzrule_kv(void* u, const char* k, const char* v) {
    tzr_ctx_t* c = u;
    if (!strcmp(k, "BYMONTH")) c->rule->month = (int8_t)atoi(v);
    else if (!strcmp(k, "BYDAY")) {
        int n, w;
        if (parse_byday(v, &n, &w)) { c->rule->nth = (int8_t)(n ? n : 1); c->rule->wday = (int8_t)w; *c->has = true; }
    }
}

// 偏移 "+0800" / "-0430" -> 分钟。/ Offset string to minutes.
static int16_t parse_offset(const char* v) {
    const int sign = *v == '-' ? -1 : 1;
    if (*v == '-' || *v == '+') v++;
    const int h = digits(v, 2), m = digits(v + 2, 2);
    return (int16_t)(h < 0 ? 0 : sign * (h * 60 + (m < 0 ? 0 : m)));
}

/* ---- 事件处理 / Event handling ---- */

static void emit(aj_ics_parser_t* p, const rec_t* r, int64_t start, int64_t end) {
    aj_ics_out_t* o = p->out;
    if (end <= start) end = start + (r->ds.flags & T_DATE ? DAY : 1);
    if (end <= o->win_lo || start >= o->win_hi) return;
    if (o->n >= o->cap) { o->overflow = true; return; }
    aj_ics_event_t* e = &o->ev[o->n++];
    e->start = start;
    e->end = end;
    e->all_day = (r->ds.flags & T_DATE) != 0;
    e->cal = o->cal;
    memcpy(e->summary, r->summary, sizeof(e->summary));
    memcpy(e->location, r->location, sizeof(e->location));
}

static int64_t duration_of(const aj_ics_parser_t* p, const rec_t* r) {
    if (r->has_de) return to_local(p, &r->de) - to_local(p, &r->ds);
    if (r->has_dur) return r->dur;
    return r->ds.flags & T_DATE ? DAY : 0;
}

static bool excluded(const aj_ics_parser_t* p, const rec_t* r, int64_t start) {
    for (int i = 0; i < r->nex; i++) {
        const int64_t x = to_local(p, &r->ex[i]);
        if (x == start || ((r->ex[i].flags & T_DATE) && aj_ics_floordiv(x, DAY) == aj_ics_floordiv(start, DAY))) return true;
    }
    for (int i = 0; i < p->novr; i++)
        if (p->ovr[i].uid == r->uid && to_local(p, &p->ovr[i].rid) == start) return true;
    return false;
}

static int cmp64(const void* a, const void* b) {
    const int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return x < y ? -1 : x > y;
}

// 一个月里符合 BYDAY/BYMONTHDAY 的日子；默认取 d0。/ Days of a month matching BYDAY/BYMONTHDAY; default d0.
static int month_days_of(const rec_t* r, int y, int m, int d0, int64_t* out, int cap) {
    int n = 0;
    const int md = mdays(y, m);
    if (r->nbymd) {
        for (int i = 0; i < r->nbymd && n < cap; i++) {
            int d = r->bymd[i] > 0 ? r->bymd[i] : md + r->bymd[i] + 1;
            if (d < 1 || d > md) continue;
            const int64_t day = aj_ics_days(y, m, d);
            bool ok = !r->nbyday;
            for (int j = 0; j < r->nbyday; j++) if (r->byday_w[j] == aj_ics_wday(day)) ok = true;
            if (ok) out[n++] = day;
        }
    } else if (r->nbyday) {
        for (int i = 0; i < r->nbyday; i++) {
            if (r->byday_n[i]) {
                const int64_t day = nth_wday(y, m, r->byday_n[i], r->byday_w[i]);
                if (day != INT64_MIN && n < cap) out[n++] = day;
            } else {
                for (int k = 1; k <= 5; k++) {
                    const int64_t day = nth_wday(y, m, k, r->byday_w[i]);
                    if (day != INT64_MIN && n < cap) out[n++] = day;
                }
            }
        }
    } else if (d0 <= md) {
        out[n++] = aj_ics_days(y, m, d0);
    }
    return n;
}

static void expand(aj_ics_parser_t* p, const rec_t* r) {
    const int64_t start0 = to_local(p, &r->ds);
    const int64_t dur = duration_of(p, r);
    if (!r->freq) {
        emit(p, r, start0, start0 + dur);
        return;
    }
    const aj_ics_out_t* o = p->out;
    const int64_t d0 = aj_ics_days(r->ds.y, r->ds.mo, r->ds.d);
    const int tod = r->ds.h * 3600 + r->ds.mi * 60 + r->ds.s;
    int64_t until = INT64_MAX;
    if (r->has_until) {
        until = to_local(p, &r->until);
        if (r->until.flags & T_DATE) until += DAY - 1;
    }
    const int interval = r->interval ? r->interval : 1;
    const int64_t win_day = aj_ics_floordiv(o->win_lo - (dur > 0 ? dur : 0), DAY) - 2;
    const int64_t hi_day = aj_ics_floordiv(o->win_hi, DAY) + 2;
    // 没有 COUNT 时直接跳到窗口附近。/ Without COUNT, jump straight to near the window.
    int64_t per = 0;
    if (!r->count && win_day > d0) {
        int64_t span = win_day - d0;
        switch (r->freq) {
            case 1: per = span / interval; break;
            case 2: per = span / (7LL * interval); break;
            case 3: per = span / (31LL * interval); break;
            default: per = span / (366LL * interval); break;
        }
        if (per > 0) per--;
    }
    int y0, m0, dd0;
    aj_ics_civil(d0, &y0, &m0, &dd0);
    const int64_t w0 = d0 - (aj_ics_wday(d0) + 6) % 7;  // 周一 / Monday
    int counted = 0;
    for (int guard = 0; guard < 40000; guard++, per++) {
        int64_t cand[40];
        int n = 0;
        int64_t first;
        if (r->freq == 1) {
            const int64_t day = d0 + per * interval;
            first = day;
            int y, m, d;
            aj_ics_civil(day, &y, &m, &d);
            bool ok = true;
            if (r->nbyday) { ok = false; for (int j = 0; j < r->nbyday; j++) if (r->byday_w[j] == aj_ics_wday(day)) ok = true; }
            if (r->nbymon) { bool mk = false; for (int j = 0; j < r->nbymon; j++) if (r->bymon[j] == m) mk = true; ok = ok && mk; }
            if (ok) cand[n++] = day;
        } else if (r->freq == 2) {
            const int64_t ws = w0 + per * 7 * interval;
            first = ws;
            if (r->nbyday) for (int j = 0; j < r->nbyday; j++) cand[n++] = ws + (r->byday_w[j] + 6) % 7;
            else cand[n++] = ws + (aj_ics_wday(d0) + 6) % 7;
        } else if (r->freq == 3) {
            const int64_t mi = (int64_t)(m0 - 1) + per * interval;
            const int y = y0 + (int)aj_ics_floordiv(mi, 12), m = (int)(mi - aj_ics_floordiv(mi, 12) * 12) + 1;
            first = aj_ics_days(y, m, 1);
            n = month_days_of(r, y, m, dd0, cand, 40);
        } else {
            const int y = y0 + (int)(per * interval);
            first = aj_ics_days(y, 1, 1);
            if (r->nbymon) {
                for (int j = 0; j < r->nbymon; j++)
                    if (r->bymon[j] >= 1 && r->bymon[j] <= 12) n += month_days_of(r, y, r->bymon[j], dd0, cand + n, 40 - n);
            } else {
                n = month_days_of(r, y, m0, dd0, cand, 40);
            }
        }
        if (first > hi_day && !r->count) return;
        if (first > hi_day + 400) return;
        qsort(cand, (size_t)n, sizeof(cand[0]), cmp64);
        for (int i = 0; i < n; i++) {
            if (cand[i] < d0) continue;
            if (i && cand[i] == cand[i - 1]) continue;
            int y, m, d;
            aj_ics_civil(cand[i], &y, &m, &d);
            ictime_t t = r->ds;
            t.y = (int16_t)y; t.mo = (int8_t)m; t.d = (int8_t)d;
            (void)tod;
            const int64_t st = to_local(p, &t);
            if (r->count && ++counted > r->count) return;
            if (st > until) return;
            if (st >= o->win_hi) return;
            if (!excluded(p, r, st)) emit(p, r, st, st + dur);
        }
    }
}

/* ---- 行处理 / Line handling ---- */

static void end_tz_sub(aj_ics_parser_t* p) {
    if (p->tz_sub == 1) {
        if (p->sub_from >= p->std_from) {
            p->std_from = p->sub_from;
            p->tzcur.std_off = p->sub_off;
            p->std_rule = p->sub_has_rule;
            if (p->sub_has_rule) p->tzcur.to_std = p->sub_rule;
        }
    } else if (p->tz_sub == 2) {
        if (p->sub_from >= p->dst_from) {
            p->dst_from = p->sub_from;
            p->tzcur.dst_off = p->sub_off;
            p->dst_rule = p->sub_has_rule;
            if (p->sub_has_rule) p->tzcur.to_dst = p->sub_rule;
        }
    }
    p->tz_sub = 0;
}

static void end_tz(aj_ics_parser_t* p) {
    tz_t* z = &p->tzcur;
    z->has_dst = p->std_rule && p->dst_rule && p->dst_from > INT64_MIN;
    // 只剩一个块（或夏令时已废止）就取最新那块的偏移。/ With one block (or DST abolished) use the latest block's offset.
    if (!z->has_dst && p->dst_from > p->std_from) z->std_off = z->dst_off;
    if (z->hash && p->ntz < TZ_MAX) p->tz[p->ntz++] = *z;
}

static void end_event(aj_ics_parser_t* p) {
    rec_t* r = &p->cur;
    p->events++;
    if (r->has_until && !(r->until.flags & (T_UTC | T_DATE))) r->until.tz = r->ds.tz;
    if (p->cur_has_rid && p->novr < OVR_MAX && !(p->cur_rid.flags & T_UTC)) {
        if (!p->cur_rid.tz) p->cur_rid.tz = r->ds.tz;
    }
    // 取消的单次实例也要记下 RECURRENCE-ID，把母事件那一次去掉。/ A cancelled instance still removes the master's occurrence.
    if (p->cur_has_rid && p->novr < OVR_MAX && r->cancelled) { p->ovr[p->novr++] = (ovr_t){ r->uid, p->cur_rid }; return; }
    if (r->cancelled || !(r->ds.flags & T_VALID)) return;
    if (p->cur_has_rid && p->novr < OVR_MAX) p->ovr[p->novr++] = (ovr_t){ r->uid, p->cur_rid };
    if (!r->freq) {
        // 单次事件先粗筛（时区差不超过两天）。/ Rough filter for single events (zones differ by under two days).
        const int64_t s = wall_secs(&r->ds);
        int64_t e = r->has_de ? wall_secs(&r->de) : s + (r->has_dur ? r->dur : 0) + DAY;
        if (e < s) e = s;
        if (e < p->out->win_lo - 2 * DAY || s > p->out->win_hi + 2 * DAY) return;
    }
    if (p->nrec < REC_MAX) p->rec[p->nrec++] = *r;
    else p->out->overflow = true;
}

static void process(aj_ics_parser_t* p, char* line) {
    // 名字、参数、值。值从第一个不在引号里的冒号后开始。/ Name, params, value after the first unquoted colon.
    char* colon = NULL;
    bool q = false;
    for (char* c = line; *c; c++) {
        if (*c == '"') q = !q;
        else if (*c == ':' && !q) { colon = c; break; }
    }
    if (!colon) return;
    *colon = 0;
    char* value = colon + 1;
    char* params = strchr(line, ';');
    if (params) *params++ = 0;
    const char* name = line;

    if (!strcmp(name, "BEGIN")) {
        if (p->in_event) { p->skip_depth++; return; }
        if (p->in_tz) {
            if (!strcmp(value, "STANDARD") || !strcmp(value, "DAYLIGHT")) {
                p->tz_sub = value[0] == 'S' ? 1 : 2;
                p->sub_from = INT64_MIN + 1;
                p->sub_off = 0;
                p->sub_has_rule = false;
                memset(&p->sub_rule, 0, sizeof(p->sub_rule));
            }
            return;
        }
        if (!strcmp(value, "VEVENT")) {
            p->in_event = true;
            p->skip_depth = 0;
            memset(&p->cur, 0, sizeof(p->cur));
            p->cur.interval = 1;
            p->cur_has_rid = false;
        } else if (!strcmp(value, "VTIMEZONE")) {
            p->in_tz = true;
            p->tz_sub = 0;
            memset(&p->tzcur, 0, sizeof(p->tzcur));
            p->std_from = p->dst_from = INT64_MIN;
            p->std_rule = p->dst_rule = false;
        }
        return;
    }
    if (!strcmp(name, "END")) {
        if (p->in_event) {
            if (p->skip_depth) { p->skip_depth--; return; }
            if (!strcmp(value, "VEVENT")) { end_event(p); p->in_event = false; }
            return;
        }
        if (p->in_tz) {
            if (!strcmp(value, "STANDARD") || !strcmp(value, "DAYLIGHT")) end_tz_sub(p);
            else if (!strcmp(value, "VTIMEZONE")) { end_tz(p); p->in_tz = false; }
        }
        return;
    }
    // 参数里的 TZID 与 VALUE=DATE。/ TZID and VALUE=DATE from the params.
    uint32_t tz = 0;
    bool date_param = false;
    if (params) {
        const char* t = strstr(params, "TZID=");
        if (t) {
            t += 5;
            if (*t == '"') t++;
            int n = 0;
            while (t[n] && t[n] != ';' && t[n] != '"') n++;
            tz = hash_str(t, n);
        }
        date_param = strstr(params, "VALUE=DATE") && !strstr(params, "VALUE=DATE-TIME");
    }

    if (p->in_tz) {
        if (!p->tz_sub) {
            if (!strcmp(name, "TZID")) p->tzcur.hash = hash_str(value, 64);
            return;
        }
        if (!strcmp(name, "TZOFFSETTO")) p->sub_off = parse_offset(value);
        else if (!strcmp(name, "DTSTART")) {
            ictime_t t;
            if (parse_time(value, false, 0, &t)) {
                p->sub_from = wall_secs(&t);
                p->sub_rule.secs = t.h * 3600 + t.mi * 60 + t.s;
            }
        } else if (!strcmp(name, "RRULE")) {
            tzr_ctx_t c = { &p->sub_rule, &p->sub_has_rule };
            each_kv(value, tzrule_kv, &c);
            if (!p->sub_rule.month) p->sub_has_rule = false;
        }
        return;
    }
    if (!p->in_event || p->skip_depth) return;
    rec_t* r = &p->cur;
    if (!strcmp(name, "DTSTART")) parse_time(value, date_param, tz, &r->ds);
    else if (!strcmp(name, "DTEND")) r->has_de = parse_time(value, date_param, tz, &r->de);
    else if (!strcmp(name, "DURATION")) r->has_dur = parse_duration(value, &r->dur);
    else if (!strcmp(name, "SUMMARY")) unescape(value, r->summary, sizeof(r->summary));
    else if (!strcmp(name, "LOCATION")) unescape(value, r->location, sizeof(r->location));
    else if (!strcmp(name, "UID")) r->uid = hash_str(value, 1 << 20);
    else if (!strcmp(name, "STATUS")) r->cancelled = !strcmp(value, "CANCELLED");
    else if (!strcmp(name, "RECURRENCE-ID")) p->cur_has_rid = parse_time(value, date_param, tz, &p->cur_rid);
    else if (!strcmp(name, "RRULE")) {
        rr_ctx_t c = { p, r };
        each_kv(value, rrule_kv, &c);
        // UNTIL 可能先于 DTSTART 出现，这里不依赖顺序：UNTIL 不带 Z 时按 DTSTART 的时区。
        // UNTIL may precede DTSTART; a UNTIL without Z takes DTSTART's zone later in to_local via ds.tz.
    } else if (!strcmp(name, "EXDATE")) {
        for (char* s = value; s && *s && r->nex < EXD_MAX;) {
            char* comma = strchr(s, ',');
            if (comma) *comma = 0;
            ictime_t t;
            if (parse_time(s, date_param, tz, &t)) r->ex[r->nex++] = t;
            s = comma ? comma + 1 : NULL;
        }
    }
}

aj_ics_parser_t* aj_ics_new(aj_ics_out_t* out) {
    aj_ics_parser_t* p = heap_caps_calloc(1, sizeof(*p), MALLOC_CAP_SPIRAM);
    if (!p) return NULL;
    p->rec = heap_caps_malloc(sizeof(rec_t) * REC_MAX, MALLOC_CAP_SPIRAM);
    p->ovr = heap_caps_malloc(sizeof(ovr_t) * OVR_MAX, MALLOC_CAP_SPIRAM);
    if (!p->rec || !p->ovr) { aj_ics_free(p); return NULL; }
    p->out = out;
    return p;
}

void aj_ics_free(aj_ics_parser_t* p) {
    if (!p) return;
    free(p->rec);
    free(p->ovr);
    free(p);
}

static void flush_logical(aj_ics_parser_t* p) {
    if (!p->lnum) return;
    p->logical[p->lnum] = 0;
    process(p, p->logical);
    p->lnum = 0;
}

void aj_ics_line(aj_ics_parser_t* p, const char* line) {
    int n = (int)strlen(line);
    while (n && (line[n - 1] == '\r' || line[n - 1] == '\n')) n--;
    int from = 0;
    if (n && (line[0] == ' ' || line[0] == '\t')) from = 1;  // 折行续行 / Folded continuation
    else flush_logical(p);
    for (int i = from; i < n && p->lnum < LOGICAL_MAX - 1; i++) p->logical[p->lnum++] = line[i];
}

void aj_ics_feed(aj_ics_parser_t* p, const char* data, int len) {
    for (int i = 0; i < len; i++) {
        const char c = data[i];
        if (c == '\n') {
            p->phys[p->pnum] = 0;
            aj_ics_line(p, p->phys);
            p->pnum = 0;
        } else if (p->pnum < PHYS_MAX - 1) {
            p->phys[p->pnum++] = c;
        }
    }
}

int aj_ics_finish(aj_ics_parser_t* p) {
    if (p->pnum) { p->phys[p->pnum] = 0; aj_ics_line(p, p->phys); p->pnum = 0; }
    flush_logical(p);
    for (int i = 0; i < p->nrec; i++) expand(p, &p->rec[i]);
    return p->events;
}

static int cmp_ev(const void* a, const void* b) {
    const aj_ics_event_t *x = a, *y = b;
    const int64_t dx = aj_ics_floordiv(x->start, DAY), dy = aj_ics_floordiv(y->start, DAY);
    if (dx != dy) return dx < dy ? -1 : 1;
    if (x->all_day != y->all_day) return x->all_day ? -1 : 1;
    if (x->start != y->start) return x->start < y->start ? -1 : 1;
    return strcmp(x->summary, y->summary);
}

void aj_ics_sort(aj_ics_event_t* ev, int n) { qsort(ev, (size_t)n, sizeof(*ev), cmp_ev); }
