/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 简繁转换实现，见 ajie_zhconv.h。表在 flash（约 57 KB）。
 * AJie Simplified/Traditional conversion; see ajie_zhconv.h. Tables live in flash (~57 KB).
 */
#include "ajie_zhconv.h"

#include "ajie_zhconv_table.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

static uint16_t find1(const uint16_t (*t)[2], size_t n, uint16_t c) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (t[mid][0] == c) return t[mid][1];
        if (t[mid][0] < c) lo = mid + 1; else hi = mid;
    }
    return 0;
}
static const uint16_t* find2(const uint16_t (*t)[4], size_t n, uint16_t a, uint16_t b) {
    size_t lo = 0, hi = n;
    uint32_t key = (uint32_t)a << 16 | b;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        uint32_t k = (uint32_t)t[mid][0] << 16 | t[mid][1];
        if (k == key) return t[mid] + 2;
        if (k < key) lo = mid + 1; else hi = mid;
    }
    return NULL;
}

uint32_t ajie_zhconv_char(uint32_t cp, aj_zh_mode_t mode) {
    if (cp < 0x80 || cp > 0xffff || mode == AJ_ZH_OFF) return cp;
    uint16_t r = mode == AJ_ZH_S2T ? find1(k_zh_s2t, N(k_zh_s2t), (uint16_t)cp) : find1(k_zh_t2s, N(k_zh_t2s), (uint16_t)cp);
    return r ? r : cp;
}

const char* ajie_zhconv_name(aj_zh_mode_t mode) {
    static const char* const k[] = { "关", "简→繁", "繁→简" };
    return mode < AJ_ZH_COUNT ? k[mode] : k[0];
}

// 只处理三字节 UTF-8（U+0800..U+FFFF），表里都是等长映射。/ Only 3-byte UTF-8 (U+0800..U+FFFF); every map keeps the length.
static uint32_t cp3(const unsigned char* p) { return (uint32_t)(p[0] & 15) << 12 | (uint32_t)(p[1] & 63) << 6 | (p[2] & 63); }
static void put3(unsigned char* p, uint32_t c) {
    p[0] = (unsigned char)(0xe0 | (c >> 12)); p[1] = (unsigned char)(0x80 | ((c >> 6) & 63)); p[2] = (unsigned char)(0x80 | (c & 63));
}
static int is3(const unsigned char* p, size_t left) {
    return left >= 3 && (p[0] & 0xf0) == 0xe0 && (p[1] & 0xc0) == 0x80 && (p[2] & 0xc0) == 0x80;
}

size_t ajie_zhconv_apply(char* utf8, size_t len, aj_zh_mode_t mode) {
    if (!utf8 || mode == AJ_ZH_OFF || mode >= AJ_ZH_COUNT) return 0;
    const uint16_t (*ph)[4] = mode == AJ_ZH_S2T ? k_zh_s2t_p : k_zh_t2s_p;
    const size_t phn = mode == AJ_ZH_S2T ? N(k_zh_s2t_p) : N(k_zh_t2s_p);
    unsigned char* p = (unsigned char*)utf8;
    size_t i = 0, changed = 0;
    while (i < len) {
        unsigned char c = p[i];
        if (c < 0x80) { ++i; continue; }
        if (!is3(p + i, len - i)) { i += c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4; continue; }
        uint32_t a = cp3(p + i);
        // 先查二字词（逐字会错的那些）。/ Two-character phrases first (those per-character conversion gets wrong).
        if (is3(p + i + 3, len - i - 3)) {
            const uint16_t* r = find2(ph, phn, (uint16_t)a, (uint16_t)cp3(p + i + 3));
            if (r && r[0] >= 0x800 && r[1] >= 0x800) {
                put3(p + i, r[0]); put3(p + i + 3, r[1]);
                changed += 2; i += 6; continue;
            }
        }
        uint32_t b = ajie_zhconv_char(a, mode);
        if (b != a && b >= 0x800) { put3(p + i, b); ++changed; }
        i += 3;
    }
    return changed;
}
