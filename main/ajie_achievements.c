/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * Achievement table and wording ported from CrossMux AchievementsStore (MIT).
 *
 * AJie 阅读成就。见 ajie_achievements.h。/ AJie reading achievements. See ajie_achievements.h.
 */
#include "ajie_achievements.h"

#include <stdio.h>
#include <string.h>

#include "ajie_stats.h"
#include "ajie_userdata.h"  // AJie：按用户分命名空间 / AJie: per-user namespace
#include "nvs.h"

#define ACH_NS "ajach"
#define ACH_VERSION 1

typedef struct {
    uint8_t metric;
    uint16_t target;   ///< 时长类单位为分钟 / Minutes for the duration metrics
    const char* title;
} ach_def_t;

// 顺序与 CrossMux 定义表一致（去掉书签 4 项）；下标即 NVS 位号，只能在末尾追加。
// Same order as the CrossMux table (minus 4 bookmark entries); the index is the NVS bit, append only.
static const ach_def_t k_defs[AJ_ACH_COUNT] = {
    { AJ_ACH_BOOKS_STARTED, 1, "开卷有益" },
    { AJ_ACH_BOOKS_STARTED, 5, "初探书海" },
    { AJ_ACH_BOOKS_STARTED, 10, "广泛涉猎" },
    { AJ_ACH_BOOKS_STARTED, 25, "博览群书" },
    { AJ_ACH_BOOKS_STARTED, 50, "万事开头" },
    { AJ_ACH_SESSIONS, 1, "很久很久以前" },
    { AJ_ACH_SESSIONS, 10, "再读一页" },
    { AJ_ACH_SESSIONS, 25, "欲罢不能" },
    { AJ_ACH_SESSIONS, 50, "驾轻就熟" },
    { AJ_ACH_SESSIONS, 100, "百炼成书" },
    { AJ_ACH_SESSIONS, 200, "永无尽头" },
    { AJ_ACH_BOOKS_FINISHED, 1, "旗开得胜" },
    { AJ_ACH_BOOKS_FINISHED, 2, "渐入佳境" },
    { AJ_ACH_BOOKS_FINISHED, 3, "三部曲" },
    { AJ_ACH_BOOKS_FINISHED, 5, "小有所成" },
    { AJ_ACH_BOOKS_FINISHED, 7, "七卷有成" },
    { AJ_ACH_BOOKS_FINISHED, 10, "学富十书" },
    { AJ_ACH_BOOKS_FINISHED, 15, "藏书初成" },
    { AJ_ACH_BOOKS_FINISHED, 20, "嗜书如命" },
    { AJ_ACH_BOOKS_FINISHED, 25, "永无止境" },
    { AJ_ACH_BOOKS_FINISHED, 30, "废寝忘食" },
    { AJ_ACH_BOOKS_FINISHED, 35, "再下一城" },
    { AJ_ACH_BOOKS_FINISHED, 40, "学海无涯" },
    { AJ_ACH_BOOKS_FINISHED, 45, "孜孜不倦" },
    { AJ_ACH_BOOKS_FINISHED, 50, "半百书成" },
    { AJ_ACH_BOOKS_FINISHED, 55, "一书当先" },
    { AJ_ACH_BOOKS_FINISHED, 60, "汗牛充栋" },
    { AJ_ACH_BOOKS_FINISHED, 65, "博古通今" },
    { AJ_ACH_BOOKS_FINISHED, 70, "学贯古今" },
    { AJ_ACH_BOOKS_FINISHED, 75, "著作等身" },
    { AJ_ACH_BOOKS_FINISHED, 80, "出神入化" },
    { AJ_ACH_BOOKS_FINISHED, 85, "妙笔生花" },
    { AJ_ACH_BOOKS_FINISHED, 90, "登峰造极" },
    { AJ_ACH_BOOKS_FINISHED, 95, "炉火纯青" },
    { AJ_ACH_BOOKS_FINISHED, 100, "百卷宗师" },
    { AJ_ACH_TOTAL_MIN, 60, "一小时之后" },
    { AJ_ACH_TOTAL_MIN, 300, "意外旅程" },
    { AJ_ACH_TOTAL_MIN, 600, "护书使者" },
    { AJ_ACH_TOTAL_MIN, 1440, "一日书光" },
    { AJ_ACH_TOTAL_MIN, 3000, "时光过半" },
    { AJ_ACH_TOTAL_MIN, 6000, "傲慢与阅读" },
    { AJ_ACH_TOTAL_MIN, 12000, "奇境漫游" },
    { AJ_ACH_GOAL_DAYS, 1, "首战告捷" },
    { AJ_ACH_GOAL_DAYS, 7, "七日王国" },
    { AJ_ACH_GOAL_DAYS, 30, "书香一月" },
    { AJ_ACH_GOAL_DAYS, 60, "矢志不渝" },
    { AJ_ACH_GOAL_DAYS, 80, "环游书界" },
    { AJ_ACH_GOAL_STREAK, 3, "绝不放弃" },
    { AJ_ACH_GOAL_STREAK, 7, "白兔先生" },
    { AJ_ACH_GOAL_STREAK, 14, "御风而行" },
    { AJ_ACH_GOAL_STREAK, 30, "风暴所祝" },
    { AJ_ACH_GOAL_STREAK, 60, "光芒万丈" },
    { AJ_ACH_SESSION_MIN, 15, "故事开场" },
    { AJ_ACH_SESSION_MIN, 30, "一发不可收拾" },
    { AJ_ACH_SESSION_MIN, 45, "蓄势待发" },
    { AJ_ACH_SESSION_MIN, 60, "往返之旅" },
    { AJ_ACH_SESSION_MIN, 90, "漫长一读" },
    { AJ_ACH_SESSION_MIN, 120, "加长版" },
};

typedef struct {
    uint32_t version;
    uint8_t popups;
    uint8_t pad[3];
    uint64_t mask;
    int16_t day[64];   ///< 解锁日（天数，够到 2059 年）；-1 未知 / Unlock day (days, fits until 2059); -1 unknown
} ach_blob_t;

static ach_blob_t s_a;
static uint64_t s_pending, s_showing;
static bool s_ach_loaded;

static void ach_save(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(ACH_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "s", &s_a, sizeof(s_a)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static void ach_defaults(void) {
    memset(&s_a, 0, sizeof(s_a));
    s_a.version = ACH_VERSION;
    s_a.popups = 1;
    for (int i = 0; i < 64; i++) s_a.day[i] = -1;
}

static uint32_t metric_value(const aj_stats_t* st, aj_ach_metric_t m) {
    switch (m) {
        case AJ_ACH_BOOKS_STARTED: return (uint32_t)st->books_started;
        case AJ_ACH_BOOKS_FINISHED: return (uint32_t)st->finished;
        case AJ_ACH_SESSIONS: return st->sessions;
        case AJ_ACH_TOTAL_MIN: return st->total_min;
        case AJ_ACH_GOAL_DAYS: return (uint32_t)st->goal_days;
        case AJ_ACH_GOAL_STREAK: return (uint32_t)st->best_goal_streak;
        case AJ_ACH_SESSION_MIN: return (uint32_t)st->max_session_min;
    }
    return 0;
}

static int evaluate(bool popups) {
    aj_stats_t st;
    ajie_stats_get(&st);
    int32_t t = ajie_stats_today();
    int n = 0;
    for (int i = 0; i < AJ_ACH_COUNT; i++) {
        uint64_t bit = 1ull << i;
        if (s_a.mask & bit) continue;
        if (metric_value(&st, (aj_ach_metric_t)k_defs[i].metric) < k_defs[i].target) continue;
        s_a.mask |= bit;
        s_a.day[i] = (int16_t)(t >= 0 && t < 32767 ? t : -1);
        if (popups && s_a.popups) s_pending |= bit;
        n++;
    }
    return n;
}

void ajie_achievements_init(void) {
    ach_defaults();
    bool have = false;
    nvs_handle_t h;
    if (ajie_user_nvs_open(ACH_NS, NVS_READONLY, &h) == ESP_OK) {
        ach_blob_t tmp;
        size_t n = sizeof(tmp);
        if (nvs_get_blob(h, "s", &tmp, &n) == ESP_OK && n == sizeof(tmp) && tmp.version == ACH_VERSION) {
            s_a = tmp;
            have = true;
        }
        nvs_close(h);
    }
    s_ach_loaded = true;
    s_pending = s_showing = 0;
    // 第一次：已经达成的直接记上，不弹窗。/ First run: record what is already met, without popups.
    if (!have) {
        evaluate(false);
        ach_save();
    }
}

int ajie_achievements_check(void) {
    if (!s_ach_loaded) return 0;
    int n = evaluate(true);
    if (n) ach_save();
    return n;
}

void ajie_achievements_reset(void) {
    uint8_t pop = s_a.popups;
    ach_defaults();
    s_a.popups = pop;
    s_pending = s_showing = 0;
    ach_save();
}

const char* ajie_achievement_title(int i) { return i >= 0 && i < AJ_ACH_COUNT ? k_defs[i].title : ""; }

aj_ach_metric_t ajie_achievement_metric(int i) {
    return i >= 0 && i < AJ_ACH_COUNT ? (aj_ach_metric_t)k_defs[i].metric : AJ_ACH_BOOKS_STARTED;
}

static void fmt_duration(char* out, int n, unsigned m) {
    if (m < 60) snprintf(out, (size_t)n, "%u 分钟", m);
    else if (m % 60 == 0) snprintf(out, (size_t)n, "%u 小时", m / 60);
    else snprintf(out, (size_t)n, "%u 小时 %u 分钟", m / 60, m % 60);
}

void ajie_achievement_desc(int i, char* out, int n) {
    if (i < 0 || i >= AJ_ACH_COUNT) { snprintf(out, (size_t)n, "%s", ""); return; }
    const unsigned t = k_defs[i].target;
    char d[48];
    switch ((aj_ach_metric_t)k_defs[i].metric) {
        case AJ_ACH_BOOKS_STARTED:
            if (t == 1) snprintf(out, (size_t)n, "开始阅读你的第一本书");
            else snprintf(out, (size_t)n, "开始阅读 %u 本不同的书", t);
            break;
        case AJ_ACH_BOOKS_FINISHED:
            if (t == 1) snprintf(out, (size_t)n, "读完你的第一本书");
            else snprintf(out, (size_t)n, "读完 %u 本书", t);
            break;
        case AJ_ACH_SESSIONS:
            if (t == 1) snprintf(out, (size_t)n, "完成你的第一次有效阅读");
            else snprintf(out, (size_t)n, "完成 %u 次有效阅读", t);
            break;
        case AJ_ACH_TOTAL_MIN:
            fmt_duration(d, sizeof(d), t);
            snprintf(out, (size_t)n, "累计阅读 %s", d);
            break;
        case AJ_ACH_GOAL_DAYS:
            if (t == 1) snprintf(out, (size_t)n, "达成一次每日目标");
            else snprintf(out, (size_t)n, "在 %u 天达成每日目标", t);
            break;
        case AJ_ACH_GOAL_STREAK:
            snprintf(out, (size_t)n, "达成 %u 天的目标连续记录", t);
            break;
        case AJ_ACH_SESSION_MIN:
            fmt_duration(d, sizeof(d), t);
            snprintf(out, (size_t)n, "完成一次 %s 的阅读", d);
            break;
    }
}

bool ajie_achievement_unlocked(int i) { return i >= 0 && i < AJ_ACH_COUNT && (s_a.mask >> i) & 1; }

int32_t ajie_achievement_unlock_day(int i) { return ajie_achievement_unlocked(i) ? s_a.day[i] : -1; }

void ajie_achievement_progress(int i, uint32_t* cur, uint32_t* target) {
    uint32_t c = 0, t = 0;
    if (i >= 0 && i < AJ_ACH_COUNT) {
        aj_stats_t st;
        ajie_stats_get(&st);
        t = k_defs[i].target;
        c = metric_value(&st, (aj_ach_metric_t)k_defs[i].metric);
        if (ajie_achievement_unlocked(i) || c > t) c = t;
    }
    if (cur) *cur = c;
    if (target) *target = t;
}

int ajie_achievements_unlocked_count(void) {
    int n = 0;
    for (int i = 0; i < AJ_ACH_COUNT; i++) n += (int)((s_a.mask >> i) & 1);
    return n;
}

bool ajie_achievements_popup_enabled(void) { return s_a.popups != 0; }

void ajie_achievements_set_popup_enabled(bool on) {
    if ((s_a.popups != 0) == on) return;
    s_a.popups = on ? 1 : 0;
    if (!on) s_pending = s_showing = 0;
    ach_save();
}

bool ajie_achievement_popup_pending(void) { return s_pending != 0; }

bool ajie_achievement_popup_take(void) {
    if (!s_pending) return false;
    s_showing = s_pending;
    s_pending = 0;
    return true;
}

bool ajie_achievement_popup_showing(void) { return s_showing != 0; }

void ajie_achievement_popup_dismiss(void) { s_showing = 0; }

int ajie_achievement_popup_items(int* out, int max) {
    int n = 0;
    for (int i = 0; i < AJ_ACH_COUNT; i++) {
        if (!((s_showing >> i) & 1)) continue;
        if (n < max && out) out[n] = i;
        n++;
    }
    return n;
}
