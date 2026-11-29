/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读笔记的 Markdown 输出，说明见 ajie_notes_md.h。
 * AJie reading-notes Markdown output; see ajie_notes_md.h.
 */
#include "ajie_notes_md.h"

#include <stdio.h>
#include <string.h>

/* ---- 小工具 / Helpers ---- */

static void put(aj_notes_sink_t sink, void* user, const char* s) {
    if (s && s[0]) sink(user, s, strlen(s));
}

static size_t utf8_cut(const char* s, size_t max) {
    size_t n = strlen(s);
    if (n <= max) return n;
    while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80) --max;
    return max;
}

// ls 是“当前在行首”的状态，跨分块保持。 / ls is the "at a line start" state, kept across chunks.
static size_t esc_core(char* out, size_t cap, const char* s, const char* nl, bool* ls) {
    if (!out || !cap) return 0;
    size_t n = 0;
    bool line_start = *ls;
    const size_t nl_len = nl ? strlen(nl) : 1;
    for (const unsigned char* p = (const unsigned char*)(s ? s : ""); *p;) {
        unsigned char c = *p;
        // 取一个完整的 UTF-8 字符，放不下就停。/ Take one whole UTF-8 character; stop when it does not fit.
        size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (c == '\r') { ++p; continue; }
        if (c == '\n') {
            if (n + nl_len + 1 > cap) break;
            if (nl) { memcpy(out + n, nl, nl_len); n += nl_len; }
            else out[n++] = ' ';
            line_start = true;
            ++p;
            continue;
        }
        const bool esc = c == '\\' || c == '`' || c == '*' || c == '_' || c == '[' || c == ']' || c == '<' || c == '>' ||
                         c == '|' || c == '~' || (line_start && (c == '#' || c == '-' || c == '+'));
        const size_t need = len + (esc ? 1 : 0) + 1;
        if (n + need > cap) break;
        if (esc) out[n++] = '\\';
        size_t i = 0;
        for (; i < len && p[i]; ++i) out[n++] = (char)p[i];
        p += i;
        line_start = false;
    }
    out[n] = 0;
    *ls = line_start;
    return n;
}

size_t ajie_md_escape(char* out, size_t cap, const char* s, const char* nl) {
    bool ls = true;
    return esc_core(out, cap, s, nl, &ls);
}

size_t ajie_notes_sanitize_name(const char* title, char* out, size_t cap, size_t max_bytes) {
    if (!out || !cap) return 0;
    char tmp[256];
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)(title ? title : ""); *p && n + 1 < sizeof(tmp); ++p) {
        unsigned char c = *p;
        if (c < 32 || c == 127 || strchr("/\\:*?\"<>|", c)) c = '_';
        tmp[n++] = (char)c;
    }
    tmp[n] = 0;
    // 去首尾空格与点。/ Trim spaces and dots at both ends.
    size_t a = 0;
    while (a < n && (tmp[a] == ' ' || tmp[a] == '.')) ++a;
    while (n > a && (tmp[n - 1] == ' ' || tmp[n - 1] == '.')) tmp[--n] = 0;
    const char* base = tmp + a;
    if (!base[0]) base = "notes";
    if (max_bytes > cap - 1) max_bytes = cap - 1;
    size_t keep = utf8_cut(base, max_bytes);
    // 截断后再去一次尾部空格与点。/ Trim again after the cut.
    while (keep > 0 && (base[keep - 1] == ' ' || base[keep - 1] == '.')) --keep;
    if (!keep) { base = "notes"; keep = 5; }
    memcpy(out, base, keep);
    out[keep] = 0;
    return keep;
}

void ajie_notes_fmt_time(uint32_t t, int tz_min, bool with_clock, char* out, size_t cap) {
    if (!out || !cap) return;
    out[0] = 0;
    if (!t) return;
    int64_t s = (int64_t)t + (int64_t)tz_min * 60;
    int64_t days = s / 86400;
    int64_t rem = s % 86400;
    if (rem < 0) { rem += 86400; --days; }
    // 自 1970-01-01 起的天数换算成公历（Howard Hinnant 的 civil_from_days）。/ Days to civil date.
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1;
    int64_t m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
    if (with_clock) snprintf(out, cap, "%04d-%02d-%02d %02d:%02d", (int)y, (int)m, (int)d, (int)(rem / 3600), (int)(rem % 3600 / 60));
    else snprintf(out, cap, "%04d-%02d-%02d", (int)y, (int)m, (int)d);
}

/* ---- 输出 / Output ---- */

// 把 s 转义后分块吐出去；nl 是换行换成的字符串。 / Emit s escaped in chunks; nl is what a newline becomes.
static void emit_esc(aj_notes_sink_t sink, void* user, const char* s, const char* nl) {
    char chunk[160];
    bool ls = true;
    size_t i = 0;
    const size_t slen = s ? strlen(s) : 0;
    // 每次最多取 48 字节原文（转义最多翻倍再加换行前缀）。 / Take at most 48 source bytes at a time.
    while (i < slen) {
        size_t take = slen - i < 48 ? slen - i : 48;
        while (take < slen - i && ((unsigned char)s[i + take] & 0xC0) == 0x80) ++take;  // 不切开字符 / do not split a character
        char piece[56 + 4];
        memcpy(piece, s + i, take);
        piece[take] = 0;
        esc_core(chunk, sizeof(chunk), piece, nl, &ls);
        put(sink, user, chunk);
        i += take;
    }
}

// YAML 双引号字符串（JSON 转义是它的子集）。 / A YAML double-quoted string.
static void emit_yaml(aj_notes_sink_t sink, void* user, const char* s) {
    put(sink, user, "\"");
    char one[8];
    for (const unsigned char* p = (const unsigned char*)(s ? s : ""); *p; ++p) {
        if (*p == '"' || *p == '\\') { one[0] = '\\'; one[1] = (char)*p; one[2] = 0; }
        else if (*p < 32) { one[0] = ' '; one[1] = 0; }
        else { one[0] = (char)*p; one[1] = 0; }
        put(sink, user, one);
    }
    put(sink, user, "\"");
}

static void emit_int(aj_notes_sink_t sink, void* user, const char* fmt, int v) {
    char b[48];
    snprintf(b, sizeof(b), fmt, v);
    put(sink, user, b);
}

void ajie_notes_md_render(const aj_notes_book_t* b, aj_notes_sink_t sink, void* user) {
    if (!b || !sink) return;
    const char* title = b->title && b->title[0] ? b->title : "未命名";
    char when[24];

    // YAML 头：Obsidian 识别 title/author/exported 等属性。 / YAML header read by Obsidian as properties.
    put(sink, user, "---\ntitle: ");
    emit_yaml(sink, user, title);
    if (b->author && b->author[0]) { put(sink, user, "\nauthor: "); emit_yaml(sink, user, b->author); }
    put(sink, user, "\nsource: \"AJie\"");
    if (b->path && b->path[0]) { put(sink, user, "\npath: "); emit_yaml(sink, user, b->path); }
    ajie_notes_fmt_time(b->exported, b->tz_min, false, when, sizeof(when));
    if (when[0]) { put(sink, user, "\nexported: "); put(sink, user, when); }
    emit_int(sink, user, "\nhighlights: %d", b->n_hl);
    emit_int(sink, user, "\nbookmarks: %d", b->n_bm);
    emit_int(sink, user, "\nwords: %d", b->n_words);
    put(sink, user, "\n---\n\n# ");
    emit_esc(sink, user, title, NULL);
    put(sink, user, "\n\n");
    if (b->author && b->author[0]) { put(sink, user, "作者：");  emit_esc(sink, user, b->author, NULL); put(sink, user, " · "); }
    emit_int(sink, user, "划线 %d 条", b->n_hl);
    emit_int(sink, user, " · 书签 %d 个", b->n_bm);
    emit_int(sink, user, " · 生词 %d 个\n\n", b->n_words);

    // 划线与批注，按章节分组。 / Highlights and notes grouped by chapter.
    int last_ch = -1;
    char last_chap[AJ_HL_CHAP] = "";
    for (int i = 0; i < b->n_hl; ++i) {
        const aj_hl_t* h = &b->hl[i];
        if ((int)h->ch != last_ch || strcmp(h->chap, last_chap)) {
            last_ch = (int)h->ch;
            snprintf(last_chap, sizeof(last_chap), "%s", h->chap);
            put(sink, user, "## ");
            if (h->chap[0]) emit_esc(sink, user, h->chap, NULL);
            else emit_int(sink, user, "第 %d 章", (int)h->ch + 1);
            put(sink, user, "\n\n");
        }
        put(sink, user, "> ");
        emit_esc(sink, user, h->text, "\n> ");
        put(sink, user, "\n");
        if (h->note[0]) {
            put(sink, user, "\n**批注**：");
            emit_esc(sink, user, h->note, NULL);
            put(sink, user, "\n");
        }
        ajie_notes_fmt_time(h->t, b->tz_min, true, when, sizeof(when));
        put(sink, user, "\n<sub>");
        emit_int(sink, user, "进度 %d%%", (int)h->pct);
        if (when[0]) { put(sink, user, " · "); put(sink, user, when); }
        put(sink, user, "</sub>\n\n");
    }

    // 书签。 / Bookmarks.
    if (b->n_bm > 0) {
        put(sink, user, "## 书签\n\n");
        for (int i = 0; i < b->n_bm; ++i) {
            const aj_bookmark_t* m = &b->bm[i];
            put(sink, user, "- ");
            emit_int(sink, user, "第 %d 章", (int)m->chapter + 1);
            emit_int(sink, user, " · 进度 %d%%", (int)m->pct);
            if (m->snippet[0]) { put(sink, user, " · 「"); emit_esc(sink, user, m->snippet, NULL); put(sink, user, "」"); }
            put(sink, user, "\n");
        }
        put(sink, user, "\n");
    }

    // 生词。 / Vocabulary.
    if (b->n_words > 0) {
        put(sink, user, "## 生词\n\n");
        for (int i = 0; i < b->n_words; ++i) {
            const aj_notes_word_t* w = &b->words[i];
            put(sink, user, "- **");
            emit_esc(sink, user, w->word, NULL);
            put(sink, user, "**");
            if (w->phon[0]) { put(sink, user, " /"); emit_esc(sink, user, w->phon, NULL); put(sink, user, "/"); }
            if (w->mean[0]) { put(sink, user, " "); emit_esc(sink, user, w->mean, NULL); }
            if (w->src[0]) { put(sink, user, " — "); emit_esc(sink, user, w->src, NULL); }
            put(sink, user, "\n");
        }
        put(sink, user, "\n");
    }
    put(sink, user, "---\n导出自 AJie\n");
}
