/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：文本编码识别与逐字符解码（UTF-8、GBK、UTF-16、Big5、Shift-JIS、EUC-JP、cp1252、cp1251），不依赖界面与 ESP-IDF。
 * English: Text encoding detection and per-character decoding (UTF-8, GBK, UTF-16, Big5, Shift-JIS, EUC-JP, cp1252,
 *          cp1251), free of UI and ESP-IDF dependencies.
 * 冻结：无效字节以 U+FFFD 替换并只消费一个字节；不写文件。
 * Frozen: invalid bytes become U+FFFD and consume one byte; never writes files.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BOOK_ENC_UTF8 = 0,
    BOOK_ENC_GBK,
    BOOK_ENC_UTF16LE,
    BOOK_ENC_UTF16BE,
    BOOK_ENC_BIG5,
    BOOK_ENC_SJIS,
    BOOK_ENC_EUCJP,
    BOOK_ENC_CP1252,
    BOOK_ENC_CP1251,
    BOOK_ENC_COUNT,
} book_enc_t;

/// 识别样本的编码；*bom 返回开头 BOM 字节数。/ Detect the encoding of a sample; *bom gets the BOM byte count.
book_enc_t book_enc_detect(const uint8_t* s, size_t n, bool sample_is_prefix, size_t* bom);
/// 解一个字符：返回消费的字节数（至少 1，n==0 返回 0），*cp 为 Unicode 码点（无效为 0xFFFD）。
/// Decode one character: returns bytes consumed (at least 1, 0 when n==0); *cp is the code point (0xFFFD when invalid).
/// UTF-16 单字节尾部（不足一个码元）当作无效并消费剩余字节。/ A lone trailing UTF-16 byte is invalid and consumed.
size_t book_enc_next(book_enc_t enc, const uint8_t* s, size_t n, uint32_t* cp);
/// 把一个码点编码成 UTF-8，返回字节数（1~4）。/ Encode a code point as UTF-8, returning 1-4 bytes.
size_t book_enc_put_utf8(uint32_t cp, char out[4]);
/// 整段转码成 UTF-8（PSRAM/堆，调用方 free，NUL 结尾）；失败返回 NULL。/ Convert a whole buffer to UTF-8 (heap, caller frees, NUL-terminated).
char* book_enc_to_utf8(book_enc_t enc, const uint8_t* s, size_t n, size_t* out_len);
/// 由名字（charset 声明里的）取编码，未知返回 false。/ Look an encoding up by its declared charset name; false when unknown.
bool book_enc_by_name(const char* name, book_enc_t* out);
