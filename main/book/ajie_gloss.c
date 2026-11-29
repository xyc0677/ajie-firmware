/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 生词释义词表，见 ajie_gloss.h。/ AJie gloss word table; see ajie_gloss.h.
 */
#include "ajie_gloss.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ajie_highlights.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#ifndef AJ_GLOSS_DIR
#define AJ_GLOSS_DIR "/sdcard/words"
#endif
#define SLOTS 32768u                 // 2 的幂 / Power of two
#define ARENA (1200u * 1024u)        // 词与释义的存放区 / Words and meanings
#define MEAN_MAX 21                  // 短释义字节（约 7 个汉字）/ Short meaning bytes (~7 CJK chars)
#define PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

static const char* TAG = "ajgloss";
static uint32_t* s_slot;             // 0 空；否则 arena 偏移 + 1 / 0 empty; otherwise arena offset + 1
static char* s_arena;
static size_t s_used;
static int s_hard;

static uint32_t fnv(const char* s) {
    uint32_t h = 2166136261u;
    while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
    return h;
}
// 找词的槽；没有返回空槽。/ Find the word's slot, or the empty slot where it would go.
static uint32_t* slot_for(const char* w) {
    uint32_t i = fnv(w) & (SLOTS - 1);
    for (unsigned k = 0; k < SLOTS; ++k, i = (i + 1) & (SLOTS - 1)) {
        if (!s_slot[i] || !strcmp(s_arena + s_slot[i] - 1, w)) return &s_slot[i];
    }
    return NULL;
}
// 存“词\0释义\0”；easy 词释义为空。/ Store "word\0meaning\0"; easy words have an empty meaning.
static void put(const char* w, const char* mean) {
    uint32_t* sl = slot_for(w);
    if (!sl) return;
    if (*sl) return;  // 先到先得：简单词先装，难词不覆盖 / First wins: easy books load first
    size_t wl = strlen(w), ml = strlen(mean);
    if (s_used + wl + ml + 2 > ARENA) return;
    memcpy(s_arena + s_used, w, wl + 1);
    memcpy(s_arena + s_used + wl + 1, mean, ml + 1);
    *sl = (uint32_t)s_used + 1;
    s_used += wl + ml + 2;
    if (ml) ++s_hard;
}

void ajie_gloss_short(const char* m, char* out, size_t max) {
    out[0] = 0;
    if (!m || max < 2) return;
    // 跳过词性 "vt. " 之类。/ Skip a part of speech such as "vt. ".
    const char* p = m;
    while (*p == ' ') ++p;
    const char* q = p;
    while (*q >= 'a' && *q <= 'z') ++q;
    if (q > p && *q == '.') { p = q + 1; while (*p == ' ') ++p; }
    size_t n = 0;
    while (p[n] && n + 1 < max) {
        unsigned char c = (unsigned char)p[n];
        if (c == ',' || c == ';' || c == '\t' || c == '\n' || c == '(' || (c == '\\' && p[n + 1] == 'n')) break;
        // ，；（ 在 UTF-8 里是 EF BC 8C / EF BC 9B / EF BC 88。/ Full-width comma, semicolon, parenthesis.
        if (c == 0xef && (unsigned char)p[n + 1] == 0xbc &&
            ((unsigned char)p[n + 2] == 0x8c || (unsigned char)p[n + 2] == 0x9b || (unsigned char)p[n + 2] == 0x88)) break;
        if (c == 0xe3 && (unsigned char)p[n + 1] == 0x80 && (unsigned char)p[n + 2] == 0x81) break;  // 、
        size_t step = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (n + step + 1 > max) break;
        n += step;
    }
    memcpy(out, p, n);
    while (n && out[n - 1] == ' ') --n;
    out[n] = 0;
}

static bool word_ok(const char* w) {
    size_t n = 0;
    for (; w[n]; ++n) if (!isalpha((unsigned char)w[n]) && w[n] != '-') return false;
    return n >= 3 && n < 40;
}
static void load_book(const char* name, bool hard, char* line, size_t cap) {
    char path[160];
    snprintf(path, sizeof(path), AJ_GLOSS_DIR "/%s", name);
    FILE* f = fopen(path, "rb");
    if (!f) return;
    while (fgets(line, (int)cap, f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        char* t1 = strchr(line, '\t');
        if (!t1) continue;
        *t1 = 0;
        for (char* c = line; *c; ++c) *c = (char)tolower((unsigned char)*c);
        if (!word_ok(line)) continue;
        if (!hard) { put(line, ""); continue; }
        char* t2 = strchr(t1 + 1, '\t');
        if (!t2) continue;
        char* t3 = strchr(t2 + 1, '\t');
        if (t3) *t3 = 0;
        char mean[MEAN_MAX + 1];
        ajie_gloss_short(t2 + 1, mean, sizeof(mean));
        if (mean[0]) put(line, mean);
    }
    fclose(f);
}

int ajie_gloss_load(void) {
    if (s_slot) return s_hard;
    s_slot = heap_caps_calloc(SLOTS, sizeof(*s_slot), PSRAM);
    s_arena = heap_caps_malloc(ARENA, PSRAM);
    char* line = heap_caps_malloc(1024, PSRAM);
    if (!s_slot || !s_arena || !line) { free(line); ajie_gloss_free(); return 0; }
    s_used = 0; s_hard = 0;
    // 简单词先装（释义留空），难词书里再出现就不收。/ Easy books first (empty meanings); hard books skip them.
    static const char* const easy[] = { "zhongkao.tsv", "gaokao.tsv", "cet4.tsv" };
    static const char* const hard[] = { "cet6.tsv", "kaoyan.tsv", "ielts.tsv", "toefl.tsv", "gre.tsv" };
    for (size_t i = 0; i < sizeof(easy) / sizeof(easy[0]); ++i) load_book(easy[i], false, line, 1024);
    for (size_t i = 0; i < sizeof(hard) / sizeof(hard[0]); ++i) load_book(hard[i], true, line, 1024);
    free(line);
    ESP_LOGI(TAG, "gloss words hard=%d arena=%u", s_hard, (unsigned)s_used);
    if (!s_hard) { ajie_gloss_free(); return 0; }
    return s_hard;
}
void ajie_gloss_free(void) {
    free(s_slot); free(s_arena);
    s_slot = NULL; s_arena = NULL; s_used = 0; s_hard = 0;
}
bool ajie_gloss_ready(void) { return s_slot && s_hard; }

static const char* find(const char* w) {
    uint32_t* sl = slot_for(w);
    if (!sl || !*sl) return NULL;
    const char* e = s_arena + *sl - 1;
    return e + strlen(e) + 1;
}
bool ajie_gloss_word(const char* word, char* mean, size_t cap) {
    if (!ajie_gloss_ready() || !cap) return false;
    char forms[6][64];
    int n = ajie_word_forms(word, forms, 6);
    for (int i = 0; i < n; ++i) {
        const char* m = find(forms[i]);
        if (!m) continue;
        if (!m[0]) return false;  // 简单词 / Easy word
        snprintf(mean, cap, "%s", m);
        return true;
    }
    return false;
}

size_t ajie_gloss_paragraph(const char* text, size_t lo, size_t hi, char* out, size_t cap, void* user) {
    (void)user;
    if (!ajie_gloss_ready() || !text || hi <= lo || cap < 32) return 0;
    size_t o = 0;
    int shown = 0;
    uint32_t seen[8];
    for (size_t i = lo; i < hi && shown < 6;) {
        if (!isalpha((unsigned char)text[i])) { ++i; continue; }
        size_t j = i;
        while (j < hi && (isalpha((unsigned char)text[j]) || text[j] == '-' || text[j] == '\'')) ++j;
        size_t n = j - i;
        char w[48];
        if (n >= 4 && n < sizeof(w) && (i == lo || (unsigned char)text[i - 1] < 0x80)) {
            memcpy(w, text + i, n);
            w[n] = 0;
            for (size_t k = 0; k < n; ++k) w[k] = (char)tolower((unsigned char)w[k]);
            uint32_t h = fnv(w);
            bool dup = false;
            for (int k = 0; k < shown; ++k) if (seen[k] == h) dup = true;
            char mean[MEAN_MAX + 8];
            if (!dup && ajie_gloss_word(w, mean, sizeof(mean))) {
                char item[96];
                int len = snprintf(item, sizeof(item), "%s%s %s", shown ? "  ·  " : "", w, mean);
                if (len < 0 || o + (size_t)len + 1 >= cap) break;
                memcpy(out + o, item, (size_t)len);
                o += (size_t)len;
                seen[shown++] = h;
            }
        }
        i = j;
    }
    if (o < cap) out[o] = 0;
    return o;
}
