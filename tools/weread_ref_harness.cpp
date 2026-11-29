/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-FileCopyrightText: 2026 CrossMux / CrossPoint Reader contributors (WeReadWebApi)
 * SPDX-License-Identifier: MIT
 *
 * CrossMux 参考程序：直接编译 CrossMux 的 WeReadProtocol.cpp，并把 WeReadClient.cpp 里的
 * makeWebAppId / makeContentBody / makeProgressBody / reverseSwaps / combineAndDecode 原样摘过来，
 * 只把时钟、随机数和 HalFile 换成参数与内存缓冲。输出与 weread_host_test 的 vectors 模式逐行比对。
 *
 * CrossMux reference program: compiles CrossMux WeReadProtocol.cpp directly and copies
 * makeWebAppId / makeContentBody / makeProgressBody / reverseSwaps / combineAndDecode from
 * WeReadClient.cpp verbatim, replacing only the clock, RNG and HalFile with parameters and memory
 * buffers. Its output is diffed line by line against weread_host_test's vectors mode.
 *
 * 用法 / Usage: weread_ref vectors | weread_ref decode <dir>
 * 冻结：仅用于主机测试。/ Frozen: host tests only.
 */
#define CC_DEPRECATED_IGNORE
#include <CommonCrypto/CommonDigest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "WeReadProtocol.h"

extern "C" {
#include "weread_vectors.h"
}

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace {

constexpr const char* kUserAgent =
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) "
    "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/135.0.0.0 "
    "Safari/537.36 Edg/135.0.0.0";

bool md5Hex(const uint8_t* data, const size_t len, char out[33]) {
  unsigned char d[CC_MD5_DIGEST_LENGTH];
  CC_MD5(data, (CC_LONG)len, d);
  for (int i = 0; i < 16; ++i) snprintf(out + i * 2, 3, "%02x", d[i]);
  out[32] = '\0';
  return true;
}

bool sha256Hex(const char* value, char* out, const size_t outSize) {
  if (!value || !out || outSize < 65) return false;
  unsigned char d[CC_SHA256_DIGEST_LENGTH];
  CC_SHA256(value, (CC_LONG)strlen(value), d);
  for (int i = 0; i < 32; ++i) snprintf(out + i * 2, outSize - i * 2, "%02x", d[i]);
  out[64] = '\0';
  return true;
}

// ---- 以下摘自 CrossMux WeReadClient.cpp / Copied from CrossMux WeReadClient.cpp ----
bool appendText(char* out, const size_t outSize, size_t& position, const char* value, const size_t length) {
  if (!out || !value || position + length >= outSize) return false;
  memcpy(out + position, value, length);
  position += length;
  out[position] = '\0';
  return true;
}

bool appendText(char* out, const size_t outSize, size_t& position, const char* value) {
  return value && appendText(out, outSize, position, value, strlen(value));
}

bool appendUnsigned(char* out, const size_t outSize, size_t& position, const uint64_t value) {
  char number[24];
  const int length = snprintf(number, sizeof(number), "%llu", static_cast<unsigned long long>(value));
  return length > 0 && static_cast<size_t>(length) < sizeof(number) &&
         appendText(out, outSize, position, number, static_cast<size_t>(length));
}

bool appendUrlEncodedPrefix(char* out, const size_t outSize, size_t& position, const char* value,
                            const size_t maxCodepoints) {
  if (!value) return false;
  static constexpr char kHex[] = "0123456789ABCDEF";
  size_t codepoints = 0;
  const auto* cursor = reinterpret_cast<const uint8_t*>(value);
  while (*cursor && codepoints < maxCodepoints) {
    size_t width = 1;
    if ((*cursor & 0xE0) == 0xC0) {
      width = 2;
    } else if ((*cursor & 0xF0) == 0xE0) {
      width = 3;
    } else if ((*cursor & 0xF8) == 0xF0) {
      width = 4;
    } else if (*cursor >= 0x80) {
      return false;
    }
    for (size_t i = 1; i < width; ++i) {
      if ((cursor[i] & 0xC0) != 0x80) return false;
    }
    for (size_t i = 0; i < width; ++i) {
      const uint8_t c = cursor[i];
      if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
          c == '.' || c == '~') {
        const char plain = static_cast<char>(c);
        if (!appendText(out, outSize, position, &plain, 1)) return false;
      } else {
        const char encoded[] = {'%', kHex[c >> 4], kHex[c & 0x0F]};
        if (!appendText(out, outSize, position, encoded, sizeof(encoded))) return false;
      }
    }
    cursor += width;
    ++codepoints;
  }
  return true;
}

bool appendJsonPrefix(char* out, const size_t outSize, size_t& position, const char* value,
                      const size_t maxCodepoints) {
  if (!value) return false;
  size_t codepoints = 0;
  const auto* cursor = reinterpret_cast<const uint8_t*>(value);
  while (*cursor && codepoints < maxCodepoints) {
    size_t width = 1;
    if ((*cursor & 0xE0) == 0xC0) {
      width = 2;
    } else if ((*cursor & 0xF0) == 0xE0) {
      width = 3;
    } else if ((*cursor & 0xF8) == 0xF0) {
      width = 4;
    } else if (*cursor >= 0x80) {
      return false;
    }
    for (size_t i = 1; i < width; ++i) {
      if ((cursor[i] & 0xC0) != 0x80) return false;
    }
    if (width == 1 && (*cursor == '"' || *cursor == '\\')) {
      const char escaped[] = {'\\', static_cast<char>(*cursor)};
      if (!appendText(out, outSize, position, escaped, sizeof(escaped))) return false;
    } else if (width == 1 && *cursor < 0x20) {
    } else if (!appendText(out, outSize, position, reinterpret_cast<const char*>(cursor), width)) {
      return false;
    }
    cursor += width;
    ++codepoints;
  }
  return true;
}

bool makeWebAppId(char* out, const size_t outSize) {
  if (!out || outSize == 0) return false;
  char prefix[13] = {};
  size_t prefixLength = 0;
  const char* cursor = kUserAgent;
  while (*cursor && prefixLength < 12) {
    while (*cursor == ' ') ++cursor;
    const char* start = cursor;
    while (*cursor && *cursor != ' ') ++cursor;
    if (cursor == start) break;
    prefix[prefixLength++] = static_cast<char>('0' + ((cursor - start) % 10));
  }
  uint32_t hash = 0;
  for (const auto* p = reinterpret_cast<const uint8_t*>(kUserAgent); *p; ++p) {
    hash = (131U * hash + *p) & 0x7fffffffU;
  }
  const int length =
      snprintf(out, outSize, "wb%.*sh%u", static_cast<int>(prefixLength), prefix, static_cast<unsigned>(hash));
  return length > 0 && static_cast<size_t>(length) < outSize;
}

bool isSafeProtocolToken(const char* value) {
  if (!value || !value[0]) return false;
  for (const auto* p = reinterpret_cast<const uint8_t*>(value); *p; ++p) {
    if (!std::isalnum(*p) && *p != '-' && *p != '_') return false;
  }
  return true;
}

// 时间戳与随机数改为参数。/ Timestamp and random value become parameters.
bool makeContentBody(const char* bookId, const char* chapterUid, const char* psvts, uint32_t timestamp,
                     uint32_t randomValue, char* scratch, const size_t scratchSize, size_t& bodySize) {
  if (timestamp == 0 || !isSafeProtocolToken(psvts)) return false;
  char encodedBook[128];
  char encodedChapter[128];
  char timestampText[16];
  char encodedTimestamp[128];
  snprintf(timestampText, sizeof(timestampText), "%u", static_cast<unsigned>(timestamp));
  if (!WeReadProtocol::encodeId(bookId, md5Hex, encodedBook, sizeof(encodedBook)) ||
      !WeReadProtocol::encodeId(chapterUid, md5Hex, encodedChapter, sizeof(encodedChapter)) ||
      !WeReadProtocol::encodeId(timestampText, md5Hex, encodedTimestamp, sizeof(encodedTimestamp))) {
    return false;
  }
  if (strcmp(encodedTimestamp, psvts) == 0) {
    ++timestamp;
    snprintf(timestampText, sizeof(timestampText), "%u", static_cast<unsigned>(timestamp));
    if (!WeReadProtocol::encodeId(timestampText, md5Hex, encodedTimestamp, sizeof(encodedTimestamp))) {
      return false;
    }
  }
  const uint32_t requestRandom = randomValue * randomValue;
  char encodedPsvts[256];
  if (!WeReadProtocol::urlEncode(psvts, encodedPsvts, sizeof(encodedPsvts))) return false;
  const int queryLen = snprintf(scratch, scratchSize, "b=%s&c=%s&ct=%u&pc=%s&prevChapter=false&ps=%s&r=%u&sc=1&st=0",
                                encodedBook, encodedChapter, static_cast<unsigned>(timestamp), encodedTimestamp,
                                encodedPsvts, static_cast<unsigned>(requestRandom));
  if (queryLen <= 0 || static_cast<size_t>(queryLen) >= scratchSize) return false;
  char signature[24];
  if (!WeReadProtocol::signQuery(scratch, signature, sizeof(signature))) return false;
  const int jsonLen = snprintf(scratch, scratchSize,
                               "{\"b\":\"%s\",\"c\":\"%s\",\"r\":%u,\"ct\":%u,\"ps\":\"%s\",\"pc\":\"%s\","
                               "\"sc\":1,\"prevChapter\":\"false\",\"st\":0,\"s\":\"%s\"}",
                               encodedBook, encodedChapter, static_cast<unsigned>(requestRandom),
                               static_cast<unsigned>(timestamp), psvts, encodedTimestamp, signature);
  if (jsonLen <= 0 || static_cast<size_t>(jsonLen) >= scratchSize) return false;
  bodySize = static_cast<size_t>(jsonLen);
  return true;
}

bool appendEncodedId(char* out, const size_t outSize, size_t& position, char* work, const size_t workSize,
                     const char* value) {
  return WeReadProtocol::encodeId(value, md5Hex, work, workSize) && appendText(out, outSize, position, work);
}

struct TocRecord {
  char chapterUid[64];
  char title[256];
  uint32_t chapterIdx;
};

bool appendProgressQuery(char* out, const size_t outSize, char* work, const size_t workSize, const char* bookId,
                         const TocRecord& chapter, const uint32_t chapterOffset, const uint32_t progress,
                         const uint32_t now, const char* psvts, const char* pclts, const char* token, const bool report,
                         const uint64_t timestampMs, const uint32_t randomNumber) {
  size_t position = 0;
  out[0] = '\0';
  if (!makeWebAppId(work, workSize) || !appendText(out, outSize, position, "appId=") ||
      !appendText(out, outSize, position, work) || !appendText(out, outSize, position, "&b=") ||
      !appendEncodedId(out, outSize, position, work, workSize, bookId) || !appendText(out, outSize, position, "&c=") ||
      !appendEncodedId(out, outSize, position, work, workSize, chapter.chapterUid) ||
      !appendText(out, outSize, position, "&ci=") || !appendUnsigned(out, outSize, position, chapter.chapterIdx) ||
      !appendText(out, outSize, position, "&co=") || !appendUnsigned(out, outSize, position, chapterOffset) ||
      !appendText(out, outSize, position, "&ct=") || !appendUnsigned(out, outSize, position, now) ||
      !appendText(out, outSize, position, "&pc=")) {
    return false;
  }
  if (WeReadProtocol::hasUsablePclts(pclts)) {
    if (!appendText(out, outSize, position, pclts)) return false;
  } else {
    char nowText[16];
    snprintf(nowText, sizeof(nowText), "%u", static_cast<unsigned>(now));
    if (!appendEncodedId(out, outSize, position, work, workSize, nowText)) return false;
  }
  if (!appendText(out, outSize, position, "&pr=") || !appendUnsigned(out, outSize, position, progress) ||
      !appendText(out, outSize, position, "&ps=") || !appendUrlEncodedPrefix(out, outSize, position, psvts, SIZE_MAX)) {
    return false;
  }
  if (report) {
    if (!appendText(out, outSize, position, "&rn=") || !appendUnsigned(out, outSize, position, randomNumber) ||
        !appendText(out, outSize, position, "&sg=")) {
      return false;
    }
    const int sourceLength = snprintf(work, workSize, "%llu%u%s", static_cast<unsigned long long>(timestampMs),
                                      static_cast<unsigned>(randomNumber), token);
    if (sourceLength <= 0 || static_cast<size_t>(sourceLength) >= workSize || !sha256Hex(work, work, workSize) ||
        !appendText(out, outSize, position, work)) {
      return false;
    }
  }
  if (!appendText(out, outSize, position, "&sm=") ||
      !appendUrlEncodedPrefix(out, outSize, position, chapter.title, 20)) {
    return false;
  }
  return !report || (appendText(out, outSize, position, "&ts=") && appendUnsigned(out, outSize, position, timestampMs));
}

// now / 随机数 / 毫秒时间戳 / 进度改为参数。/ now, random, millisecond timestamp and progress become parameters.
bool makeProgressBody(const char* bookId, const TocRecord& chapter, const uint32_t chapterOffset,
                      const uint32_t progress, const uint32_t now, const char* psvts, const char* pclts,
                      const char* readerToken, const bool report, const uint64_t timestampMs,
                      const uint32_t randomNumber, char* body, const size_t bodySize, char* work, const size_t workSize,
                      size_t& written) {
  static constexpr char kDefaultReaderToken[] = "3c5c8717f3daf09iop3423zafeqoi";
  if (now == 0 || !isSafeProtocolToken(bookId) || !isSafeProtocolToken(chapter.chapterUid) ||
      !isSafeProtocolToken(psvts)) {
    return false;
  }
  const char* token = readerToken && readerToken[0] ? readerToken : kDefaultReaderToken;
  if (!isSafeProtocolToken(token) || (pclts && pclts[0] && !isSafeProtocolToken(pclts))) return false;
  if (!appendProgressQuery(body, bodySize, work, workSize, bookId, chapter, chapterOffset, progress, now, psvts, pclts,
                           token, report, timestampMs, randomNumber)) {
    return false;
  }
  char signature[24];
  if (!WeReadProtocol::signQuery(body, signature, sizeof(signature))) return false;

  size_t position = 0;
  body[0] = '\0';
  if (!makeWebAppId(work, workSize) || !appendText(body, bodySize, position, "{\"appId\":\"") ||
      !appendText(body, bodySize, position, work) || !appendText(body, bodySize, position, "\",\"b\":\"") ||
      !appendEncodedId(body, bodySize, position, work, workSize, bookId) ||
      !appendText(body, bodySize, position, "\",\"c\":\"") ||
      !appendEncodedId(body, bodySize, position, work, workSize, chapter.chapterUid) ||
      !appendText(body, bodySize, position, "\",\"ci\":") ||
      !appendUnsigned(body, bodySize, position, chapter.chapterIdx) ||
      !appendText(body, bodySize, position, ",\"co\":") || !appendUnsigned(body, bodySize, position, chapterOffset) ||
      !appendText(body, bodySize, position, ",\"sm\":\"") ||
      !appendJsonPrefix(body, bodySize, position, chapter.title, 20) ||
      !appendText(body, bodySize, position, "\",\"pr\":") || !appendUnsigned(body, bodySize, position, progress) ||
      !appendText(body, bodySize, position, ",\"ct\":") || !appendUnsigned(body, bodySize, position, now) ||
      !appendText(body, bodySize, position, ",\"ps\":\"") || !appendText(body, bodySize, position, psvts) ||
      !appendText(body, bodySize, position, "\",\"pc\":\"")) {
    return false;
  }
  if (WeReadProtocol::hasUsablePclts(pclts)) {
    if (!appendText(body, bodySize, position, pclts)) return false;
  } else {
    char nowText[16];
    snprintf(nowText, sizeof(nowText), "%u", static_cast<unsigned>(now));
    if (!appendEncodedId(body, bodySize, position, work, workSize, nowText)) return false;
  }
  if (!appendText(body, bodySize, position, "\"")) return false;
  if (report) {
    if (!appendText(body, bodySize, position, ",\"ts\":") || !appendUnsigned(body, bodySize, position, timestampMs) ||
        !appendText(body, bodySize, position, ",\"rn\":") || !appendUnsigned(body, bodySize, position, randomNumber)) {
      return false;
    }
    const int sourceLength = snprintf(work, workSize, "%llu%u%s", static_cast<unsigned long long>(timestampMs),
                                      static_cast<unsigned>(randomNumber), token);
    if (sourceLength <= 0 || static_cast<size_t>(sourceLength) >= workSize || !sha256Hex(work, work, workSize) ||
        !appendText(body, bodySize, position, ",\"sg\":\"") || !appendText(body, bodySize, position, work) ||
        !appendText(body, bodySize, position, "\"")) {
      return false;
    }
  }
  if (!appendText(body, bodySize, position, ",\"s\":\"") || !appendText(body, bodySize, position, signature) ||
      !appendText(body, bodySize, position, "\"}")) {
    return false;
  }
  written = position;
  return true;
}

// validateShard / reverseSwaps / combineAndDecode：HalFile 换成内存。/ HalFile replaced by memory.
bool validateShard(const std::vector<uint8_t>& file) {
  if (file.size() <= 32) return false;
  char actual[33];
  md5Hex(file.data() + 32, file.size() - 32, actual);
  return WeReadProtocol::matchesMd5(reinterpret_cast<const char*>(file.data()), 32, actual, 32);
}

bool reverseSwaps(std::vector<uint8_t>& file) {
  const size_t length = file.size();
  if (length < 4) return false;
  const size_t tailLen = std::min<size_t>(4, (length + 9) / 10);
  uint8_t tail[4] = {};
  memcpy(tail, file.data() + length - tailLen, tailLen);
  uint32_t positions[10] = {};
  const size_t count = WeReadProtocol::swapPositions(length, tail, tailLen, positions);
  if (count == 0 || (count & 1U)) return false;
  for (size_t pair = count; pair >= 2; pair -= 2) {
    for (int delta = 1; delta >= 0; --delta) {
      const size_t left = positions[pair - 1] + static_cast<size_t>(delta);
      const size_t right = positions[pair - 2] + static_cast<size_t>(delta);
      if (left >= length || right >= length) continue;
      std::swap(file[left], file[right]);
    }
    if (pair == 2) break;
  }
  return true;
}

bool decoderSink(void* raw, const uint8_t* data, const size_t len) {
  auto* out = static_cast<std::vector<uint8_t>*>(raw);
  out->insert(out->end(), data, data + len);
  return true;
}

bool combineAndDecode(const std::vector<std::vector<uint8_t>>& shards, std::vector<uint8_t>& decoded) {
  std::vector<uint8_t> encoded;
  bool skipFirst = true;
  for (const auto& shard : shards) {
    if (shard.size() < 32) return false;
    size_t offset = 32;
    if (skipFirst && shard.size() > 32) {
      offset = 33;
      skipFirst = false;
    }
    encoded.insert(encoded.end(), shard.begin() + offset, shard.end());
  }
  if (!reverseSwaps(encoded)) return false;
  WeReadProtocol::Base64UrlDecoder decoder(decoderSink, &decoded);
  if (!decoder.feed(encoded.data(), encoded.size())) return false;
  return decoder.finish();
}

void printEscaped(const char* tag, size_t index, const char* value) {
  printf("%s[%zu]\t%s\n", tag, index, value ? value : "FAIL");
}

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  uint8_t buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
  fclose(f);
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 2 && !strcmp(argv[1], "vectors")) {
    char out[4096];
    for (size_t i = 0; i < WRV_STRING_COUNT; ++i) {
      const char* s = WRV_STRINGS[i];
      char md5[33];
      md5Hex(reinterpret_cast<const uint8_t*>(s), strlen(s), md5);
      printEscaped("md5", i, md5);
      char sha[65];
      sha256Hex(s, sha, sizeof(sha));
      printEscaped("sha256", i, sha);
      char crc[16];
      snprintf(crc, sizeof(crc), "%08x",
               (unsigned)~WeReadProtocol::crc32Update(0xFFFFFFFFu, reinterpret_cast<const uint8_t*>(s), strlen(s)));
      printEscaped("crc", i, crc);
      printEscaped("e", i, WeReadProtocol::encodeId(s, md5Hex, out, 128) ? out : nullptr);
      printEscaped("s", i, WeReadProtocol::signQuery(s, out, 24) ? out : nullptr);
      printEscaped("url", i, WeReadProtocol::urlEncode(s, out, sizeof(out)) ? out : nullptr);
    }
    makeWebAppId(out, sizeof(out));
    printEscaped("appid", 0, out);
    for (size_t i = 0; i < WRV_CONTENT_COUNT; ++i) {
      const auto& c = WRV_CONTENT[i];
      size_t n = 0;
      printEscaped("content", i, makeContentBody(c.book, c.chapter, c.psvts, c.ts, c.rnd, out, sizeof(out), n) ? out : nullptr);
    }
    for (size_t i = 0; i < WRV_PROGRESS_COUNT; ++i) {
      const auto& p = WRV_PROGRESS[i];
      TocRecord rec{};
      snprintf(rec.chapterUid, sizeof(rec.chapterUid), "%s", p.chapter);
      snprintf(rec.title, sizeof(rec.title), "%s", p.title);
      rec.chapterIdx = p.idx;
      char work[256];
      size_t n = 0;
      printEscaped("progress", i,
                   makeProgressBody(p.book, rec, p.offset, p.progress, p.now, p.psvts, p.pclts, p.token, p.report != 0,
                                    p.ts_ms, p.rn, out, sizeof(out), work, sizeof(work), n)
                       ? out
                       : nullptr);
    }
    for (size_t i = 0; i < WRV_SWAP_COUNT; ++i) {
      const auto& s = WRV_SWAP[i];
      const size_t tailLen = s.len < 11 ? 0 : std::min<size_t>(4, (s.len + 9) / 10);
      uint32_t pos[10] = {};
      const size_t count = WeReadProtocol::swapPositions(s.len, s.tail, tailLen, pos);
      std::string line = std::to_string(count);
      for (size_t k = 0; k < count; ++k) line += " " + std::to_string(pos[k]);
      printEscaped("swap", i, line.c_str());
    }
    for (size_t i = 0; i < WRV_B64_COUNT; ++i) {
      std::vector<uint8_t> dec;
      WeReadProtocol::Base64UrlDecoder decoder(decoderSink, &dec);
      const bool ok = decoder.feed(reinterpret_cast<const uint8_t*>(WRV_B64[i]), strlen(WRV_B64[i])) && decoder.finish();
      std::string hex;
      for (uint8_t b : dec) {
        char h[3];
        snprintf(h, sizeof(h), "%02x", b);
        hex += h;
      }
      printEscaped("b64", i, ok ? hex.c_str() : nullptr);
    }
    for (size_t d = 0; d < WRV_TOKEN_DOC_COUNT; ++d) {
      for (size_t k = 0; k < WRV_TOKEN_KEY_COUNT; ++k) {
        char value[64];
        WeReadProtocol::PsvtsExtractor ex(value, sizeof(value), WRV_TOKEN_KEYS[k]);
        ex.reset();
        ex.feed(reinterpret_cast<const uint8_t*>(WRV_TOKEN_DOCS[d]), strlen(WRV_TOKEN_DOCS[d]));
        printEscaped("token", d * WRV_TOKEN_KEY_COUNT + k, ex.complete() ? value : "NONE");
      }
    }
    for (size_t i = 0; i < WRV_TOKEN_DOC_COUNT; ++i) {
      const auto* d = reinterpret_cast<const uint8_t*>(WRV_TOKEN_DOCS[i]);
      printEscaped("empty", i, WeReadProtocol::isEmptyJsonObject(d, strlen(WRV_TOKEN_DOCS[i])) ? "1" : "0");
    }
    return 0;
  }
  if (argc >= 3 && !strcmp(argv[1], "decode")) {
    // manifest：每行 "<样本号> <分片数>"。/ manifest: one "<sample> <shard count>" per line.
    const std::string dir = argv[2];
    FILE* manifest = fopen((dir + "/manifest.txt").c_str(), "r");
    if (!manifest) return 2;
    unsigned sample = 0, count = 0;
    while (fscanf(manifest, "%u %u", &sample, &count) == 2) {
      std::vector<std::vector<uint8_t>> shards(count);
      bool valid = true;
      for (unsigned k = 0; k < count; ++k) {
        char name[64];
        snprintf(name, sizeof(name), "/s%u_%u.bin", sample, k);
        if (!readFile(dir + name, shards[k])) return 3;
        valid = valid && validateShard(shards[k]);
      }
      std::vector<uint8_t> decoded;
      const bool ok = valid && combineAndDecode(shards, decoded);
      char md5[33];
      md5Hex(decoded.data(), decoded.size(), md5);
      printf("decode[%u]\t%s\n", sample, ok ? md5 : "FAIL");
    }
    fclose(manifest);
    return 0;
  }
  fprintf(stderr, "usage: %s vectors | decode <dir>\n", argv[0]);
  return 1;
}
