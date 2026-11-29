/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 成语、拼音与释义来自 pwxcoo/chinese-xinhua（MIT 许可）的 data/idiom.json，由 tools/gen_ajie_idioms.py
 * 裁成四字、四字都在 GB2312 一级字里的约 2.4 万条，写成紧凑二进制（格式见该脚本）。
 * Idioms, pinyin and explanations come from pwxcoo/chinese-xinhua (MIT License) data/idiom.json, trimmed
 * by tools/gen_ajie_idioms.py to about 24k four-character idioms whose characters are all GB2312 level 1,
 * in a compact binary (format documented in that script).
 *
 * AJie 成语接龙：词库放 TF 卡 /sdcard/games/idioms.bin（约 2.5 MB），没有时可在本页“下载成语库”。
 * 两种玩法：接龙——电脑出一个成语，从四个候选里挑能接上的（规则可设：尾字同字，或同音不论声调），
 * 接上的成为下一题；猜词——给出首字和释义，从四个同首字的成语里挑对的。每局三次机会，连击加分，
 * 最高分与最长连击、玩法与规则存 NVS（命名空间 "ajidiom"）。成语本身只用一级字，内置字库能显示；
 * 拼音和释义可能有生僻字，TF 卡上有阅读字体时用阅读字体画（没有时拼音去掉声调显示）。
 * 记录索引（约 540 KB）放 PSRAM，释义按需从卡上读。
 *
 * AJie idiom chain: the data lives on TF at /sdcard/games/idioms.bin (about 2.5 MB) and can be
 * downloaded from this page. Two modes: Chain — the device shows an idiom and you pick, from four, the
 * one that continues it (rule: same last character, or same sound ignoring tones), which becomes the
 * next prompt; Guess — given the first character and the explanation, pick the right idiom from four
 * sharing that first character. Three chances per round, combos add points; best score, longest combo,
 * mode and rule are kept in NVS (namespace "ajidiom"). Idioms use level-1 characters only, which the
 * built-in font covers; pinyin and explanations may contain rare characters and are drawn with the TF
 * reading font when present (otherwise pinyin is shown without tone marks). The record index (about
 * 540 KB) lives in PSRAM; explanations are read from the card on demand.
 *
 * 冻结：只在用户点按时联网，离页取消下载并断网；点按在抬手时生效；render 只画图并记命中区，读卡在手势里做。
 * Frozen: Network only on taps, leaving cancels and disconnects; taps act on release; render paints and
 * records hit areas only, card reads happen in gesture handlers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ajie_net.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "read_pico_sd.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

static const char* TAG = "ajie_idioms";

#ifndef AJI_DIR
#define AJI_DIR "/sdcard/games"
#endif
#define AJI_PATH AJI_DIR "/idioms.bin"
// 托管在背单词同一个仓库的 idioms/ 下。/ Hosted under idioms/ in the same repo as the word books.
#ifndef AJI_DL_REPO
#define AJI_DL_REPO "xyc0677/ajie-words"
#endif
#ifndef AJI_DL_REF
#define AJI_DL_REF "main"
#endif
#define AJI_KB 2480
#define AJI_NS "ajidiom"
#define AJI_LIVES 3
#define AJI_USED 24

/* ---- 词库 / Data ---- */

typedef struct __attribute__((packed)) {
    char w[12];      ///< 四个三字节 UTF-8 汉字 / Four 3-byte UTF-8 characters
    uint16_t fs, ls; ///< 首尾音节号 / First and last syllable ids
    uint32_t off;    ///< 文本偏移 / Text offset
} id_rec_t;

typedef struct {
    int n, syl_n;
    uint32_t text_off;
    char (*syl)[8];
    id_rec_t* rec;
    uint16_t* by_syl;
    FILE* f;
} id_db_t;

static id_db_t s_db;

static void* ps_alloc(size_t n) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

static void db_close(void) {
    if (s_db.f) fclose(s_db.f);
    free(s_db.syl);
    free(s_db.rec);
    free(s_db.by_syl);
    memset(&s_db, 0, sizeof(s_db));
}

static bool db_open(void) {
    if (s_db.rec) return true;
    FILE* f = fopen(AJI_PATH, "rb");
    if (!f) return false;
    uint8_t h[16];
    bool ok = fread(h, 1, 16, f) == 16 && !memcmp(h, "AJID", 4) && (h[4] | h[5] << 8) == 1;
    if (ok) {
        s_db.syl_n = h[6] | h[7] << 8;
        s_db.n = (int)(h[8] | h[9] << 8 | h[10] << 16 | (uint32_t)h[11] << 24);
        s_db.text_off = (uint32_t)(h[12] | h[13] << 8 | h[14] << 16 | (uint32_t)h[15] << 24);
        ok = s_db.n > 8 && s_db.n < 65536 && s_db.syl_n > 0 &&
             s_db.text_off == 16u + (uint32_t)s_db.syl_n * 8u + (uint32_t)s_db.n * 22u;
    }
    if (ok) {
        s_db.syl = ps_alloc((size_t)s_db.syl_n * 8);
        s_db.rec = ps_alloc((size_t)s_db.n * sizeof(id_rec_t));
        s_db.by_syl = ps_alloc((size_t)s_db.n * 2);
        ok = s_db.syl && s_db.rec && s_db.by_syl &&
             fread(s_db.syl, 8, (size_t)s_db.syl_n, f) == (size_t)s_db.syl_n &&
             fread(s_db.rec, sizeof(id_rec_t), (size_t)s_db.n, f) == (size_t)s_db.n &&
             fread(s_db.by_syl, 2, (size_t)s_db.n, f) == (size_t)s_db.n;
    }
    if (ok) {
        for (int i = 0; i < s_db.n && ok; i++) ok = s_db.rec[i].fs < s_db.syl_n && s_db.rec[i].ls < s_db.syl_n;
        for (int i = 0; i < s_db.n && ok; i++) ok = s_db.by_syl[i] < s_db.n;
        for (int i = 0; i < s_db.syl_n; i++) s_db.syl[i][7] = 0;
    }
    if (!ok) {
        ESP_LOGW(TAG, "bad %s", AJI_PATH);
        fclose(f);
        db_close();
        return false;
    }
    s_db.f = f;
    ESP_LOGI(TAG, "%d idioms, %d syllables", s_db.n, s_db.syl_n);
    return true;
}

// 截断复制，不切断 UTF-8 字符。/ Truncating copy that does not split a UTF-8 character.
static void copy_cut(char* out, size_t n, const char* in) {
    size_t k = strlen(in);
    if (k >= n) {
        k = n - 1;
        while (k > 0 && ((unsigned char)in[k] & 0xC0) == 0x80) k--;
    }
    memcpy(out, in, k);
    out[k] = 0;
}

// 读第 i 条的带调拼音与释义。/ Read record i's toned pinyin and explanation.
static void db_text(int i, char* py, size_t npy, char* ex, size_t nex) {
    py[0] = ex[0] = 0;
    char buf[400];
    if (!s_db.f || fseek(s_db.f, (long)(s_db.text_off + s_db.rec[i].off), SEEK_SET)) return;
    const size_t n = fread(buf, 1, sizeof(buf) - 1, s_db.f);
    buf[n] = 0;
    char* tab = strchr(buf, '\t');
    if (!tab) return;
    *tab = 0;
    copy_cut(py, npy, buf);
    copy_cut(ex, nex, tab + 1);
}

static void word_of(int i, char* out) {
    memcpy(out, s_db.rec[i].w, 12);
    out[12] = 0;
}

typedef struct { int lo, hi; bool syl; } id_range_t;

static int range_at(id_range_t r, int k) { return r.syl ? s_db.by_syl[r.lo + k] : r.lo + k; }

// 首字为 ch（三字节）的记录区间。/ The range of records starting with ch (three bytes).
static id_range_t range_char(const char* ch) {
    int lo = 0, hi = s_db.n;
    while (lo < hi) {
        const int m = (lo + hi) / 2;
        if (memcmp(s_db.rec[m].w, ch, 3) < 0) lo = m + 1;
        else hi = m;
    }
    int e = lo;
    while (e < s_db.n && !memcmp(s_db.rec[e].w, ch, 3)) e++;
    return (id_range_t){ lo, e, false };
}

// 首音节为 syl 的记录（经 by_syl 索引）。/ Records whose first syllable is syl (via by_syl).
static id_range_t range_syl(int syl) {
    int lo = 0, hi = s_db.n;
    while (lo < hi) {
        const int m = (lo + hi) / 2;
        if (s_db.rec[s_db.by_syl[m]].fs < syl) lo = m + 1;
        else hi = m;
    }
    int e = lo;
    while (e < s_db.n && s_db.rec[s_db.by_syl[e]].fs == syl) e++;
    return (id_range_t){ lo, e, true };
}

/* ---- 游戏状态 / Game state ---- */

typedef enum { V_PLAY = 0, V_NODATA, V_NO_WIFI, V_CONNECTING, V_DOWNLOAD } view_t;
enum { MODE_CHAIN = 0, MODE_GUESS };
enum { RULE_CHAR = 0, RULE_SOUND };

static view_t s_view;
static uint8_t s_mode, s_rule;
static int s_cur = -1, s_cand[4], s_right = -1, s_picked = -1;
static int s_lives, s_combo;
static uint32_t s_score, s_best_score;
static uint16_t s_best_combo;
static bool s_over, s_new_best;
static uint16_t s_used[AJI_USED];
static int s_used_n;
static char s_py[80], s_ex[240], s_msg[80];
static EpdRect s_cand_r[4], s_btn[3], s_again_btn, s_main_btn;
static int s_kcur = -1;  ///< 实体键光标：选中的候选，-1 = 无 / Hardware-key cursor on a candidate, -1 = none

// 下载 / Download
static TaskHandle_t s_task;
static volatile bool s_quit, s_cancel, s_start, s_finished;
static volatile uint64_t s_done, s_total;
static volatile esp_err_t s_result;
static volatile int s_mirror;
static uint64_t s_free;
static bool s_net;
static int s_drawn_pct;
static int64_t s_drawn_ms;

#define STAT_Y (AJ_BODY_TOP + 12)
#define STAT_H 100
#define CARD_Y (STAT_Y + STAT_H + 20)
#define CARD_H 286
#define MSG_Y (CARD_Y + CARD_H + 12)
#define ASK_Y (MSG_Y + 42)
#define CAND_Y (ASK_Y + 52)
#define CAND_H 94
#define CAND_GAP 12
#define BTN_Y (CAND_Y + 4 * (CAND_H + CAND_GAP) + 4)
#define BTN_H 90
#define FIELD_W (AJ_W - 2 * AJ_MARGIN)

static uint32_t rnd(uint32_t n) { return n ? esp_random() % n : 0; }

static void save_prefs(void) {
    nvs_handle_t h;
    if (nvs_open(AJI_NS, NVS_READWRITE, &h) != ESP_OK) return;
    const uint32_t v[3] = { s_best_score, s_best_combo, (uint32_t)(s_mode | s_rule << 8) };
    nvs_set_blob(h, "prefs", v, sizeof(v));
    nvs_commit(h);
    nvs_close(h);
}

static void load_prefs(void) {
    nvs_handle_t h;
    if (nvs_open(AJI_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint32_t v[3];
    size_t n = sizeof(v);
    if (nvs_get_blob(h, "prefs", v, &n) == ESP_OK && n == sizeof(v)) {
        s_best_score = v[0];
        s_best_combo = (uint16_t)v[1];
        s_mode = (v[2] & 0xFF) ? MODE_GUESS : MODE_CHAIN;
        s_rule = (v[2] >> 8 & 0xFF) ? RULE_SOUND : RULE_CHAR;
    }
    nvs_close(h);
}

static bool used(int i) {
    for (int k = 0; k < s_used_n; k++)
        if (s_used[k] == i) return true;
    return false;
}

static void mark_used(int i) {
    if (s_used_n == AJI_USED) { memmove(s_used, s_used + 1, sizeof(s_used[0]) * (AJI_USED - 1)); s_used_n--; }
    s_used[s_used_n++] = (uint16_t)i;
}

// 接龙：i 能不能接在 cur 后面。/ Chain: whether i continues cur.
static bool continues(int cur, int i) {
    if (i == cur) return false;
    if (s_rule == RULE_SOUND) return s_db.rec[i].fs == s_db.rec[cur].ls;
    return !memcmp(s_db.rec[i].w, s_db.rec[cur].w + 9, 3);
}

static id_range_t next_range(int cur) {
    return s_rule == RULE_SOUND ? range_syl(s_db.rec[cur].ls) : range_char(s_db.rec[cur].w + 9);
}

static int count_next(int cur) {
    const id_range_t r = next_range(cur);
    int n = 0;
    for (int k = r.lo; k < r.hi && n < 2; k++) n += range_at(r, k - r.lo) != cur;
    return n;
}

static bool in_cand(int i, int n) {
    for (int k = 0; k < n; k++)
        if (s_cand[k] == i) return true;
    return false;
}

static void shuffle_cand(int right_idx) {
    const int right = s_cand[right_idx];
    for (int k = 3; k > 0; k--) {
        const int j = (int)rnd((uint32_t)k + 1);
        const int t = s_cand[k];
        s_cand[k] = s_cand[j];
        s_cand[j] = t;
    }
    for (int k = 0; k < 4; k++)
        if (s_cand[k] == right) s_right = k;
}

// 接龙出题：一个正确答案 + 三个接不上的（优先含尾字的，更像）。
// Chain question: one right answer plus three that do not continue (prefer ones containing the last character).
static void ask_chain(void) {
    const id_range_t r = next_range(s_cur);
    const int span = r.hi - r.lo;
    int right = -1;
    for (int t = 0; t < 12 && right < 0; t++) {
        const int i = range_at(r, (int)rnd((uint32_t)span));
        if (i != s_cur && (!used(i) || t > 8)) right = i;
    }
    if (right < 0)
        for (int k = 0; k < span && right < 0; k++)
            if (range_at(r, k) != s_cur) right = range_at(r, k);
    s_cand[0] = right;
    int n = 1;
    // 蓄水池抽样：全库里含尾字（第二到四字）又接不上的，随机留 16 个，再从中挑。
    // Reservoir sampling: keep 16 random idioms that contain the last character (positions 2-4) but do
    // not continue it, then pick from those.
    const char* tail = s_db.rec[s_cur].w + 9;
    uint16_t pool[16];
    int pool_n = 0, seen = 0;
    for (int i = 0; i < s_db.n; i++) {
        const char* w = s_db.rec[i].w;
        if (memcmp(w + 3, tail, 3) && memcmp(w + 6, tail, 3) && memcmp(w + 9, tail, 3)) continue;
        if (i == s_cur || i == right || continues(s_cur, i)) continue;
        seen++;
        if (pool_n < 16) pool[pool_n++] = (uint16_t)i;
        else {
            const int j = (int)rnd((uint32_t)seen);
            if (j < 16) pool[j] = (uint16_t)i;
        }
    }
    for (int t = 0; t < 32 && n < 4 && pool_n; t++) {
        const int i = pool[rnd((uint32_t)pool_n)];
        // 首字尽量不同，免得四个长得一样。/ Prefer different first characters so the four do not look alike.
        bool same_head = false;
        for (int k = 1; k < n; k++) same_head |= !memcmp(s_db.rec[s_cand[k]].w, s_db.rec[i].w, 3);
        if (!in_cand(i, n) && (!same_head || t > 20)) s_cand[n++] = i;
    }
    while (n < 4) {
        const int i = (int)rnd((uint32_t)s_db.n);
        if (i != s_cur && !continues(s_cur, i) && !in_cand(i, n)) s_cand[n++] = i;
    }
    shuffle_cand(0);
    s_picked = -1;
}

// 猜词出题：目标 + 三个同首字的（不够就随便补）。/ Guess question: target plus three with the same first character.
static void ask_guess(void) {
    int target = -1;
    id_range_t r = { 0, 0, false };
    for (int t = 0; t < 40; t++) {
        target = (int)rnd((uint32_t)s_db.n);
        r = range_char(s_db.rec[target].w);
        if (r.hi - r.lo >= 4 && !used(target)) break;
    }
    s_cur = target;
    mark_used(target);
    s_cand[0] = target;
    int n = 1;
    for (int t = 0; t < 40 && n < 4 && r.hi - r.lo > 1; t++) {
        const int i = r.lo + (int)rnd((uint32_t)(r.hi - r.lo));
        if (!in_cand(i, n)) s_cand[n++] = i;
    }
    while (n < 4) {
        const int i = (int)rnd((uint32_t)s_db.n);
        if (!in_cand(i, n)) s_cand[n++] = i;
    }
    shuffle_cand(0);
    s_picked = -1;
    db_text(target, s_py, sizeof(s_py), s_ex, sizeof(s_ex));
}

// 换一个有下文的成语当题面。/ Pick a fresh prompt idiom that can be continued.
static void pick_start(void) {
    for (int t = 0; t < 60; t++) {
        const int i = (int)rnd((uint32_t)s_db.n);
        if (!used(i) && count_next(i) > 0) { s_cur = i; break; }
    }
    mark_used(s_cur);
}

static void ask(void) {
    s_kcur = -1;
    if (s_mode == MODE_GUESS) { ask_guess(); return; }
    if (s_cur < 0 || count_next(s_cur) == 0) pick_start();
    db_text(s_cur, s_py, sizeof(s_py), s_ex, sizeof(s_ex));
    ask_chain();
}

static void new_round(void) {
    s_lives = AJI_LIVES;
    s_combo = 0;
    s_score = 0;
    s_over = s_new_best = false;
    s_cur = -1;
    s_msg[0] = 0;
    ask();
}

/* ---- 字体 / Fonts ---- */

// TF 卡上有阅读字体就用它画拼音和释义（生僻字）；返回是否切了。
// Draw pinyin and explanations with the TF reading font when present (rare characters); returns whether it switched.
static bool rf_begin(ttf_scope_t* sc) {
    if (!ttf_slot_ready(TTF_SLOT_READ) || ttf_slot_is_builtin(TTF_SLOT_READ)) return false;
    ttf_scope_begin(sc, TTF_SLOT_READ);
    return true;
}

// 去掉声调符号（内置字库没有带调字母时用）。/ Strip tone marks (when the built-in font lacks toned letters).
static void strip_tones(const char* in, char* out, size_t n) {
    static const struct { uint16_t cp; char c; } k_map[] = {
        { 0x0101, 'a' }, { 0x00E1, 'a' }, { 0x01CE, 'a' }, { 0x00E0, 'a' }, { 0x0113, 'e' }, { 0x00E9, 'e' },
        { 0x011B, 'e' }, { 0x00E8, 'e' }, { 0x012B, 'i' }, { 0x00ED, 'i' }, { 0x01D0, 'i' }, { 0x00EC, 'i' },
        { 0x014D, 'o' }, { 0x00F3, 'o' }, { 0x01D2, 'o' }, { 0x00F2, 'o' }, { 0x016B, 'u' }, { 0x00FA, 'u' },
        { 0x01D4, 'u' }, { 0x00F9, 'u' }, { 0x01D6, 'v' }, { 0x01D8, 'v' }, { 0x01DA, 'v' }, { 0x01DC, 'v' },
        { 0x00FC, 'v' }, { 0x0144, 'n' }, { 0x0148, 'n' }, { 0x01F9, 'n' }, { 0x1E3F, 'm' },
    };
    size_t o = 0;
    const unsigned char* p = (const unsigned char*)in;
    while (*p && o + 1 < n) {
        int cp = *p, len = 1;
        if (*p >= 0xE0 && p[1] && p[2]) { cp = (p[0] & 15) << 12 | (p[1] & 63) << 6 | (p[2] & 63); len = 3; }
        else if (*p >= 0xC0 && p[1]) { cp = (p[0] & 31) << 6 | (p[1] & 63); len = 2; }
        p += len;
        if (cp < 0x80) { out[o++] = (char)cp; continue; }
        for (size_t k = 0; k < sizeof(k_map) / sizeof(k_map[0]); k++)
            if (k_map[k].cp == cp) { out[o++] = k_map[k].c; break; }
    }
    out[o] = 0;
}

/* ---- 绘制 / Drawing ---- */

static void stat_box(uint8_t* fb, EpdRect r, const char* label, uint32_t v) {
    aj_card(fb, r);
    char t[16];
    snprintf(t, sizeof(t), "%lu", (unsigned long)v);
    aj_text_t(fb, r.x + 22, r.y + 12, AJ_PX_TINY, label, false, AJ_T_INK, 15);
    aj_text_fit_t(fb, r.x + 22, r.y + 42, r.width - 42, AJ_PX_H2, t, true, AJ_T_INK, 15);
}

static void center_note(uint8_t* fb, int cy, aj_icon_t icon, const char* title, const char* sub) {
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_INK, AJ_WHITE);
    aj_text_center_t(fb, AJ_W / 2, cy + 96, AJ_PX_H2, title, true, AJ_T_INK, 15);
    if (sub) aj_text_center_t(fb, AJ_W / 2, cy + 156, AJ_PX_SMALL, sub, false, AJ_T_INK, 15);
}

static void draw_prompt_card(uint8_t* fb) {
    const EpdRect c = { AJ_MARGIN, CARD_Y, FIELD_W, CARD_H };
    aj_card_dark(fb, c);
    const int x = c.x + 28, w = c.width - 6 - 56, cx = c.x + (c.width - 6) / 2;
    char word[16];
    ttf_scope_t sc;
    if (s_mode == MODE_CHAIN) {
        word_of(s_cur, word);
        aj_text_center_t(fb, cx, c.y + 22, 96, word, true, 15, 0);
        const bool rf = rf_begin(&sc);
        char py[80];
        if (rf) snprintf(py, sizeof(py), "%s", s_py);
        else strip_tones(s_py, py, sizeof(py));
        aj_text_center_t(fb, cx, c.y + 134, AJ_PX_SMALL, py, false, 15, 0);
        aj_text_wrap_t(fb, x, c.y + 182, w, AJ_PX_SMALL, 38, s_ex, 2, false, 15, 0);
        if (rf) ttf_scope_end(&sc);
    } else {
        char first[8] = { 0 };
        memcpy(first, s_db.rec[s_cur].w, 3);
        char t[24];
        snprintf(t, sizeof(t), "「%s」字开头", first);
        aj_text_center_t(fb, cx, c.y + 24, AJ_PX_H1, t, true, 15, 0);
        const bool rf = rf_begin(&sc);
        aj_text_wrap_t(fb, x, c.y + 104, w, AJ_PX_BODY, 44, s_ex, 4, false, 15, 0);
        if (rf) ttf_scope_end(&sc);
    }
}

static void render_play(uint8_t* fb) {
    char right[24];
    snprintf(right, sizeof(right), "机会 %d", s_lives);
    aj_header(fb, "成语接龙", true, right);
    const int gap = 20, bw = (FIELD_W - 2 * gap) / 3;
    stat_box(fb, (EpdRect){ AJ_MARGIN, STAT_Y, bw, STAT_H }, "得分", s_score);
    stat_box(fb, (EpdRect){ AJ_MARGIN + bw + gap, STAT_Y, bw, STAT_H }, "连击", (uint32_t)s_combo);
    stat_box(fb, (EpdRect){ AJ_MARGIN + 2 * (bw + gap), STAT_Y, bw, STAT_H },
             s_mode == MODE_CHAIN ? "最长连击" : "最高分", s_mode == MODE_CHAIN ? s_best_combo : s_best_score);
    draw_prompt_card(fb);
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, MSG_Y, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);

    char ask_s[64];
    if (s_picked >= 0) snprintf(ask_s, sizeof(ask_s), "黑框是正确答案，点任意处继续");
    else if (s_mode == MODE_GUESS) snprintf(ask_s, sizeof(ask_s), "哪个成语是这个意思？");
    else {
        char tail[4] = { 0 };
        memcpy(tail, s_db.rec[s_cur].w + 9, 3);
        if (s_rule == RULE_SOUND) snprintf(ask_s, sizeof(ask_s), "接「%s」音（%s）开头的成语", tail, s_db.syl[s_db.rec[s_cur].ls]);
        else snprintf(ask_s, sizeof(ask_s), "接「%s」字开头的成语", tail);
    }
    aj_text_center_t(fb, AJ_W / 2, ASK_Y, AJ_PX_BODY, ask_s, true, AJ_T_INK, 15);

    for (int k = 0; k < 4; k++) {
        const EpdRect r = { AJ_MARGIN, CAND_Y + k * (CAND_H + CAND_GAP), FIELD_W, CAND_H };
        s_cand_r[k] = r;
        const bool dark = s_picked >= 0 && k == s_right;
        if (dark) aj_card_dark(fb, r);
        else aj_card(fb, r);
        char w[16];
        word_of(s_cand[k], w);
        const int cx = r.x + (r.width - 6) / 2;
        aj_text_center_t(fb, cx, r.y + (r.height - 6 - AJ_PX_H1) / 2 - 4, AJ_PX_H1, w, true, dark ? 15 : 0, dark ? 0 : 15);
        if (k == s_kcur && s_picked < 0)  // 实体键光标：内圈粗框 / Key cursor: thick inner frame
            aj_round_stroke(fb, (EpdRect){ r.x + 10, r.y + 10, r.width - 26, r.height - 26 }, 0, 4, AJ_INK);
        if (s_picked >= 0 && k == s_picked && k != s_right)  // 选错的划掉 / Strike out the wrong pick
            aj_fill(fb, (EpdRect){ cx - 130, r.y + (r.height - 6) / 2 - 3, 260, 6 }, AJ_INK);
    }

    static const char* const k_mode[2] = { "玩法：接龙", "玩法：猜词" };
    static const char* const k_rule[2] = { "规则：同字", "规则：同音" };
    const int g2 = 16, w2 = (FIELD_W - 2 * g2) / 3;
    for (int k = 0; k < 3; k++) s_btn[k] = (EpdRect){ AJ_MARGIN + k * (w2 + g2), BTN_Y, w2, BTN_H };
    aj_button(fb, s_btn[0], k_mode[s_mode], false);
    if (s_mode == MODE_CHAIN) aj_button(fb, s_btn[1], k_rule[s_rule], false);
    else s_btn[1] = (EpdRect){ 0, 0, 0, 0 };
    aj_button(fb, s_btn[2], "换一题", false);

    s_again_btn = (EpdRect){ 0, 0, 0, 0 };
    if (s_over) {
        EpdRect o = { AJ_MARGIN + 40, CAND_Y - 40, FIELD_W - 80, 300 };
        aj_fill(fb, (EpdRect){ o.x - 14, o.y - 14, o.width + 28, o.height + 28 }, AJ_WHITE);
        aj_card_dark(fb, o);
        const int cx = o.x + (o.width - 6) / 2;
        aj_text_center_t(fb, cx, o.y + 30, AJ_PX_H1, "本局结束", true, 15, 0);
        char line[48];
        snprintf(line, sizeof(line), s_new_best ? "%lu 分 · 新纪录" : "%lu 分 · 最高 %lu", (unsigned long)s_score,
                 (unsigned long)s_best_score);
        aj_text_center_t(fb, cx, o.y + 106, AJ_PX_BODY, line, false, 15, 0);
        s_again_btn = (EpdRect){ o.x + 60, o.y + 176, o.width - 126, 88 };
        aj_button(fb, s_again_btn, "再来一局", false);
    }
}

// 进度条：3px 框 + 实心填充。/ Meter: 3px frame and solid fill.
static void meter(uint8_t* fb, EpdRect r, int pct) {
    aj_fill(fb, r, AJ_INK);
    aj_fill(fb, (EpdRect){ r.x + 3, r.y + 3, r.width - 6, r.height - 6 }, AJ_WHITE);
    const int w = (r.width - 10) * (pct > 100 ? 100 : pct) / 100;
    if (w > 0) aj_fill(fb, (EpdRect){ r.x + 5, r.y + 5, w, r.height - 10 }, AJ_INK);
}

static void render_other(uint8_t* fb) {
    aj_header(fb, "成语接龙", true, NULL);
    const EpdRect b = { AJ_MARGIN, AJ_H - 190, FIELD_W, 100 };
    s_main_btn = b;
    if (s_view == V_NODATA || s_view == V_NO_WIFI) {
        center_note(fb, 330, AJ_ICON_LIBRARY, "还没有成语库", "约 2.5 MB，存到 TF 卡 games 文件夹");
        aj_text_center_t(fb, AJ_W / 2, 590, AJ_PX_TINY, "数据：chinese-xinhua（MIT）", false, AJ_T_INK, 15);
        if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, 680, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
        aj_card_dark(fb, b);
        aj_text_center_t(fb, b.x + (b.width - 6) / 2, b.y + (b.height - 6 - AJ_PX_BODY) / 2 - 3, AJ_PX_BODY,
                         s_view == V_NO_WIFI ? "去配置 Wi-Fi" : "下载成语库", true, 15, 0);
        return;
    }
    if (s_view == V_CONNECTING) center_note(fb, AJ_H / 2 - 220, AJ_ICON_WIFI, "正在连接 Wi-Fi", "成语库");
    else {
        char sub[24];
        snprintf(sub, sizeof(sub), "线路 %d", s_mirror + 1);
        center_note(fb, AJ_H / 2 - 220, AJ_ICON_LIBRARY, "下载成语库", sub);
        const uint64_t total = s_total ? s_total : (uint64_t)AJI_KB * 1024u;
        int pct = total ? (int)(s_done * 100 / total) : 0;
        if (pct > 100) pct = 100;
        const int y = AJ_H / 2 + 30;
        meter(fb, (EpdRect){ AJ_MARGIN + 40, y, FIELD_W - 80, 24 }, pct);
        char t[48];
        snprintf(t, sizeof(t), "%u KB（%d%%）", (unsigned)(s_done / 1024), pct);
        aj_text_center_t(fb, AJ_W / 2, y + 44, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
        s_drawn_pct = pct;
    }
    aj_button(fb, b, s_cancel ? "正在取消…" : "取消", false);
}

static void id_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    if (s_view == V_PLAY) render_play(fb);
    else render_other(fb);
}

/* ---- 下载 / Download ---- */

static bool on_progress(uint64_t done, uint64_t total, void* user) {
    (void)user;
    s_done = done;
    s_total = total;
    return !s_cancel;
}

static void worker(void* arg) {
    (void)arg;
    while (!s_quit) {
        if (!s_start) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        s_start = false;
        mkdir(AJI_DIR, 0775);
        static const char* const k_fmt[3] = {
            "https://cdn.jsdelivr.net/gh/%s@%s/idioms/idioms.bin",
            "https://fastly.jsdelivr.net/gh/%s@%s/idioms/idioms.bin",
            "https://raw.githubusercontent.com/%s/%s/idioms/idioms.bin",
        };
        esp_err_t err = ESP_FAIL;
        for (int m = 0; m < 3 && !s_cancel; m++) {
            char url[160];
            snprintf(url, sizeof(url), k_fmt[m], AJI_DL_REPO, AJI_DL_REF);
            s_mirror = m;
            s_done = 0;
            err = ajie_https_download(url, AJI_PATH, s_free, on_progress, NULL);
            if (err == ESP_OK || err == ESP_ERR_INVALID_STATE || err == ESP_ERR_NO_MEM) break;
            ESP_LOGW(TAG, "mirror %d failed: %s", m, esp_err_to_name(err));
        }
        if (s_cancel && err != ESP_OK) err = ESP_ERR_INVALID_STATE;
        s_result = err;
        s_finished = true;
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static void stop_net(void) {
    s_quit = true;
    s_cancel = true;
    s_start = false;
    // 等工作任务收尾（最多 20 秒）再断网。/ Wait for the worker (up to 20 s) before disconnecting.
    for (int i = 0; i < 200 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_net) ajie_session_end();
    s_net = false;
}

static void begin_download(void) {
    read_pico_sd_info_t sd = { 0 };
    read_pico_sd_get_info(&sd);
    if (!sd.mounted) { snprintf(s_msg, sizeof(s_msg), "没有 TF 卡，成语库要存在卡上"); return; }
    if (sd.free_bytes < 8u * 1024u * 1024u) { snprintf(s_msg, sizeof(s_msg), "TF 卡空间不足"); return; }
    s_free = sd.free_bytes;
    s_msg[0] = 0;
    s_cancel = s_finished = s_start = s_quit = false;
    s_done = s_total = 0;
    s_mirror = 0;
    if (!s_net) {
        const aj_net_state_t n = ajie_session_begin();
        if (n == AJ_NET_NO_WIFI) { s_view = V_NO_WIFI; snprintf(s_msg, sizeof(s_msg), "还没有配置 Wi-Fi"); return; }
        if (n == AJ_NET_FAILED) { snprintf(s_msg, sizeof(s_msg), "无法启动 Wi-Fi，稍后再试"); ajie_session_end(); return; }
        s_net = true;
    }
    s_view = V_CONNECTING;
}

/* ---- 操作 / Actions ---- */

static void answer_right(void) {
    s_combo++;
    const int mult = s_combo < 5 ? s_combo : 5;
    s_score += (uint32_t)(10 * mult);
    if (s_combo > s_best_combo) s_best_combo = (uint16_t)s_combo;
    if (s_score > s_best_score) { s_best_score = s_score; s_new_best = true; }
    char w[16];
    word_of(s_cand[s_right], w);
    if (s_combo > 1) snprintf(s_msg, sizeof(s_msg), "答对「%s」 连击 %d  +%d", w, s_combo, 10 * mult);
    else snprintf(s_msg, sizeof(s_msg), "答对「%s」  +%d", w, 10 * mult);
    if (s_mode == MODE_CHAIN) {
        s_cur = s_cand[s_right];
        mark_used(s_cur);
        if (!count_next(s_cur)) {
            snprintf(s_msg, sizeof(s_msg), "「%s」接不下去了，换一个", w);
            s_cur = -1;
        }
    }
    ask();
}

// 错题揭晓后继续：接龙用正确答案接着往下。/ Continue after a reveal: in Chain the right answer carries on.
static void after_reveal(void) {
    s_msg[0] = 0;
    if (s_lives <= 0) {
        s_over = true;
        save_prefs();
        return;
    }
    if (s_mode == MODE_CHAIN) {
        s_cur = s_cand[s_right];
        mark_used(s_cur);
        if (!count_next(s_cur)) s_cur = -1;
    }
    ask();
}

static app_redraw_t play_gesture(app_ctx_t* ctx, int x, int y) {
    if (s_over) {
        if (!ui_rect_hit(s_again_btn, x, y)) return APP_REDRAW_NONE;
        new_round();
        return APP_REDRAW_PAGE;
    }
    if (s_picked >= 0) { after_reveal(); return APP_REDRAW_PAGE; }
    for (int k = 0; k < 4; k++) {
        if (!ui_rect_hit(s_cand_r[k], x, y)) continue;
        if (k == s_right) { answer_right(); return APP_REDRAW_PAGE; }
        s_picked = k;
        s_lives--;
        s_combo = 0;
        char w[16];
        word_of(s_cand[s_right], w);
        snprintf(s_msg, sizeof(s_msg), s_lives > 0 ? "答错了，应该是「%s」" : "机会用完了，应该是「%s」", w);
        if (s_best_score) save_prefs();
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_btn[0], x, y)) {
        s_mode = s_mode == MODE_CHAIN ? MODE_GUESS : MODE_CHAIN;
        save_prefs();
        new_round();
        return APP_REDRAW_PAGE;
    }
    if (s_btn[1].width && ui_rect_hit(s_btn[1], x, y)) {
        s_rule = s_rule == RULE_CHAR ? RULE_SOUND : RULE_CHAR;
        save_prefs();
        s_msg[0] = 0;
        ask();
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_btn[2], x, y)) {
        // 换题不扣机会，但连击清零。/ Skipping costs no chance but resets the combo.
        s_combo = 0;
        s_cur = -1;
        snprintf(s_msg, sizeof(s_msg), "换了一题，连击清零");
        ask();
        return APP_REDRAW_PAGE;
    }
    (void)ctx;
    return APP_REDRAW_NONE;
}

static app_redraw_t id_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) {
        if (s_view == V_CONNECTING || s_view == V_DOWNLOAD) {
            s_cancel = true;
            return APP_REDRAW_PAGE;
        }
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    switch (s_view) {
        case V_PLAY: return play_gesture(ctx, x, y);
        case V_NODATA:
            if (!ui_rect_hit(s_main_btn, x, y)) return APP_REDRAW_NONE;
            begin_download();
            return APP_REDRAW_PAGE;
        case V_NO_WIFI:
            if (!ui_rect_hit(s_main_btn, x, y)) return APP_REDRAW_NONE;
            app_transfer_open_wifi_setup();
            ctx->request_app = &app_transfer;
            return APP_REDRAW_NONE;
        default:
            if (!ui_rect_hit(s_main_btn, x, y) || s_cancel) return APP_REDRAW_NONE;
            s_cancel = true;
            return APP_REDRAW_PAGE;
    }
}

static app_redraw_t id_tick(app_ctx_t* ctx) {
    if (s_view == V_CONNECTING) {
        const aj_net_state_t n = ajie_session_poll();
        if (n == AJ_NET_FAILED || s_cancel) {
            ajie_session_end();
            s_net = false;
            s_view = V_NODATA;
            snprintf(s_msg, sizeof(s_msg), "%s", s_cancel ? "已取消下载" : "Wi-Fi 连接失败，稍后再试");
            s_cancel = false;
            return APP_REDRAW_PAGE;
        }
        if (n != AJ_NET_READY) return APP_REDRAW_NONE;
        // 工作任务等 Wi-Fi 起来再建（Wi-Fi 初始化要内部内存）。/ Create the worker after Wi-Fi is up.
        if (!s_task && xTaskCreatePinnedToCore(worker, "idiomdl", 10240, NULL, 4, &s_task, 1) != pdPASS) {
            s_task = NULL;
            s_view = V_NODATA;
            snprintf(s_msg, sizeof(s_msg), "内存不足，无法下载");
            return APP_REDRAW_PAGE;
        }
        s_start = true;
        s_view = V_DOWNLOAD;
        s_drawn_pct = 0;
        s_drawn_ms = ctx->now_ms;
        return APP_REDRAW_PAGE;
    }
    if (s_view != V_DOWNLOAD) return APP_REDRAW_NONE;
    if (s_finished) {
        s_finished = false;
        const esp_err_t err = s_result;
        s_cancel = false;
        stop_net();
        if (err == ESP_OK && db_open()) {
            s_view = V_PLAY;
            new_round();
            snprintf(s_msg, sizeof(s_msg), "成语库已下载，共 %d 条", s_db.n);
            return APP_REDRAW_FULL;
        }
        s_view = V_NODATA;
        if (err == ESP_OK) snprintf(s_msg, sizeof(s_msg), "下载的文件不对，再试一次");
        else if (err == ESP_ERR_INVALID_STATE) snprintf(s_msg, sizeof(s_msg), "已取消下载");
        else if (err == ESP_ERR_NO_MEM) snprintf(s_msg, sizeof(s_msg), "TF 卡空间不足或写入失败");
        else snprintf(s_msg, sizeof(s_msg), "下载失败，换了几条线路都不行");
        return APP_REDRAW_FULL;
    }
    // 墨水屏刷新慢：进度每变 5% 且隔 1.5 秒才重画。/ Redraw on 5% steps at most every 1.5 s.
    const uint64_t total = s_total ? s_total : (uint64_t)AJI_KB * 1024u;
    const int pct = total ? (int)(s_done * 100 / total) : 0;
    if (pct - s_drawn_pct >= 5 && ctx->now_ms - s_drawn_ms >= 1500 && !(ctx->touch && ctx->touch->touched)) {
        s_drawn_ms = ctx->now_ms;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

/* ---- 生命周期 / Lifecycle ---- */

static void id_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    static bool s_loaded;
    if (!s_loaded) { s_loaded = true; load_prefs(); }
    s_cancel = s_quit = s_finished = s_start = false;
    s_msg[0] = 0;
    if (db_open()) {
        s_view = V_PLAY;
        // 重新打开词库后记录号可能变了，从新一局开始。/ Record ids may change after reopening; start a new round.
        new_round();
    } else {
        s_view = V_NODATA;
    }
}

static void id_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    stop_net();
    save_prefs();
    db_close();
}

static void id_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    stop_net();
    db_close();
    s_view = V_NODATA;
    snprintf(s_msg, sizeof(s_msg), "TF 卡不可用");
}

// 实体键：左右移动候选光标（粗内框），中 = 确认；答完后中 = 继续；结束后中 = 再来一局；没有光标时落到全局。
// Hardware keys: left/right move the candidate cursor (thick inner frame), middle = confirm; after an answer middle continues;
// when over middle starts again; with no cursor and no pending action the keys fall to global. Power key: click = confirm/continue.
static app_redraw_t id_key(app_ctx_t* ctx, int key) {
    if (s_view != V_PLAY) return APP_REDRAW_NONE;
    if (s_over) return key == UI_KEY_2 ? play_gesture(ctx, s_again_btn.x + s_again_btn.width / 2, s_again_btn.y + s_again_btn.height / 2) : APP_REDRAW_NONE;
    if (s_picked >= 0) return key == UI_KEY_2 ? play_gesture(ctx, 0, 0) : APP_REDRAW_NONE;
    if (key == UI_KEY_1) { s_kcur = s_kcur < 0 ? 0 : (s_kcur + 3) % 4; return APP_REDRAW_PAGE; }
    if (key == UI_KEY_3) { s_kcur = (s_kcur + 1) % 4; return APP_REDRAW_PAGE; }
    if (key == UI_KEY_2 && s_kcur >= 0)
        return play_gesture(ctx, s_cand_r[s_kcur].x + s_cand_r[s_kcur].width / 2, s_cand_r[s_kcur].y + s_cand_r[s_kcur].height / 2);
    return APP_REDRAW_NONE;
}
static bool id_pwant(void) { return ajie_prefs_pwr_turn() && s_view == V_PLAY && (s_over || s_picked >= 0 || s_kcur >= 0); }
static app_redraw_t id_pclick(app_ctx_t* ctx, int dir) {
    if (dir > 0) return id_key(ctx, UI_KEY_2);
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_idioms = {
    .nav_keys = true,
    .on_key = id_key,
    .wants_power_clicks = id_pwant,
    .on_power_click = id_pclick,
    .title = "成语接龙 Idioms",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = id_enter,
    .on_exit = id_exit,
    .on_media_lost = id_media_lost,
    .render = id_render,
    .on_gesture = id_gesture,
    .on_tick = id_tick,
    .area_hint = NULL,
};
