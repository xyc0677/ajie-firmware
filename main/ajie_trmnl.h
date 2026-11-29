/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie TRMNL 兼容客户端：按 TRMNL 公开的 BYOS 设备接口（GET /api/setup 用 MAC 换密钥，GET /api/display
 * 取图片地址与刷新间隔）把设备当 TRMNL 屏用。只按接口文档实现，没有用 TRMNL 固件（GPL-3.0）的代码。
 * 图片解成 684×1216 灰度帧放在 PSRAM，原图缓存到内部存储，开机后离线也能显示上一张。
 *
 * AJie TRMNL-compatible client: following TRMNL's public BYOS device API (GET /api/setup trades the MAC
 * for a key, GET /api/display returns the image URL and refresh interval) the device acts as a TRMNL
 * screen. Implemented from the API docs only; no code from the TRMNL firmware (GPL-3.0) is used. Images
 * are decoded into a 684x1216 gray frame in PSRAM and the original is cached on internal storage so
 * the last one shows offline after a reboot.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/// 当前帧（684×1216，8 位灰度，255 白），没有返回 NULL。主线程。/ Current frame or NULL. Main thread.
const uint8_t* ajie_trmnl_frame(void);
/// 有新帧就换上并返回 true（主线程）。/ Swap in a new frame if one arrived (main thread).
bool ajie_trmnl_take_new(void);
/// 从缓存解出上一张（主线程，进页时）。/ Decode the cached image (main thread, on entry).
void ajie_trmnl_load_cache(void);
/// 离页释放帧内存。/ Free the frame when leaving.
void ajie_trmnl_release(void);
/// 服务器给的刷新间隔（秒，已夹到 60–86400）。/ Server refresh interval in seconds, clamped to 60-86400.
int ajie_trmnl_refresh_s(void);
/// 最近一次的提示（未注册、出错等），没有为空串。/ Latest notice (not registered, error...), empty when none.
const char* ajie_trmnl_msg(void);
/// 设备 ID（Wi-Fi MAC，AA:BB:…）。/ Device ID (Wi-Fi MAC, AA:BB:...).
void ajie_trmnl_device_id(char* out, size_t cap);
/// 上次成功拉取的 UTC 秒。/ UTC seconds of the last successful fetch.
uint32_t ajie_trmnl_updated(void);
