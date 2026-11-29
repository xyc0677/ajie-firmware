/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：内存诊断。开机后约 30 s、150 s、300 s 各打一行内部 RAM / PSRAM 余量和已知任务的栈余量（日志关键字
 *       "heapdiag"），tools/ram_report.py 用它们汇总。只读，不分配内存，不改变行为。
 * English: Memory diagnostics. About 30 s, 150 s and 300 s after boot it logs one line of internal RAM / PSRAM headroom
 *          and the stack headroom of the known tasks (log tag "heapdiag"); tools/ram_report.py summarizes them.
 *          Read-only, no allocation, no behaviour change.
 */
#pragma once

/// 开机时调用一次；定时器是一次性链，打完第三次就停。/ Call once at boot; a one-shot timer chain that stops after the third sample.
void ajie_heapdiag_start(void);
