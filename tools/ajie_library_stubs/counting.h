// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 书库主机测试：给 ajie_library.c 的 fopen / stat 计数（-include 进去）。/ Library host test: count fopen / stat in ajie_library.c.
#pragma once
#include <stdio.h>
#include <sys/stat.h>
FILE* counted_fopen(const char* p, const char* m);
int counted_stat(const char* p, struct stat* st);
#define fopen counted_fopen
#define stat(p, s) counted_stat(p, s)
