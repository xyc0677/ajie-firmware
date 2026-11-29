/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 全书搜索，说明见 ajie_book_search.h。/ AJie full-book search; see ajie_book_search.h.
 */
#include "ajie_book_search.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "book_source.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char* TAG = "ajfind";

static aj_find_hit_t* s_hits;   // PSRAM
static int s_count, s_failed;
static size_t s_next, s_total;
static bool s_running, s_truncated;
static char s_query[AJ_FIND_QUERY + 1];
static size_t s_qlen;

size_t ajie_find_in(const char* text, size_t len, size_t from, const char* q, size_t qlen) {
    if (!qlen || len < qlen) return SIZE_MAX;
    const unsigned char first = (unsigned char)tolower((unsigned char)q[0]);
    const bool alpha = isalpha(first) != 0;
    for (size_t i = from; i + qlen <= len; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (alpha ? (unsigned char)tolower(c) != first : c != first) continue;
        size_t k = 1;
        while (k < qlen) {
            unsigned char a = (unsigned char)text[i + k], b = (unsigned char)q[k];
            if (a != b && (a >= 0x80 || b >= 0x80 || tolower(a) != tolower(b))) break;
            ++k;
        }
        if (k == qlen) return i;
    }
    return SIZE_MAX;
}

static bool is_cont(unsigned char c) { return (c & 0xc0) == 0x80; }

void ajie_find_context(const char* text, size_t text_len, size_t off, size_t len, aj_find_hit_t* hit) {
    // 前面约 18 个字、后面填满；按字符边界。/ About 18 characters before, the rest after; on character boundaries.
    size_t lo = off;
    for (int chars = 0; lo > 0 && chars < 18; ++chars) {
        --lo;
        while (lo > 0 && is_cont((unsigned char)text[lo])) --lo;
        if (text[lo] == '\n' && chars > 4) { ++lo; break; }
    }
    size_t o = 0;
    bool space = false;
    hit->pre = 0;
    for (size_t i = lo; i < text_len && o + 5 < sizeof(hit->ctx);) {
        if (i == off) hit->pre = (uint16_t)o;
        unsigned char c = (unsigned char)text[i];
        size_t step = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (i + step > text_len) break;
        if (c < 0x20 || c == ' ') {
            if (!space && o) hit->ctx[o++] = ' ';
            space = true;
            ++i;
            continue;
        }
        // 全角空格也折叠。/ Collapse ideographic spaces too.
        if (step == 3 && c == 0xe3 && (unsigned char)text[i + 1] == 0x80 && (unsigned char)text[i + 2] == 0x80) {
            if (!space && o) hit->ctx[o++] = ' ';
            space = true;
            i += 3;
            continue;
        }
        space = false;
        memcpy(hit->ctx + o, text + i, step);
        o += step;
        i += step;
        if (i >= off + len && o > (size_t)hit->pre + 90) break;
    }
    hit->ctx[o] = 0;
}

bool ajie_find_begin(const char* query) {
    ajie_find_free();
    if (!query) return false;
    // 去掉首尾空白。/ Trim surrounding blanks.
    while (*query == ' ') ++query;
    size_t n = strlen(query);
    while (n && query[n - 1] == ' ') --n;
    if (!n) return false;
    if (n > AJ_FIND_QUERY) {
        n = AJ_FIND_QUERY;
        while (n && is_cont((unsigned char)query[n])) --n;
    }
    memcpy(s_query, query, n);
    s_query[n] = 0;
    s_qlen = n;
    s_hits = heap_caps_malloc(sizeof(aj_find_hit_t) * AJ_FIND_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_hits) s_hits = malloc(sizeof(aj_find_hit_t) * AJ_FIND_MAX);
    if (!s_hits) return false;
    s_total = book_chapter_count();
    s_next = 0;
    s_running = s_total > 0;
    ESP_LOGI(TAG, "search begin chapters=%u", (unsigned)s_total);
    return true;
}

bool ajie_find_step(void) {
    if (!s_running) return false;
    int64_t t0 = esp_timer_get_time();
    (void)t0;
    char* text = NULL;
    size_t len = 0;
    esp_err_t err = book_chapter_load(s_next, &text, &len);
    if (err != ESP_OK) ++s_failed;
    else {
        for (size_t at = 0; (at = ajie_find_in(text, len, at, s_query, s_qlen)) != SIZE_MAX; at += s_qlen) {
            if (s_count >= AJ_FIND_MAX) { s_truncated = true; break; }
            aj_find_hit_t* h = &s_hits[s_count++];
            h->ch = (uint16_t)s_next;
            h->off = (uint32_t)at;
            h->len = (uint16_t)s_qlen;
            ajie_find_context(text, len, at, s_qlen, h);
        }
    }
    free(text);
    ESP_LOGI(TAG, "search chapter %u bytes=%u hits=%d err=%s ms=%lld", (unsigned)s_next, (unsigned)len, s_count,
             esp_err_to_name(err), (long long)((esp_timer_get_time() - t0) / 1000));
    ++s_next;
    if (s_next >= s_total || s_truncated) s_running = false;
    return s_running;
}

bool ajie_find_running(void) { return s_running; }
void ajie_find_cancel(void) { s_running = false; }
void ajie_find_free(void) {
    free(s_hits);
    s_hits = NULL;
    s_count = s_failed = 0;
    s_next = s_total = 0;
    s_running = s_truncated = false;
}
const char* ajie_find_query(void) { return s_query; }
int ajie_find_scanned(void) { return (int)s_next; }
int ajie_find_chapters(void) { return (int)s_total; }
int ajie_find_count(void) { return s_hits ? s_count : 0; }
bool ajie_find_truncated(void) { return s_truncated; }
int ajie_find_failed(void) { return s_failed; }
const aj_find_hit_t* ajie_find_at(int i) { return s_hits && i >= 0 && i < s_count ? &s_hits[i] : NULL; }
