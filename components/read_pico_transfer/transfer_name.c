/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 书名整理，说明见 transfer_name.h。/ File-name tidy-up, see transfer_name.h.
 */
#include "transfer_name.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define RAW_MAX 600  // 先把输入限制在这个长度，防止恶意超长名字 / Cap the raw input so absurd names stay cheap

static size_t utf8_char_len(unsigned char c) {
    if (c < 0x80) return 1;
    if (c >= 0xc2 && c <= 0xdf) return 2;
    if (c >= 0xe0 && c <= 0xef) return 3;
    if (c >= 0xf0 && c <= 0xf4) return 4;
    return 0;
}

// s[i..] 开头是否是一个合法 UTF-8 字符，返回字节数，非法返回 0。/ Bytes of a valid UTF-8 character at s[i], or 0.
static size_t utf8_valid_at(const unsigned char *s, size_t n, size_t i) {
    size_t len = utf8_char_len(s[i]);
    if (!len || i + len > n) return 0;
    if (len == 1) return 1;
    unsigned cp = len == 2 ? (s[i] & 0x1f) : len == 3 ? (s[i] & 0x0f) : (s[i] & 0x07);
    for (size_t k = 1; k < len; k++) {
        if ((s[i + k] & 0xc0) != 0x80) return 0;
        cp = (cp << 6) | (s[i + k] & 0x3f);
    }
    if ((len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) || (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return 0;
    return len;
}

// 在 UTF-8 字符边界处把长度收到 ≤ max。/ Shrink a length to <= max at a UTF-8 boundary.
static size_t cut_boundary(const char *s, size_t len, size_t max) {
    if (len <= max) return len;
    size_t n = max;
    while (n > 0 && ((unsigned char)s[n] & 0xc0) == 0x80) n--;
    return n;
}

static bool contains_ci(const char *hay, size_t len, const char *needle) {
    size_t nl = strlen(needle);
    if (nl > len) return false;
    for (size_t i = 0; i + nl <= len; i++) if (!strncasecmp(hay + i, needle, nl)) return true;
    return false;
}

// 去掉一个含站点标记的括号组，返回是否去掉了。/ Remove one bracket group that carries a site tag; whether one was removed.
static bool strip_site_tag(char *s, size_t *len) {
    for (size_t i = 0; i < *len; i++) {
        size_t open_len = 0;
        if (s[i] == '(') open_len = 1;
        else if (i + 2 < *len && (unsigned char)s[i] == 0xef && (unsigned char)s[i + 1] == 0xbc && (unsigned char)s[i + 2] == 0x88) open_len = 3;
        if (!open_len) continue;
        for (size_t j = i + open_len; j < *len; j++) {
            size_t close_len = 0;
            if (s[j] == ')') close_len = 1;
            else if (j + 2 < *len && (unsigned char)s[j] == 0xef && (unsigned char)s[j + 1] == 0xbc && (unsigned char)s[j + 2] == 0x89) close_len = 3;
            if (!close_len) continue;
            const char *inner = s + i + open_len;
            size_t inner_len = j - (i + open_len);
            if (contains_ci(inner, inner_len, "z-lib") || contains_ci(inner, inner_len, "1lib") ||
                contains_ci(inner, inner_len, "library.sk") || contains_ci(inner, inner_len, "zlibrary")) {
                size_t end = j + close_len;
                // 一并去掉前面的空格。/ Take the spaces before it too.
                size_t start = i;
                while (start > 0 && s[start - 1] == ' ') start--;
                memmove(s + start, s + end, *len - end);
                *len -= end - start;
                s[*len] = 0;
                return true;
            }
            break;
        }
    }
    return false;
}

static size_t find_ext(const char *s, size_t len) {
    // 返回扩展名起点（"."的位置），没有返回 len。/ Index of the extension's dot, or len when there is none.
    static const char fb2zip[] = ".fb2.zip";
    if (len > sizeof(fb2zip) - 1 && !strcasecmp(s + len - (sizeof(fb2zip) - 1), fb2zip)) return len - (sizeof(fb2zip) - 1);
    size_t dot = len;
    for (size_t i = len; i-- > 0;) {
        if (s[i] == '.') { dot = i; break; }
        if (!isalnum((unsigned char)s[i])) break;
    }
    if (dot == len) return len;
    size_t ext_len = len - dot - 1;
    if (ext_len < 1 || ext_len > 8) return len;
    return dot;
}

static void trim_base(char *s, size_t *len) {
    // 去首部的空格和点、尾部的空格和点。/ Trim leading spaces/dots and trailing spaces/dots.
    size_t a = 0;
    while (a < *len && (s[a] == ' ' || s[a] == '.')) a++;
    if (a) { memmove(s, s + a, *len - a); *len -= a; }
    while (*len && (s[*len - 1] == ' ' || s[*len - 1] == '.')) (*len)--;
    s[*len] = 0;
}

bool transfer_name_sanitize(const char *in, char *out, size_t cap) {
    if (!out || cap < TRANSFER_NAME_MAX + 1) return false;
    out[0] = 0;
    if (!in) in = "";
    const unsigned char *src = (const unsigned char *)in;
    size_t n = strnlen(in, RAW_MAX + 4);
    if (n > RAW_MAX) {
        n = RAW_MAX;
        while (n > 0 && (src[n] & 0xc0) == 0x80) n--;
    }

    // 1) 逐字符清理：丢弃坏 UTF-8 与控制字符，非法 ASCII 换成 "_"。/ Per-character clean-up.
    char work[RAW_MAX + 8];
    size_t w = 0;
    for (size_t i = 0; i < n;) {
        size_t len = utf8_valid_at(src, n, i);
        if (!len) { i++; continue; }
        if (len == 1) {
            unsigned char c = src[i];
            if (c < 32 || c == 127) { i++; continue; }
            work[w++] = strchr("/\\:*?\"<>|", c) ? '_' : (char)c;
        } else {
            memcpy(work + w, src + i, len);
            w += len;
        }
        i += len;
    }
    work[w] = 0;

    // 2) 连续的点合并成一个。/ Collapse dot runs.
    size_t k = 0;
    for (size_t i = 0; i < w; i++) {
        if (work[i] == '.' && k && work[k - 1] == '.') continue;
        work[k++] = work[i];
    }
    work[k] = 0;
    w = k;

    // 3) 拆出扩展名。/ Split the extension.
    size_t dot = find_ext(work, w);
    char ext[16] = {0};
    size_t ext_len = w - dot;
    if (ext_len >= sizeof(ext)) { dot = w; ext_len = 0; }
    if (ext_len) memcpy(ext, work + dot, ext_len);
    work[dot] = 0;
    size_t base_len = dot;
    trim_base(work, &base_len);

    // 4) 过长：先去站点标记，再截断。/ Too long: strip site tags, then cut.
    while (base_len + ext_len > TRANSFER_NAME_MAX && strip_site_tag(work, &base_len)) trim_base(work, &base_len);
    if (base_len + ext_len > TRANSFER_NAME_MAX) {
        base_len = cut_boundary(work, base_len, TRANSFER_NAME_MAX - ext_len);
        work[base_len] = 0;
        trim_base(work, &base_len);
    }
    if (!base_len) { strcpy(work, "book"); base_len = 4; }

    memcpy(out, work, base_len);
    memcpy(out + base_len, ext, ext_len);
    out[base_len + ext_len] = 0;
    return strcmp(in, out) != 0;
}

bool transfer_name_book_ext_ok(const char *name) {
    if (!name) return false;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    static const char *const k[] = {".txt", ".epub", ".mobi", ".azw", ".azw3", ".prc", ".fb2", ".html", ".htm", ".xhtml",
                                    ".md", ".markdown", ".rtf", ".docx", ".pdf", ".cbz"};
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (!strcasecmp(dot, k[i])) return true;
    size_t len = strlen(name);
    return len > 8 && !strcasecmp(name + len - 8, ".fb2.zip");
}

bool transfer_name_is_book_zip(const char *name) {
    if (!name) return false;
    size_t len = strlen(name);
    if (len < 5 || strcasecmp(name + len - 4, ".zip")) return false;
    return !(len > 8 && !strcasecmp(name + len - 8, ".fb2.zip"));
}

bool transfer_name_unique(const char *dir, const char *name, char *out, size_t cap) {
    if (!dir || !name || !out || cap < TRANSFER_NAME_MAX + 1) return false;
    char path[400];
    struct stat st;
    if (snprintf(path, sizeof(path), "%s/%s", dir, name) < (int)sizeof(path) && stat(path, &st) != 0) {
        snprintf(out, cap, "%s", name);
        return true;
    }
    size_t len = strlen(name), dot = find_ext(name, len), ext_len = len - dot;
    for (int i = 2; i < 100; i++) {
        char suffix[8];
        int sl = snprintf(suffix, sizeof(suffix), "-%d", i);
        size_t room = TRANSFER_NAME_MAX - ext_len - (size_t)sl;
        size_t base = cut_boundary(name, dot, room);
        char cand[TRANSFER_NAME_MAX + 8];
        memcpy(cand, name, base);
        memcpy(cand + base, suffix, (size_t)sl);
        memcpy(cand + base + sl, name + dot, ext_len);
        cand[base + sl + ext_len] = 0;
        if (snprintf(path, sizeof(path), "%s/%s", dir, cand) >= (int)sizeof(path)) continue;
        if (stat(path, &st) != 0) { snprintf(out, cap, "%s", cand); return true; }
    }
    return false;
}
