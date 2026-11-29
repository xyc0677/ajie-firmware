/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 待办与便签存储。有 TF 卡时存 /sdcard/.ajie/todo.json、/sdcard/.ajie/memo.json（先写 .tmp 再改名）；
 * 没卡时退到 NVS（每份 JSON 最多 1.5 KB）。卡上文件优先；存到卡上后清掉 NVS 里的旧份。
 * 列表放 PSRAM，所有读写持锁，可在 HTTP 任务里调用。网页按整表替换，设备上勾选、新增、置顶、删除。
 *
 * AJie to-do and sticky-note storage. With a TF card they live in /sdcard/.ajie/todo.json and
 * /sdcard/.ajie/memo.json (written to .tmp, then renamed); without one they fall back to NVS (1.5 KB of
 * JSON each). The card file wins; saving to the card drops the NVS copy. Lists live in PSRAM and every
 * access holds a lock, so the HTTP task may call in. The web page replaces whole lists; the device ticks,
 * adds, pins and deletes.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "epdiy.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AJ_TODO_MAX 60
#define AJ_TODO_TEXT 121  ///< 120 字节 + NUL / 120 bytes + NUL
#define AJ_MEMO_MAX 40
#define AJ_MEMO_TEXT 1001 ///< 1000 字节 + NUL / 1000 bytes + NUL

typedef struct {
    char text[AJ_TODO_TEXT];
    char due[11];  ///< "YYYY-MM-DD" 或空 / or empty
    bool done;
} aj_todo_t;

typedef struct {
    char text[AJ_MEMO_TEXT];
    bool pinned;
    uint32_t time;  ///< 写下时刻（UTC 秒，0 未知）/ Written at (UTC seconds, 0 unknown)
} aj_memo_t;

/// 重新读一遍（TF 卡可能刚挂上）。/ Reload (the card may have just mounted).
void ajie_todo_reload(void);

int ajie_todo_count(void);
/// 未完成的条数。/ Number of open items.
int ajie_todo_open_count(void);
bool ajie_todo_get(int i, aj_todo_t* out);
bool ajie_todo_toggle(int i);
bool ajie_todo_add(const char* text);
bool ajie_todo_remove(int i);
/// 删掉所有已完成的，返回删掉几条。/ Remove every finished item; returns how many.
int ajie_todo_clear_done(void);
/// {"items":[{"text","due","done"}]}，malloc 分配。/ malloc'd JSON.
char* ajie_todo_to_json(void);
esp_err_t ajie_todo_from_json(const char* json);

/// 便签按“置顶在前、新的在前”排好。/ Notes are ordered pinned first, newest first.
int ajie_memo_count(void);
bool ajie_memo_get(int i, aj_memo_t* out);
bool ajie_memo_set_pinned(int i, bool on);
bool ajie_memo_remove(int i);
/// {"items":[{"text","pinned","time"}]}，malloc 分配。/ malloc'd JSON.
char* ajie_memo_to_json(void);
esp_err_t ajie_memo_from_json(const char* json);

/// 首页小组件（在 app_ajie_todo.c / app_ajie_memo.c 里画）。/ Home widgets (drawn in app_ajie_todo.c / app_ajie_memo.c).
void aj_w_todo(uint8_t* fb, EpdRect r);
void aj_w_memo(uint8_t* fb, EpdRect r);

#ifdef __cplusplus
}
#endif
