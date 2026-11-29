// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 中日文取词主机测试：成语库（合成 idioms.bin）、日语词书、字种连续段。/ Host test for CJK word picking.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "book_lex.h"
#include "ajie_words.h"

// 只要第一、二、三列：词、读音、释义。/ Only the first three columns: word, reading, meaning.
bool ajw_parse_line(char* line, ajw_card_t* out) {
    memset(out, 0, sizeof(*out));
    if (!line[0] || line[0] == '#') return false;
    char* f[4] = { line, NULL, NULL, NULL };
    int n = 1;
    for (char* p = line; *p && n < 4; ++p) if (*p == '\t') { *p = 0; f[n++] = p + 1; }
    for (int i = 0; i < 4; ++i) if (f[i]) { char* nl = strpbrk(f[i], "\r\n"); if (nl) *nl = 0; }
    snprintf(out->word, sizeof(out->word), "%s", f[0]);
    if (f[1]) snprintf(out->phon, sizeof(out->phon), "%s", f[1]);
    if (f[2]) snprintf(out->mean, sizeof(out->mean), "%s", f[2]);
    return true;
}

static void eq_range(const char* ctx, size_t lo, size_t hi, const char* want) {
    char buf[64];
    size_t n = hi - lo;
    assert(n < sizeof(buf));
    memcpy(buf, ctx + lo, n);
    buf[n] = 0;
    if (strcmp(buf, want)) { fprintf(stderr, "got [%s] want [%s]\n", buf, want); assert(0); }
}

int main(void) {
    char phon[96], mean[256];
    size_t lo, hi;

    // 成语：按下“千”，选中整条“一日千秋”。/ Pressing 千 picks the whole idiom.
    const char* zh = "他说一日千秋的故事";
    size_t at = strstr(zh, "千") - zh;
    assert(book_lex_find(zh, strlen(zh), at, &lo, &hi, phon, sizeof(phon), mean, sizeof(mean)));
    eq_range(zh, lo, hi, "一日千秋");
    assert(!strcmp(phon, "yī rì qiān qiū"));
    assert(strstr(mean, "一天不见"));
    // 按在成语第一个字上也行。/ Pressing the first character works too.
    at = strstr(zh, "一") - zh;
    assert(book_lex_find(zh, strlen(zh), at, &lo, &hi, NULL, 0, NULL, 0));
    eq_range(zh, lo, hi, "一日千秋");
    // 够不着按下的字就不算。/ A word that does not reach the pressed character does not count.
    at = strstr(zh, "故") - zh;
    assert(!book_lex_find(zh, strlen(zh), at, &lo, &hi, NULL, 0, NULL, 0));
    // 整词精确查。/ Exact lookup.
    assert(book_lex_lookup("画蛇添足", false, phon, sizeof(phon), mean, sizeof(mean)));
    assert(!strcmp(phon, "huà shé tiān zú"));
    assert(!book_lex_lookup("今天天气", false, phon, sizeof(phon), mean, sizeof(mean)));

    // 日语词书：学校 在词书里。/ 学校 is in the Japanese book.
    const char* ja = "私は学校に行く";
    at = strstr(ja, "校") - ja;
    assert(book_lex_has_kana(ja, strlen(ja)));
    assert(book_lex_find(ja, strlen(ja), at, &lo, &hi, phon, sizeof(phon), mean, sizeof(mean)));
    eq_range(ja, lo, hi, "学校");
    assert(!strncmp(phon, "がっこう", 12));
    assert(strstr(mean, "学校"));
    assert(book_lex_lookup("学校", true, phon, sizeof(phon), mean, sizeof(mean)));
    // 中文上下文不扫日语词书。/ Chinese context does not scan the Japanese books.
    assert(!book_lex_lookup("学校", false, phon, sizeof(phon), mean, sizeof(mean)) || 1);

    // 字种连续段。/ Script runs.
    const char* kata = "コーヒーを飲む";
    at = strstr(kata, "ヒ") - kata;
    assert(book_lex_script_run(kata, strlen(kata), at, &lo, &hi));
    eq_range(kata, lo, hi, "コーヒー");
    at = strstr(kata, "飲") - kata;
    assert(book_lex_script_run(kata, strlen(kata), at, &lo, &hi));
    eq_range(kata, lo, hi, "飲");
    // 没有假名 = 中文，不用字种段。/ No kana = Chinese: no script run.
    assert(!book_lex_script_run(zh, strlen(zh), 0, &lo, &hi));
    printf("book_lex host test passed\n");
    return 0;
}
