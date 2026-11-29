/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 主机测试替身：ajie_year.c 需要的书库与分类（由测试填内容）。
 * Host-test stand-ins for the library and shelves that ajie_year.c needs (the test fills them in).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char path[160];
    char author[64];
    int cat;  ///< 分类下标，-1 无 / category index, -1 none
} aj_book_t;

int ajie_library_count(void);
const aj_book_t* ajie_library_at(int index);
int ajie_shelves_of(const aj_book_t* b);
bool ajie_shelves_name(int i, char* out, size_t cap);
