/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 拼音输入法引擎，见 ajie_ime.h。/ Pinyin input-method engine, see ajie_ime.h.
 */
#include "ajie_ime.h"

#include <stdint.h>
#include <string.h>

#include "ajie_ime_table.inc"

typedef struct {
    uint16_t cp;       ///< 汉字码点 / Code point
    uint8_t consume;   ///< 选它要吃掉的拼音字母数 / Pinyin letters consumed when picked
} cand_t;

static char s_py[AJ_IME_PY_MAX + 1];
static size_t s_len;
static cand_t s_cand[AJ_IME_CAND_MAX];
static int s_ncand;

static const char* syl_name(int i) { return k_ime_names + k_ime_name_off[i]; }

// 音节表按字典序，二分找 s[0..n) 的精确下标；找不到返回 -1。/ Binary search the sorted syllable table; -1 when absent.
static int syl_find(const char* s, size_t n) {
    int lo = 0, hi = AJ_IME_SYL_N - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const char* name = syl_name(mid);
        const size_t nl = strlen(name);
        const size_t m = nl < n ? nl : n;
        int c = memcmp(name, s, m);
        if (c == 0) c = nl < n ? -1 : nl > n ? 1 : 0;
        if (c == 0) return mid;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

// 第一个以 s[0..n) 为前缀的音节下标（没有则返回 AJ_IME_SYL_N）。/ First syllable that starts with s[0..n).
static int syl_first_with_prefix(const char* s, size_t n) {
    int lo = 0, hi = AJ_IME_SYL_N;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        const char* name = syl_name(mid);
        const size_t nl = strlen(name);
        const size_t m = nl < n ? nl : n;
        int c = memcmp(name, s, m);
        if (c == 0 && nl < n) c = -1;
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return lo;
}

static void add_syllable(int si, uint8_t consume) {
    for (unsigned k = k_ime_off[si]; k < k_ime_off[si + 1] && s_ncand < AJ_IME_CAND_MAX; k++) {
        const uint16_t cp = k_ime_chars[k];
        bool dup = false;
        for (int j = 0; j < s_ncand; j++) if (s_cand[j].cp == cp) { dup = true; break; }
        if (dup) continue;
        s_cand[s_ncand].cp = cp;
        s_cand[s_ncand].consume = consume;
        s_ncand++;
    }
}

static void rebuild(void) {
    s_ncand = 0;
    if (!s_len) return;
    // 1) 各个音节前缀，长的在前。/ Syllable prefixes, longest first.
    size_t max = s_len < 6 ? s_len : 6;
    for (size_t l = max; l >= 1; l--) {
        const int si = syl_find(s_py, l);
        if (si >= 0) add_syllable(si, (uint8_t)l);
        if (l == 1) break;
    }
    // 2) 以整个输入串为前缀的音节（补全），整串吃掉。/ Completions: syllables the whole buffer is a prefix of.
    if (s_len <= 5) {
        for (int si = syl_first_with_prefix(s_py, s_len); si < AJ_IME_SYL_N; si++) {
            const char* name = syl_name(si);
            if (strncmp(name, s_py, s_len) != 0) break;
            if (strlen(name) == s_len) continue;  // 精确音节已在上面。/ The exact syllable is above.
            add_syllable(si, (uint8_t)s_len);
        }
    }
}

void ajie_ime_reset(void) {
    s_len = 0;
    s_py[0] = 0;
    s_ncand = 0;
}

bool ajie_ime_push(char c) {
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c < 'a' || c > 'z' || s_len >= AJ_IME_PY_MAX) return false;
    s_py[s_len++] = c;
    s_py[s_len] = 0;
    rebuild();
    return true;
}

bool ajie_ime_backspace(void) {
    if (!s_len) return false;
    s_py[--s_len] = 0;
    rebuild();
    return true;
}

const char* ajie_ime_pinyin(void) { return s_py; }
size_t ajie_ime_pinyin_len(void) { return s_len; }
int ajie_ime_count(void) { return s_ncand; }
bool ajie_ime_valid(void) { return s_ncand > 0; }

static int utf8_of(uint16_t cp, char* out) {
    if (cp < 0x80) { out[0] = (char)cp; out[1] = 0; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); out[2] = 0; return 2; }
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    out[3] = 0;
    return 3;
}

int ajie_ime_get(int index, char* out) {
    if (!out) return 0;
    out[0] = 0;
    if (index < 0 || index >= s_ncand) return 0;
    return utf8_of(s_cand[index].cp, out);
}

int ajie_ime_pick(int index, char* out) {
    if (!out) return 0;
    out[0] = 0;
    if (index < 0 || index >= s_ncand) return 0;
    const int n = utf8_of(s_cand[index].cp, out);
    const size_t eat = s_cand[index].consume < s_len ? s_cand[index].consume : s_len;
    memmove(s_py, s_py + eat, s_len - eat + 1);
    s_len -= eat;
    rebuild();
    return n;
}

#ifdef AJIE_IME_HOST_TEST
// 主机测试用：检查字表自身（音节严格升序、偏移单调、码点在 GB2312 汉字范围内）。/ Host test: check the table itself.
int ajie_ime_selftest_table(void) {
    for (int i = 1; i < AJ_IME_SYL_N; i++) if (strcmp(syl_name(i - 1), syl_name(i)) >= 0) return 1;
    for (int i = 0; i < AJ_IME_SYL_N; i++) if (k_ime_off[i] >= k_ime_off[i + 1]) return 2;
    if (k_ime_off[AJ_IME_SYL_N] != AJ_IME_CHAR_N) return 3;
    for (int i = 0; i < AJ_IME_CHAR_N; i++) if (k_ime_chars[i] < 0x4E00 || k_ime_chars[i] > 0x9FFF) return 4;
    return 0;
}
#endif
