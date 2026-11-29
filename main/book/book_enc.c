/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 中文：文本编码识别与逐字符解码。查表数据由 tools/gen_cjk_tables.py 从 Python 标准库编解码器导出（Big5、JIS X 0208）。
 * English: Text encoding detection and per-character decoding. Lookup data is exported from Python's standard codecs
 *          by tools/gen_cjk_tables.py (Big5, JIS X 0208).
 */
#include "book_enc.h"
#include "book_cjk_table.h"
#include "gbk.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define ENC_ALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#else
#define ENC_ALLOC(n) malloc(n)
#endif

#define FFFD 0xFFFDu

static size_t utf8_one(const uint8_t* s, size_t n, uint32_t* cp) {
    *cp = FFFD;
    if (!n) return 0;
    if (s[0] < 0x80) { *cp = s[0]; return 1; }
    size_t k = s[0] >= 0xc2 && s[0] <= 0xdf ? 2 : s[0] >= 0xe0 && s[0] <= 0xef ? 3 : s[0] >= 0xf0 && s[0] <= 0xf4 ? 4 : 0;
    if (!k || k > n) return 1;
    uint32_t c = s[0] & (0x7f >> k);
    for (size_t j = 1; j < k; ++j) {
        if ((s[j] & 0xc0) != 0x80) return 1;
        c = (c << 6) | (s[j] & 63);
    }
    if ((k == 2 && c < 0x80) || (k == 3 && c < 0x800) || (k == 4 && c < 0x10000) || (c >= 0xd800 && c <= 0xdfff) || c > 0x10ffff) return 1;
    *cp = c;
    return k;
}

size_t book_enc_put_utf8(uint32_t cp, char out[4]) {
    if (!cp) cp = FFFD;
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xc0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 63)); return 2; }
    if (cp < 0x10000) {
        out[0] = (char)(0xe0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 63)); out[2] = (char)(0x80 | (cp & 63));
        return 3;
    }
    out[0] = (char)(0xf0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 63));
    out[2] = (char)(0x80 | ((cp >> 6) & 63)); out[3] = (char)(0x80 | (cp & 63));
    return 4;
}

// Windows-1252 0x80..0x9F 的特殊映射。/ The special Windows-1252 mappings for 0x80..0x9F.
static const uint16_t k_cp1252[32] = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178,
};

// Windows-1251 0x80..0xBF；0xC0..0xFF 是 U+0410..U+044F。/ Windows-1251 0x80..0xBF; 0xC0..0xFF map to U+0410..U+044F.
static const uint16_t k_cp1251[64] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, 0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
    0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0xFFFD, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
    0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, 0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
};

static uint32_t big5_cp(uint8_t a, uint8_t b) {
    if (a < 0xA1 || a > 0xF9) return FFFD;
    int col;
    if (b >= 0x40 && b <= 0x7E) col = b - 0x40;
    else if (b >= 0xA1 && b <= 0xFE) col = b - 0xA1 + 63;
    else return FFFD;
    uint16_t v = k_big5_table[(a - 0xA1) * BOOK_BIG5_TRAILS + col];
    return v ? v : FFFD;
}

static uint32_t jis_cp(uint8_t row, uint8_t col) {  // 区点 1..94
    if (row < 1 || row > 94 || col < 1 || col > 94) return FFFD;
    uint16_t v = k_jis0208_table[(row - 1) * BOOK_JIS_ROWS + (col - 1)];
    return v ? v : FFFD;
}

size_t book_enc_next(book_enc_t enc, const uint8_t* s, size_t n, uint32_t* cp) {
    *cp = FFFD;
    if (!n) return 0;
    switch (enc) {
    case BOOK_ENC_UTF16LE:
    case BOOK_ENC_UTF16BE: {
        if (n < 2) return n;
        uint32_t u = enc == BOOK_ENC_UTF16LE ? (uint32_t)(s[0] | (s[1] << 8)) : (uint32_t)((s[0] << 8) | s[1]);
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (n < 4) return 2;
            uint32_t v = enc == BOOK_ENC_UTF16LE ? (uint32_t)(s[2] | (s[3] << 8)) : (uint32_t)((s[2] << 8) | s[3]);
            if (v >= 0xDC00 && v <= 0xDFFF) { *cp = 0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00); return 4; }
            return 2;
        }
        if (u >= 0xDC00 && u <= 0xDFFF) return 2;
        *cp = u;
        return 2;
    }
    case BOOK_ENC_GBK:
        if (s[0] < 0x80) { *cp = s[0]; return 1; }
        if (s[0] >= 0x81 && s[0] <= 0xfe && n > 1 && s[1] >= 0x40 && s[1] <= 0xfe && s[1] != 0x7f) {
            *cp = gbk_codepoint(s[0], s[1]);
            return 2;
        }
        return 1;
    case BOOK_ENC_BIG5:
        if (s[0] < 0x80) { *cp = s[0]; return 1; }
        if (s[0] >= 0x81 && s[0] <= 0xfe && n > 1 && (((s[1] >= 0x40) && s[1] <= 0x7e) || (s[1] >= 0xa1 && s[1] <= 0xfe))) {
            *cp = big5_cp(s[0], s[1]);
            return 2;
        }
        return 1;
    case BOOK_ENC_SJIS:
        if (s[0] < 0x80) { *cp = s[0] == 0x5c ? 0x5c : s[0]; return 1; }
        if (s[0] >= 0xA1 && s[0] <= 0xDF) { *cp = 0xFF61 + (s[0] - 0xA1); return 1; }  // 半角片假名 / half-width katakana
        if (((s[0] >= 0x81 && s[0] <= 0x9F) || (s[0] >= 0xE0 && s[0] <= 0xEF)) && n > 1 &&
            ((s[1] >= 0x40 && s[1] <= 0x7E) || (s[1] >= 0x80 && s[1] <= 0xFC))) {
            // 标准 Shift-JIS → 区点。/ Standard Shift-JIS to row/cell.
            int lead = s[0] <= 0x9F ? s[0] - 0x81 : s[0] - 0xC1;
            int row, col;
            if (s[1] >= 0x9F) { row = lead * 2 + 2; col = s[1] - 0x9F + 1; }
            else { row = lead * 2 + 1; col = s[1] - (s[1] >= 0x80 ? 0x41 : 0x40) + 1; }
            *cp = jis_cp((uint8_t)row, (uint8_t)col);
            return 2;
        }
        return 1;
    case BOOK_ENC_EUCJP:
        if (s[0] < 0x80) { *cp = s[0]; return 1; }
        if (s[0] == 0x8E && n > 1 && s[1] >= 0xA1 && s[1] <= 0xDF) { *cp = 0xFF61 + (s[1] - 0xA1); return 2; }
        if (s[0] >= 0xA1 && s[0] <= 0xFE && n > 1 && s[1] >= 0xA1 && s[1] <= 0xFE) {
            *cp = jis_cp((uint8_t)(s[0] - 0xA0), (uint8_t)(s[1] - 0xA0));
            return 2;
        }
        return 1;
    case BOOK_ENC_CP1252:
        if (s[0] >= 0x80 && s[0] < 0xA0) *cp = k_cp1252[s[0] - 0x80];
        else *cp = s[0];
        return 1;
    case BOOK_ENC_CP1251:
        if (s[0] < 0x80) *cp = s[0];
        else if (s[0] < 0xC0) *cp = k_cp1251[s[0] - 0x80];
        else *cp = 0x0410 + (s[0] - 0xC0);
        return 1;
    case BOOK_ENC_UTF8:
    default:
        return utf8_one(s, n, cp);
    }
}

char* book_enc_to_utf8(book_enc_t enc, const uint8_t* s, size_t n, size_t* out_len) {
    char* out = ENC_ALLOC(n * 4 + 1);
    if (!out) return NULL;
    size_t used = 0, at = 0;
    while (at < n) {
        uint32_t cp;
        size_t k = book_enc_next(enc, s + at, n - at, &cp);
        if (!k) break;
        at += k;
        char b[4];
        size_t m = book_enc_put_utf8(cp, b);
        memcpy(out + used, b, m);
        used += m;
    }
    out[used] = 0;
    if (out_len) *out_len = used;
    return out;
}

bool book_enc_by_name(const char* name, book_enc_t* out) {
    static const struct { const char* n; book_enc_t e; } k[] = {
        {"utf-8", BOOK_ENC_UTF8}, {"utf8", BOOK_ENC_UTF8}, {"gbk", BOOK_ENC_GBK}, {"gb2312", BOOK_ENC_GBK},
        {"gb18030", BOOK_ENC_GBK}, {"x-gbk", BOOK_ENC_GBK}, {"big5", BOOK_ENC_BIG5}, {"big5-hkscs", BOOK_ENC_BIG5},
        {"shift_jis", BOOK_ENC_SJIS}, {"shift-jis", BOOK_ENC_SJIS}, {"sjis", BOOK_ENC_SJIS}, {"x-sjis", BOOK_ENC_SJIS},
        {"windows-31j", BOOK_ENC_SJIS}, {"euc-jp", BOOK_ENC_EUCJP}, {"utf-16", BOOK_ENC_UTF16LE},
        {"utf-16le", BOOK_ENC_UTF16LE}, {"utf-16be", BOOK_ENC_UTF16BE}, {"windows-1252", BOOK_ENC_CP1252},
        {"iso-8859-1", BOOK_ENC_CP1252}, {"latin1", BOOK_ENC_CP1252}, {"windows-1251", BOOK_ENC_CP1251},
        {"cp1251", BOOK_ENC_CP1251},
    };
    if (!name) return false;
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        if (!strcasecmp(name, k[i].n)) { *out = k[i].e; return true; }
    }
    return false;
}

/* ---- 识别 / Detection ---- */

static bool valid_utf8(const uint8_t* s, size_t n, bool prefix) {
    size_t i = 0;
    while (i < n) {
        uint32_t cp;
        size_t k = utf8_one(s + i, n - i, &cp);
        if (k == 1 && s[i] >= 0x80) {
            // 取样被截断在字符中间不算错：已有的字节都是合法的后续字节、只是还没读完。
            // A sample cut in the middle of a character is not an error: the bytes present are valid continuations, just not all of them.
            if (prefix && s[i] >= 0xc2 && s[i] <= 0xf4) {
                size_t need = s[i] >= 0xf0 ? 4 : s[i] >= 0xe0 ? 3 : 2;
                if (n - i < need) {
                    bool cont = true;
                    for (size_t j = i + 1; j < n; j++) if ((s[j] & 0xc0) != 0x80) cont = false;
                    if (cont) return true;
                }
            }
            return false;
        }
        i += k;
    }
    return true;
}

book_enc_t book_enc_detect(const uint8_t* s, size_t n, bool prefix, size_t* bom) {
    size_t unused;
    if (!bom) bom = &unused;
    *bom = 0;
    if (n >= 3 && !memcmp(s, "\xef\xbb\xbf", 3)) { *bom = 3; return BOOK_ENC_UTF8; }
    if (n >= 2 && s[0] == 0xFF && s[1] == 0xFE) { *bom = 2; return BOOK_ENC_UTF16LE; }
    if (n >= 2 && s[0] == 0xFE && s[1] == 0xFF) { *bom = 2; return BOOK_ENC_UTF16BE; }
    // 无 BOM 的 UTF-16：偶数位或奇数位上大量 0 字节。/ UTF-16 without a BOM: many zero bytes on even or odd positions.
    if (n >= 16) {
        size_t even0 = 0, odd0 = 0, total = n < 4096 ? n : 4096;
        for (size_t i = 0; i < total; i++) if (!s[i]) { if (i & 1) odd0++; else even0++; }
        const size_t half = total / 2;
        if (odd0 * 10 > half * 6 && even0 * 20 < half) return BOOK_ENC_UTF16LE;
        if (even0 * 10 > half * 6 && odd0 * 20 < half) return BOOK_ENC_UTF16BE;
    }
    if (valid_utf8(s, n, prefix)) return BOOK_ENC_UTF8;

    // 统计双字节序列在各编码下的“像不像”。/ Score how plausible the double-byte sequences are in each encoding.
    size_t pairs = 0, gbk_bad = 0, lead_a4a5 = 0, lead_8_9 = 0, trail_low = 0, big5_ok = 0, sjis_ok = 0, sjis_kana = 0;
    size_t high_singletons = 0;
    for (size_t i = 0; i < n;) {
        uint8_t a = s[i];
        if (a < 0x80) { i++; continue; }
        if (i + 1 >= n) break;
        uint8_t b = s[i + 1];
        pairs++;
        if (!(a >= 0x81 && a <= 0xfe && b >= 0x40 && b <= 0xfe && b != 0x7f)) gbk_bad++;
        if (a == 0xA4 || a == 0xA5) lead_a4a5++;
        if (a >= 0x81 && a <= 0x9F) lead_8_9++;
        if (b >= 0x40 && b <= 0x7E) trail_low++;
        if (a >= 0xA1 && a <= 0xF9 && ((b >= 0x40 && b <= 0x7E) || (b >= 0xA1 && b <= 0xFE))) big5_ok++;
        if (((a >= 0x81 && a <= 0x9F) || (a >= 0xE0 && a <= 0xEF)) && ((b >= 0x40 && b <= 0x7E) || (b >= 0x80 && b <= 0xFC))) {
            sjis_ok++;
            if (a == 0x82 || a == 0x83) sjis_kana++;
        }
        if (a >= 0xA1 && a <= 0xDF && (b < 0x80 || b > 0xDF)) high_singletons++;
        i += 2;
    }
    if (!pairs) return BOOK_ENC_GBK;
    // Shift-JIS：假名首字节 0x82/0x83 占多数，且有大量 0x81..0x9F 首字节。/ Shift-JIS: kana leads 0x82/0x83 dominate.
    if (lead_8_9 * 10 > pairs * 4 && sjis_ok * 10 > pairs * 8 && sjis_kana * 10 > sjis_ok * 3) return BOOK_ENC_SJIS;
    // EUC-JP：平假名/片假名首字节 0xA4/0xA5 占多数。/ EUC-JP: hiragana/katakana leads 0xA4/0xA5 dominate.
    if (lead_a4a5 * 10 > pairs * 3 && gbk_bad * 10 < pairs) return BOOK_ENC_EUCJP;
    // Big5：次字节落在 0x40..0x7E 的比例远高于 GBK 文本，且每对都是合法 Big5。
    // Big5: a much higher share of trail bytes in 0x40..0x7E than GBK text, and every pair is valid Big5.
    if (trail_low * 100 > pairs * 15 && big5_ok * 100 > pairs * 97 && gbk_bad * 100 < pairs * 3) return BOOK_ENC_BIG5;
    (void)high_singletons;
    return BOOK_ENC_GBK;
}
