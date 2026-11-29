/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: MIT
 *
 * CrossMux StreamingJsonParser 的空替身，只为让 WeReadProtocol.cpp 在主机上编译；
 * 参考程序不用到 JSON 解析。/ Empty stand-in for CrossMux StreamingJsonParser so WeReadProtocol.cpp
 * compiles on the host; the reference program does not exercise JSON parsing.
 *
 * 冻结：仅用于主机测试。/ Frozen: host tests only.
 */
#pragma once
#include <cstddef>

struct JsonCallbacks {
  void* ctx;
  void (*onKey)(void*, const char*, size_t);
  void (*onString)(void*, const char*, size_t);
  void (*onNumber)(void*, const char*, size_t);
  void (*onBool)(void*, bool);
  void (*onNull)(void*);
  void (*onObjectStart)(void*);
  void (*onObjectEnd)(void*);
  void (*onArrayStart)(void*);
  void (*onArrayEnd)(void*);
  void (*onStringChunk)(void*, const char*, size_t, bool);
};

class StreamingJsonParser {
 public:
  explicit StreamingJsonParser(JsonCallbacks callbacks) : callbacks_(callbacks) {}
  void reset() {}
  void feed(const char*, size_t) {}
  bool hasError() const { return false; }

 private:
  JsonCallbacks callbacks_;
};
