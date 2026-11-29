/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 微信读书笔记转 Markdown。见 ajie_wrnotes_fmt.h。/ WeRead notes to Markdown. See ajie_wrnotes_fmt.h.
 */
#include "ajie_wrnotes_fmt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_extract.h"
#include "cJSON.h"

typedef struct {
    int chapter;       ///< 章节顺序（未知章节排后）/ Chapter order (unknown ones last)
    long uid;
    long pos;          ///< range 起点 / Range start
    const char* mark;  ///< 划线原文（可为 NULL）/ Highlighted text (may be NULL)
    const char* note;  ///< 想法（可为 NULL）/ Thought (may be NULL)
    const char* range;
} ent_t;

static long uid_of(const cJSON* o) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, "chapterUid");
    if (cJSON_IsNumber(v)) return (long)v->valuedouble;
    if (cJSON_IsString(v) && v->valuestring) return atol(v->valuestring);
    return -1;
}

static const char* str_of(const cJSON* o, const char* k) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) && v->valuestring && v->valuestring[0] ? v->valuestring : NULL;
}

static int cmp(const void* a, const void* b) {
    const ent_t* x = a, *y = b;
    if (x->chapter != y->chapter) return x->chapter < y->chapter ? -1 : 1;
    if (x->uid != y->uid) return x->uid < y->uid ? -1 : 1;
    return x->pos < y->pos ? -1 : x->pos > y->pos;
}

// Markdown 引用：每行前加“> ”。/ Markdown quote: prefix each line with "> ".
static void quote(aj_sbuf_t* b, const char* s) {
    aj_sb_str(b, "> ");
    for (const char* p = s; *p; p++) {
        if (*p == '\r') continue;
        aj_sb_put(b, p, 1);
        if (*p == '\n' && p[1]) aj_sb_str(b, "> ");
    }
    aj_sb_str(b, "\n\n");
}

int wrn_format_markdown(const char* title, const char* author, const char* bookmarks_json, const char* reviews_json,
                        char** out) {
    *out = NULL;
    cJSON* bm = bookmarks_json ? cJSON_Parse(bookmarks_json) : NULL;
    cJSON* rv = reviews_json ? cJSON_Parse(reviews_json) : NULL;
    if ((bookmarks_json && !bm) || (reviews_json && !rv)) { cJSON_Delete(bm); cJSON_Delete(rv); return -1; }
    const cJSON* chapters = cJSON_GetObjectItemCaseSensitive(bm, "chapters");
    const cJSON* marks = cJSON_GetObjectItemCaseSensitive(bm, "updated");
    const cJSON* reviews = cJSON_GetObjectItemCaseSensitive(rv, "reviews");
    int cap = (cJSON_IsArray(marks) ? cJSON_GetArraySize(marks) : 0) + (cJSON_IsArray(reviews) ? cJSON_GetArraySize(reviews) : 0);
    ent_t* e = calloc((size_t)(cap ? cap : 1), sizeof(ent_t));
    if (!e) { cJSON_Delete(bm); cJSON_Delete(rv); return -1; }
    int n = 0, total = 0;
    const cJSON* it;
    cJSON_ArrayForEach(it, marks) {
        const char* t = str_of(it, "markText");
        if (!t) continue;
        e[n] = (ent_t){ .uid = uid_of(it), .mark = t, .range = str_of(it, "range") };
        e[n].pos = e[n].range ? atol(e[n].range) : 0;
        n++;
        total++;
    }
    aj_sbuf_t book_reviews = {0};
    cJSON_ArrayForEach(it, reviews) {
        const cJSON* r = cJSON_GetObjectItemCaseSensitive(it, "review");
        if (!r) r = it;
        const char* content = str_of(r, "content");
        const char* abs = str_of(r, "abstract");
        const char* range = str_of(r, "range");
        long uid = uid_of(r);
        if (!content) continue;
        total++;
        if (uid < 0 && !abs) {
            // 整本书的书评。/ A review of the whole book.
            aj_sb_str(&book_reviews, content);
            aj_sb_str(&book_reviews, "\n\n");
            continue;
        }
        int k = -1;
        for (int i = 0; i < n && k < 0; i++)
            if (e[i].mark && !e[i].note && e[i].uid == uid && range && e[i].range && !strcmp(range, e[i].range)) k = i;
        if (k >= 0) { e[k].note = content; continue; }
        e[n] = (ent_t){ .uid = uid, .mark = abs, .note = content, .range = range };
        e[n].pos = range ? atol(range) : 0;
        n++;
    }
    for (int i = 0; i < n; i++) {
        int order = 1 << 20;
        int idx = 0;
        const cJSON* c;
        cJSON_ArrayForEach(c, chapters) {
            if (uid_of(c) == e[i].uid) { order = idx; break; }
            idx++;
        }
        e[i].chapter = order;
    }
    qsort(e, (size_t)n, sizeof(ent_t), cmp);
    aj_sbuf_t b = {0};
    aj_sb_str(&b, "# ");
    aj_sb_str(&b, title && title[0] ? title : "未命名");
    aj_sb_str(&b, "\n\n");
    if (author && author[0]) { aj_sb_str(&b, "作者："); aj_sb_str(&b, author); aj_sb_str(&b, "  \n"); }
    char line[64];
    snprintf(line, sizeof(line), "来自微信读书 · 共 %d 条\n\n", total);
    aj_sb_str(&b, line);
    long last_uid = -2;
    for (int i = 0; i < n; i++) {
        if (e[i].uid != last_uid) {
            last_uid = e[i].uid;
            const char* name = NULL;
            const cJSON* c;
            cJSON_ArrayForEach(c, chapters) if (uid_of(c) == e[i].uid) { name = str_of(c, "title"); break; }
            aj_sb_str(&b, "## ");
            aj_sb_str(&b, name ? name : "其他");
            aj_sb_str(&b, "\n\n");
        }
        if (e[i].mark) quote(&b, e[i].mark);
        if (e[i].note) { aj_sb_str(&b, "想法："); aj_sb_str(&b, e[i].note); aj_sb_str(&b, "\n\n"); }
    }
    if (book_reviews.len) { aj_sb_str(&b, "## 书评\n\n"); aj_sb_put(&b, book_reviews.p, book_reviews.len); }
    aj_sb_free(&book_reviews);
    free(e);
    cJSON_Delete(bm);
    cJSON_Delete(rv);
    if (b.fail) { aj_sb_free(&b); return -1; }
    *out = b.p;
    return total;
}
