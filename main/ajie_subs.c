/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 内容订阅。见 ajie_subs.h。/ AJie content subscriptions. See ajie_subs.h.
 *
 * 文件 / Files:
 *   /sdcard/.ajie/subs/subs.json     配置 / config
 *   /sdcard/.ajie/subs/later.json    稍后读队列 / read-later queue
 *   /sdcard/.ajie/subs/s<hash>.bin   每个源已收过的条目哈希（最多 400 个）/ entry hashes seen per feed (up to 400)
 *   /sdcard/.ajie/subs/daily.txt     每日一篇（首行标题，次行来源与日期）/ daily article (title, then source and date)
 * NVS "ajsubs"：day = 上次成功更新的 YYYYMMDD / last successful update day.
 */
#include "ajie_subs.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ajie_epubw.h"
#include "ajie_extract.h"
#include "ajie_httpx.h"
#include "ajie_net.h"
#include "ajie_prefs.h"
#include "ajie_wrnotes.h"
#include "book_progress.h"
#include "book_store.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gbk.h"
#include "nvs.h"

static const char* TAG = "ajie_subs";

#define STATE_DIR "/sdcard/.ajie/subs"
#define CFG_PATH STATE_DIR "/subs.json"
#define LATER_PATH STATE_DIR "/later.json"
#define SEEN_MAX 400
#define FEED_MAX_BYTES (2 * 1024 * 1024)
#define PAGE_MAX_BYTES (2 * 1024 * 1024)
#define IMG_MAX_BYTES (300 * 1024)
#define IMG_PER_ARTICLE 6
#define IMG_PER_BOOK 40
#define LATER_MAX 30
#define ARTICLE_TEXT_MAX (512 * 1024)
#define OLD_DAYS 7

static const char* const k_ua =
    "Mozilla/5.0 (Linux; Android 13) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Mobile Safari/537.36 AJie";

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;
static aj_subs_status_t s_st;
static volatile bool s_cancel;
static volatile bool s_changed;
static TaskHandle_t s_task;
static int s_jobs;
static uint8_t s_feed_count;
static bool s_auto = true;
static bool s_inited;

static void lock(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

static void set_msg(const char* fmt, const char* arg) {
    lock();
    snprintf(s_st.msg, sizeof(s_st.msg), fmt, arg ? arg : "");
    unlock();
}

static void set_progress(int done, int total) {
    lock();
    s_st.done = done;
    s_st.total = total;
    unlock();
}

/* ---- 时间 / Time ---- */

static bool local_tm(struct tm* out) {
    time_t now = time(NULL);
    if (now < 1704067200) return false;  // 未对时 / clock not set
    now += (time_t)ajie_prefs_tz_offset_min() * 60;
    gmtime_r(&now, out);
    return true;
}

uint32_t ajie_subs_today(void) {
    struct tm t;
    if (!local_tm(&t)) return 0;
    return (uint32_t)((t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday);
}

static void nvs_day(uint32_t* get, const uint32_t* put) {
    nvs_handle_t h;
    if (nvs_open("ajsubs", put ? NVS_READWRITE : NVS_READONLY, &h) != ESP_OK) return;
    if (get) nvs_get_u32(h, "day", get);
    if (put) { nvs_set_u32(h, "day", *put); nvs_commit(h); }
    nvs_close(h);
}

/* ---- 文件 / Files ---- */

static void ensure_dirs(void) {
    mkdir("/sdcard/.ajie", 0777);
    mkdir(STATE_DIR, 0777);
}

static char* read_file(const char* path, size_t max, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (n >= 0 && (size_t)n <= max) ? heap_caps_malloc((size_t)n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[n] = 0; if (len) *len = (size_t)n; }
    return b;
}

static bool write_file(const char* path, const void* data, size_t n) {
    char part[160];
    snprintf(part, sizeof(part), "%s.part", path);
    FILE* f = fopen(part, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    if (fclose(f) != 0) ok = false;
    if (ok) { unlink(path); ok = rename(part, path) == 0; }
    if (!ok) unlink(part);
    return ok;
}

static void safe_name(const char* in, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < cap; i++) {
        unsigned char ch = (unsigned char)in[i];
        out[o++] = (ch < 0x20 || strchr("/\\:*?\"<>|", ch)) ? '_' : (char)ch;
    }
    while (o && ((unsigned char)out[o - 1] & 0x80)) {
        size_t k = o - 1;
        while (k && ((unsigned char)out[k] & 0xC0) == 0x80) k--;
        unsigned char lead = (unsigned char)out[k];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (o - k >= need) break;
        o = k;
    }
    while (o && (out[o - 1] == ' ' || out[o - 1] == '.')) o--;
    size_t s = 0;
    while (s < o && (out[s] == ' ' || out[s] == '.')) s++;
    memmove(out, out + s, o - s);
    out[o - s] = 0;
    if (!out[0]) snprintf(out, cap, "未命名");
}

/* ---- 配置 / Config ---- */

static void defaults(aj_subs_cfg_t* c) {
    memset(c, 0, sizeof(*c));
    c->keep = 7;
    c->auto_update = true;
}

static bool feed_from_json(const cJSON* o, aj_sub_feed_t* f) {
    const cJSON* name = cJSON_GetObjectItemCaseSensitive(o, "name");
    const cJSON* url = cJSON_GetObjectItemCaseSensitive(o, "url");
    const cJSON* max = cJSON_GetObjectItemCaseSensitive(o, "max");
    if (!cJSON_IsString(url) || strncmp(url->valuestring, "http", 4) || strlen(url->valuestring) >= AJ_SUBS_URL_MAX ||
        !strstr(url->valuestring, "://"))
        return false;
    memset(f, 0, sizeof(*f));
    snprintf(f->url, sizeof(f->url), "%s", url->valuestring);
    const char* n = cJSON_IsString(name) && name->valuestring[0] ? name->valuestring : "";
    aj_utf8_copy(f->name, sizeof(f->name), n, strlen(n));
    if (!f->name[0]) ajx_host(f->url, f->name, sizeof(f->name));
    int m = cJSON_IsNumber(max) ? max->valueint : 10;
    f->max = (uint8_t)(m < 1 ? 1 : m > 50 ? 50 : m);
    f->full = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "full"));
    f->img = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "img"));
    return true;
}

static bool cfg_from_json(const char* text, aj_subs_cfg_t* c, bool strict) {
    cJSON* root = cJSON_Parse(text);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return false; }
    defaults(c);
    bool ok = true;
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(root, "keep");
    if (cJSON_IsNumber(v)) {
        if (v->valueint < 1 || v->valueint > 60) ok = false;
        else c->keep = (uint8_t)v->valueint;
    }
    v = cJSON_GetObjectItemCaseSensitive(root, "auto");
    if (cJSON_IsBool(v)) c->auto_update = cJSON_IsTrue(v);
    c->later_img = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "later_img"));
    const cJSON* feeds = cJSON_GetObjectItemCaseSensitive(root, "feeds");
    if (feeds && (!cJSON_IsArray(feeds) || cJSON_GetArraySize(feeds) > AJ_SUBS_FEEDS)) ok = false;
    const cJSON* it;
    cJSON_ArrayForEach(it, feeds) {
        if (c->count >= AJ_SUBS_FEEDS) break;
        if (feed_from_json(it, &c->feeds[c->count])) c->count++;
        else ok = false;
    }
    cJSON_Delete(root);
    return ok || !strict;
}

static cJSON* cfg_to_json(const aj_subs_cfg_t* c) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "keep", c->keep);
    cJSON_AddBoolToObject(root, "auto", c->auto_update);
    cJSON_AddBoolToObject(root, "later_img", c->later_img);
    cJSON* arr = cJSON_AddArrayToObject(root, "feeds");
    for (int i = 0; i < c->count; i++) {
        const aj_sub_feed_t* f = &c->feeds[i];
        cJSON* o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", f->name);
        cJSON_AddStringToObject(o, "url", f->url);
        cJSON_AddNumberToObject(o, "max", f->max);
        cJSON_AddBoolToObject(o, "full", f->full);
        cJSON_AddBoolToObject(o, "img", f->img);
        cJSON_AddItemToArray(arr, o);
    }
    return root;
}

bool ajie_subs_load(aj_subs_cfg_t* c) {
    char* t = read_file(CFG_PATH, 64 * 1024, NULL);
    bool ok = t && cfg_from_json(t, c, false);
    free(t);
    if (!ok) defaults(c);
    s_feed_count = c->count;
    s_auto = c->auto_update;
    return ok;
}

esp_err_t ajie_subs_save(const aj_subs_cfg_t* c) {
    ensure_dirs();
    cJSON* root = cfg_to_json(c);
    char* t = root ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    if (!t) return ESP_ERR_NO_MEM;
    bool ok = write_file(CFG_PATH, t, strlen(t));
    cJSON_free(t);
    if (!ok) return ESP_FAIL;
    s_feed_count = c->count;
    s_auto = c->auto_update;
    return ESP_OK;
}

int ajie_subs_feed_count(void) { return s_feed_count; }
bool ajie_subs_auto(void) { return s_auto; }

void ajie_subs_set_auto(bool on) {
    aj_subs_cfg_t* c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
    if (!c) return;
    ajie_subs_load(c);
    c->auto_update = on;
    ajie_subs_save(c);
    free(c);
}

void ajie_subs_init(void) {
    if (s_inited) return;
    s_inited = true;
    aj_subs_cfg_t* c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
    if (c) { ajie_subs_load(c); free(c); }
    uint32_t day = 0;
    nvs_day(&day, NULL);
    lock();
    s_st.last_day = day;
    unlock();
}

bool ajie_subs_take_changed(void) {
    bool c = s_changed;
    s_changed = false;
    return c;
}

/* ---- 网络 / Network ---- */

static bool gbk_text(const char* b, size_t n) {
    if (aj_html_is_gbk(b, n)) return true;
    size_t m = n < 256 ? n : 256;
    for (size_t i = 0; i + 12 < m; i++)
        if (!strncasecmp(b + i, "encoding=", 9) && (b[i + 9] == '"' || b[i + 9] == '\'') && !strncasecmp(b + i + 10, "gb", 2)) return true;
    return false;
}

/// 取一个网址到内存（GBK 页面转成 UTF-8）。/ Fetch a URL into memory (GBK pages converted to UTF-8).
static esp_err_t fetch(const char* url, size_t max, const char* accept, char** body, size_t* len, int* status) {
    *body = NULL;
    *len = 0;
    const char* hdr[] = { "User-Agent", k_ua, "Accept", accept, "Accept-Language", "zh-CN,zh;q=0.9,en;q=0.6", NULL };
    ajx_req_t q = { .method = "GET", .url = url, .headers = hdr, .max = max, .timeout_ms = 20000, .cancel = &s_cancel };
    ajx_resp_t r;
    esp_err_t err = ajx_request(&q, &r);
    if (status) *status = r.status;
    if (err == ESP_OK && (r.status < 200 || r.status >= 300)) err = ESP_ERR_INVALID_RESPONSE;
    if (err == ESP_OK && !r.body) err = ESP_ERR_INVALID_RESPONSE;
    if (err != ESP_OK) { ajx_resp_free(&r); return err; }
    if (gbk_text(r.body, r.len)) {
        size_t cap = r.len * 3 / 2 + 16;
        char* u = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (u) {
            size_t n = gbk_to_utf8(r.body, r.len, u, cap);
            u[n] = 0;
            free(r.body);
            r.body = u;
            r.len = n;
        }
    }
    *body = r.body;
    *len = r.len;
    return ESP_OK;
}

// tjpgd 不解渐进式 JPEG，跳过。/ tjpgd cannot decode progressive JPEG; skip those.
static bool jpeg_baseline(const uint8_t* d, size_t n) {
    size_t i = 2;
    while (i + 4 <= n) {
        if (d[i] != 0xFF) return false;
        uint8_t m = d[i + 1];
        if (m == 0xC2 || m == 0xC6 || m == 0xCA || m == 0xCE) return false;
        if (m == 0xC0 || m == 0xC1 || m == 0xDA) return true;
        size_t seg = ((size_t)d[i + 2] << 8) | d[i + 3];
        i += 2 + seg;
    }
    return false;
}

typedef struct {
    aj_epub_t* e;
    int left;       ///< 整本还能放几张 / Images left for the book
    int article;    ///< 本篇已放 / Images in this article
    bool on;
} img_ctx_t;

static const char* map_image(const char* url, void* user) {
    img_ctx_t* c = user;
    if (!c->on || c->left <= 0 || c->article >= IMG_PER_ARTICLE || s_cancel) return NULL;
    char* body;
    size_t len;
    if (fetch(url, IMG_MAX_BYTES, "image/jpeg,image/png,image/*;q=0.5", &body, &len, NULL) != ESP_OK) return NULL;
    const uint8_t* d = (const uint8_t*)body;
    const bool jpg = len > 4 && d[0] == 0xFF && d[1] == 0xD8 && jpeg_baseline(d, len);
    const bool png = len > 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G';
    const char* href = (jpg || png) ? aj_epub_image(c->e, body, len, png) : NULL;
    free(body);
    if (href) { c->left--; c->article++; }
    return href;
}

/* ---- 文章 / Articles ---- */

typedef struct {
    char title[192];
    char link[400];
    char author[64];
    uint32_t id;
    int64_t when;
    uint32_t body_off, body_len;
} item_t;

typedef struct {
    item_t* items;
    int count, cap;
    const uint32_t* seen;
    int seen_n;
    const char* xml;
    int64_t oldest;
} collect_t;

static bool seen_has(const collect_t* c, uint32_t id) {
    for (int i = 0; i < c->seen_n; i++) if (c->seen[i] == id) return true;
    return false;
}

static bool on_item(const aj_rss_item_t* it, void* user) {
    collect_t* c = user;
    if (c->count >= c->cap) return false;
    if (seen_has(c, it->id)) return true;
    if (it->when && it->when < c->oldest) return true;
    for (int i = 0; i < c->count; i++) if (c->items[i].id == it->id) return true;
    item_t* d = &c->items[c->count++];
    memset(d, 0, sizeof(*d));
    snprintf(d->title, sizeof(d->title), "%s", it->title[0] ? it->title : "（无标题）");
    snprintf(d->link, sizeof(d->link), "%s", it->link);
    snprintf(d->author, sizeof(d->author), "%s", it->author);
    d->id = it->id;
    d->when = it->when;
    d->body_off = (uint32_t)(it->body - c->xml);
    d->body_len = (uint32_t)(it->body_end - it->body);
    return true;
}

/// 文章的段落行：抓全文（可选）失败就用订阅里的正文。/ Article blocks: full fetch (optional), else the feed body.
static void article_blocks(const char* body, size_t blen, const char* link, bool full, int max_img, aj_sbuf_t* out,
                           char* title, size_t tcap) {
    if (full && link && !strncmp(link, "http", 4)) {
        char* page;
        size_t plen;
        if (fetch(link, PAGE_MAX_BYTES, "text/html,application/xhtml+xml,*/*;q=0.8", &page, &plen, NULL) == ESP_OK) {
            bool ok = aj_extract_article(page, plen, link, out, title, tcap, max_img);
            free(page);
            if (ok) return;
        }
    }
    if (!body || !blen) return;
    aj_sbuf_t html = { .limit = ARTICLE_TEXT_MAX };
    aj_xml_unescape(body, body + blen, &html);
    if (html.p) aj_html_blocks(html.p, html.len, link, out, max_img);
    aj_sb_free(&html);
}

static void fmt_time(int64_t when, char* out, size_t cap) {
    out[0] = 0;
    if (!when) return;
    time_t t = (time_t)(when + (int64_t)ajie_prefs_tz_offset_min() * 60);
    struct tm tm;
    gmtime_r(&t, &tm);
    snprintf(out, cap, "%04u-%02u-%02u %02u:%02u", (unsigned)(tm.tm_year + 1900) % 10000u, (unsigned)(tm.tm_mon + 1) % 100u,
             (unsigned)tm.tm_mday % 100u, (unsigned)tm.tm_hour % 100u, (unsigned)tm.tm_min % 100u);
}

/// 一篇章节：标题、作者时间来源一行、正文、原文地址。/ One chapter: title, a byline, the body and the source URL.
static bool add_article(aj_epub_t* e, img_ctx_t* ic, const char* title, const char* author, int64_t when,
                        const char* link, const aj_sbuf_t* blocks) {
    aj_sbuf_t x = { .limit = ARTICLE_TEXT_MAX * 2 };
    aj_sb_str(&x, "<h2>");
    aj_sb_xml(&x, title, strlen(title));
    aj_sb_str(&x, "</h2>\n<p class=\"meta\">");
    char line[160], ts[24], host[64] = "";
    fmt_time(when, ts, sizeof(ts));
    if (link[0]) ajx_host(link, host, sizeof(host));
    snprintf(line, sizeof(line), "%s%s%s%s%s", author, author[0] && ts[0] ? " · " : "", ts,
             (author[0] || ts[0]) && host[0] ? " · " : "", host);
    aj_sb_xml(&x, line, strlen(line));
    aj_sb_str(&x, "</p>\n");
    ic->article = 0;
    if (blocks->len) aj_blocks_xhtml(blocks->p, blocks->len, &x, map_image, ic);
    else aj_sb_str(&x, "<p>（这篇没有正文，可在原文网址阅读）</p>\n");
    if (link[0]) {
        aj_sb_str(&x, "<p class=\"src\">原文：");
        aj_sb_xml(&x, link, strlen(link));
        aj_sb_str(&x, "</p>\n");
    }
    bool ok = !x.fail && aj_epub_chapter(e, title, x.p, x.len);
    aj_sb_free(&x);
    return ok;
}

/* ---- 每日一篇候选 / Daily candidate ---- */

typedef struct {
    uint32_t best;       ///< 最小哈希 / Lowest hash
    aj_sbuf_t text;
    char title[120];
    char source[64];
} daily_pick_t;

static void daily_offer(daily_pick_t* d, uint32_t day, uint32_t id, const char* title, const char* source,
                        const aj_sbuf_t* blocks) {
    if (!blocks->len || aj_blocks_text_len(blocks->p, blocks->len) < 400) return;
    uint32_t h = (id ^ (day * 2654435761u)) * 2246822519u;
    h ^= h >> 15;
    if (d->text.len && h >= d->best) return;
    d->best = h;
    d->text.len = 0;
    if (d->text.p) d->text.p[0] = 0;
    d->text.fail = false;
    aj_blocks_text(blocks->p, blocks->len, &d->text);
    aj_utf8_copy(d->title, sizeof(d->title), title, strlen(title));
    aj_utf8_copy(d->source, sizeof(d->source), source, strlen(source));
}

static uint32_t s_daily_rev;

static void daily_write(daily_pick_t* d, uint32_t day) {
    if (!d->text.len || d->text.fail) return;
    aj_sbuf_t f = {0};
    char head[256];
    snprintf(head, sizeof(head), "%s\n%s · %04u-%02u-%02u\n\n", d->title, d->source, (unsigned)(day / 10000),
             (unsigned)(day / 100 % 100), (unsigned)(day % 100));
    aj_sb_str(&f, head);
    aj_sb_put(&f, d->text.p, d->text.len);
    if (!f.fail && write_file(AJ_DAILY_PATH, f.p, f.len)) s_daily_rev++;
    aj_sb_free(&f);
}

/* ---- 一个源 / One feed ---- */

static void seen_path(const char* url, char* out, size_t cap) {
    snprintf(out, cap, STATE_DIR "/s%08lx.bin", (unsigned long)aj_fnv1a(url));
}

static int name_desc(const void* a, const void* b) { return -strcmp(*(char* const*)a, *(char* const*)b); }

/// 只留最近 keep 期。/ Keep only the newest `keep` issues.
static void prune(const char* base, int keep) {
    DIR* dir = opendir(AJ_SUBS_BOOKS_DIR);
    if (!dir) return;
    char** names = heap_caps_calloc(200, sizeof(char*), MALLOC_CAP_SPIRAM);
    int n = 0;
    size_t bl = strlen(base);
    struct dirent* ent;
    while (names && (ent = readdir(dir)) && n < 200) {
        const char* s = ent->d_name;
        size_t l = strlen(s);
        // “源名 2026-11-28….epub”：前缀后面必须是日期，免得误删名字相近的源。
        // "name 2026-11-28….epub": a date must follow the prefix so similar names are not touched.
        if (l < bl + 16 || strncmp(s, base, bl) || s[bl] != ' ' || strcasecmp(s + l - 5, ".epub")) continue;
        const char* d = s + bl + 1;
        if (!(d[0] >= '0' && d[0] <= '9' && d[4] == '-' && d[7] == '-')) continue;
        names[n] = strdup(s);
        if (names[n]) n++;
    }
    closedir(dir);
    if (names) {
        qsort(names, (size_t)n, sizeof(char*), name_desc);
        for (int i = 0; i < n; i++) {
            if (i >= keep) {
                char path[BOOK_STORE_PATH_MAX];
                snprintf(path, sizeof(path), "%s/%s", AJ_SUBS_BOOKS_DIR, names[i]);
                if (unlink(path) == 0) { book_progress_forget(path); s_changed = true; }
            }
            free(names[i]);
        }
        free(names);
    }
}

static void unique_path(const char* dir, const char* base, char* out, size_t cap) {
    struct stat st;
    snprintf(out, cap, "%s/%s.epub", dir, base);
    for (int i = 2; i < 30 && stat(out, &st) == 0; i++) snprintf(out, cap, "%s/%s 第%d期.epub", dir, base, i);
}

static esp_err_t run_feed(const aj_subs_cfg_t* cfg, const aj_sub_feed_t* f, uint32_t day, daily_pick_t* daily, int* new_articles) {
    *new_articles = 0;
    set_msg("正在读取 %s", f->name);
    char* xml;
    size_t len;
    esp_err_t err = fetch(f->url, FEED_MAX_BYTES, "application/rss+xml,application/atom+xml,application/xml,text/xml,*/*;q=0.5",
                          &xml, &len, NULL);
    if (err != ESP_OK) return err;
    char spath[96];
    seen_path(f->url, spath, sizeof(spath));
    size_t slen = 0;
    uint32_t* seen = (uint32_t*)read_file(spath, SEEN_MAX * 4, &slen);
    collect_t c = { .cap = f->max, .seen = seen, .seen_n = seen ? (int)(slen / 4) : 0, .xml = xml };
    c.items = heap_caps_calloc(f->max, sizeof(item_t), MALLOC_CAP_SPIRAM);
    c.oldest = (int64_t)time(NULL) - OLD_DAYS * 86400;
    char ftitle[96] = "";
    int n = c.items ? aj_rss_parse(xml, len, f->url, ftitle, sizeof(ftitle), on_item, &c) : 0;
    if (!c.items) err = ESP_ERR_NO_MEM;
    else if (n < 0) err = ESP_ERR_INVALID_RESPONSE;
    ESP_LOGI(TAG, "%s: %d entries, %d new", f->name, n, c.count);
    if (err == ESP_OK && c.count) {
        char base[AJ_SUBS_NAME_MAX + 4], path[BOOK_STORE_PATH_MAX], title[96];
        safe_name(f->name, base, sizeof(base));
        char stem[AJ_SUBS_NAME_MAX + 20];
        snprintf(stem, sizeof(stem), "%s %04u-%02u-%02u", base, (unsigned)(day / 10000), (unsigned)(day / 100 % 100),
                 (unsigned)(day % 100));
        mkdir("/sdcard/books", 0777);
        mkdir(AJ_SUBS_BOOKS_DIR, 0777);
        unique_path(AJ_SUBS_BOOKS_DIR, stem, path, sizeof(path));
        const char* slash = strrchr(path, '/');
        snprintf(title, sizeof(title), "%.*s", (int)(strlen(slash + 1) - 5), slash + 1);
        char modified[24];
        snprintf(modified, sizeof(modified), "%04u-%02u-%02uT00:00:00Z", (unsigned)(day / 10000), (unsigned)(day / 100 % 100),
                 (unsigned)(day % 100));
        aj_epub_t* e = aj_epub_begin(path, title, ftitle[0] ? ftitle : f->name, modified);
        img_ctx_t ic = { .e = e, .left = IMG_PER_BOOK, .on = f->img };
        int done = 0;
        for (int i = 0; e && i < c.count && !s_cancel; i++) {
            item_t* it = &c.items[i];
            lock();
            snprintf(s_st.msg, sizeof(s_st.msg), "%.40s：%.40s", f->name, it->title);
            unlock();
            aj_sbuf_t blocks = { .limit = ARTICLE_TEXT_MAX };
            article_blocks(xml + it->body_off, it->body_len, it->link, f->full, f->img ? IMG_PER_ARTICLE : 0, &blocks, NULL, 0);
            if (add_article(e, &ic, it->title, it->author, it->when, it->link, &blocks)) done++;
            daily_offer(daily, day, it->id, it->title, f->name, &blocks);
            aj_sb_free(&blocks);
        }
        if (s_cancel) { aj_epub_abort(e); err = ESP_ERR_INVALID_STATE; }
        else if (!e || !done || !aj_epub_finish(e)) err = ESP_FAIL;
        else {
            *new_articles = done;
            s_changed = true;
            // 记下已收条目（新的在前）。/ Remember the entries (newest first).
            int keep_old = c.seen_n;
            if (keep_old + c.count > SEEN_MAX) keep_old = SEEN_MAX - c.count;
            uint32_t* all = heap_caps_malloc(SEEN_MAX * 4, MALLOC_CAP_SPIRAM);
            if (all) {
                for (int i = 0; i < c.count; i++) all[i] = c.items[i].id;
                if (keep_old > 0) memcpy(all + c.count, seen, (size_t)keep_old * 4);
                write_file(spath, all, (size_t)(c.count + (keep_old > 0 ? keep_old : 0)) * 4);
                free(all);
            }
            prune(base, cfg->keep);
        }
    }
    free(c.items);
    free(seen);
    free(xml);
    return err;
}

/* ---- 稍后读 / Read later ---- */

static cJSON* later_load(void) {
    char* t = read_file(LATER_PATH, 256 * 1024, NULL);
    cJSON* root = t ? cJSON_Parse(t) : NULL;
    free(t);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); root = cJSON_CreateObject(); }
    if (root && !cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(root, "items"))) {
        cJSON_DeleteItemFromObjectCaseSensitive(root, "items");
        cJSON_AddArrayToObject(root, "items");
    }
    return root;
}

static bool later_save(cJSON* root) {
    ensure_dirs();
    char* t = cJSON_PrintUnformatted(root);
    bool ok = t && write_file(LATER_PATH, t, strlen(t));
    cJSON_free(t);
    return ok;
}

static int s_later_pending = -1;

int ajie_later_pending(void) {
    if (s_later_pending < 0) {
        cJSON* r = later_load();
        s_later_pending = r ? cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(r, "items")) : 0;
        cJSON_Delete(r);
    }
    return s_later_pending;
}

/// 一篇存成单章 EPUB。/ Store one article as a single-chapter EPUB.
static esp_err_t save_single(const char* title, const char* link, const aj_sbuf_t* blocks, bool img, char* out_path, size_t cap) {
    mkdir("/sdcard/books", 0777);
    mkdir(AJ_LATER_DIR, 0777);
    char base[100];
    safe_name(title[0] ? title : "稍后读", base, sizeof(base));
    struct stat st;
    snprintf(out_path, cap, "%s/%s.epub", AJ_LATER_DIR, base);
    for (int i = 2; i < 30 && stat(out_path, &st) == 0; i++) snprintf(out_path, cap, "%s/%s (%d).epub", AJ_LATER_DIR, base, i);
    char modified[24] = "";
    uint32_t day = ajie_subs_today();
    if (day) snprintf(modified, sizeof(modified), "%04u-%02u-%02uT00:00:00Z", (unsigned)(day / 10000), (unsigned)(day / 100 % 100),
                      (unsigned)(day % 100));
    char host[64] = "";
    if (link && link[0]) ajx_host(link, host, sizeof(host));
    aj_epub_t* e = aj_epub_begin(out_path, title[0] ? title : "稍后读", host[0] ? host : "稍后读", modified);
    if (!e) return ESP_FAIL;
    img_ctx_t ic = { .e = e, .left = IMG_PER_BOOK, .on = img };
    if (!add_article(e, &ic, title[0] ? title : "稍后读", "", 0, link ? link : "", blocks)) { aj_epub_abort(e); return ESP_FAIL; }
    if (!aj_epub_finish(e)) return ESP_FAIL;
    s_changed = true;
    book_store_notify_changed();
    return ESP_OK;
}

static void run_later(const aj_subs_cfg_t* cfg) {
    cJSON* root = later_load();
    if (!root) return;
    cJSON* items = cJSON_GetObjectItemCaseSensitive(root, "items");
    int total = cJSON_GetArraySize(items);
    int k = 0;
    bool dirty = false;
    for (int i = 0; i < cJSON_GetArraySize(items) && !s_cancel;) {
        cJSON* it = cJSON_GetArrayItem(items, i);
        const cJSON* url = cJSON_GetObjectItemCaseSensitive(it, "url");
        if (!cJSON_IsString(url)) { cJSON_DeleteItemFromArray(items, i); dirty = true; continue; }
        set_progress(k++, total);
        set_msg("稍后读：%s", url->valuestring);
        char* page = NULL;
        size_t plen = 0;
        int status = 0;
        esp_err_t err = fetch(url->valuestring, PAGE_MAX_BYTES, "text/html,application/xhtml+xml,*/*;q=0.8", &page, &plen, &status);
        aj_sbuf_t blocks = { .limit = ARTICLE_TEXT_MAX };
        char title[160] = "";
        if (err == ESP_OK) {
            if (!aj_extract_article(page, plen, url->valuestring, &blocks, title, sizeof(title), cfg->later_img ? IMG_PER_ARTICLE : 0)) {
                // 提取不到就整页转段落。/ Extraction failed: convert the whole page.
                aj_html_blocks(page, plen, url->valuestring, &blocks, cfg->later_img ? IMG_PER_ARTICLE : 0);
            }
            free(page);
            const cJSON* t = cJSON_GetObjectItemCaseSensitive(it, "title");
            if (cJSON_IsString(t) && t->valuestring[0]) snprintf(title, sizeof(title), "%s", t->valuestring);
            if (!title[0]) ajx_host(url->valuestring, title, sizeof(title));
            char path[BOOK_STORE_PATH_MAX];
            err = save_single(title, url->valuestring, &blocks, cfg->later_img, path, sizeof(path));
        }
        aj_sb_free(&blocks);
        const cJSON* tries = cJSON_GetObjectItemCaseSensitive(it, "tries");
        int tn = cJSON_IsNumber(tries) ? tries->valueint + 1 : 1;
        // 成功、网址错（4xx）或试了 3 次就移出队列。/ Leave the queue on success, a 4xx or after three tries.
        if (err == ESP_OK || (status >= 400 && status < 500) || tn >= 3) {
            if (err == ESP_OK) { lock(); s_st.books++; unlock(); }
            else { lock(); s_st.failed++; unlock(); }
            cJSON_DeleteItemFromArray(items, i);
        } else {
            cJSON_DeleteItemFromObjectCaseSensitive(it, "tries");
            cJSON_AddNumberToObject(it, "tries", tn);
            lock(); s_st.failed++; unlock();
            i++;
        }
        dirty = true;
    }
    if (dirty) later_save(root);
    s_later_pending = cJSON_GetArraySize(items);
    cJSON_Delete(root);
}

/* ---- 任务 / Worker ---- */

static void notes_progress(int done, int total, const char* title, void* user) {
    (void)user;
    set_progress(done, total);
    set_msg("笔记：%s", title);
}

static volatile int s_more;  ///< 跑的时候又被要求的工作，跑完接着做 / Jobs requested meanwhile, run next

static esp_err_t run_jobs(int jobs);

static void worker(void* arg) {
    (void)arg;
    int jobs = s_jobs;
    esp_err_t result;
    for (;;) {
        result = run_jobs(jobs);
        lock();
        int more = s_more & ~jobs;
        s_more = 0;
        if (!more || s_cancel) { unlock(); break; }
        // 接着做后来要求的工作（比如自动更新时又点了同步笔记）。/ Continue with jobs requested meanwhile.
        jobs = more;
        s_st.job = jobs;
        s_st.done = s_st.total = 0;
        unlock();
    }
    if (s_changed) book_store_notify_changed();
    lock();
    s_st.running = false;
    s_st.err = s_cancel ? ESP_ERR_INVALID_STATE : result;
    s_st.msg[0] = 0;
    s_task = NULL;
    unlock();
    ESP_LOGI(TAG, "done: %s articles=%d books=%d failed=%d", esp_err_to_name(result), s_st.articles, s_st.books, s_st.failed);
    vTaskDelete(NULL);
}

static esp_err_t run_jobs(int jobs) {
    aj_subs_cfg_t* cfg = heap_caps_malloc(sizeof(*cfg), MALLOC_CAP_SPIRAM);
    esp_err_t result = cfg ? ESP_OK : ESP_ERR_NO_MEM;
    if (cfg) {
        ajie_subs_load(cfg);
        ensure_dirs();
    }
    const uint32_t day = ajie_subs_today();
    if (cfg && (jobs & AJ_JOB_FEEDS)) {
        if (!day) result = ESP_ERR_INVALID_STATE;
        daily_pick_t* daily = heap_caps_calloc(1, sizeof(*daily), MALLOC_CAP_SPIRAM);
        int ok_feeds = 0;
        for (int i = 0; day && daily && i < cfg->count && !s_cancel; i++) {
            set_progress(i, cfg->count);
            int na = 0;
            esp_err_t e = run_feed(cfg, &cfg->feeds[i], day, daily, &na);
            lock();
            s_st.articles += na;
            if (na) s_st.books++;
            if (e != ESP_OK) s_st.failed++;
            unlock();
            if (e == ESP_OK) ok_feeds++;
            else ESP_LOGW(TAG, "feed %s: %s", cfg->feeds[i].name, esp_err_to_name(e));
        }
        if (daily) {
            daily_write(daily, day);
            aj_sb_free(&daily->text);
            free(daily);
        }
        if (s_cancel) result = ESP_ERR_INVALID_STATE;
        else if (day && (ok_feeds || !cfg->count)) {
            nvs_day(NULL, &day);
            lock();
            s_st.last_day = day;
            unlock();
        } else if (day) result = ESP_FAIL;
    }
    if (cfg && (jobs & AJ_JOB_LATER) && !s_cancel) run_later(cfg);
    if ((jobs & AJ_JOB_NOTES) && !s_cancel) {
        int written = 0;
        esp_err_t e = ajie_wrnotes_sync(&s_cancel, notes_progress, NULL, &written);
        lock();
        s_st.books += written;
        unlock();
        if (e != ESP_OK) result = e;
    }
    free(cfg);
    return result;
}

esp_err_t ajie_subs_start(int jobs) {
    lock();
    if (s_st.running) {
        s_more |= jobs & ~s_st.job;
        unlock();
        return ESP_ERR_INVALID_STATE;
    }
    uint32_t last = s_st.last_day;
    memset(&s_st, 0, sizeof(s_st));
    s_st.last_day = last;
    s_st.running = true;
    s_st.job = jobs;
    snprintf(s_st.msg, sizeof(s_st.msg), "准备中…");
    s_jobs = jobs;
    s_more = 0;
    s_cancel = false;
    // 文章解析与 TLS 都在 PSRAM，任务栈 10 KB 足够。/ Parsing and TLS live in PSRAM; a 10 KB stack is enough.
    if (xTaskCreatePinnedToCore(worker, "ajie_subs", 10240, NULL, 3, &s_task, 1) != pdPASS) {
        s_task = NULL;
        s_st.running = false;
        s_st.err = ESP_ERR_NO_MEM;
        unlock();
        return ESP_ERR_NO_MEM;
    }
    unlock();
    return ESP_OK;
}

void ajie_subs_cancel(void) { s_cancel = true; }

void ajie_subs_cancel_wait(int ms) {
    if (!ajie_subs_busy()) return;
    s_cancel = true;
    for (int i = 0; i < ms / 50 && ajie_subs_busy(); i++) vTaskDelay(pdMS_TO_TICKS(50));
}

bool ajie_subs_busy(void) {
    lock();
    bool r = s_st.running;
    unlock();
    return r;
}

void ajie_subs_status(aj_subs_status_t* out) {
    lock();
    *out = s_st;
    unlock();
}

bool ajie_subs_due(void) {
    uint32_t today = ajie_subs_today();
    lock();
    uint32_t last = s_st.last_day;
    unlock();
    return s_auto && s_feed_count > 0 && today && last != today;
}

void ajie_subs_on_session(bool up) {
    if (up) ajie_subs_init();
    if (!up) {
        // 会话要关了：别让后台任务在断网时写半截文件。/ The session is closing: stop the worker first.
        ajie_subs_cancel_wait(4000);
        return;
    }
    struct stat st;
    if (ajie_subs_due() && !ajie_subs_busy() && stat("/sdcard", &st) == 0) {
        ESP_LOGI(TAG, "auto update");
        ajie_subs_start(AJ_JOB_FEEDS | AJ_JOB_LATER);
    }
}

/* ---- 每日一篇 / Daily ---- */

const aj_daily_t* ajie_daily_get(void) {
    // 摘要缓存放 PSRAM，不占内部内存。/ The summary cache lives in PSRAM, not internal RAM.
    static aj_daily_t* dp;
    static const aj_daily_t none;
    if (!dp) dp = heap_caps_calloc(1, sizeof(*dp), MALLOC_CAP_SPIRAM);
    if (!dp) return &none;
    static uint32_t rev = UINT32_MAX;
    static uint32_t mtime;
    struct stat st;
    uint32_t mt = stat(AJ_DAILY_PATH, &st) == 0 ? (uint32_t)st.st_mtime ^ (uint32_t)st.st_size : 0;
    if (rev == s_daily_rev && mt == mtime) return dp;
    rev = s_daily_rev;
    mtime = mt;
    memset(dp, 0, sizeof(*dp));
    if (!mt) return dp;
    FILE* f = fopen(AJ_DAILY_PATH, "rb");
    if (!f) return dp;
    char* buf = malloc(1024);
    size_t n = buf ? fread(buf, 1, 1023, f) : 0;
    fclose(f);
    if (!buf) return dp;
    buf[n] = 0;
    char* l1 = buf;
    char* l2 = strchr(l1, '\n');
    if (l2) {
        *l2++ = 0;
        char* l3 = strchr(l2, '\n');
        if (l3) *l3++ = 0;
        aj_utf8_copy(dp->title, sizeof(dp->title), l1, strlen(l1));
        char* dot = strstr(l2, " · ");
        if (dot) {
            aj_utf8_copy(dp->source, sizeof(dp->source), l2, (size_t)(dot - l2));
            unsigned y = 0, m = 0, dd = 0;
            if (sscanf(dot + 4, "%u-%u-%u", &y, &m, &dd) == 3) dp->day = y * 10000 + m * 100 + dd;
        }
        if (l3) {
            // 摘要：去掉段首全角空格，换行折成空格。/ Excerpt: drop leading ideographic spaces, newlines to spaces.
            size_t o = 0;
            for (char* p = l3; *p && o + 4 < sizeof(dp->excerpt);) {
                if ((unsigned char)p[0] == 0xE3 && (unsigned char)p[1] == 0x80 && (unsigned char)p[2] == 0x80) { p += 3; continue; }
                if (*p == '\n') { if (o && dp->excerpt[o - 1] != ' ') dp->excerpt[o++] = ' '; p++; continue; }
                dp->excerpt[o++] = *p++;
            }
            while (o && ((unsigned char)dp->excerpt[o - 1] & 0xC0) == 0x80) o--;
            if (o && ((unsigned char)dp->excerpt[o - 1] & 0x80)) o--;
            dp->excerpt[o] = 0;
        }
        dp->valid = dp->title[0] != 0;
    }
    free(buf);
    return dp;
}

/* ---- 网页扩展 / Web extension ---- */

static char* print(cJSON* root) {
    char* t = root ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    return t;
}

static void list_dir(cJSON* arr, const char* dir, int cap) {
    DIR* d = opendir(dir);
    if (!d) return;
    struct dirent* e;
    int n = 0;
    while ((e = readdir(d)) && n < cap) {
        size_t l = strlen(e->d_name);
        if (l < 6 || e->d_name[0] == '.' || strcasecmp(e->d_name + l - 5, ".epub")) continue;
        cJSON_AddItemToArray(arr, cJSON_CreateString(e->d_name));
        n++;
    }
    closedir(d);
}

char* ajie_subs_ext_get(const char* name) {
    if (!strcmp(name, "subs")) {
        aj_subs_cfg_t* c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
        if (!c) return NULL;
        ajie_subs_load(c);
        cJSON* root = cfg_to_json(c);
        free(c);
        aj_subs_status_t st;
        ajie_subs_status(&st);
        cJSON* s = cJSON_AddObjectToObject(root, "status");
        cJSON_AddBoolToObject(s, "running", st.running);
        cJSON_AddStringToObject(s, "msg", st.msg);
        cJSON_AddNumberToObject(s, "done", st.done);
        cJSON_AddNumberToObject(s, "total", st.total);
        cJSON_AddNumberToObject(s, "last_day", st.last_day);
        cJSON_AddNumberToObject(s, "articles", st.articles);
        cJSON_AddNumberToObject(s, "failed", st.failed);
        list_dir(cJSON_AddArrayToObject(root, "books"), AJ_SUBS_BOOKS_DIR, 120);
        return print(root);
    }
    if (!strcmp(name, "later")) {
        cJSON* root = later_load();
        if (!root) return NULL;
        list_dir(cJSON_AddArrayToObject(root, "books"), AJ_LATER_DIR, 120);
        return print(root);
    }
    if (!strcmp(name, "wrnotes")) {
        char (*names)[AJ_WRNOTES_NAME] = heap_caps_malloc(AJ_WRNOTES_MAX * AJ_WRNOTES_NAME, MALLOC_CAP_SPIRAM);
        if (!names) return NULL;
        int n = ajie_wrnotes_list(names, AJ_WRNOTES_MAX);
        cJSON* root = cJSON_CreateObject();
        cJSON* arr = cJSON_AddArrayToObject(root, "items");
        for (int i = 0; i < n; i++) cJSON_AddItemToArray(arr, cJSON_CreateString(names[i]));
        free(names);
        aj_subs_status_t st;
        ajie_subs_status(&st);
        cJSON_AddBoolToObject(root, "running", st.running && (st.job & AJ_JOB_NOTES));
        return print(root);
    }
    if (!strncmp(name, "wrnote_", 7)) {
        int idx = atoi(name + 7);
        char (*names)[AJ_WRNOTES_NAME] = heap_caps_malloc(AJ_WRNOTES_MAX * AJ_WRNOTES_NAME, MALLOC_CAP_SPIRAM);
        if (!names) return NULL;
        int n = ajie_wrnotes_list(names, AJ_WRNOTES_MAX);
        char* text = NULL;
        size_t len = 0;
        cJSON* root = NULL;
        if (idx >= 0 && idx < n && ajie_wrnotes_read(names[idx], &text, &len)) {
            root = cJSON_CreateObject();
            cJSON_AddStringToObject(root, "name", names[idx]);
            cJSON_AddStringToObject(root, "md", text);
        }
        free(text);
        free(names);
        return print(root);
    }
    return NULL;
}

esp_err_t ajie_subs_ext_set(const char* name, const char* json, size_t len) {
    (void)len;
    if (!strcmp(name, "subs")) {
        aj_subs_cfg_t* c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
        if (!c) return ESP_ERR_NO_MEM;
        esp_err_t err = cfg_from_json(json, c, true) ? ajie_subs_save(c) : ESP_ERR_INVALID_ARG;
        free(c);
        return err;
    }
    if (!strcmp(name, "subs_run") || !strcmp(name, "wrnotes")) {
        // 网页只在设备联网时打得开，可以直接开工。/ The page is only reachable while online, so start right away.
        cJSON* root = cJSON_Parse(json);
        bool later = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "later"));
        cJSON_Delete(root);
        int jobs = !strcmp(name, "wrnotes") ? AJ_JOB_NOTES : later ? AJ_JOB_LATER : (AJ_JOB_FEEDS | AJ_JOB_LATER);
        if (!ajie_net_online()) return ESP_ERR_INVALID_STATE;  // 设备热点模式没有外网 / No internet on the device hotspot
        esp_err_t err = ajie_subs_start(jobs);
        return err == ESP_ERR_INVALID_STATE ? ESP_OK : err;  // 已在跑也算成功 / Already running counts as accepted
    }
    if (!strcmp(name, "later")) {
        cJSON* in = cJSON_Parse(json);
        if (!cJSON_IsObject(in)) { cJSON_Delete(in); return ESP_ERR_INVALID_ARG; }
        const cJSON* url = cJSON_GetObjectItemCaseSensitive(in, "url");
        const cJSON* text = cJSON_GetObjectItemCaseSensitive(in, "text");
        const cJSON* title = cJSON_GetObjectItemCaseSensitive(in, "title");
        const cJSON* del = cJSON_GetObjectItemCaseSensitive(in, "remove");
        esp_err_t err = ESP_OK;
        if (cJSON_IsNumber(del)) {
            cJSON* root = later_load();
            cJSON* items = cJSON_GetObjectItemCaseSensitive(root, "items");
            if (del->valueint >= 0 && del->valueint < cJSON_GetArraySize(items)) cJSON_DeleteItemFromArray(items, del->valueint);
            err = later_save(root) ? ESP_OK : ESP_FAIL;
            s_later_pending = cJSON_GetArraySize(items);
            cJSON_Delete(root);
        } else if (cJSON_IsString(text) && text->valuestring[0]) {
            // 文字：不用联网，直接成书。/ Text: no network needed; make the book now.
            aj_sbuf_t blocks = { .limit = ARTICLE_TEXT_MAX };
            const char* s = text->valuestring;
            while (*s) {
                const char* nl = strchr(s, '\n');
                size_t n = nl ? (size_t)(nl - s) : strlen(s);
                size_t a = 0;
                while (a < n && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
                size_t b = n;
                while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
                if (b > a) { aj_sb_put(&blocks, "P", 1); aj_sb_put(&blocks, s + a, b - a); aj_sb_put(&blocks, "\n", 1); }
                s += n + (nl ? 1 : 0);
            }
            char t[100] = "";
            if (cJSON_IsString(title) && title->valuestring[0]) aj_utf8_copy(t, sizeof(t), title->valuestring, strlen(title->valuestring));
            else if (blocks.len > 1) {
                // 没写标题就取第一段开头。/ No title: take the start of the first paragraph.
                const char* nl = memchr(blocks.p, '\n', blocks.len);
                aj_utf8_copy(t, 37, blocks.p + 1, nl ? (size_t)(nl - blocks.p - 1) : blocks.len - 1);
            }
            char path[BOOK_STORE_PATH_MAX];
            err = blocks.fail ? ESP_ERR_INVALID_SIZE : !blocks.len ? ESP_ERR_INVALID_ARG : save_single(t, "", &blocks, false, path, sizeof(path));
            aj_sb_free(&blocks);
        } else if (cJSON_IsString(url) && !strncmp(url->valuestring, "http", 4) && strstr(url->valuestring, "://") &&
                   strlen(url->valuestring) < AJ_SUBS_URL_MAX) {
            cJSON* root = later_load();
            cJSON* items = cJSON_GetObjectItemCaseSensitive(root, "items");
            if (cJSON_GetArraySize(items) >= LATER_MAX) err = ESP_ERR_INVALID_SIZE;
            else {
                cJSON* o = cJSON_CreateObject();
                cJSON_AddStringToObject(o, "url", url->valuestring);
                if (cJSON_IsString(title) && title->valuestring[0]) cJSON_AddStringToObject(o, "title", title->valuestring);
                cJSON_AddNumberToObject(o, "t", (double)time(NULL));
                cJSON_AddItemToArray(items, o);
                err = later_save(root) ? ESP_OK : ESP_FAIL;
                s_later_pending = cJSON_GetArraySize(items);
            }
            cJSON_Delete(root);
            // 已联网就顺手抓。/ Already online: fetch right away.
            if (err == ESP_OK && !ajie_subs_busy() && ajie_net_online()) ajie_subs_start(AJ_JOB_LATER);
        } else err = ESP_ERR_INVALID_ARG;
        cJSON_Delete(in);
        return err;
    }
    return ESP_ERR_NOT_FOUND;
}
