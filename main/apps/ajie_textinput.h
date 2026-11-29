/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 共用的文字输入页：英文 / 拼音（中文）两种模式的屏幕键盘。调用方 ajie_textinput_open() 后把控制权交给本页，
 * 用户点“完成”时回调 done(text, true)，点页头返回箭头时回调 done(NULL, false)，之后本页自己返回上一页。
 * 中文模式见 ajie_ime.h：输入拼音字母，候选条里点字上屏，空格选第一个，数字 1-6 选候选。
 *
 * Shared text input page: an on-screen keyboard with English and pinyin (Chinese) modes. A caller opens it with
 * ajie_textinput_open(); "Done" calls done(text, true), the header back arrow calls done(NULL, false), and the page
 * then returns by itself. Chinese mode is described in ajie_ime.h: type pinyin letters, tap a candidate to commit,
 * space picks the first one, digits 1-6 pick a candidate.
 */
#pragma once

#include <stdbool.h>

#include "app.h"

typedef void (*ajie_textinput_done_fn)(const char* text, bool ok);

/// 打开输入页。max_chars 按字符计；max_bytes 另限 UTF-8 字节数（0 = 不限，用于用户名这类有字节上限的字段）；allow_empty 为 false 时空文本点“完成”无效。
/// 回调在输入页的手势处理里被调用，之后输入页请求返回；回调里不要再请求别的页面。
/// Open the input page. max_chars counts characters; max_bytes additionally caps UTF-8 bytes (0 = no cap, for fields with a byte limit such as user names); with allow_empty false an empty text cannot be accepted.
/// The callback runs inside the page's gesture handler and the page then asks to return; do not request another page from it.
void ajie_textinput_open(app_ctx_t* ctx, const char* title, const char* hint, const char* initial, int max_chars,
                         int max_bytes, bool allow_empty, ajie_textinput_done_fn done);

extern const app_desc_t app_ajie_textinput;
