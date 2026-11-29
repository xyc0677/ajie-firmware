/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 划线与书摘、生词本、本地查词，说明见 ajie_highlights.h。JSON 自己写自己读（只认本文件写出的格式，容忍多余键），
 * 不用 cJSON：它的小块分配会落在紧张的内部 RAM 里。
 * AJie highlights, notes, vocabulary and lookup; see ajie_highlights.h. The JSON is written and read here (only the shape
 * this file writes, tolerating extra keys) instead of cJSON, whose small allocations would land in scarce internal RAM.
 */
#include "ajie_highlights.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_words.h"
#include "ajie_userdata.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "read_pico_pmu.h"

#define NOTES_PATH_MAX 288
#define NOTES_FILE_MAX (600u * 1024u)
#define EXPORT_MAX (1536u * 1024u)
#define PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
// 书摘文件名（目录 + 8 位哈希）；主机预览目录较长。/ Notes file name (directory + 8-digit hash); host preview dirs are longer.
#define NAME_CAP 200

static const char* TAG = "ajnotes";

static aj_hl_t* s_list;          // PSRAM，AJ_HL_MAX 条 / PSRAM, AJ_HL_MAX entries
static int s_count;
static char s_path[NOTES_PATH_MAX];
static char s_title[128];
static uint32_t s_size, s_file_size;  // 文件里记的书大小 / 当前书大小 / Size stored in the file / current size
static bool s_loaded, s_unsaved;

static void* ps_alloc(size_t n) {
    void* p = heap_caps_malloc(n, PSRAM);
    return p ? p : malloc(n);
}

// 多用户：按当前用户取目录。/ Multi-user: the folder follows the current user.
const char* ajie_hl_dir(void) {
    static char dir[96];
    ajie_user_path(dir, sizeof(dir), "notes");
    return dir;
}

static void notes_file(const char* path, char* out, size_t n, const char* ext) {
    uint32_t h = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)path; *p; ++p) h = (h ^ *p) * 16777619u;
    snprintf(out, n, "%s/%08lx.%s", AJ_HL_DIR, (unsigned long)h, ext);
}

// 截断停在 UTF-8 字符边界。/ Truncate on a UTF-8 character boundary.
static void copy_utf8(char* dst, size_t cap, const char* src) {
    if (!cap) return;
    size_t n = src ? strlen(src) : 0;
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)src[n] & 0xc0) == 0x80) --n;
    }
    if (n) memcpy(dst, src, n);
    dst[n] = 0;
}

/* ---- JSON 写 / JSON writing ---- */

size_t ajie_json_quote(char* out, size_t cap, const char* s) {
    size_t n = 0;
    if (cap < 3) { if (cap) out[0] = 0; return 0; }
    out[n++] = '"';
    for (const unsigned char* p = (const unsigned char*)(s ? s : ""); *p;) {
        char esc[8];
        size_t k = 0, step = 1;
        if (*p == '"' || *p == '\\') { esc[0] = '\\'; esc[1] = (char)*p; k = 2; }
        else if (*p == '\n') { memcpy(esc, "\\n", 2); k = 2; }
        else if (*p == '\t') { memcpy(esc, "\\t", 2); k = 2; }
        else if (*p == '\r') { memcpy(esc, "\\r", 2); k = 2; }
        else if (*p < 0x20) { k = (size_t)snprintf(esc, sizeof(esc), "\\u%04x", *p); }
        else {
            step = *p < 0x80 ? 1 : *p < 0xe0 ? 2 : *p < 0xf0 ? 3 : 4;
            for (size_t i = 1; i < step; ++i) if (!p[i]) { step = i; break; }
            k = 0;
        }
        size_t need = k ? k : step;
        if (n + need + 2 > cap) break;
        if (k) memcpy(out + n, esc, k);
        else memcpy(out + n, p, step);
        n += need;
        p += step;
    }
    out[n++] = '"';
    out[n] = 0;
    return n;
}

// 最长字段 AJ_HL_TEXT，转义最多 6 倍；暂存放 PSRAM。/ The longest field is AJ_HL_TEXT; escapes grow it at most
// sixfold; the scratch lives in PSRAM.
#define QUOTE_CAP (AJ_HL_TEXT * 6 + 8)
static char* s_quote;
static bool put_str(FILE* f, const char* key, const char* value) {
    ajie_json_quote(s_quote, QUOTE_CAP, value);
    return fprintf(f, "\"%s\":%s", key, s_quote) > 0;
}

static esp_err_t save(void) {
#ifndef AJIE_HOST_PREVIEW
    mkdir("/sdcard/.ajie", 0775);
#endif
    mkdir(AJ_HL_DIR, 0775);
    char final[NAME_CAP], tmp[NAME_CAP];
    notes_file(s_path, final, sizeof(final), "json");
    notes_file(s_path, tmp, sizeof(tmp), "tmp");
    if (!s_count) {
        struct stat st;
        if (stat(final, &st) == 0 && remove(final) != 0) return ESP_FAIL;
        return ESP_OK;
    }
    if (!s_quote) s_quote = ps_alloc(QUOTE_CAP);
    if (!s_quote) return ESP_ERR_NO_MEM;
    FILE* f = fopen(tmp, "wb");
    if (!f) return ESP_FAIL;
    bool ok = fputs("{\"v\":1,", f) >= 0 && put_str(f, "path", s_path) && fputc(',', f) != EOF &&
              put_str(f, "title", s_title) && fprintf(f, ",\"size\":%lu,\"items\":[", (unsigned long)s_size) > 0;
    for (int i = 0; ok && i < s_count; ++i) {
        const aj_hl_t* n = &s_list[i];
        ok = fprintf(f, "%s\n{\"ch\":%u,\"off\":%lu,\"len\":%lu,\"pct\":%u,\"t\":%lu,", i ? "," : "", n->ch,
                     (unsigned long)n->off, (unsigned long)n->len, n->pct, (unsigned long)n->t) > 0 &&
             put_str(f, "chap", n->chap) && fputc(',', f) != EOF && put_str(f, "text", n->text) &&
             fputc(',', f) != EOF && put_str(f, "note", n->note) && fputc('}', f) != EOF;
    }
    ok = ok && fputs("]}\n", f) >= 0;
    ok = (fclose(f) == 0) && ok;
    if (!ok) { remove(tmp); return ESP_FAIL; }
    remove(final);  // FAT 的 rename 不覆盖 / FAT rename does not replace
    if (rename(tmp, final) != 0) { remove(tmp); return ESP_FAIL; }
    return ESP_OK;
}

static esp_err_t persist(void) {
    if (save() != ESP_OK) {
        s_unsaved = true;
        ESP_LOGW(TAG, "notes save failed, kept in RAM");
        return ESP_ERR_INVALID_STATE;
    }
    s_unsaved = false;
    return ESP_OK;
}

/* ---- JSON 读 / JSON reading ---- */

static const char* ws(const char* p) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') ++p;
    return p;
}
static void put_utf8(char* out, size_t cap, size_t* n, unsigned cp) {
    char b[4];
    size_t k;
    if (cp < 0x80) { b[0] = (char)cp; k = 1; }
    else if (cp < 0x800) { b[0] = (char)(0xc0 | cp >> 6); b[1] = (char)(0x80 | (cp & 63)); k = 2; }
    else if (cp < 0x10000) { b[0] = (char)(0xe0 | cp >> 12); b[1] = (char)(0x80 | ((cp >> 6) & 63)); b[2] = (char)(0x80 | (cp & 63)); k = 3; }
    else { b[0] = (char)(0xf0 | cp >> 18); b[1] = (char)(0x80 | ((cp >> 12) & 63)); b[2] = (char)(0x80 | ((cp >> 6) & 63)); b[3] = (char)(0x80 | (cp & 63)); k = 4; }
    if (out && *n + k < cap) { memcpy(out + *n, b, k); *n += k; }
}
static unsigned hex4(const char* p) {
    unsigned v = 0;
    for (int i = 0; i < 4; ++i) {
        char c = p[i];
        v = v * 16 + (unsigned)(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0);
    }
    return v;
}
// 读一个字符串值；out 为 NULL 只跳过。失败返回 NULL。/ Read a string; NULL out only skips. NULL on failure.
static const char* jstr(const char* p, char* out, size_t cap) {
    p = ws(p);
    if (*p != '"') return NULL;
    ++p;
    size_t n = 0;
    while (*p && *p != '"') {
        if (*p == '\\') {
            ++p;
            char c = *p;
            if (!c) return NULL;
            if (c == 'u') {
                if (strlen(p) < 5) return NULL;
                unsigned cp = hex4(p + 1);
                p += 5;
                if (cp >= 0xd800 && cp < 0xdc00 && p[0] == '\\' && p[1] == 'u') {
                    unsigned lo = hex4(p + 2);
                    if (lo >= 0xdc00 && lo < 0xe000) { cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00); p += 6; }
                }
                put_utf8(out, cap, &n, cp);
                continue;
            }
            char v = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
            if (out && n + 1 < cap) out[n++] = v;
            ++p;
            continue;
        }
        // 放不下的部分丢掉，但不切断多字节字符。/ Drop what does not fit without splitting a character.
        unsigned char b = (unsigned char)*p;
        size_t step = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
        for (size_t i = 1; i < step; ++i) if (!p[i] || p[i] == '"') { step = i; break; }
        if (out && n + step < cap) { memcpy(out + n, p, step); n += step; }
        p += step;
    }
    if (*p != '"') return NULL;
    if (out && cap) out[n < cap ? n : cap - 1] = 0;
    return p + 1;
}
static const char* jnum(const char* p, unsigned long* v) {
    p = ws(p);
    char* end;
    *v = strtoul(p, &end, 10);
    if (end == p) return NULL;
    // 小数或指数部分略过。/ Skip any fraction or exponent.
    while (*end == '.' || *end == 'e' || *end == 'E' || *end == '+' || *end == '-' || (*end >= '0' && *end <= '9')) ++end;
    return end;
}
static const char* jskip(const char* p) {
    p = ws(p);
    if (*p == '"') return jstr(p, NULL, 0);
    if (*p == '{' || *p == '[') {
        const char open = *p, close = open == '{' ? '}' : ']';
        p = ws(p + 1);
        if (*p == close) return p + 1;
        for (;;) {
            if (open == '{') {
                p = jstr(p, NULL, 0);
                if (!p) return NULL;
                p = ws(p);
                if (*p++ != ':') return NULL;
            }
            p = jskip(p);
            if (!p) return NULL;
            p = ws(p);
            if (*p == ',') { ++p; continue; }
            return *p == close ? p + 1 : NULL;
        }
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') ++p;
    return p;
}
static const char* jitem(const char* p, aj_hl_t* n) {
    p = ws(p);
    if (*p++ != '{') return NULL;
    memset(n, 0, sizeof(*n));
    p = ws(p);
    if (*p == '}') return p + 1;
    for (;;) {
        char key[8];
        p = jstr(p, key, sizeof(key));
        if (!p) return NULL;
        p = ws(p);
        if (*p++ != ':') return NULL;
        unsigned long v = 0;
        if (!strcmp(key, "chap")) p = jstr(p, n->chap, sizeof(n->chap));
        else if (!strcmp(key, "text")) p = jstr(p, n->text, sizeof(n->text));
        else if (!strcmp(key, "note")) p = jstr(p, n->note, sizeof(n->note));
        else if (!strcmp(key, "ch") || !strcmp(key, "off") || !strcmp(key, "len") || !strcmp(key, "pct") || !strcmp(key, "t")) {
            p = jnum(p, &v);
            if (key[0] == 'c') n->ch = (uint16_t)v;
            else if (key[0] == 'o') n->off = (uint32_t)v;
            else if (key[0] == 'l') n->len = (uint32_t)v;
            else if (key[0] == 'p') n->pct = (uint8_t)(v > 100 ? 100 : v);
            else n->t = (uint32_t)v;
        } else p = jskip(p);
        if (!p) return NULL;
        p = ws(p);
        if (*p == ',') { p = ws(p + 1); continue; }
        return *p == '}' ? p + 1 : NULL;
    }
}
// 解析整份书摘文件到调用方给的数组；stored_path 用来防哈希碰撞，title 可空。
// Parse a whole notes file into caller storage; stored_path guards against hash collisions, title may be NULL.
static bool parse_into(const char* text, char* stored_path, size_t path_cap, char* title, size_t title_cap, uint32_t* size,
                       aj_hl_t* list, int* count, int max) {
    const char* p = ws(text);
    if (*p++ != '{') return false;
    if (stored_path && path_cap) stored_path[0] = 0;
    if (title && title_cap) title[0] = 0;
    for (;;) {
        char key[8];
        p = jstr(p, key, sizeof(key));
        if (!p) return false;
        p = ws(p);
        if (*p++ != ':') return false;
        if (!strcmp(key, "path")) p = jstr(p, stored_path, path_cap);
        else if (!strcmp(key, "title")) p = jstr(p, title, title_cap);
        else if (!strcmp(key, "size")) { unsigned long v = 0; p = jnum(p, &v); *size = (uint32_t)v; }
        else if (!strcmp(key, "items")) {
            p = ws(p);
            if (*p++ != '[') return false;
            p = ws(p);
            if (*p == ']') ++p;
            else for (;;) {
                aj_hl_t n;
                p = jitem(p, &n);
                if (!p) return false;
                if (*count < max && n.len) list[(*count)++] = n;
                p = ws(p);
                if (*p == ',') { ++p; continue; }
                if (*p++ != ']') return false;
                break;
            }
        } else p = jskip(p);
        if (!p) return false;
        p = ws(p);
        if (*p == ',') { ++p; continue; }
        return *p == '}';
    }
}
static bool parse(const char* text, char* stored_path, size_t path_cap, uint32_t* size) {
    return parse_into(text, stored_path, path_cap, NULL, 0, size, s_list, &s_count, AJ_HL_MAX);
}

// 读任意一本的书摘文件（不动当前装载的那本），笔记导出用。返回条数，失败 -1。
// Read any book's notes file without touching the loaded one; used by the notes export. Count, or -1 on failure.
int ajie_hl_read_file(const char* file, aj_hl_t* items, int max, char* path, size_t path_cap, char* title, size_t title_cap,
                      uint32_t* size) {
    if (!file || !items || max <= 0) return -1;
    FILE* f = fopen(file, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || (size_t)len > NOTES_FILE_MAX) { fclose(f); return -1; }
    char* text = ps_alloc((size_t)len + 1);
    if (!text) { fclose(f); return -1; }
    const bool got = fread(text, 1, (size_t)len, f) == (size_t)len;
    fclose(f);
    int count = 0;
    uint32_t sz = 0;
    bool ok = false;
    if (got) {
        text[len] = 0;
        ok = parse_into(text, path, path_cap, title, title_cap, &sz, items, &count, max);
    }
    free(text);
    if (size) *size = sz;
    return ok ? count : -1;
}

static int cmp_note(const void* a, const void* b) {
    const aj_hl_t *x = a, *y = b;
    if (x->ch != y->ch) return x->ch < y->ch ? -1 : 1;
    return x->off < y->off ? -1 : x->off > y->off;
}

bool ajie_hl_load(const char* path, uint32_t file_size, const char* title) {
    if (!path) return false;
    if (!s_list) s_list = ps_alloc(sizeof(aj_hl_t) * AJ_HL_MAX);
    if (!s_list) return false;
    if (s_unsaved && !strcmp(s_path, path)) {
        // 同一本书还有没写下去的：沿用内存里的并再试一次。/ Same book with unsaved changes: keep RAM and retry.
        s_loaded = true;
        s_file_size = file_size;
        persist();
        return true;
    }
    if (s_unsaved) persist();
    s_unsaved = false;
    s_count = 0;
    copy_utf8(s_path, sizeof(s_path), path);
    copy_utf8(s_title, sizeof(s_title), title ? title : "");
    s_size = s_file_size = file_size;
    s_loaded = true;
    char name[NAME_CAP];
    notes_file(path, name, sizeof(name), "json");
    FILE* f = fopen(name, "rb");
    if (!f) return true;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = n > 0 && (unsigned long)n < NOTES_FILE_MAX ? ps_alloc((size_t)n + 1) : NULL;
    char* stored = ps_alloc(NOTES_PATH_MAX);
    bool ok = buf && stored && fread(buf, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    uint32_t size = file_size;
    if (ok) {
        buf[n] = 0;
        ok = parse(buf, stored, NOTES_PATH_MAX, &size) && !strcmp(stored, path);
    }
    if (!ok) s_count = 0;  // 坏文件或碰撞：当空的，首次保存才覆盖 / Bad file or collision: empty until the first save
    else {
        s_size = size;
        qsort(s_list, (size_t)s_count, sizeof(aj_hl_t), cmp_note);
    }
    free(buf);
    free(stored);
    ESP_LOGI(TAG, "loaded %d notes%s", s_count, s_size != s_file_size ? " (book changed)" : "");
    return true;
}

void ajie_hl_unload(void) {
    s_loaded = false;
    if (!s_unsaved) s_count = 0;
}

int ajie_hl_count(void) { return s_loaded ? s_count : 0; }
const aj_hl_t* ajie_hl_at(int i) { return s_loaded && i >= 0 && i < s_count ? &s_list[i] : NULL; }
bool ajie_hl_offsets_valid(void) { return s_loaded && s_size == s_file_size; }

int ajie_hl_find(uint16_t ch, uint32_t lo, uint32_t hi) {
    if (!ajie_hl_offsets_valid()) return -1;
    for (int i = 0; i < s_count; ++i)
        if (s_list[i].ch == ch && s_list[i].off < hi && s_list[i].off + s_list[i].len > lo) return i;
    return -1;
}

esp_err_t ajie_hl_add(const aj_hl_t* note, int* out_index) {
    if (!s_loaded || !note || !note->len) return ESP_ERR_INVALID_ARG;
    if (s_count >= AJ_HL_MAX) return ESP_ERR_NO_MEM;
    // 书已改过：新偏移按新书算，旧条目随之一起当作新书的。/ The book changed: new offsets follow the new file.
    s_size = s_file_size;
    int at = 0;
    while (at < s_count && cmp_note(&s_list[at], note) <= 0) ++at;
    memmove(&s_list[at + 1], &s_list[at], sizeof(aj_hl_t) * (size_t)(s_count - at));
    s_list[at] = *note;
    aj_hl_t* n = &s_list[at];
    n->chap[AJ_HL_CHAP - 1] = n->text[AJ_HL_TEXT - 1] = n->note[AJ_HL_NOTE - 1] = 0;
    if (!n->t) n->t = read_pico_pmu_get()->unix_sec;
    ++s_count;
    if (out_index) *out_index = at;
    return persist();
}

esp_err_t ajie_hl_set_note(int i, const char* note) {
    if (!s_loaded || i < 0 || i >= s_count) return ESP_ERR_INVALID_ARG;
    copy_utf8(s_list[i].note, sizeof(s_list[i].note), note ? note : "");
    return persist();
}

esp_err_t ajie_hl_remove(int i) {
    if (!s_loaded || i < 0 || i >= s_count) return ESP_ERR_INVALID_ARG;
    memmove(&s_list[i], &s_list[i + 1], sizeof(aj_hl_t) * (size_t)(s_count - i - 1));
    --s_count;
    return persist();
}

char* ajie_hl_export_json(void) {
    char* out = ps_alloc(EXPORT_MAX);
    if (!out) return NULL;
    size_t n = (size_t)snprintf(out, EXPORT_MAX, "{\"books\":[");
    int books = 0;
    DIR* dir = opendir(AJ_HL_DIR);
    if (dir) {
        struct dirent* ent;
        char name[320];
        while ((ent = readdir(dir))) {
            const char* ext = strrchr(ent->d_name, '.');
            if (!ext || strcasecmp(ext, ".json")) continue;
            snprintf(name, sizeof(name), "%s/%s", AJ_HL_DIR, ent->d_name);
            FILE* f = fopen(name, "rb");
            if (!f) continue;
            fseek(f, 0, SEEK_END);
            long len = ftell(f);
            fseek(f, 0, SEEK_SET);
            // 前面留逗号与结尾 "]}" 的位置。/ Leave room for the comma and the closing "]}".
            if (len > 0 && n + (size_t)len + 8 < EXPORT_MAX) {
                size_t at = n + (books ? 1 : 0);
                if (fread(out + at, 1, (size_t)len, f) == (size_t)len) {
                    // 只收看起来完整的对象。/ Only take what looks like a whole object.
                    size_t e = at + (size_t)len;
                    while (e > at && (out[e - 1] == '\n' || out[e - 1] == '\r' || out[e - 1] == ' ')) --e;
                    if (out[at] == '{' && e > at && out[e - 1] == '}') {
                        if (books) out[n] = ',';
                        n = e;
                        ++books;
                    }
                }
            }
            fclose(f);
        }
        closedir(dir);
    }
    memcpy(out + n, "]}", 3);
    return out;
}

/* ---- 生词本 / Vocabulary ---- */

// TSV 字段：去掉制表符和回车，换行写成两个字符 \n。/ TSV field: drop tabs and CRs, write newlines as the two characters \n.
static void tsv_field(FILE* f, const char* s) {
    for (const char* p = s ? s : ""; *p; ++p) {
        if (*p == '\t' || *p == '\r') fputc(' ', f);
        else if (*p == '\n') fputs("\\n", f);
        else fputc(*p, f);
    }
}

static bool same_word(const char* line, const char* word) {
    size_t n = strlen(word);
    if (!n || strncasecmp(line, word, n)) return false;
    return line[n] == '\t' || line[n] == '\n' || line[n] == '\r' || line[n] == 0;
}

bool ajie_vocab_has(const char* word) {
    if (!word || !word[0]) return false;
    FILE* f = fopen(AJW_DIR "/" AJ_VOCAB_FILE, "rb");
    if (!f) return false;
    char* line = ps_alloc(2048);
    bool has = false;
    while (line && fgets(line, 2048, f)) {
        if (line[0] != '#' && same_word(line, word)) { has = true; break; }
    }
    free(line);
    fclose(f);
    return has;
}

esp_err_t ajie_vocab_add(const char* word, const char* phon, const char* mean, const char* note) {
    if (!word || !word[0]) return ESP_ERR_INVALID_ARG;
    mkdir(AJW_DIR, 0775);
    const char* path = AJW_DIR "/" AJ_VOCAB_FILE;
    bool need_head = true, need_nl = false;
    FILE* f = fopen(path, "rb");
    if (f) {
        need_head = false;
        char* line = ps_alloc(2048);
        bool dup = false;
        int last = '\n';
        while (line && fgets(line, 2048, f)) {
            size_t len = strlen(line);
            if (len) last = (unsigned char)line[len - 1];
            if (line[0] != '#' && same_word(line, word)) { dup = true; break; }
        }
        need_nl = last != '\n';
        free(line);
        fclose(f);
        if (dup) return ESP_ERR_INVALID_STATE;
    }
    f = fopen(path, "ab");
    if (!f) return ESP_FAIL;
    if (need_head) fputs("# title: 生词本\n# AJie 阅读时长按加入的生词。单词\t音标\t释义\t出处\n", f);
    if (need_nl) fputc('\n', f);
    tsv_field(f, word);
    fputc('\t', f);
    tsv_field(f, phon);
    fputc('\t', f);
    tsv_field(f, mean && mean[0] ? mean : "（释义待查）");
    fputc('\t', f);
    tsv_field(f, note);
    fputc('\n', f);
    return fclose(f) == 0 ? ESP_OK : ESP_FAIL;
}

/* ---- 查词 / Lookup ---- */

static bool consonant(char c) { return c && !strchr("aeiou", c); }

int ajie_word_forms(const char* word, char out[][64], int max) {
    char w[64];
    size_t n = 0;
    for (const char* p = word; *p && n + 1 < sizeof(w); ++p) w[n++] = (char)tolower((unsigned char)*p);
    w[n] = 0;
    // 去掉所有格 's 与首尾撇号。/ Drop a possessive 's and surrounding apostrophes.
    if (n > 2 && w[n - 2] == '\'' && w[n - 1] == 's') w[n -= 2] = 0;
    while (n && (w[n - 1] == '\'' || w[n - 1] == '-')) w[--n] = 0;
    int k = 0;
#define ADD(s_, len_, tail_) do { if (k < max && (len_) >= 2) { snprintf(out[k], 64, "%.*s%s", (int)(len_), (s_), (tail_)); \
        bool dup_ = false; for (int i_ = 0; i_ < k; ++i_) if (!strcmp(out[i_], out[k])) dup_ = true; if (!dup_) ++k; } } while (0)
    if (!n) return 0;
    ADD(w, n, "");
#define ENDS(t_) (n > strlen(t_) && !strcmp(w + n - strlen(t_), t_))
    if (ENDS("ies")) ADD(w, n - 3, "y");
    if (ENDS("ied")) ADD(w, n - 3, "y");
    if (ENDS("ing")) {
        ADD(w, n - 3, "");
        ADD(w, n - 3, "e");
        if (n >= 5 && w[n - 4] == w[n - 5] && consonant(w[n - 4])) ADD(w, n - 4, "");
    }
    if (ENDS("ed")) {
        ADD(w, n - 2, "");
        ADD(w, n - 1, "");
        if (n >= 4 && w[n - 3] == w[n - 4] && consonant(w[n - 3])) ADD(w, n - 3, "");
    }
    if (ENDS("es")) ADD(w, n - 2, "");
    if (ENDS("s") && !ENDS("ss")) ADD(w, n - 1, "");
    if (ENDS("er")) { ADD(w, n - 2, ""); ADD(w, n - 1, ""); }
    if (ENDS("est")) { ADD(w, n - 3, ""); ADD(w, n - 2, ""); }
    if (ENDS("ly")) ADD(w, n - 2, "");
#undef ENDS
#undef ADD
    return k;
}

// 文件头里写了日语就跳过。/ Skip files whose header says Japanese.
static bool japanese_book(const char* head) {
    return strstr(head, "lang: ja") || strstr(head, "lang:ja");
}

#define LOOK_BUF (32u * 1024u)
#define LOOK_FORMS 12

bool ajie_dict_lookup(const char* word, char* phon, size_t phon_n, char* mean, size_t mean_n, bool* has_dict) {
    if (has_dict) *has_dict = false;
    if (phon_n) phon[0] = 0;
    if (mean_n) mean[0] = 0;
    char (*forms)[64] = ps_alloc(sizeof(char[64]) * LOOK_FORMS);
    char* buf = ps_alloc(LOOK_BUF + 1);
    char* best = ps_alloc(2048);
    if (!forms || !buf || !best) { free(forms); free(buf); free(best); return false; }
    int nf = ajie_word_forms(word, forms, LOOK_FORMS), best_rank = nf;
    DIR* dir = nf ? opendir(AJW_DIR) : NULL;
    struct dirent* ent;
    while (dir && best_rank > 0 && (ent = readdir(dir))) {
        if (ent->d_name[0] == '.' || !strcmp(ent->d_name, AJ_VOCAB_FILE)) continue;
        const char* ext = strrchr(ent->d_name, '.');
        if (!ext || (strcasecmp(ext, ".tsv") && strcasecmp(ext, ".txt"))) continue;
        char path[320];
        snprintf(path, sizeof(path), AJW_DIR "/%s", ent->d_name);
        FILE* f = fopen(path, "rb");
        if (!f) continue;
        size_t have = 0;
        bool first = true;
        for (;;) {
            size_t got = fread(buf + have, 1, LOOK_BUF - have, f);
            have += got;
            buf[have] = 0;
            if (first) {
                first = false;
                char keep = buf[have < 512 ? have : 512];
                buf[have < 512 ? have : 512] = 0;
                bool ja = japanese_book(buf);
                buf[have < 512 ? have : 512] = keep;
                if (ja) break;
                if (has_dict) *has_dict = true;
            }
            // 逐行比第一列；只比完整的行。/ Compare the first column line by line, whole lines only.
            char* p = buf;
            char* end = buf + have;
            for (;;) {
                char* nl = memchr(p, '\n', (size_t)(end - p));
                if (!nl && got) break;           // 行没读完，下一块接着 / Incomplete; continue with the next chunk
                char* line_end = nl ? nl : end;
                if (line_end > p && *p != '#') {
                    for (int r = 0; r < best_rank; ++r) {
                        size_t fl = strlen(forms[r]);
                        if ((size_t)(line_end - p) > fl && tolower((unsigned char)*p) == forms[r][0] &&
                            !strncasecmp(p, forms[r], fl) && p[fl] == '\t') {
                            size_t ll = (size_t)(line_end - p);
                            if (ll > 2047) ll = 2047;
                            memcpy(best, p, ll);
                            best[ll] = 0;
                            best_rank = r;
                            break;
                        }
                    }
                }
                if (!nl || best_rank == 0) { p = end; break; }
                p = nl + 1;
            }
            if (best_rank == 0 || !got) break;
            // 把没读完的那行挪到开头；一行比缓冲还长就丢掉。/ Move the partial line to the front; drop one longer than the buffer.
            have = (size_t)(end - p);
            if (have >= LOOK_BUF) have = 0;
            else memmove(buf, p, have);
        }
        fclose(f);
    }
    if (dir) closedir(dir);
    bool found = best_rank < nf;
    if (found) {
        ajw_card_t* card = ps_alloc(sizeof(*card));
        if (card && ajw_parse_line(best, card)) {
            copy_utf8(phon, phon_n, card->phon);
            // 多条释义用“；”连成一段，卡片里折行显示。/ Join senses with "；" so the card wraps them as one paragraph.
            size_t o = 0;
            for (const char* s = card->mean; *s && o + 4 < mean_n; ++s) {
                if (*s == '\n') { memcpy(mean + o, "；", 3); o += 3; }
                else mean[o++] = *s;
            }
            // 半个字不要。/ Drop a trailing partial character.
            size_t keep = o;
            while (keep && ((unsigned char)mean[keep - 1] & 0xc0) == 0x80) --keep;
            if (keep && (unsigned char)mean[keep - 1] >= 0xc0) {
                unsigned char lead = (unsigned char)mean[keep - 1];
                size_t need = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
                if (o - (keep - 1) == need) keep = o; else keep -= 1;
            } else keep = o;
            if (mean_n) mean[keep] = 0;
        } else found = false;
        free(card);
    }
    free(forms);
    free(buf);
    free(best);
    return found;
}
