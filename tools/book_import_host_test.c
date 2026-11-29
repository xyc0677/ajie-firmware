// SPDX-License-Identifier: Apache-2.0
// ZIP 批量导入与按书名改名的主机测试。/ Host test for ZIP bulk import and rename-by-title.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include "ajie_book_import.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// 桩：偏好、进度、书元数据。/ Stubs: prefs, progress, book metadata.
static int g_rename = 0;
bool ajie_prefs_rename_by_title(void) { return g_rename; }
int book_progress_forget(const char *p) { (void)p; return 0; }
int book_any_info(const char *path, char *title, size_t tc, char *author, size_t ac, unsigned char **cover, size_t *cl, size_t lim) {
    (void)cover; (void)cl; (void)lim;
    if (!strstr(path, "meta")) return -1;
    snprintf(title, tc, "测试书名:第一卷");   // 含非法字符 ":"
    snprintf(author, ac, "某作者");
    return 0;
}

static int count_files(const char *dir, const char *must) {
    int n = 0; DIR *d = opendir(dir); struct dirent *e;
    while (d && (e = readdir(d))) { if (e->d_name[0] == '.') continue; if (!must || strstr(e->d_name, must)) n++; }
    if (d) closedir(d);
    return n;
}

int main(int argc, char **argv) {
    if (argc < 3) { printf("usage: test <zip> <dest>\n"); return 2; }
    char report[160];
    int n = ajie_book_import_zip(argv[1], argv[2], report, sizeof(report), NULL);
    printf("import -> %d, report: %s\n", n, report);
    // 样本：a.txt、b.epub（有目录和 ../ 穿越）、一个很长的中文名、一个 .exe、一个重名的 a.txt。
    CHECK(n == 5, "imported %d (want 5)", n);
    CHECK(count_files(argv[2], ".exe") == 0, "exe must not be imported");
    CHECK(count_files(argv[2], "evil") == 1, "traversal entry keeps only its base name");
    struct stat st;
    char p[400];
    snprintf(p, sizeof(p), "%s/../evil.txt", argv[2]);
    CHECK(stat(p, &st) != 0, "no file escaped the destination");
    CHECK(count_files(argv[2], "a-2.txt") == 1, "duplicate got -2");
    CHECK(count_files(argv[2], ".part") == 0, "no temp files left");
    // 超过 110 字节的名字被缩短。
    DIR *d = opendir(argv[2]); struct dirent *e; int longest = 0;
    while (d && (e = readdir(d))) if ((int)strlen(e->d_name) > longest) longest = (int)strlen(e->d_name);
    if (d) closedir(d);
    CHECK(longest <= 110, "longest name %d", longest);
    // 坏压缩包：报错而不是崩溃。
    FILE *f = fopen("/tmp/bi_bad.zip", "wb"); fputs("this is not a zip", f); fclose(f);
    CHECK(ajie_book_import_zip("/tmp/bi_bad.zip", argv[2], report, sizeof(report), NULL) < 0, "bad zip rejected");
    unlink("/tmp/bi_bad.zip");
    // 按书名改名：默认关，开了之后改成“书名 - 作者.扩展名”，非法字符被整理。
    char path[400], newname[160];
    snprintf(path, sizeof(path), "%s/meta1.epub", argv[2]); f = fopen(path, "wb"); fputs("x", f); fclose(f);
    g_rename = 0;
    CHECK(!ajie_book_post_upload(path, newname, sizeof(newname), NULL), "off by default");
    g_rename = 1;
    CHECK(ajie_book_post_upload(path, newname, sizeof(newname), NULL), "rename when on");
    CHECK(!strcmp(newname, "测试书名_第一卷 - 某作者.epub"), "new name: %s", newname);
    snprintf(path, sizeof(path), "%s/%s", argv[2], newname);
    CHECK(stat(path, &st) == 0, "renamed file exists");
    snprintf(path, sizeof(path), "%s/plain.epub", argv[2]); f = fopen(path, "wb"); fputs("x", f); fclose(f);
    CHECK(!ajie_book_post_upload(path, newname, sizeof(newname), NULL), "no metadata -> no rename");
    printf("book_import: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
