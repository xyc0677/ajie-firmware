/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: MIT
 *
 * 微信读书协议测试向量输入：主机测试（C）与 CrossMux 参考程序（C++）共用，输出逐行比对。
 * WeRead protocol test-vector inputs shared by the host test (C) and the CrossMux reference
 * program (C++); their outputs are compared line by line.
 *
 * 冻结：仅用于主机测试。/ Frozen: host tests only.
 */
#pragma once
#include <stdint.h>

static const char* const WRV_STRINGS[] = {
    "",
    "a",
    "abc",
    "1",
    "813773",
    "22806788",
    "3300048397",
    "123456789",
    "1234567890",
    "123456789012345678901234567",
    "MP_WXS_3077416413",
    "CB_9Wk4Fz9Gb",
    "1700000000",
    "1764316800",
    "\xe4\xb9\xa6\xe5\x90\x8d",  // 书名
    "b=1&c=2&ct=3",
    "The quick brown fox jumps over the lazy dog",
    "0000000000000000000000000000000000000000000000000000000000000000000000000",
};
#define WRV_STRING_COUNT (sizeof(WRV_STRINGS) / sizeof(WRV_STRINGS[0]))

typedef struct {
    const char *book, *chapter, *psvts;
    uint32_t ts, rnd;
} wrv_content_t;

static const wrv_content_t WRV_CONTENT[] = {
    {"3300048397", "1", "abc123", 1764316800u, 0u},
    {"22806788", "42", "Zx-_09", 1764316801u, 9999u},
    {"813773", "4096", "psvtsValue", 1700000000u, 1234u},
    {"CB_9Wk4Fz9Gb", "7", "q1w2e3", 1764000000u, 77u},
};
#define WRV_CONTENT_COUNT (sizeof(WRV_CONTENT) / sizeof(WRV_CONTENT[0]))

typedef struct {
    const char *book, *chapter, *title, *psvts, *pclts, *token;
    uint32_t idx, offset, progress, now;
    int report;
    uint64_t ts_ms;
    uint32_t rn;
} wrv_progress_t;

static const wrv_progress_t WRV_PROGRESS[] = {
    {"3300048397", "12", "\xe7\xac\xac\xe5\x8d\x81\xe4\xba\x8c\xe7\xab\xa0 \"\xe8\xb5\xb7\xe7\x82\xb9\"", "abcDEF",
     "", "", 11, 0, 37, 1764316800u, 0, 0, 0},
    {"3300048397", "12", "Chapter Twelve: A very long title that exceeds twenty codepoints", "abcDEF", "0", "", 11,
     345, 37, 1764316800u, 1, 1764316800123ULL, 456},
    {"22806788", "3", "\xe5\xba\x8f", "Zx-_09", "pcl7", "tok_9", 2, 10, 100, 1700000000u, 1, 1700000000999ULL, 999},
    {"813773", "4096", "x/y?z&w", "p", "", "", 4095, 0, 0, 1764000000u, 0, 0, 0},
};
#define WRV_PROGRESS_COUNT (sizeof(WRV_PROGRESS) / sizeof(WRV_PROGRESS[0]))

// swapPositions：长度与尾部字节。/ swapPositions: length plus tail bytes.
typedef struct {
    uint32_t len;
    uint8_t tail[4];
} wrv_swap_t;

static const wrv_swap_t WRV_SWAP[] = {
    {4, {0}},           {10, {0}},           {11, {'A', 'b'}},      {20, {'z', 'Q'}},
    {31, {'0', '9', '_', 0}}, {40, {'a', 'b', 'c', 'd'}}, {1000, {'x', 'Y', '-', '_'}}, {123457, {'M', 'z', '3', '8'}},
};
#define WRV_SWAP_COUNT (sizeof(WRV_SWAP) / sizeof(WRV_SWAP[0]))

static const char* const WRV_B64[] = {
    "", "QQ", "QUI", "QUJD", "5Lmm5ZCN", "5Lmm5ZCN-_-_", "a+b/c==", "Zm9v YmFy\n", "A",
};
#define WRV_B64_COUNT (sizeof(WRV_B64) / sizeof(WRV_B64[0]))

static const char* const WRV_TOKEN_DOCS[] = {
    "<script>window.__INITIAL_STATE__={\"reader\":{\"psvts\":\"v1Abc-_9\",\"pclts\":\"77\"}}</script>",
    "{\"psvts\" : \"spaced\"}",
    "{\"psvts\":\"bad value\",\"psvts\":\"second\"}",
    "{\"xpsvts\":\"no\",\"psvts\":\"yes\"}",
    "{\"psvts\":\"\"}",
    "\"\"psvts\":\"q\"",
    "{\"bookId\":\"3300048397\",\"chapterUid\":5}",
    "{\"token\":\"tok_123\"}",
    "nothing here",
};
#define WRV_TOKEN_DOC_COUNT (sizeof(WRV_TOKEN_DOCS) / sizeof(WRV_TOKEN_DOCS[0]))
static const char* const WRV_TOKEN_KEYS[] = {"psvts", "pclts", "token", "bookId"};
#define WRV_TOKEN_KEY_COUNT (sizeof(WRV_TOKEN_KEYS) / sizeof(WRV_TOKEN_KEYS[0]))
