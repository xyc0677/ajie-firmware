/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书架分类整理主机测试：分类顺序上移/下移并写进 json、重启后读回、旧格式（没有 order）照常读、改名、删除（文件夹分类
 * 不能删）、批量改分类、删除后标签下标重映射、传书网页整表写入时带上顺序。
 *
 * AJie shelf organizing host test: move categories up/down with the order saved to json and read back after a restart,
 * old files without "order" load as before, rename, delete (folder categories refuse), batch move, tag re-mapping after a
 * delete, and the order carried by the transfer page's whole-list write.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define AJ_SHELVES_PATH "/tmp/ajie_shelves_test.json"
#include "../main/book/ajie_shelves.c"

static aj_book_t g_lib[6];
static int g_nlib;
int ajie_library_count(void) { return g_nlib; }
const aj_book_t* ajie_library_at(int i) { return i >= 0 && i < g_nlib ? &g_lib[i] : NULL; }
const char* ajie_prefs_shelf_dir(void) { return ""; }

static int g_fail;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static void names(char out[8][AJ_SHELF_NAME_MAX], int* n) {
    *n = ajie_shelves_count();
    for (int i = 0; i < *n && i < 8; i++) ajie_shelves_name(i, out[i], AJ_SHELF_NAME_MAX);
}

// 模拟重启：丢掉内存状态，下次访问从文件读。/ Simulate a restart: drop RAM state; the next access reads the file.
static void restart(void) {
    s_loaded = false;
    s_ncat = s_ntag = s_norder = 0;
    s_filter = AJ_SHELF_ALL;
    s_last[0] = 0;
}

static void lib_set(int i, const char* path) {
    memset(&g_lib[i], 0, sizeof(g_lib[i]));
    snprintf(g_lib[i].path, sizeof(g_lib[i].path), "%s", path);
    snprintf(g_lib[i].title, sizeof(g_lib[i].title), "b%d", i);
}

int main(void) {
    remove(AJ_SHELVES_PATH);
    // 书库：两个文件夹分类（历史、小说）+ 根目录书。/ Two folder categories (hist, novel) plus root books.
    lib_set(0, "/sdcard/books/hist/a.epub");
    lib_set(1, "/sdcard/books/hist/b.epub");
    lib_set(2, "/sdcard/books/novel/c.epub");
    lib_set(3, "/sdcard/books/d.epub");
    lib_set(4, "/sdcard/books/e.epub");
    lib_set(5, "/sdcard/books/f.epub");
    g_nlib = 6;
    ajie_shelves_refresh();
    CHECK(ajie_shelves_count() == 2);
    int vm = ajie_shelves_add("manual");  // 手动新建一个 / one made by hand
    CHECK(vm == 2);
    char nm[8][AJ_SHELF_NAME_MAX];
    int n;
    names(nm, &n);
    CHECK(n == 3 && !strcmp(nm[0], "hist") && !strcmp(nm[1], "novel") && !strcmp(nm[2], "manual"));

    // 1. 上移 / 下移。/ Move up / down.
    CHECK(ajie_shelves_move(2, -1) == ESP_OK);
    names(nm, &n);
    CHECK(!strcmp(nm[0], "hist") && !strcmp(nm[1], "manual") && !strcmp(nm[2], "novel"));
    CHECK(ajie_shelves_move(0, -1) == ESP_ERR_INVALID_ARG || ajie_shelves_move(0, -1) != ESP_OK);  // 到头不动 / at the end
    CHECK(ajie_shelves_move(0, 1) == ESP_OK);
    names(nm, &n);
    CHECK(!strcmp(nm[0], "manual") && !strcmp(nm[1], "hist") && !strcmp(nm[2], "novel"));
    // 顺序与标签：给 e.epub 放进“manual”(0)，书所属分类跟着名字走。/ Tags follow names, not slots.
    CHECK(ajie_shelves_set(&g_lib[4], 0) == ESP_OK);
    CHECK(ajie_shelves_of(&g_lib[4]) == 0);
    CHECK(ajie_shelves_move(0, 1) == ESP_OK);  // manual 下移到第 1 位 / manual moves to slot 1
    CHECK(ajie_shelves_of(&g_lib[4]) == 1);    // 标签重映射 / tag re-mapped
    CHECK(ajie_shelves_of(&g_lib[0]) == 0);    // hist 现在是第 0 个 / hist is now first

    // 2. 重启后读回顺序和标签。/ Order and tags survive a restart.
    restart();
    ajie_shelves_refresh();
    names(nm, &n);
    CHECK(n == 3 && !strcmp(nm[0], "hist") && !strcmp(nm[1], "manual") && !strcmp(nm[2], "novel"));
    CHECK(ajie_shelves_of(&g_lib[4]) == 1);

    // 3. 旧格式：没有 "order" 的文件按原来的次序读。/ Old file without "order" loads in its stored order.
    FILE* f = fopen(AJ_SHELVES_PATH, "wb");
    fputs("{\"version\":1,\"last\":\"*\",\"cats\":[{\"id\":\"novel\",\"name\":\"小说\"},{\"id\":\"zz\",\"name\":\"手动\",\"manual\":true},{\"id\":\"hist\"}],\"tags\":{\"/sdcard/books/d.epub\":\"zz\"}}", f);
    fclose(f);
    restart();
    ajie_shelves_refresh();
    names(nm, &n);
    printf("old file: %d [%s %s %s]\n", n, nm[0], nm[1], nm[2]);
    CHECK(n == 3 && !strcmp(nm[0], "小说") && !strcmp(nm[1], "手动") && !strcmp(nm[2], "hist"));
    CHECK(ajie_shelves_of(&g_lib[3]) == 1 && ajie_shelves_has_tag(&g_lib[3]));

    // 4. 改名（可中文），id 不变。/ Rename (Chinese allowed); the id is unchanged.
    CHECK(ajie_shelves_rename(1, "我的书单") == ESP_OK);
    names(nm, &n);
    CHECK(!strcmp(nm[1], "我的书单"));
    CHECK(ajie_shelves_rename(1, "") == ESP_OK);  // 空名 = 显示 id / an empty name shows the id
    names(nm, &n);
    CHECK(!strcmp(nm[1], "zz"));
    CHECK(ajie_shelves_rename(1, "我的书单") == ESP_OK);
    CHECK(ajie_shelves_rename(9, "x") != ESP_OK);

    // 5. 批量改分类：d、e、f 一起放进“我的书单”。/ Batch move d, e, f into the renamed category.
    int idx[3] = { 3, 4, 5 };
    CHECK(ajie_shelves_set_many(idx, 3, 1) == ESP_OK);
    CHECK(ajie_shelves_of(&g_lib[3]) == 1 && ajie_shelves_of(&g_lib[4]) == 1 && ajie_shelves_of(&g_lib[5]) == 1);
    ajie_shelves_refresh();
    CHECK(ajie_shelves_set_many(idx, 3, -1) == ESP_OK);  // 清除手动标签 / clear manual tags
    CHECK(ajie_shelves_of(&g_lib[3]) == -1 && ajie_shelves_of(&g_lib[5]) == -1);
    CHECK(ajie_shelves_set_many(idx, 0, 1) != ESP_OK && ajie_shelves_set_many(idx, 3, 9) != ESP_OK);
    CHECK(ajie_shelves_set_many(idx, 3, 1) == ESP_OK);

    // 6. 删除：文件夹分类不能删；手动分类删掉后别的标签下标不乱。/ Delete: folder categories refuse; others keep their tags.
    CHECK(ajie_shelves_remove(0) == ESP_ERR_NOT_SUPPORTED);
    CHECK(ajie_shelves_set(&g_lib[0], 2) == ESP_OK);  // a.epub 手动标到 hist(2)... 按当前顺序 / tag a.epub to slot 2
    const int a_cat = ajie_shelves_of(&g_lib[0]);
    char a_name[AJ_SHELF_NAME_MAX];
    ajie_shelves_name(a_cat, a_name, sizeof(a_name));
    CHECK(ajie_shelves_remove(1) == ESP_OK);  // 删“我的书单” / delete the manual one
    names(nm, &n);
    CHECK(n == 2);
    int a2 = ajie_shelves_of(&g_lib[0]);
    char a2_name[AJ_SHELF_NAME_MAX] = "";
    if (a2 >= 0) ajie_shelves_name(a2, a2_name, sizeof(a2_name));
    CHECK(a2 >= 0 && !strcmp(a_name, a2_name));  // a.epub 仍在同名分类里 / still in the same-named category
    CHECK(ajie_shelves_of(&g_lib[3]) == -1);     // 被删分类里的书回到未分类 / books of the deleted category are uncategorized
    CHECK(ajie_shelves_remove(7) == ESP_ERR_NOT_FOUND);

    // 7. 传书网页整表写入：顺序跟着列表走。/ The transfer page's whole-list write sets the order.
    restart();
    ajie_shelves_refresh();
    char* j = ajie_shelves_json();
    CHECK(j && strstr(j, "\"cats\""));
    free(j);
    CHECK(ajie_shelves_set_json("{\"cats\":[{\"id\":\"novel\",\"name\":\"小说\"},{\"id\":\"hist\",\"name\":\"历史\"}]}") == ESP_OK);
    names(nm, &n);
    CHECK(n == 2 && !strcmp(nm[0], "小说") && !strcmp(nm[1], "历史"));
    restart();
    ajie_shelves_refresh();
    names(nm, &n);
    CHECK(!strcmp(nm[0], "小说") && !strcmp(nm[1], "历史"));

    remove(AJ_SHELVES_PATH);
    if (g_fail) { fprintf(stderr, "%d failures\n", g_fail); return 1; }
    printf("ajie shelves host test: all passed\n");
    return 0;
}
