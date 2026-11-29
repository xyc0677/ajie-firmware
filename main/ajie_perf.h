/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 上屏耗时埋点：每次刷屏记一条“页面 / 刷新类型 / 渲染耗时 / 刷屏耗时”，存进 32 项环形缓冲，
 * 并打日志 `perf page=… render=… push=… mode=…`。“关于本机 → 性能”页读它显示平均与最大值。
 * 渲染耗时由主循环 app_present 在 render 前后打点；刷屏耗时由 display.c 的各推屏出口打点，
 * 推屏时把尚未配对的渲染耗时一并记上。只在主循环线程调用。
 *
 * AJie present timing: every panel push records page / refresh kind / render time / push time into a
 * 32-entry ring and logs `perf page=… render=… push=… mode=…`. The About → Performance page shows averages
 * and maxima from it. app_present times render(); display.c times each push and attaches the pending render
 * time. Main-loop thread only.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AJ_PERF_RING 32

typedef struct {
    const char* page;     ///< 页面标题（静态字符串）/ Page title (static string)
    const char* mode;     ///< 刷新类型，如 "GC16" "GL16/area" / Refresh kind, e.g. "GC16", "GL16/area"
    uint32_t render_us;   ///< 渲染耗时，0 表示这次没有渲染 / Render time; 0 when nothing was rendered
    uint32_t push_us;     ///< 刷屏耗时 / Push time
} aj_perf_rec_t;

/// 设置之后推屏归属的页面（切页、present 时调用）。/ Set the page later pushes belong to.
void ajie_perf_set_page(const char* page);
/// 渲染开始 / 结束打点。/ Mark the start / end of a render.
void ajie_perf_render_begin(const char* page);
void ajie_perf_render_end(void);
/// 推屏结束后调用：记一条并打日志。/ Call after a push: record and log one entry.
void ajie_perf_push(const char* mode, int64_t push_us);
/// 环形缓冲里的条数（最多 AJ_PERF_RING）与第 i 新的一条（0 = 最新）。/ Count and the i-th newest record.
int ajie_perf_count(void);
bool ajie_perf_get(int i, aj_perf_rec_t* out);
void ajie_perf_clear(void);

#ifdef __cplusplus
}
#endif
