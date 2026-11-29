// 主机测试：可设置的“今天”。/ Host test: a settable today.
#pragma once
#include <stdbool.h>
extern int g_today_y, g_today_m, g_today_d;
static inline bool aj_local_time(int* y, int* mo, int* d, int* wd, int* h, int* mi) {
    if (!g_today_y) return false;
    *y = g_today_y; *mo = g_today_m; *d = g_today_d; *wd = 0; *h = 12; *mi = 0; return true;
}
