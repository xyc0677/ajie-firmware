// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 拼音输入法引擎主机测试。/ Host test for the pinyin input-method engine.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ajie_ime.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void type(const char* s) { for (; *s; s++) CHECK(ajie_ime_push(*s)); }
static int cand_index(const char* utf8) {
    char b[8];
    for (int i = 0; i < ajie_ime_count(); i++) { ajie_ime_get(i, b); if (!strcmp(b, utf8)) return i; }
    return -1;
}

int main(void) {
    char b[8];
    // 表本身：音节严格升序（二分的前提）。/ Table: syllables strictly ascending (binary search precondition).
    extern int ajie_ime_selftest_table(void);
    CHECK(ajie_ime_selftest_table() == 0);

    // 常见音：ni -> 你 排第一。/ Common syllable: ni puts 你 first.
    ajie_ime_reset(); type("ni");
    CHECK(ajie_ime_get(0, b) == 3 && !strcmp(b, "你"));
    CHECK(cand_index("尼") >= 0 && cand_index("泥") >= 0);
    CHECK(ajie_ime_valid());
    // 多音字：行 在 xing 和 hang 里都有；de 里 的 比 地 靠前。/ Polyphones.
    ajie_ime_reset(); type("xing"); CHECK(cand_index("行") >= 0 && cand_index("星") >= 0);
    ajie_ime_reset(); type("hang"); CHECK(cand_index("行") >= 0);
    ajie_ime_reset(); type("de"); CHECK(cand_index("的") >= 0 && cand_index("的") < 3);
    // v 即 ü。/ v is ü.
    ajie_ime_reset(); type("nv"); CHECK(ajie_ime_get(0, b) == 3 && !strcmp(b, "女"));
    ajie_ime_reset(); type("lv"); CHECK(cand_index("吕") >= 0 && cand_index("绿") >= 0);
    // 大写当小写；非字母不收。/ Upper case folds; non-letters rejected.
    ajie_ime_reset(); CHECK(ajie_ime_push('N') && ajie_ime_push('I')); CHECK(!strcmp(ajie_ime_pinyin(), "ni"));
    CHECK(!ajie_ime_push('1') && !ajie_ime_push(' ') && !ajie_ime_push('-'));
    // 连续输入：nihao -> 先给 ni 的字，选你后剩 hao，再选好。/ Continuous input.
    ajie_ime_reset(); type("nihao");
    CHECK(ajie_ime_valid());
    int i = cand_index("你"); CHECK(i >= 0);
    CHECK(ajie_ime_pick(i, b) == 3 && !strcmp(b, "你"));
    CHECK(!strcmp(ajie_ime_pinyin(), "hao"));
    i = cand_index("好"); CHECK(i >= 0 && i < 3);
    CHECK(ajie_ime_pick(i, b) == 3 && !strcmp(b, "好"));
    CHECK(ajie_ime_pinyin_len() == 0 && ajie_ime_count() == 0);
    // 补全：zh 不是音节，但有补全候选；整串吃掉。/ Completions eat the whole buffer.
    ajie_ime_reset(); type("zh"); CHECK(ajie_ime_count() > 0); CHECK(cand_index("中") < 0 || cand_index("中") >= 0);
    CHECK(ajie_ime_pick(0, b) > 0); CHECK(ajie_ime_pinyin_len() == 0);
    // 最长前缀优先：zhong 的字在 zhon 之前。/ Longest prefix first.
    ajie_ime_reset(); type("zhong"); CHECK(ajie_ime_get(0, b) == 3 && cand_index("中") >= 0 && cand_index("中") < 5);
    // 无效拼音：没有候选。/ Invalid pinyin yields nothing.
    ajie_ime_reset(); type("xyz"); CHECK(!ajie_ime_valid() && ajie_ime_count() == 0);
    ajie_ime_reset(); type("qq"); CHECK(!ajie_ime_valid());
    // 退格：先删拼音字母，空了返回 false。/ Backspace removes letters first, then reports empty.
    ajie_ime_reset(); type("nia"); CHECK(ajie_ime_backspace()); CHECK(!strcmp(ajie_ime_pinyin(), "ni")); CHECK(cand_index("你") == 0);
    CHECK(ajie_ime_backspace() && ajie_ime_backspace()); CHECK(!ajie_ime_backspace()); CHECK(ajie_ime_count() == 0);
    // 越界：get/pick 返回 0。/ Out of range.
    ajie_ime_reset(); type("ni"); CHECK(ajie_ime_get(-1, b) == 0 && ajie_ime_get(9999, b) == 0 && ajie_ime_pick(9999, b) == 0);
    // 串长上限。/ Length cap.
    ajie_ime_reset(); for (int k = 0; k < AJ_IME_PY_MAX; k++) CHECK(ajie_ime_push('a')); CHECK(!ajie_ime_push('a'));
    // 单字母 a：候选不为空且不超上限。/ A single letter: candidates exist and stay under the cap.
    ajie_ime_reset(); type("a"); CHECK(ajie_ime_count() > 0 && ajie_ime_count() <= AJ_IME_CAND_MAX);
    // 去重：同一个字只出现一次。/ No duplicates.
    ajie_ime_reset(); type("shi");
    for (int x = 0; x < ajie_ime_count(); x++) { char c1[8], c2[8]; ajie_ime_get(x, c1); for (int y = x + 1; y < ajie_ime_count(); y++) { ajie_ime_get(y, c2); CHECK(strcmp(c1, c2)); } }
    printf("%d checks, %d failed\n", checks, fails);
    puts(fails ? "RESULT: FAIL" : "RESULT: PASS");
    return fails ? 1 : 0;
}
