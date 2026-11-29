/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie Calibre 无线连接：Calibre「连接到智能设备 / 无线设备」协议的设备端（按协议自行实现，未使用 Calibre 或
 * KOReader 代码）。流程：UDP 广播到 54982/48123/39001/44044/59678 发现 Calibre（或用网页里填的地址），TCP 连上后
 * 按「十进制长度 + JSON 数组 [操作码, {…}]」收发；收到 SEND_BOOK 就把后面 length 字节的书写进书库根目录。
 * 只收书：向 Calibre 报告设备上 0 本书，不回传、不删除（Calibre 发来的删除只记一条通知）。
 * 后台任务处理网络，页面只读状态；联网会话由页面开关。
 *
 * AJie Calibre wireless: the device side of Calibre's "Connect to smart device" protocol, implemented from the
 * protocol (no Calibre or KOReader code). UDP broadcast to 54982/48123/39001/44044/59678 to discover Calibre (or
 * use the address set on the web page); over TCP, messages are "decimal length + JSON array [opcode, {...}]";
 * SEND_BOOK is followed by `length` raw bytes written into the library root. Receive only: reports 0 books, never
 * uploads or deletes (a delete request from Calibre only adds a notification). A worker task does the networking;
 * the page reads the status and owns the network session.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AJ_CAL_IDLE = 0,
    AJ_CAL_SEARCHING,   ///< 广播找 Calibre / Broadcasting for Calibre
    AJ_CAL_CONNECTING,
    AJ_CAL_CONNECTED,   ///< 已连上，等 Calibre 发书 / Connected, waiting for books
    AJ_CAL_RECEIVING,   ///< 正在收一本书 / Receiving a book
    AJ_CAL_FAILED,      ///< 见 msg / See msg
} aj_cal_state_t;

typedef struct {
    aj_cal_state_t state;
    char server[48];    ///< Calibre 主机名或地址 / Calibre host
    char library[48];   ///< Calibre 书库名 / Library name
    char book[96];      ///< 正在收 / 最近收的书名 / Current or last book title
    int pct;            ///< 当前这本的进度 / Current book progress
    int received;       ///< 本次连接收到几本 / Books received this connection
    int this_book, total_books;
    char msg[96];
} aj_cal_status_t;

/// 开始（网络必须已就绪）。已在跑返回 false。/ Start (network must be ready). False when already running.
bool ajie_calibre_start(void);
/// 停止并等后台任务退出（最多约 3 秒）。/ Stop and wait for the worker (about 3 s at most).
void ajie_calibre_stop(void);
bool ajie_calibre_running(void);
void ajie_calibre_status(aj_cal_status_t* out);
/// 自上次调用以来收到的新书数（主循环用来让书库重扫）。/ New books since the last call (main loop triggers a rescan).
int ajie_calibre_take_new(void);
/// 取走 Calibre 要求删除的本数（只提示，不删）。/ Take the count of delete requests (notice only).
int ajie_calibre_take_deletes(void);

#ifdef __cplusplus
}
#endif
