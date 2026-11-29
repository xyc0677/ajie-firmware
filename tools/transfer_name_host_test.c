// SPDX-License-Identifier: Apache-2.0
// 传书文件名整理的主机测试。/ Host test for the transfer file-name tidy-up.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "transfer_name.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int utf8_ok(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p;) {
        int n = *p < 0x80 ? 1 : (*p >> 5) == 6 ? 2 : (*p >> 4) == 14 ? 3 : (*p >> 3) == 30 ? 4 : 0;
        if (!n) return 0;
        for (int i = 1; i < n; i++) if ((p[i] & 0xc0) != 0x80) return 0;
        p += n;
    }
    return 1;
}

static void run(const char *in, const char *want) {
    char out[TRANSFER_NAME_MAX + 8];
    transfer_name_sanitize(in, out, sizeof(out));
    CHECK(strlen(out) <= TRANSFER_NAME_MAX, "too long %zu: %s", strlen(out), out);
    CHECK(utf8_ok(out), "bad utf8: %s", out);
    if (want) CHECK(!strcmp(out, want), "in=[%s] got=[%s] want=[%s]", in, out, want);
}

int main(void) {
    char out[TRANSFER_NAME_MAX + 8];
    run("短书.epub", "短书.epub");
    run("a: b?c.txt", "a_ b_c.txt");
    run("a/b\\c|d<e>f\"g*.txt", "a_b_c_d_e_f_g_.txt");
    run("书..名.fb2.zip", "书.名.fb2.zip");
    run("...hidden.txt", "hidden.txt");
    run("  spaced name  .TXT", "spaced name.TXT");
    run(".epub", "book.epub");
    run("noext", "noext");
    run("x\x01y\x7f.md", "xy.md");
    // 坏 UTF-8 被丢弃。/ Bad UTF-8 is dropped.
    run("ab\xff\xfe" "cd.txt", "abcd.txt");
    run("\xe4\xb8" "x.txt", "x.txt");
    // 用户那两个真名字：必须落在 110 字节内、扩展名保留、站点标记先去掉。
    const char *a = "宋词选 (集词选、词史、词论于一本的经典宋词选本，博览宋词全貌，领略宋词魅力。现代词学研究宗师胡云翼精心选录评注，收录两宋名家词作近 300 首) (z-library.sk, 1lib.sk, z-lib.sk).epub";
    transfer_name_sanitize(a, out, sizeof(out));
    CHECK(strlen(out) <= TRANSFER_NAME_MAX && !strstr(out, "z-lib") && strlen(out) > 4 && !strcmp(out + strlen(out) - 5, ".epub"), "a: %s", out);
    const char *b = "生活，是很好玩的(汪曾祺散文精华，一册囊括。读汪曾祺，发现生活之美，做个有趣之人)(果麦经典)(汪曾祺 [汪曾祺]) (z-library.sk, 1lib.sk, z-lib.sk).EPUB";
    transfer_name_sanitize(b, out, sizeof(out));
    CHECK(strlen(out) <= TRANSFER_NAME_MAX && !strcmp(out + strlen(out) - 5, ".EPUB") && !strstr(out, "z-lib"), "b: %s", out);
    // 站点标记较短时：只去标记，不截断正文。
    run("小王子 (z-library.sk, 1lib.sk, z-lib.sk).epub", NULL);
    transfer_name_sanitize("小王子 (z-library.sk, 1lib.sk, z-lib.sk).epub", out, sizeof(out));
    CHECK(!strcmp(out, "小王子 (z-library.sk, 1lib.sk, z-lib.sk).epub"), "short names keep tags: %s", out);
    // 边界：恰好 110 字节不动，111 字节被收到 ≤110。
    char exact[200]; memset(exact, 'a', 105); strcpy(exact + 105, ".epub");
    transfer_name_sanitize(exact, out, sizeof(out));
    CHECK(strlen(out) == 110 && !strcmp(out, exact), "110 stays");
    char over[200]; memset(over, 'a', 106); strcpy(over + 106, ".epub");
    CHECK(transfer_name_sanitize(over, out, sizeof(out)) && strlen(out) == 110, "111 cut to 110: %zu", strlen(out));
    // 汉字边界：每个汉字 3 字节，不会从字中间切。
    char cn[400] = {0}; for (int i = 0; i < 60; i++) strcat(cn, "字"); strcat(cn, ".txt");
    transfer_name_sanitize(cn, out, sizeof(out));
    CHECK(utf8_ok(out) && strlen(out) <= 110 && strlen(out) >= 107 && !strcmp(out + strlen(out) - 4, ".txt"), "cn cut: %zu", strlen(out));
    // 极端：很长的输入、全是非法字符。
    char huge[2000]; memset(huge, '/', 1999); huge[1999] = 0; strcat(huge, "");
    transfer_name_sanitize(huge, out, sizeof(out));
    CHECK(strlen(out) <= 110 && strlen(out) > 0, "huge");
    transfer_name_sanitize("", out, sizeof(out));
    CHECK(!strcmp(out, "book"), "empty -> book: %s", out);
    // 扩展名判断。
    CHECK(transfer_name_book_ext_ok("a.EPUB") && transfer_name_book_ext_ok("a.pdf") && transfer_name_book_ext_ok("a.cbz") &&
          transfer_name_book_ext_ok("a.fb2.zip") && transfer_name_book_ext_ok("a.azw3"), "ext ok");
    CHECK(!transfer_name_book_ext_ok("a.exe") && !transfer_name_book_ext_ok("a") && !transfer_name_book_ext_ok("a.zip"), "ext bad");
    CHECK(transfer_name_is_book_zip("books.ZIP") && !transfer_name_is_book_zip("x.fb2.zip") && !transfer_name_is_book_zip("x.epub"), "zip");
    // 重名：-2、-3，且总长不超限。
    char dir[] = "/tmp/tn_test_XXXXXX";
    CHECK(mkdtemp(dir) != NULL, "mkdtemp");
    char p[300], uniq[TRANSFER_NAME_MAX + 8];
    CHECK(transfer_name_unique(dir, "书.epub", uniq, sizeof(uniq)) && !strcmp(uniq, "书.epub"), "free name kept");
    snprintf(p, sizeof(p), "%s/书.epub", dir); FILE *f = fopen(p, "w"); fclose(f);
    CHECK(transfer_name_unique(dir, "书.epub", uniq, sizeof(uniq)) && !strcmp(uniq, "书-2.epub"), "-2: %s", uniq);
    snprintf(p, sizeof(p), "%s/书-2.epub", dir); f = fopen(p, "w"); fclose(f);
    CHECK(transfer_name_unique(dir, "书.epub", uniq, sizeof(uniq)) && !strcmp(uniq, "书-3.epub"), "-3: %s", uniq);
    char longname[200]; memset(longname, 'a', 105); strcpy(longname + 105, ".epub");
    snprintf(p, sizeof(p), "%s/%s", dir, longname); f = fopen(p, "w"); fclose(f);
    CHECK(transfer_name_unique(dir, longname, uniq, sizeof(uniq)) && strlen(uniq) <= 110 && strstr(uniq, "-2.epub"), "long unique: %s", uniq);
    snprintf(p, sizeof(p), "rm -rf %s", dir); (void)!system(p);
    printf("transfer_name: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
