/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读笔记导出，说明见 ajie_notes_export.h。
 * AJie reading-notes export; see ajie_notes_export.h.
 */
#include "ajie_notes_export.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "ajie_bookmarks.h"
#include "ajie_highlights.h"
#include "ajie_httpx.h"
#include "ajie_library.h"
#include "ajie_notes_md.h"
#include "ajie_prefs.h"
#include "ajie_sync_cfg.h"
#include "ajie_userdata.h"
#include "ajie_words.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "ajnotes_x";

#define PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define MAX_BOOKS 400
#define MAX_WORDS 64
#define MD_NAME_BYTES 100
#define WEB_MAX (1536u * 1024u)  // 网页 JSON 上限 / Web JSON limit
#define PUSH_MD_MAX (900u * 1024u)

static void* ps_alloc(size_t n) {
    void* p = heap_caps_malloc(n, PSRAM);
    return p ? p : malloc(n);
}

/* ---- 内存缓冲 / Growing memory buffers ---- */

typedef struct {
    char* b;
    size_t n, cap, limit;
    bool json;      ///< 写入时做 JSON 转义 / JSON-escape while writing
    bool overflow;
} mbuf_t;

static bool mbuf_reserve(mbuf_t* m, size_t more) {
    if (m->overflow) return false;
    if (m->n + more + 1 > m->limit) { m->overflow = true; return false; }
    if (m->n + more + 1 > m->cap) {
        size_t cap = m->cap ? m->cap * 2 : 4096;
        while (cap < m->n + more + 1) cap *= 2;
        if (cap > m->limit + 1) cap = m->limit + 1;
        char* nb = heap_caps_realloc(m->b, cap, PSRAM);
        if (!nb) nb = realloc(m->b, cap);
        if (!nb) { m->overflow = true; return false; }
        m->b = nb;
        m->cap = cap;
    }
    return true;
}

static void mbuf_raw(mbuf_t* m, const char* s, size_t n) {
    if (!n || !mbuf_reserve(m, n)) return;
    memcpy(m->b + m->n, s, n);
    m->n += n;
    m->b[m->n] = 0;
}

static void mbuf_str(mbuf_t* m, const char* s) { mbuf_raw(m, s, strlen(s)); }

// JSON 转义写入。 / Write JSON-escaped.
static void mbuf_json(mbuf_t* m, const char* s, size_t n) {
    char tmp[8];
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        size_t k;
        if (c == '"' || c == '\\') { tmp[0] = '\\'; tmp[1] = (char)c; k = 2; }
        else if (c == '\n') { tmp[0] = '\\'; tmp[1] = 'n'; k = 2; }
        else if (c == '\r') { tmp[0] = '\\'; tmp[1] = 'r'; k = 2; }
        else if (c == '\t') { tmp[0] = '\\'; tmp[1] = 't'; k = 2; }
        else if (c < 32) { k = (size_t)snprintf(tmp, sizeof(tmp), "\\u%04x", c); }
        else { tmp[0] = (char)c; k = 1; }
        mbuf_raw(m, tmp, k);
    }
}

static void md_to_mbuf(void* user, const char* s, size_t n) {
    mbuf_t* m = user;
    if (m->json) mbuf_json(m, s, n);
    else mbuf_raw(m, s, n);
}

static void md_to_file(void* user, const char* s, size_t n) {
    FILE* f = user;
    if (f) fwrite(s, 1, n, f);
}

/* ---- 数据收集 / Data collection ---- */

typedef struct {
    aj_hl_t* hl;
    aj_bookmark_t* bm;
    aj_notes_word_t* words;
    char** names;  ///< 目录里的文件名（先收集再处理，避免边遍历边写）/ Folder entries, collected first so writing does not disturb the listing
    int n_names;
} work_t;

static uint32_t path_hash(const char* path) {
    uint32_t h = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)path; *p; ++p) h = (h ^ *p) * 16777619u;
    return h;
}

static bool has_ext(const char* name, const char* ext) {
    const char* dot = strrchr(name, '.');
    return dot && !strcasecmp(dot, ext);
}

static int list_dir(work_t* w, const char* dir, const char* ext) {
    w->n_names = 0;
    DIR* d = opendir(dir);
    if (!d) return 0;
    struct dirent* e;
    while ((e = readdir(d)) && w->n_names < MAX_BOOKS) {
        if (e->d_name[0] == '.' || !has_ext(e->d_name, ext) || strlen(e->d_name) >= 24) continue;
        w->names[w->n_names] = ps_alloc(24);
        if (!w->names[w->n_names]) break;
        snprintf(w->names[w->n_names], 24, "%s", e->d_name);
        w->n_names++;
    }
    closedir(d);
    return w->n_names;
}

static void free_names(work_t* w) {
    for (int i = 0; i < w->n_names; ++i) free(w->names[i]);
    w->n_names = 0;
}

// 书库里按路径找书名与作者（只在主循环用）。 / Look up title and author by path in the library (main loop only).
static bool lib_lookup(const char* path, char* title, size_t tc, char* author, size_t ac) {
    const int n = ajie_library_count();
    for (int i = 0; i < n; ++i) {
        const aj_book_t* b = ajie_library_at(i);
        if (b && !strcmp(b->path, path)) {
            if (title && b->title[0]) snprintf(title, tc, "%s", b->title);
            if (author) snprintf(author, ac, "%s", b->author);
            return true;
        }
    }
    return false;
}

static void title_from_path(const char* path, char* out, size_t cap) {
    const char* slash = strrchr(path, '/');
    snprintf(out, cap, "%s", slash ? slash + 1 : path);
    char* dot = strrchr(out, '.');
    if (dot && dot != out) *dot = 0;
}

// 生词本里“出处”含《书名》的词。 / Vocabulary entries whose source mentions 《title》.
static int collect_words(const char* title, aj_notes_word_t* out, int max) {
    if (!title || !title[0]) return 0;
    char needle[140];
    snprintf(needle, sizeof(needle), "《%.120s》", title);
    FILE* f = fopen(AJW_DIR "/" AJ_VOCAB_FILE, "rb");
    if (!f) return 0;
    char* line = ps_alloc(2048);
    int n = 0;
    while (line && n < max && fgets(line, 2048, f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char* f1 = strchr(line, '\t');
        if (!f1) continue;
        *f1++ = 0;
        char* f2 = strchr(f1, '\t');
        if (!f2) continue;
        *f2++ = 0;
        char* f3 = strchr(f2, '\t');
        if (!f3) continue;
        *f3++ = 0;
        size_t el = strlen(f3);
        while (el && (f3[el - 1] == '\n' || f3[el - 1] == '\r')) f3[--el] = 0;
        if (!strstr(f3, needle)) continue;
        aj_notes_word_t* w = &out[n++];
        snprintf(w->word, sizeof(w->word), "%s", line);
        snprintf(w->phon, sizeof(w->phon), "%s", f1);
        snprintf(w->mean, sizeof(w->mean), "%s", f2);
        snprintf(w->src, sizeof(w->src), "%s", f3);
        // 生词本里换行写成两个字符 \n，还原成空格。 / Newlines are stored as the two characters \n; make them spaces.
        for (char* c = w->src; *c; ++c) if (c[0] == '\\' && c[1] == 'n') { c[0] = ' '; c[1] = ' '; }
        for (char* c = w->mean; *c; ++c) if (c[0] == '\\' && c[1] == 'n') { c[0] = ' '; c[1] = ' '; }
    }
    free(line);
    fclose(f);
    return n;
}

static uint32_t now_unix(void) {
    time_t t = time(NULL);
    return t > 1700000000 ? (uint32_t)t : 0;  // 没对时就不写导出时间 / No export time while the clock is unset
}

typedef bool (*book_cb)(const aj_notes_book_t* b, void* user);

// 逐本调用 cb：先是有划线的书（书摘文件），再是只有书签的书。cb 返回 false 停止。
// Call cb for each book: first those with highlights (notes files), then those with bookmarks only. cb returns false to stop.
static int for_each_book(bool use_library, book_cb cb, void* user) {
    work_t w = { 0 };
    w.hl = ps_alloc(sizeof(aj_hl_t) * AJ_HL_MAX);
    w.bm = ps_alloc(sizeof(aj_bookmark_t) * AJ_BM_MAX);
    w.words = ps_alloc(sizeof(aj_notes_word_t) * MAX_WORDS);
    w.names = ps_alloc(sizeof(char*) * MAX_BOOKS);
    uint32_t* seen = ps_alloc(sizeof(uint32_t) * MAX_BOOKS);
    int books = 0, nseen = 0;
    if (!w.hl || !w.bm || !w.words || !w.names || !seen) goto out;
    const int tz = ajie_prefs_tz_offset_min();
    const uint32_t now = now_unix();
    char path[288], title[120], author[64], file[320];
    bool go = true;

    list_dir(&w, AJ_HL_DIR, ".json");
    for (int i = 0; go && i < w.n_names; ++i) {
        snprintf(file, sizeof(file), "%s/%s", AJ_HL_DIR, w.names[i]);
        uint32_t size = 0;
        int n = ajie_hl_read_file(file, w.hl, AJ_HL_MAX, path, sizeof(path), title, sizeof(title), &size);
        if (n <= 0 || !path[0]) continue;
        author[0] = 0;
        if (use_library) lib_lookup(path, title, sizeof(title), author, sizeof(author));
        if (!title[0]) title_from_path(path, title, sizeof(title));
        const int nbm = ajie_bookmarks_read_for(path, w.bm, AJ_BM_MAX);
        const int nw = collect_words(title, w.words, MAX_WORDS);
        aj_notes_book_t b = { .title = title, .author = author, .path = path, .hl = w.hl, .n_hl = n, .bm = w.bm, .n_bm = nbm,
                              .words = w.words, .n_words = nw, .tz_min = tz, .exported = now };
        if (nseen < MAX_BOOKS) seen[nseen++] = path_hash(path);
        ++books;
        go = cb(&b, user);
    }
    free_names(&w);

    if (go) list_dir(&w, AJ_BM_DIR, ".bm");
    for (int i = 0; go && i < w.n_names; ++i) {
        if (!ajie_bookmarks_file_path(w.names[i], path, sizeof(path))) continue;
        const uint32_t h = path_hash(path);
        bool dup = false;
        for (int k = 0; k < nseen; ++k) if (seen[k] == h) { dup = true; break; }
        if (dup) continue;
        title[0] = 0;
        author[0] = 0;
        if (use_library) lib_lookup(path, title, sizeof(title), author, sizeof(author));
        if (!title[0]) title_from_path(path, title, sizeof(title));
        const int nbm = ajie_bookmarks_read_for(path, w.bm, AJ_BM_MAX);
        if (nbm <= 0) continue;
        const int nw = collect_words(title, w.words, MAX_WORDS);
        aj_notes_book_t b = { .title = title, .author = author, .path = path, .hl = w.hl, .n_hl = 0, .bm = w.bm, .n_bm = nbm,
                              .words = w.words, .n_words = nw, .tz_min = tz, .exported = now };
        ++books;
        go = cb(&b, user);
    }
    free_names(&w);
out:
    free(w.hl);
    free(w.bm);
    free(w.words);
    free(w.names);
    free(seen);
    return books;
}

/* ---- 写到卡上 / Write to the card ---- */

static void yaml_escape(const char* s, char* out, size_t cap) {
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p && n + 3 < cap; ++p) {
        if (*p == '"' || *p == '\\') out[n++] = '\\';
        out[n++] = *p < 32 ? ' ' : (char)*p;
    }
    out[n] = 0;
}

// 选 .md 文件路径：同一本书覆盖；同名但不是这本书（或不是我们写的文件）加哈希后缀。
// Pick the .md path: the same book overwrites; a same-named file of another book (or not ours) gets a hash suffix.
static void choose_md_path(const char* title, const char* book_path, char* out, size_t cap) {
    char base[128];
    ajie_notes_sanitize_name(title, base, sizeof(base), MD_NAME_BYTES);
    snprintf(out, cap, "%s/%s.md", AJ_HL_DIR, base);
    FILE* f = fopen(out, "rb");
    if (!f) return;
    char head[900];
    size_t got = fread(head, 1, sizeof(head) - 1, f);
    fclose(f);
    head[got] = 0;
    char esc[320], needle[360];
    yaml_escape(book_path, esc, sizeof(esc));
    snprintf(needle, sizeof(needle), "\npath: \"%s\"", esc);
    if (strstr(head, "source: \"AJie\"") && strstr(head, needle)) return;  // 同一本书 / The same book
    snprintf(out, cap, "%s/%s-%08lx.md", AJ_HL_DIR, base, (unsigned long)path_hash(book_path));
}

typedef struct {
    aj_notes_result_t* r;
    esp_err_t err;
} export_ctx_t;

static bool write_book_cb(const aj_notes_book_t* b, void* user) {
    export_ctx_t* c = user;
    c->r->books++;
    c->r->highlights += b->n_hl;
    c->r->bookmarks += b->n_bm;
    c->r->words += b->n_words;
    mkdir("/sdcard/.ajie", 0775);
    mkdir(AJ_HL_DIR, 0775);
    char final[360], tmp[368];
    choose_md_path(b->title, b->path, final, sizeof(final));
    snprintf(tmp, sizeof(tmp), "%s.tmp", final);
    FILE* f = fopen(tmp, "wb");
    if (!f) { c->err = ESP_FAIL; return true; }
    ajie_notes_md_render(b, md_to_file, f);
    const bool ok = fclose(f) == 0;
    if (!ok) { remove(tmp); c->err = ESP_FAIL; return true; }
    remove(final);  // FAT 的 rename 不覆盖 / FAT rename does not replace
    if (rename(tmp, final) != 0) { remove(tmp); c->err = ESP_FAIL; return true; }
    c->r->files++;
    const char* slash = strrchr(final, '/');
    snprintf(c->r->last_name, sizeof(c->r->last_name), "%s", slash ? slash + 1 : final);
    return true;
}

esp_err_t ajie_notes_export_to_card(bool use_library, aj_notes_result_t* r) {
    aj_notes_result_t local;
    if (!r) r = &local;
    memset(r, 0, sizeof(*r));
    export_ctx_t c = { .r = r, .err = ESP_OK };
    for_each_book(use_library, write_book_cb, &c);
    ESP_LOGI(TAG, "exported %d books, %d files (%d highlights, %d bookmarks, %d words)", r->books, r->files, r->highlights,
             r->bookmarks, r->words);
    return c.err;
}

/* ---- 传书网页 / Transfer page ---- */

typedef struct {
    mbuf_t* out;
    int count;
} web_ctx_t;

static bool web_book_cb(const aj_notes_book_t* b, void* user) {
    web_ctx_t* c = user;
    mbuf_t* o = c->out;
    const size_t before = o->n;
    char name[128];
    ajie_notes_sanitize_name(b->title, name, sizeof(name), MD_NAME_BYTES);
    if (c->count) mbuf_str(o, ",");
    mbuf_str(o, "{\"name\":\"");
    o->json = true;
    mbuf_json(o, name, strlen(name));
    mbuf_str(o, ".md\",\"title\":\"");
    mbuf_json(o, b->title, strlen(b->title));
    o->json = false;
    char num[64];
    snprintf(num, sizeof(num), "\",\"hl\":%d,\"bm\":%d,\"words\":%d,\"md\":\"", b->n_hl, b->n_bm, b->n_words);
    mbuf_str(o, num);
    o->json = true;
    ajie_notes_md_render(b, md_to_mbuf, o);
    o->json = false;
    mbuf_str(o, "\"}");
    if (o->overflow) {
        // 放不下这一本：退回到它之前，标记被截断。 / This book does not fit: roll back and mark truncated.
        o->n = before;
        o->b[o->n] = 0;
        o->overflow = false;
        return false;
    }
    c->count++;
    return true;
}

char* ajie_notes_md_json(void) {
    mbuf_t o = { .limit = WEB_MAX };
    mbuf_str(&o, "{\"books\":[");
    web_ctx_t c = { .out = &o, .count = 0 };
    const int total = for_each_book(false, web_book_cb, &c);
    mbuf_str(&o, c.count < total ? "],\"truncated\":true}" : "],\"truncated\":false}");
    if (o.overflow) { free(o.b); return NULL; }
    return o.b;
}

/* ---- 推送 / Push ---- */

// 百分号编码一个路径片段（UTF-8 字节）。 / Percent-encode a path segment (UTF-8 bytes).
static void url_encode(const char* s, char* out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p && n + 4 < cap; ++p) {
        const bool plain = (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '-' ||
                           *p == '_' || *p == '.' || *p == '~';
        if (plain) out[n++] = (char)*p;
        else { out[n++] = '%'; out[n++] = hex[*p >> 4]; out[n++] = hex[*p & 15]; }
    }
    out[n] = 0;
}

typedef struct {
    aj_notes_result_t* r;
    aj_src_cfg_t dav;
    bool use_dav, use_hook;
    char hook[260];
    char dav_notes_url[400];
} push_ctx_t;

static int dav_req(const aj_src_cfg_t* c, const char* method, const char* url, const char* body, size_t len, const char* ctype) {
    ajx_req_t q = { .method = method, .url = url, .user = c->user, .pass = c->pass, .body = body, .body_len = len,
                    .content_type = ctype, .max = 2048, .timeout_ms = 30000 };
    ajx_resp_t r = { 0 };
    const esp_err_t err = ajx_request(&q, &r);
    const int st = r.status;
    ajx_resp_free(&r);
    return err == ESP_OK ? st : 0;
}

static bool push_book_cb(const aj_notes_book_t* b, void* user) {
    push_ctx_t* c = user;
    mbuf_t md = { .limit = PUSH_MD_MAX };
    ajie_notes_md_render(b, md_to_mbuf, &md);
    if (md.overflow || !md.b) { c->r->push_failed++; free(md.b); return true; }
    char name[128], enc[420];
    ajie_notes_sanitize_name(b->title, name, sizeof(name), MD_NAME_BYTES);
    strncat(name, ".md", sizeof(name) - strlen(name) - 1);
    if (c->use_dav) {
        url_encode(name, enc, sizeof(enc));
        char url[820];
        snprintf(url, sizeof(url), "%s%s", c->dav_notes_url, enc);
        const int st = dav_req(&c->dav, "PUT", url, md.b, md.n, "text/markdown; charset=utf-8");
        if (st >= 200 && st < 300) c->r->pushed++; else { c->r->push_failed++; ESP_LOGW(TAG, "webdav put %d", st); }
    }
    if (c->use_hook) {
        mbuf_t j = { .limit = PUSH_MD_MAX + 4096 };
        char head[64];
        snprintf(head, sizeof(head), "{\"v\":1,\"source\":\"AJie\",\"title\":\"");
        mbuf_str(&j, head);
        mbuf_json(&j, b->title, strlen(b->title));
        mbuf_str(&j, "\",\"author\":\"");
        mbuf_json(&j, b->author ? b->author : "", b->author ? strlen(b->author) : 0);
        char counts[96];
        snprintf(counts, sizeof(counts), "\",\"highlights\":%d,\"bookmarks\":%d,\"words\":%d,\"markdown\":\"", b->n_hl, b->n_bm,
                 b->n_words);
        mbuf_str(&j, counts);
        mbuf_json(&j, md.b, md.n);
        mbuf_str(&j, "\"}");
        if (!j.overflow && j.b) {
            const int st = dav_req(&(aj_src_cfg_t){ 0 }, "POST", c->hook, j.b, j.n, "application/json");
            if (st >= 200 && st < 300) c->r->pushed++; else { c->r->push_failed++; ESP_LOGW(TAG, "webhook post %d", st); }
        } else c->r->push_failed++;
        free(j.b);
    }
    free(md.b);
    return true;
}

esp_err_t ajie_notes_push(aj_notes_result_t* r) {
    aj_notes_result_t local;
    if (!r) r = &local;
    push_ctx_t* c = calloc(1, sizeof(*c));
    if (!c) return ESP_ERR_NO_MEM;
    c->r = r;
    c->use_hook = ajie_prefs_notes_hook()[0] != 0 && !strncmp(ajie_prefs_notes_hook(), "http", 4);
    if (c->use_hook) snprintf(c->hook, sizeof(c->hook), "%s", ajie_prefs_notes_hook());
    if (ajie_prefs_notes_dav() && ajie_sync_cfg_get(AJ_SRC_DAV, &c->dav)) {
        char dir[64], enc_dir[200];
        ajie_dav_backup_dir(dir, sizeof(dir));
        url_encode(dir, enc_dir, sizeof(enc_dir));
        const size_t ul = strlen(c->dav.url);
        char base[400], notes[420];
        snprintf(base, sizeof(base), "%s%s%s/", c->dav.url, ul && c->dav.url[ul - 1] == '/' ? "" : "/", enc_dir);
        snprintf(c->dav_notes_url, sizeof(c->dav_notes_url), "%snotes/", base);
        snprintf(notes, sizeof(notes), "%s", base);
        // 建目录（已存在的 405 算成功）。 / Create the folders (405 = exists).
        dav_req(&c->dav, "MKCOL", notes, NULL, 0, NULL);
        dav_req(&c->dav, "MKCOL", c->dav_notes_url, NULL, 0, NULL);
        c->use_dav = true;
    }
    esp_err_t err = ESP_OK;
    if (!c->use_dav && !c->use_hook) err = ESP_ERR_NOT_SUPPORTED;  // 没开推送 / Nothing to push to
    else for_each_book(false, push_book_cb, c);
    memset(&c->dav, 0, sizeof(c->dav));  // 清掉账号 / Wipe the account
    free(c);
    return err;
}

/* ---- 后台任务 / Background job ---- */

static volatile int s_state;
static aj_notes_result_t s_result;
static char s_msg[96];
static volatile bool s_push, s_lib;
static TaskHandle_t s_task;

static void job(void* arg) {
    (void)arg;
    memset(&s_result, 0, sizeof(s_result));
    esp_err_t err = ajie_notes_export_to_card(s_lib, &s_result);
    if (err != ESP_OK) snprintf(s_msg, sizeof(s_msg), "写入 TF 卡失败，请检查卡");
    else if (!s_result.books) snprintf(s_msg, sizeof(s_msg), "还没有可导出的笔记");
    else snprintf(s_msg, sizeof(s_msg), "已导出 %d 本书的笔记（划线 %d、书签 %d、生词 %d）", s_result.books, s_result.highlights,
                  s_result.bookmarks, s_result.words);
    if (err == ESP_OK && s_result.books && s_push) {
        err = ajie_notes_push(&s_result);
        if (err == ESP_OK) {
            const size_t n = strlen(s_msg);
            snprintf(s_msg + n, sizeof(s_msg) - n, "；已推送 %d 份%s", s_result.pushed,
                     s_result.push_failed ? "，有失败" : "");
        } else if (err != ESP_ERR_NOT_SUPPORTED) {
            const size_t n = strlen(s_msg);
            snprintf(s_msg + n, sizeof(s_msg) - n, "；推送失败");
        }
    }
    s_state = err == ESP_OK || err == ESP_ERR_NOT_SUPPORTED ? 2 : 3;
    s_task = NULL;
    vTaskDelete(NULL);
}

bool ajie_notes_job_start(bool push) {
    if (s_state == 1 || s_task) return false;
    s_push = push;
    s_lib = false;  // 工作任务不碰书库 / The worker never touches the library
    s_state = 1;
    snprintf(s_msg, sizeof(s_msg), "正在导出…");
    if (xTaskCreatePinnedToCore(job, "ajnotes_x", 10240, NULL, 3, &s_task, 1) != pdPASS) {
        s_task = NULL;
        s_state = 3;
        snprintf(s_msg, sizeof(s_msg), "内存不足，稍后再试");
        return false;
    }
    return true;
}

bool ajie_notes_job_busy(void) { return s_state == 1; }

int ajie_notes_job_state(aj_notes_result_t* r, char* msg, size_t msg_cap) {
    if (r) *r = s_result;
    if (msg && msg_cap) snprintf(msg, msg_cap, "%s", s_msg);
    return s_state;
}
