/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 年度阅读报告的数据：一年读完几本、总时长、读书天数与最长连续、最爱的作者/分类、每月分钟、最长的一次阅读。
 * 设备上的报告页和传书网页（/ajie?k=year）共用这一份。每日分钟取自按天记录（最近 53 周，所以只出当年），
 * 作者/分类/最长一次取自逐日书目日志（会话），不需要书还在书架里时只缺作者/分类。
 *
 * AJie year-in-reading data: books finished, total time, reading days and longest streak, favourite author/category,
 * minutes per month and the longest single session. Shared by the on-device report page and the transfer page
 * (/ajie?k=year). Daily minutes come from the per-day record (last 53 weeks, hence only the current year); author,
 * category and the longest session come from the per-day session log, and a book gone from the shelf only loses its
 * author/category.
 *
 * 冻结：只在主循环或 HTTP 任务里调用，会读 TF 卡文件。/ Frozen: main loop or HTTP task; reads card files.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int year;
    bool dated;            ///< 时间已对过 / Clock is set
    int goal;              ///< 年度目标本数 / Year goal in books
    int finished;          ///< 今年读完 / Finished this year
    int total_min;         ///< 今年总分钟 / Minutes this year
    int read_days;         ///< 读书天数 / Days with reading
    int best_streak;       ///< 今年最长连续 / Longest streak this year
    int month_min[12];     ///< 每月分钟 / Minutes per month
    char fav_author[64];   ///< 读得最久的作者，空 = 没有 / Most-read author, empty = none
    int fav_author_min;
    char fav_cat[40];      ///< 读得最久的分类，空 = 没有 / Most-read category, empty = none
    int fav_cat_min;
    int longest_min;       ///< 最长的一次阅读（分钟）/ Longest single session in minutes
    int32_t longest_day;   ///< 那一天，-1 无 / That day, -1 none
    char longest_title[80];
} aj_year_t;

/// 计算今年的报告；时间没对过时 dated = false，其余清零。/ Compute this year's report; undated leaves dated = false and zeros.
void ajie_year_compute(aj_year_t* out);
