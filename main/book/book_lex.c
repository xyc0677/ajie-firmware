/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 中日文取词，说明见 book_lex.h。成语库格式见 tools/gen_ajie_idioms.py。
 * AJie CJK word picking; see book_lex.h. The idiom file format is described in tools/gen_ajie_idioms.py.
 */
#include "book_lex.h"

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ajie_words.h"

#ifndef BOOK_LEX_IDIOMS
#define BOOK_LEX_IDIOMS "/sdcard/games/idioms.bin"
#endif
#ifndef BOOK_LEX_WORDS_DIR
#define BOOK_LEX_WORDS_DIR AJW_DIR
#endif

#define LEX_BACK 3        // 起点最多往前几个字符 / How many characters back a word may start
#define LEX_LINE 2048
#define IDI_REC 20

/* ---- UTF-8 ---- */

static size_t cp_len(unsigned char c) { return c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4; }
static uint32_t cp_at(const char* s, size_t len, size_t off) {
    const unsigned char* p = (const unsigned char*)s + off;
    size_t n = cp_len(p[0]);
    if (off + n > len) return 0;
    if (n == 1) return p[0];
    if (n == 2) return (uint32_t)(p[0] & 31) << 6 | (p[1] & 63);
    if (n == 3) return (uint32_t)(p[0] & 15) << 12 | (uint32_t)(p[1] & 63) << 6 | (p[2] & 63);
    return (uint32_t)(p[0] & 7) << 18 | (uint32_t)(p[1] & 63) << 12 | (uint32_t)(p[2] & 63) << 6 | (p[3] & 63);
}
static size_t prev_off(const char* s, size_t off) {
    if (!off) return 0;
    do --off; while (off && ((unsigned char)s[off] & 0xc0) == 0x80);
    return off;
}

static bool is_hira(uint32_t c) { return c >= 0x3041 && c <= 0x309f; }
static bool is_kata(uint32_t c) { return (c >= 0x30a1 && c <= 0x30ff) || c == 0x30fc || (c >= 0x31f0 && c <= 0x31ff); }
static bool is_kanji(uint32_t c) { return (c >= 0x4e00 && c <= 0x9fff) || (c >= 0x3400 && c <= 0x4dbf) || c == 0x3005; }

bool book_lex_has_kana(const char* ctx, size_t len) {
    for (size_t i = 0; i < len;) {
        size_t n = cp_len((unsigned char)ctx[i]);
        if (i + n > len) break;
        uint32_t c = cp_at(ctx, len, i);
        if (is_hira(c) || (is_kata(c) && c != 0x30fc)) return true;
        i += n;
    }
    return false;
}

/* ---- 成语库 / Idiom file ---- */

typedef struct {
    FILE* f;
    uint32_t n, text_off, rec_base;
} idi_t;

static bool idi_open(idi_t* d) {
    d->f = fopen(BOOK_LEX_IDIOMS, "rb");
    if (!d->f) return false;
    uint8_t h[16];
    if (fread(h, 1, 16, d->f) != 16 || memcmp(h, "AJID", 4)) { fclose(d->f); d->f = NULL; return false; }
    const uint32_t syl = h[6] | (uint32_t)h[7] << 8;
    d->n = h[8] | (uint32_t)h[9] << 8 | (uint32_t)h[10] << 16 | (uint32_t)h[11] << 24;
    d->text_off = h[12] | (uint32_t)h[13] << 8 | (uint32_t)h[14] << 16 | (uint32_t)h[15] << 24;
    d->rec_base = 16 + syl * 8;
    return d->n > 0 && d->n < 200000;
}

// 第一个首字不小于 key 的记录号。/ Index of the first record whose first character is not below key.
static uint32_t idi_first(idi_t* d, const unsigned char key[3]) {
    uint32_t lo = 0, hi = d->n;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        unsigned char w[3];
        if (fseek(d->f, (long)(d->rec_base + mid * IDI_REC), SEEK_SET) != 0 || fread(w, 1, 3, d->f) != 3) return d->n;
        if (memcmp(w, key, 3) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

// 读第 rec 条的拼音和释义。/ Read the pinyin and explanation of record rec.
static void idi_text(idi_t* d, uint32_t rec, char* phon, size_t pn, char* mean, size_t mn) {
    uint8_t r[IDI_REC];
    if (phon && pn) phon[0] = 0;
    if (mean && mn) mean[0] = 0;
    if (fseek(d->f, (long)(d->rec_base + rec * IDI_REC), SEEK_SET) != 0 || fread(r, 1, IDI_REC, d->f) != IDI_REC) return;
    const uint32_t off = r[16] | (uint32_t)r[17] << 8 | (uint32_t)r[18] << 16 | (uint32_t)r[19] << 24;
    char buf[256];
    if (fseek(d->f, (long)(d->text_off + off), SEEK_SET) != 0) return;
    size_t got = fread(buf, 1, sizeof(buf) - 1, d->f);
    buf[got] = 0;
    char* tab = strchr(buf, '\t');
    if (tab) *tab = 0;
    if (phon && pn) snprintf(phon, pn, "%s", buf);
    if (tab && mean && mn) snprintf(mean, mn, "%s", tab + 1);
}

// text 起始处是不是一个成语；是则返回记录号，否则 UINT32_MAX。/ Does an idiom start at text; its record or UINT32_MAX.
static uint32_t idi_match(idi_t* d, const char* text, size_t avail) {
    if (avail < 12) return UINT32_MAX;
    unsigned char key[3] = { (unsigned char)text[0], (unsigned char)text[1], (unsigned char)text[2] };
    for (uint32_t i = idi_first(d, key); i < d->n; ++i) {
        uint8_t r[12];
        if (fseek(d->f, (long)(d->rec_base + i * IDI_REC), SEEK_SET) != 0 || fread(r, 1, 12, d->f) != 12) break;
        if (memcmp(r, key, 3) != 0) break;  // 首字不同了 / The first character changed
        if (memcmp(r, text, 12) == 0) return i;
    }
    return UINT32_MAX;
}

/* ---- 日语词书 / Japanese word books ---- */

static bool ja_header(FILE* f) {
    char head[512];
    size_t n = fread(head, 1, sizeof(head) - 1, f);
    head[n] = 0;
    rewind(f);
    return strstr(head, "lang: ja") || strstr(head, "lang:ja");
}

typedef struct { char* line; size_t hl; size_t start; bool found; } ja_best_t;

// 解析最佳行里的读音与释义。/ Parse the best line into reading and meaning.
static void ja_fill(char* line, char* phon, size_t pn, char* mean, size_t mn) {
    if (phon && pn) phon[0] = 0;
    if (mean && mn) mean[0] = 0;
    ajw_card_t* card = malloc(sizeof(*card));
    if (!card) return;
    if (ajw_parse_line(line, card)) {
        if (phon && pn) snprintf(phon, pn, "%s", card->phon);
        if (mean && mn) {
            size_t o = 0;
            for (const char* s = card->mean; *s && o + 4 < mn; ++s) {
                if (*s == '\n') { memcpy(mean + o, "；", 3); o += 3; }
                else mean[o++] = *s;
            }
            mean[o] = 0;
        }
    }
    free(card);
}

// 扫日语词书：starts[] 是候选起点（字符边界），找覆盖 at 的最长词。exact 非空时只比整词。
// Scan the Japanese books: starts[] are candidate starts; the longest word covering at wins. A non-NULL exact compares whole words.
static bool ja_scan(const char* ctx, size_t len, const size_t* starts, int ns, size_t at, const char* exact,
                    size_t* lo, size_t* hi, char* phon, size_t pn, char* mean, size_t mn) {
    DIR* dir = opendir(BOOK_LEX_WORDS_DIR);
    if (!dir) return false;
    char* line = malloc(LEX_LINE);
    char* best = malloc(LEX_LINE);
    if (!line || !best) { free(line); free(best); closedir(dir); return false; }
    size_t best_hl = 0, best_start = 0;
    bool found = false;
    struct dirent* ent;
    while ((ent = readdir(dir))) {
        if (ent->d_name[0] == '.') continue;
        const char* ext = strrchr(ent->d_name, '.');
        if (!ext || (strcasecmp(ext, ".tsv") && strcasecmp(ext, ".txt"))) continue;
        char path[320];
        snprintf(path, sizeof(path), BOOK_LEX_WORDS_DIR "/%s", ent->d_name);
        FILE* f = fopen(path, "rb");
        if (!f) continue;
        if (!ja_header(f)) { fclose(f); continue; }
        while (fgets(line, LEX_LINE, f)) {
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
            const char* tab = strchr(line, '\t');
            if (!tab) continue;
            const size_t hl = (size_t)(tab - line);
            if (hl < 3 || hl > 48) continue;
            if (exact) {
                if (hl == strlen(exact) && !memcmp(line, exact, hl)) {
                    snprintf(best, LEX_LINE, "%s", line);
                    best_hl = hl;
                    found = true;
                }
                continue;
            }
            if (hl <= best_hl) continue;
            for (int k = 0; k < ns; ++k) {
                const size_t s = starts[k];
                if (s + hl > len || s + hl <= at) continue;
                if (!memcmp(ctx + s, line, hl)) {
                    snprintf(best, LEX_LINE, "%s", line);
                    best_hl = hl;
                    best_start = s;
                    found = true;
                    break;
                }
            }
        }
        fclose(f);
        if (found && exact) break;
    }
    closedir(dir);
    if (found) {
        if (lo) *lo = best_start;
        if (hi) *hi = best_start + best_hl;
        ja_fill(best, phon, pn, mean, mn);
    }
    free(line);
    free(best);
    return found;
}

/* ---- 对外接口 / Public API ---- */

bool book_lex_find(const char* ctx, size_t len, size_t at, size_t* lo, size_t* hi, char* phon, size_t phon_n,
                   char* mean, size_t mean_n) {
    if (!ctx || at >= len) return false;
    size_t starts[LEX_BACK + 1];
    int ns = 0;
    size_t s = at;
    for (int k = 0; k <= LEX_BACK; ++k) {
        starts[ns++] = s;
        if (!s) break;
        s = prev_off(ctx, s);
    }
    // 先试成语（四字，最具体）。/ Idioms first (four characters, the most specific).
    idi_t d;
    if (idi_open(&d)) {
        for (int k = 0; k < ns; ++k) {
            const size_t st = starts[k];
            if (st + 12 <= at) continue;  // 够不着按下的字 / Does not reach the pressed character
            uint32_t rec = idi_match(&d, ctx + st, len - st);
            if (rec != UINT32_MAX) {
                if (lo) *lo = st;
                if (hi) *hi = st + 12;
                idi_text(&d, rec, phon, phon_n, mean, mean_n);
                fclose(d.f);
                return true;
            }
        }
        fclose(d.f);
    }
    // 日语：上下文里有假名才扫日语词书。/ Japanese: scan the books only when the context has kana.
    if (book_lex_has_kana(ctx, len)) {
        // 起点要从“字符边界”里取，starts 已经是。/ The starts are already character boundaries.
        size_t l2 = 0, h2 = 0;
        if (ja_scan(ctx, len, starts, ns, at, NULL, &l2, &h2, phon, phon_n, mean, mean_n)) {
            if (lo) *lo = l2;
            if (hi) *hi = h2;
            return true;
        }
    }
    return false;
}

bool book_lex_lookup(const char* word, bool ja_ok, char* phon, size_t phon_n, char* mean, size_t mean_n) {
    if (!word || !word[0]) return false;
    const size_t wl = strlen(word);
    if (phon && phon_n) phon[0] = 0;
    if (mean && mean_n) mean[0] = 0;
    if (wl == 12) {
        idi_t d;
        if (idi_open(&d)) {
            uint32_t rec = idi_match(&d, word, wl);
            if (rec != UINT32_MAX) {
                idi_text(&d, rec, phon, phon_n, mean, mean_n);
                fclose(d.f);
                return true;
            }
            fclose(d.f);
        }
    }
    if (ja_ok || book_lex_has_kana(word, wl)) {
        // 汉字写法的词（如“学校”）也在日语词书里。/ Kanji spellings such as 学校 live in the Japanese books too.
        size_t starts[1] = { 0 };
        return ja_scan(word, wl, starts, 1, 0, word, NULL, NULL, phon, phon_n, mean, mean_n);
    }
    return false;
}

bool book_lex_script_run(const char* ctx, size_t len, size_t at, size_t* lo, size_t* hi) {
    if (!ctx || at >= len || !book_lex_has_kana(ctx, len)) return false;
    const uint32_t c = cp_at(ctx, len, at);
    bool (*same)(uint32_t) = NULL;
    int max_chars = 6;
    if (is_kata(c)) { same = is_kata; max_chars = 16; }
    else if (is_kanji(c)) same = is_kanji;
    else if (is_hira(c)) same = is_hira;
    else return false;
    size_t a = at, b = at + cp_len((unsigned char)ctx[at]);
    int n = 1;
    while (a > 0 && n < max_chars) {
        size_t p = prev_off(ctx, a);
        if (!same(cp_at(ctx, len, p))) break;
        a = p;
        ++n;
    }
    while (b < len && n < max_chars) {
        if (!same(cp_at(ctx, len, b))) break;
        b += cp_len((unsigned char)ctx[b]);
        ++n;
    }
    if (b > len) b = len;
    if (lo) *lo = a;
    if (hi) *hi = b;
    return true;
}
