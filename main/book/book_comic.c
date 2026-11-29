/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 图片书书源实现，见 book_comic.h。PDF 解析思路参考 PDF 1.7 规范第 7.5 节（xref 表/流、对象流），
 * 只实现取图需要的最小子集。
 * AJie picture-book source; see book_comic.h. The PDF part follows section 7.5 of the PDF 1.7 specification
 * (xref tables/streams, object streams), implementing only the subset needed to reach page images.
 */
#include "book_comic.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "book_image.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "zip_reader.h"

#define PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define NAME_ARENA (256u * 1024u)
#define PDF_OBJ_MAX 65536
#define PDF_DEPTH 24

static const char* TAG = "comic";
static book_comic_kind_t s_kind;
static bool s_open;
static size_t s_pages;
static uint32_t s_size_key;
static const char* s_error = "";
static char s_root[256];
// CBZ：条目序号；目录：文件名在 arena 里的偏移。/ CBZ: entry indices; folder: name offsets into the arena.
static zip_reader_t* s_zip;
static uint32_t* s_index;
static char* s_names;
// PDF：每页图片流的文件偏移与长度（长度 0 表示这页不是 JPEG）。/ PDF: each page image stream's offset and length (0: not JPEG).
static FILE* s_pdf;
typedef struct { uint32_t off, len; } pdf_page_t;
static pdf_page_t* s_ppage;

static void* ps_alloc(size_t n) { return heap_caps_malloc(n, PSRAM); }

/* ---- 共用 / Shared ---- */
static bool image_name(const char* n) {
    if (!n || n[0] == '.' || strstr(n, "__MACOSX")) return false;
    const char* base = strrchr(n, '/');
    base = base ? base + 1 : n;
    if (base[0] == '.') return false;
    const char* ext = strrchr(base, '.');
    return ext && (!strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg") || !strcasecmp(ext, ".png"));
}
int book_comic_natcmp(const char* a, const char* b) {
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0') ++a;
            while (*b == '0') ++b;
            const char *ea = a, *eb = b;
            while (isdigit((unsigned char)*ea)) ++ea;
            while (isdigit((unsigned char)*eb)) ++eb;
            if (ea - a != eb - b) return (int)(ea - a) - (int)(eb - b);
            int c = strncmp(a, b, (size_t)(ea - a));
            if (c) return c;
            a = ea; b = eb;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        ++a; ++b;
    }
    return (unsigned char)*a - (unsigned char)*b;
}
bool book_comic_dir_has_images(const char* path) {
    DIR* d = opendir(path);
    if (!d) return false;
    bool found = false;
    struct dirent* e;
    for (int k = 0; k < 64 && !found && (e = readdir(d)); ++k) found = image_name(e->d_name);
    closedir(d);
    return found;
}
bool book_comic_path(const char* path) {
    if (!path) return false;
    const char* ext = strrchr(path, '.');
    const char* slash = strrchr(path, '/');
    if (ext && (!slash || ext > slash) && (!strcasecmp(ext, ".cbz") || !strcasecmp(ext, ".pdf"))) return true;
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode) && book_comic_dir_has_images(path);
}
void book_comic_close(void) {
    zip_close(s_zip); s_zip = NULL;
    if (s_pdf) fclose(s_pdf);
    s_pdf = NULL;
    free(s_index); s_index = NULL;
    free(s_names); s_names = NULL;
    free(s_ppage); s_ppage = NULL;
    s_pages = 0; s_open = false; s_size_key = 0; s_root[0] = 0;
}
bool book_comic_is_open(void) { return s_open; }
book_comic_kind_t book_comic_kind(void) { return s_kind; }
size_t book_comic_pages(void) { return s_pages; }
uint32_t book_comic_size_key(void) { return s_size_key; }
const char* book_comic_error(void) { return s_error; }

/* ---- 排序（插入排序够用：一本至多几千页）/ Sorting (insertion sort is enough for a few thousand pages) ---- */
static const char* cbz_name(uint32_t i, char* buf, size_t cap) {
    const char* n = zip_entry_name(s_zip, (int)i);
    snprintf(buf, cap, "%s", n ? n : "");
    return buf;
}
static void sort_index(bool zip) {
    char a[256], b[256];
    for (size_t i = 1; i < s_pages; ++i) {
        uint32_t v = s_index[i];
        const char* nv = zip ? cbz_name(v, a, sizeof(a)) : s_names + v;
        size_t j = i;
        while (j > 0) {
            const char* nj = zip ? cbz_name(s_index[j - 1], b, sizeof(b)) : s_names + s_index[j - 1];
            if (book_comic_natcmp(nj, nv) <= 0) break;
            s_index[j] = s_index[j - 1];
            --j;
        }
        s_index[j] = v;
    }
}

/* ---- CBZ ---- */
static esp_err_t open_cbz(const char* path) {
    esp_err_t err = zip_open(path, &s_zip);
    if (err != ESP_OK) { s_error = "CBZ 文件损坏或格式不支持"; return err; }
    size_t n = zip_entry_count(s_zip);
    s_index = ps_alloc(sizeof(uint32_t) * (n < BOOK_COMIC_PAGES_MAX ? n + 1 : BOOK_COMIC_PAGES_MAX));
    if (!s_index) { s_error = "内存不足"; return ESP_ERR_NO_MEM; }
    for (size_t i = 0; i < n && s_pages < BOOK_COMIC_PAGES_MAX; ++i)
        if (image_name(zip_entry_name(s_zip, (int)i)) && zip_entry_size(s_zip, (int)i)) s_index[s_pages++] = (uint32_t)i;
    if (!s_pages) { s_error = "CBZ 里没有 JPG/PNG 图片"; return ESP_ERR_NOT_FOUND; }
    sort_index(true);
    return ESP_OK;
}

/* ---- 图片目录 / Image folder ---- */
static esp_err_t open_dir(const char* path) {
    DIR* d = opendir(path);
    if (!d) { s_error = "无法打开图片目录"; return ESP_ERR_NOT_FOUND; }
    s_names = ps_alloc(NAME_ARENA);
    s_index = ps_alloc(sizeof(uint32_t) * BOOK_COMIC_PAGES_MAX);
    if (!s_names || !s_index) { closedir(d); s_error = "内存不足"; return ESP_ERR_NO_MEM; }
    size_t used = 0;
    struct dirent* e;
    while ((e = readdir(d)) && s_pages < BOOK_COMIC_PAGES_MAX) {
        if (!image_name(e->d_name)) continue;
        size_t n = strlen(e->d_name) + 1;
        if (used + n > NAME_ARENA) break;
        memcpy(s_names + used, e->d_name, n);
        s_index[s_pages++] = (uint32_t)used;
        used += n;
    }
    closedir(d);
    if (!s_pages) { s_error = "目录里没有 JPG/PNG 图片"; return ESP_ERR_NOT_FOUND; }
    sort_index(false);
    s_size_key = (uint32_t)s_pages;
    return ESP_OK;
}

/* ---- PDF ---- */
static uint32_t* s_xoff;      // 类型 1：文件偏移；类型 2：对象流号 / Type 1: file offset; type 2: object stream number
static uint16_t* s_xidx;      // 类型 2：流内序号 / Type 2: index inside the stream
static uint8_t* s_xtype;      // 0 未知，1 普通，2 在对象流，3 空闲 / 0 unknown, 1 plain, 2 in a stream, 3 free
static int s_nobj, s_root_obj;
static bool s_encrypted;
static int s_stm_num = -1;    // 缓存的对象流 / Cached object stream
static uint8_t* s_stm_buf;
static size_t s_stm_len;

static bool is_ws(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0; }
static bool is_delim(char c) { return is_ws(c) || strchr("()<>[]{}/%", c) != NULL; }
static const char* ws(const char* p, const char* e) {
    while (p < e) {
        if (*p == '%') { while (p < e && *p != '\n' && *p != '\r') ++p; }
        else if (is_ws(*p) && *p) ++p;
        else break;
    }
    return p;
}
static long num_at(const char* p, const char* e, const char** after) {
    long v = 0;
    bool neg = false;
    if (p < e && (*p == '-' || *p == '+')) { neg = *p == '-'; ++p; }
    while (p < e && isdigit((unsigned char)*p)) v = v * 10 + (*p++ - '0');
    if (after) *after = p;
    return neg ? -v : v;
}
// "n g R" 引用，返回 n，否则 -1。/ An "n g R" reference returns n, otherwise -1.
static int ref_at(const char* p, const char* e) {
    p = ws(p, e);
    if (p >= e || !isdigit((unsigned char)*p)) return -1;
    const char* q;
    long n = num_at(p, e, &q);
    q = ws(q, e);
    if (q >= e || !isdigit((unsigned char)*q)) return -1;
    num_at(q, e, &q);
    q = ws(q, e);
    return q < e && *q == 'R' && (q + 1 >= e || is_delim(q[1])) ? (int)n : -1;
}
static const char* skip_obj(const char* p, const char* e);
static const char* skip_nested(const char* p, const char* e) {
    int depth = 0;
    while (p < e) {
        if (p + 1 < e && p[0] == '<' && p[1] == '<') { depth++; p += 2; continue; }
        if (p + 1 < e && p[0] == '>' && p[1] == '>') { depth--; p += 2; if (!depth) return p; continue; }
        if (*p == '[') { depth++; ++p; continue; }
        if (*p == ']') { depth--; ++p; if (!depth) return p; continue; }
        if (*p == '(') {
            int sd = 0;
            for (; p < e; ++p) {
                if (*p == '\\') { ++p; continue; }
                if (*p == '(') ++sd;
                else if (*p == ')' && !--sd) { ++p; break; }
            }
            continue;
        }
        if (*p == '<') { while (p < e && *p != '>') ++p; if (p < e) ++p; continue; }
        ++p;
    }
    return e;
}
static const char* skip_obj(const char* p, const char* e) {
    p = ws(p, e);
    if (p >= e) return e;
    if ((*p == '<' && p + 1 < e && p[1] == '<') || *p == '[') return skip_nested(p, e);
    if (*p == '<') { while (p < e && *p != '>') ++p; return p < e ? p + 1 : e; }
    if (*p == '(') {
        int sd = 0;
        for (; p < e; ++p) {
            if (*p == '\\') { ++p; continue; }
            if (*p == '(') ++sd;
            else if (*p == ')' && !--sd) return p + 1;
        }
        return e;
    }
    if (*p == '/') { ++p; while (p < e && !is_delim(*p)) ++p; return p; }
    if (isdigit((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.') {
        if (ref_at(p, e) >= 0) { while (p < e && *p != 'R') ++p; return p + 1; }
        while (p < e && !is_delim(*p)) ++p;
        return p;
    }
    while (p < e && !is_delim(*p)) ++p;
    return p > e ? e : p;
}
// 字典 d（以 << 开头）第一层的 key 的值，没有返回 NULL。/ The value of key at the top level of dict d, or NULL.
static const char* dict_get(const char* d, const char* e, const char* key) {
    d = ws(d, e);
    if (d + 1 >= e || d[0] != '<' || d[1] != '<') return NULL;
    const char* p = d + 2;
    const size_t kl = strlen(key);
    for (int guard = 0; guard < 4096; ++guard) {
        p = ws(p, e);
        if (p + 1 >= e || (p[0] == '>' && p[1] == '>')) return NULL;
        if (*p != '/') { p = skip_obj(p, e); continue; }
        const char* n = p;
        ++p;
        while (p < e && !is_delim(*p)) ++p;
        const bool hit = (size_t)(p - n) == kl && !memcmp(n, key, kl);
        const char* v = ws(p, e);
        if (hit) return v;
        p = skip_obj(v, e);
    }
    return NULL;
}
static bool name_is(const char* v, const char* e, const char* name) {
    size_t n = strlen(name);
    return v && v + n <= e && !memcmp(v, name, n) && (v + n == e || is_delim(v[n]));
}

static size_t read_at(long off, char* buf, size_t cap) {
    if (fseek(s_pdf, off, SEEK_SET)) return 0;
    size_t n = fread(buf, 1, cap - 1, s_pdf);
    buf[n] = 0;
    return n;
}

typedef struct {
    char* buf;        ///< 对象正文（"obj" 之后）所在缓冲，调用方 free / Buffer holding the body, caller frees
    const char* body; ///< 正文起点 / Body start
    const char* end;
    long stream;      ///< 流数据的文件偏移，没有为 -1 / File offset of stream data, -1 when none
} pdf_obj_t;
static void obj_free(pdf_obj_t* o) { free(o->buf); o->buf = NULL; }
static bool load_objstm(int num);
static long obj_int(const char* v, const char* e);

static bool obj_get(int num, pdf_obj_t* o) {
    memset(o, 0, sizeof(*o));
    o->stream = -1;
    if (num <= 0 || num >= s_nobj) return false;
    if (s_xtype[num] == 2) {
        if (!load_objstm((int)s_xoff[num])) return false;
        // 头部是 N 对“对象号 偏移”。/ The header holds N pairs of "object offset".
        const char* p = (const char*)s_stm_buf;
        const char* e = p + s_stm_len;
        // s_stm_buf 末尾记着 First 与 N（见 load_objstm）。/ First and N are stashed by load_objstm.
        long first = (long)s_stm_len, nobj = 0;
        memcpy(&first, s_stm_buf + s_stm_len + 1, sizeof(first));
        memcpy(&nobj, s_stm_buf + s_stm_len + 1 + sizeof(first), sizeof(nobj));
        long off = -1, next = (long)s_stm_len - first;
        const char* q = p;
        for (long k = 0; k < nobj; ++k) {
            q = ws(q, e);
            long on = num_at(q, e, &q);
            q = ws(q, e);
            long oo = num_at(q, e, &q);
            if (off >= 0) { next = oo; break; }
            if (k == s_xidx[num] || on == num) off = oo;
        }
        if (off < 0 || first + off >= (long)s_stm_len) return false;
        if (first + next > (long)s_stm_len) next = (long)s_stm_len - first;
        size_t n = (size_t)(next - off);
        o->buf = ps_alloc(n + 1);
        if (!o->buf) return false;
        memcpy(o->buf, s_stm_buf + first + off, n);
        o->buf[n] = 0;
        o->body = o->buf;
        o->end = o->buf + n;
        return true;
    }
    if (s_xtype[num] != 1) return false;
    for (size_t cap = 8192; cap <= 512u * 1024u; cap *= 8) {
        o->buf = ps_alloc(cap);
        if (!o->buf) return false;
        size_t n = read_at((long)s_xoff[num], o->buf, cap);
        const char* e = o->buf + n;
        const char* p = ws(o->buf, e);
        if (num_at(p, e, &p) != num) { obj_free(o); return false; }
        p = ws(p, e);
        num_at(p, e, &p);
        p = ws(p, e);
        if (p + 3 > e || memcmp(p, "obj", 3)) { obj_free(o); return false; }
        o->body = ws(p + 3, e);
        const char* after = skip_obj(o->body, e);
        if (after < e) {
            const char* s = ws(after, e);
            if (s + 6 <= e && !memcmp(s, "stream", 6)) {
                s += 6;
                if (s < e && *s == '\r') ++s;
                if (s < e && *s == '\n') ++s;
                o->stream = (long)s_xoff[num] + (long)(s - o->buf);
            }
            o->end = after;
            return true;
        }
        obj_free(o);
        if (n + 1 < cap) return false;  // 文件到头了 / End of file reached
    }
    return false;
}
static long obj_int(const char* v, const char* e) {
    int r = ref_at(v, e);
    if (r < 0) return v ? num_at(ws(v, e), e, NULL) : -1;
    pdf_obj_t o;
    if (!obj_get(r, &o)) return -1;
    long n = num_at(o.body, o.end, NULL);
    obj_free(&o);
    return n;
}
// 读一个流的原始字节（FlateDecode 就解压），调用方 free。/ Read a stream's raw bytes (inflating FlateDecode); caller frees.
static uint8_t* stream_bytes(const pdf_obj_t* o, size_t max, size_t* out_len) {
    *out_len = 0;
    if (o->stream < 0) return NULL;
    long len = obj_int(dict_get(o->body, o->end, "/Length"), o->end);
    if (len <= 0 || (size_t)len > max) return NULL;
    uint8_t* raw = ps_alloc((size_t)len + 1);
    if (!raw) return NULL;
    if (fseek(s_pdf, o->stream, SEEK_SET) || fread(raw, 1, (size_t)len, s_pdf) != (size_t)len) { free(raw); return NULL; }
    const char* f = dict_get(o->body, o->end, "/Filter");
    if (!f) { *out_len = (size_t)len; return raw; }
    f = ws(f, o->end);
    if (*f == '[') f = ws(f + 1, o->end);
    if (!name_is(f, o->end, "/FlateDecode")) { free(raw); return NULL; }
    size_t n = 0;
    uint8_t* out = book_image_inflate(raw, (size_t)len, 2u * 1024u * 1024u, &n);
    free(raw);
    *out_len = n;
    return out;
}
static bool load_objstm(int num) {
    if (s_stm_num == num && s_stm_buf) return true;
    free(s_stm_buf); s_stm_buf = NULL; s_stm_num = -1;
    if (num <= 0 || num >= s_nobj || s_xtype[num] != 1) return false;
    pdf_obj_t o;
    if (!obj_get(num, &o)) return false;
    long first = obj_int(dict_get(o.body, o.end, "/First"), o.end);
    long nobj = obj_int(dict_get(o.body, o.end, "/N"), o.end);
    size_t n = 0;
    uint8_t* data = stream_bytes(&o, 4u * 1024u * 1024u, &n);
    obj_free(&o);
    if (!data || first <= 0 || (size_t)first > n || nobj <= 0) { free(data); return false; }
    // 末尾附上 First 和 N，省一个结构体。/ Stash First and N after the data.
    uint8_t* buf = heap_caps_realloc(data, n + 1 + 2 * sizeof(long), PSRAM);
    if (!buf) { free(data); return false; }
    buf[n] = 0;
    memcpy(buf + n + 1, &first, sizeof(first));
    memcpy(buf + n + 1 + sizeof(first), &nobj, sizeof(nobj));
    s_stm_buf = buf; s_stm_len = n; s_stm_num = num;
    return true;
}
static void xref_set(long num, uint8_t type, uint32_t v, uint16_t idx) {
    if (num <= 0 || num >= PDF_OBJ_MAX || s_xtype[num]) return;  // 新的优先 / Newer wins
    s_xtype[num] = type; s_xoff[num] = v; s_xidx[num] = idx;
    if (num + 1 > s_nobj) s_nobj = (int)num + 1;
}
static void trailer_common(const char* d, const char* e) {
    if (!s_root_obj) { int r = ref_at(dict_get(d, e, "/Root"), e); if (r > 0) s_root_obj = r; }
    if (dict_get(d, e, "/Encrypt")) s_encrypted = true;
}
static bool parse_xref(long off, int depth);
static bool xref_stream(long off, int depth) {
    char head[64];
    read_at(off, head, sizeof(head));
    const char* p = ws(head, head + sizeof(head));
    long num = num_at(p, head + sizeof(head), NULL);
    if (num <= 0 || num >= PDF_OBJ_MAX) return false;
    // 先把自己登记成类型 1，才能用 obj_get 读。/ Register itself as type 1 so obj_get can read it.
    uint8_t saved = s_xtype[num];
    uint32_t saved_off = s_xoff[num];
    s_xtype[num] = 1; s_xoff[num] = (uint32_t)off;
    if (num + 1 > s_nobj) s_nobj = (int)num + 1;
    pdf_obj_t o;
    bool ok = obj_get((int)num, &o);
    s_xtype[num] = saved; s_xoff[num] = saved_off;
    if (!ok) return false;
    trailer_common(o.body, o.end);
    int w[3] = {0, 0, 0};
    const char* wv = dict_get(o.body, o.end, "/W");
    if (!wv || *wv != '[') { obj_free(&o); return false; }
    const char* q = wv + 1;
    for (int k = 0; k < 3; ++k) { q = ws(q, o.end); w[k] = (int)num_at(q, o.end, &q); }
    long size = obj_int(dict_get(o.body, o.end, "/Size"), o.end);
    long idx[64];
    int ni = 0;
    const char* iv = dict_get(o.body, o.end, "/Index");
    if (iv && *iv == '[') {
        q = iv + 1;
        while (ni < 64) { q = ws(q, o.end); if (q >= o.end || *q == ']') break; idx[ni++] = num_at(q, o.end, &q); }
    } else { idx[0] = 0; idx[1] = size; ni = 2; }
    int pred = 0, cols = w[0] + w[1] + w[2];
    const char* dp = dict_get(o.body, o.end, "/DecodeParms");
    if (dp) {
        pred = (int)obj_int(dict_get(dp, o.end, "/Predictor"), o.end);
        long c = obj_int(dict_get(dp, o.end, "/Columns"), o.end);
        if (c > 0) cols = (int)c;
    }
    long prev = dict_get(o.body, o.end, "/Prev") ? obj_int(dict_get(o.body, o.end, "/Prev"), o.end) : -1;
    size_t n = 0;
    uint8_t* data = stream_bytes(&o, 8u * 1024u * 1024u, &n);
    obj_free(&o);
    if (!data || cols != w[0] + w[1] + w[2] || cols <= 0 || cols > 32) { free(data); return false; }
    // PNG 预测（常见 Up=2）：每行前面一个滤波字节。/ PNG predictor (usually Up=2): one filter byte per row.
    size_t row = (size_t)cols + (pred >= 10 ? 1 : 0), rows = n / row;
    uint8_t prior[33] = {0}, cur[33];
    size_t r = 0;
    for (int s = 0; s + 1 < ni; s += 2) {
        for (long k = 0; k < idx[s + 1] && r < rows; ++k, ++r) {
            const uint8_t* src = data + r * row;
            if (pred >= 10) {
                const uint8_t f = src[0];
                for (int c = 0; c < cols; ++c) {
                    uint8_t left = c ? cur[c - 1] : 0;
                    cur[c] = (uint8_t)(src[1 + c] + (f == 1 ? left : f == 2 ? prior[c] : f == 3 ? (left + prior[c]) / 2 : 0));
                }
            } else memcpy(cur, src, (size_t)cols);
            memcpy(prior, cur, (size_t)cols);
            uint32_t f[3] = {w[0] ? 0u : 1u, 0, 0};
            int at = 0;
            for (int t = 0; t < 3; ++t) for (int b = 0; b < w[t]; ++b) f[t] = f[t] << 8 | cur[at++];
            if (w[0] == 0) f[0] = 1;
            long on = idx[s] + k;
            if (f[0] == 1) xref_set(on, 1, f[1], 0);
            else if (f[0] == 2) xref_set(on, 2, f[1], (uint16_t)f[2]);
            else xref_set(on, 3, 0, 0);
        }
    }
    free(data);
    if (prev > 0 && depth < 16) parse_xref(prev, depth + 1);
    return true;
}
static bool xref_table(long off, int depth) {
    char* buf = ps_alloc(64 * 1024 + 1);
    if (!buf) return false;
    long pos = off + 4;
    long trailer = -1;
    for (int guard = 0; guard < 100000; ++guard) {
        size_t n = read_at(pos, buf, 256);
        const char* e = buf + n;
        const char* p = ws(buf, e);
        if (p + 7 <= e && !memcmp(p, "trailer", 7)) { trailer = pos + (long)(p - buf) + 7; break; }
        if (p >= e || !isdigit((unsigned char)*p)) break;
        long start = num_at(p, e, &p);
        p = ws(p, e);
        long count = num_at(p, e, &p);
        while (p < e && (*p == ' ' || *p == '\r' || *p == '\n')) ++p;
        pos += (long)(p - buf);
        // 每条 20 字节："oooooooooo ggggg n\r\n"。/ Each entry is 20 bytes.
        for (long k = 0; k < count;) {
            long chunk = count - k > 3000 ? 3000 : count - k;
            size_t got = read_at(pos, buf, (size_t)chunk * 20 + 1);
            if (got < (size_t)chunk * 20) { free(buf); return false; }
            for (long j = 0; j < chunk; ++j) {
                const char* en = buf + j * 20;
                long o = num_at(en, en + 10, NULL);
                xref_set(start + k + j, en[17] == 'n' ? 1 : 3, (uint32_t)o, 0);
            }
            pos += chunk * 20;
            k += chunk;
        }
    }
    bool ok = false;
    if (trailer > 0) {
        size_t n = read_at(trailer, buf, 4096);
        const char* e = buf + n;
        trailer_common(buf, e);
        const char* xs = dict_get(buf, e, "/XRefStm");
        long xstm = xs ? num_at(xs, e, NULL) : -1;
        const char* pv = dict_get(buf, e, "/Prev");
        long prev = pv ? num_at(pv, e, NULL) : -1;
        ok = true;
        free(buf); buf = NULL;
        if (xstm > 0 && depth < 16) parse_xref(xstm, depth + 1);
        if (prev > 0 && depth < 16) parse_xref(prev, depth + 1);
    }
    free(buf);
    return ok;
}
static bool parse_xref(long off, int depth) {
    char head[16];
    if (read_at(off, head, sizeof(head)) < 4) return false;
    const char* p = ws(head, head + sizeof(head) - 1);
    if (!memcmp(p, "xref", 4)) return xref_table(off + (long)(p - head), depth);
    return xref_stream(off, depth);
}

typedef struct { uint32_t off, len; uint64_t area; bool image, jpeg; } img_pick_t;
// 在资源字典里挑最大的图片 XObject。/ Pick the largest image XObject in a resources dict.
static void pick_image(const char* res, const char* e, img_pick_t* best) {
    pdf_obj_t ro = {0}, xo = {0};
    int r = ref_at(res, e);
    if (r > 0) { if (!obj_get(r, &ro)) return; res = ro.body; e = ro.end; }
    const char* xv = dict_get(res, e, "/XObject");
    if (xv) {
        int xr = ref_at(xv, e);
        const char* xe = e;
        if (xr > 0 && obj_get(xr, &xo)) { xv = xo.body; xe = xo.end; }
        const char* p = ws(xv, xe);
        if (p + 1 < xe && p[0] == '<' && p[1] == '<') {
            p += 2;
            for (int guard = 0; guard < 256; ++guard) {
                p = ws(p, xe);
                if (p + 1 >= xe || (p[0] == '>' && p[1] == '>')) break;
                if (*p != '/') { p = skip_obj(p, xe); continue; }
                while (p < xe && !is_delim(*++p)) {}
                int ir = ref_at(p, xe);
                p = skip_obj(p, xe);
                pdf_obj_t io;
                if (ir <= 0 || !obj_get(ir, &io)) continue;
                if (name_is(dict_get(io.body, io.end, "/Subtype"), io.end, "/Image") && io.stream >= 0) {
                    long w = obj_int(dict_get(io.body, io.end, "/Width"), io.end);
                    long h = obj_int(dict_get(io.body, io.end, "/Height"), io.end);
                    long len = obj_int(dict_get(io.body, io.end, "/Length"), io.end);
                    const char* f = dict_get(io.body, io.end, "/Filter");
                    bool jpeg = false;
                    if (f) {
                        f = ws(f, io.end);
                        if (*f == '[') {
                            const char* g = ws(f + 1, io.end);
                            jpeg = name_is(g, io.end, "/DCTDecode") && *ws(skip_obj(g, io.end), io.end) == ']';
                        } else jpeg = name_is(f, io.end, "/DCTDecode");
                    }
                    uint64_t area = w > 0 && h > 0 ? (uint64_t)w * (uint64_t)h : 1;
                    best->image = true;
                    if (jpeg && len > 0 && area > best->area) {
                        best->area = area; best->off = (uint32_t)io.stream; best->len = (uint32_t)len; best->jpeg = true;
                    }
                }
                obj_free(&io);
            }
        }
    }
    obj_free(&xo);
    obj_free(&ro);
}
static size_t s_nonjpeg;
static void add_page(const img_pick_t* pick) {
    if (s_pages >= BOOK_COMIC_PAGES_MAX) return;
    s_ppage[s_pages].off = pick->jpeg ? pick->off : 0;
    s_ppage[s_pages].len = pick->jpeg ? pick->len : 0;
    if (!pick->jpeg && pick->image) ++s_nonjpeg;
    ++s_pages;
}
static void walk_pages(int num, int res_holder, int depth) {
    if (depth > PDF_DEPTH || s_pages >= BOOK_COMIC_PAGES_MAX) return;
    pdf_obj_t o;
    if (!obj_get(num, &o)) return;
    const char* kids = dict_get(o.body, o.end, "/Kids");
    const bool has_res = dict_get(o.body, o.end, "/Resources") != NULL;
    if (kids) {
        int holder = has_res ? num : res_holder;
        pdf_obj_t ko = {0};
        const char* ke = o.end;
        int kr = ref_at(kids, ke);
        if (kr > 0 && obj_get(kr, &ko)) { kids = ko.body; ke = ko.end; }
        const char* p = ws(kids, ke);
        if (p < ke && *p == '[') {
            ++p;
            for (;;) {
                p = ws(p, ke);
                if (p >= ke || *p == ']') break;
                int r = ref_at(p, ke);
                p = skip_obj(p, ke);
                if (r > 0 && r != num) walk_pages(r, holder, depth + 1);
            }
        }
        obj_free(&ko);
    } else {
        img_pick_t pick = {0};
        if (has_res) pick_image(dict_get(o.body, o.end, "/Resources"), o.end, &pick);
        else if (res_holder > 0) {
            pdf_obj_t h;
            if (obj_get(res_holder, &h)) {
                const char* rv = dict_get(h.body, h.end, "/Resources");
                if (rv) pick_image(rv, h.end, &pick);
                obj_free(&h);
            }
        }
        add_page(&pick);
    }
    obj_free(&o);
}
static esp_err_t open_pdf(const char* path) {
    s_pdf = fopen(path, "rb");
    if (!s_pdf) { s_error = "无法打开 PDF"; return ESP_ERR_NOT_FOUND; }
    s_xoff = ps_alloc(sizeof(*s_xoff) * PDF_OBJ_MAX);
    s_xidx = ps_alloc(sizeof(*s_xidx) * PDF_OBJ_MAX);
    s_xtype = heap_caps_calloc(PDF_OBJ_MAX, 1, PSRAM);
    s_ppage = ps_alloc(sizeof(*s_ppage) * BOOK_COMIC_PAGES_MAX);
    s_nobj = 0; s_root_obj = 0; s_encrypted = false; s_nonjpeg = 0;
    esp_err_t err = ESP_OK;
    if (!s_xoff || !s_xidx || !s_xtype || !s_ppage) { s_error = "内存不足"; err = ESP_ERR_NO_MEM; goto done; }
    fseek(s_pdf, 0, SEEK_END);
    long size = ftell(s_pdf);
    char tail[1100];
    long from = size > 1024 ? size - 1024 : 0;
    size_t n = read_at(from, tail, sizeof(tail));
    const char* sx = NULL;
    for (const char* p = tail; p + 9 <= tail + n; ++p) if (!memcmp(p, "startxref", 9)) sx = p;
    if (size < 64 || !sx || !parse_xref(num_at(ws(sx + 9, tail + n), tail + n, NULL), 0)) {
        s_error = "PDF 结构损坏或不支持"; err = ESP_ERR_INVALID_RESPONSE; goto done;
    }
    if (s_encrypted) { s_error = "PDF 已加密，暂不支持"; err = ESP_ERR_NOT_SUPPORTED; goto done; }
    pdf_obj_t root;
    if (s_root_obj && obj_get(s_root_obj, &root)) {
        int pages = ref_at(dict_get(root.body, root.end, "/Pages"), root.end);
        obj_free(&root);
        if (pages > 0) walk_pages(pages, 0, 0);
    }
    size_t jpeg = 0;
    for (size_t i = 0; i < s_pages; ++i) if (s_ppage[i].len) ++jpeg;
    ESP_LOGI(TAG, "pdf objects=%d pages=%u jpeg=%u nonjpeg=%u", s_nobj, (unsigned)s_pages, (unsigned)jpeg, (unsigned)s_nonjpeg);
    if (!jpeg) {
        s_error = s_nonjpeg ? "PDF 里的图片不是 JPEG 编码，暂不支持" : "这是文字型 PDF，暂不支持（只支持扫描版/漫画图片 PDF）";
        err = ESP_ERR_NOT_SUPPORTED;
    }
    s_size_key = (uint32_t)size;
done:
    free(s_xoff); free(s_xidx); free(s_xtype);
    s_xoff = NULL; s_xidx = NULL; s_xtype = NULL;
    free(s_stm_buf); s_stm_buf = NULL; s_stm_num = -1;
    return err;
}

esp_err_t book_comic_open(const char* path) {
    book_comic_close();
    s_error = "";
    if (!path || !*path) return ESP_ERR_INVALID_ARG;
    snprintf(s_root, sizeof(s_root), "%s", path);
    const char* ext = strrchr(path, '.');
    const char* slash = strrchr(path, '/');
    if (ext && slash && ext < slash) ext = NULL;
    esp_err_t err;
    struct stat st;
    if (stat(path, &st) != 0) { s_error = "找不到文件"; return ESP_ERR_NOT_FOUND; }
    if (S_ISDIR(st.st_mode)) { s_kind = BOOK_COMIC_DIR; err = open_dir(path); }
    else if (ext && !strcasecmp(ext, ".cbz")) { s_kind = BOOK_COMIC_CBZ; err = open_cbz(path); s_size_key = (uint32_t)st.st_size; }
    else if (ext && !strcasecmp(ext, ".pdf")) { s_kind = BOOK_COMIC_PDF; err = open_pdf(path); }
    else { s_error = "不是图片书"; return ESP_ERR_NOT_SUPPORTED; }
    if (err != ESP_OK) { const char* e = s_error; book_comic_close(); s_error = e; return err; }
    snprintf(s_root, sizeof(s_root), "%s", path);
    s_open = true;
    ESP_LOGI(TAG, "open kind=%d pages=%u %s", (int)s_kind, (unsigned)s_pages, path);
    return ESP_OK;
}

esp_err_t book_comic_page_bytes(size_t i, uint8_t** data, size_t* len) {
    *data = NULL; *len = 0;
    if (!s_open || i >= s_pages) return ESP_ERR_INVALID_ARG;
    if (s_kind == BOOK_COMIC_CBZ) {
        size_t n = zip_entry_size(s_zip, (int)s_index[i]);
        if (!n || n > BOOK_COMIC_PAGE_BYTES_MAX) return ESP_ERR_INVALID_SIZE;
        uint8_t* b = ps_alloc(n);
        if (!b) return ESP_ERR_NO_MEM;
        esp_err_t err = zip_extract(s_zip, (int)s_index[i], b, n);
        if (err != ESP_OK) { free(b); return err; }
        *data = b; *len = n;
        return ESP_OK;
    }
    FILE* f = NULL;
    long off = 0;
    size_t n = 0;
    if (s_kind == BOOK_COMIC_DIR) {
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", s_root, s_names + s_index[i]);
        f = fopen(p, "rb");
        if (!f) return ESP_ERR_NOT_FOUND;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        n = sz > 0 ? (size_t)sz : 0;
    } else {
        if (!s_ppage[i].len) return ESP_ERR_NOT_SUPPORTED;
        f = s_pdf; off = (long)s_ppage[i].off; n = s_ppage[i].len;
    }
    esp_err_t err = ESP_OK;
    uint8_t* b = NULL;
    if (!n || n > BOOK_COMIC_PAGE_BYTES_MAX) err = ESP_ERR_INVALID_SIZE;
    else if (!(b = ps_alloc(n))) err = ESP_ERR_NO_MEM;
    else if (fseek(f, off, SEEK_SET) || fread(b, 1, n, f) != n) err = ESP_FAIL;
    if (f != s_pdf) fclose(f);
    if (err != ESP_OK) { free(b); return err; }
    *data = b; *len = n;
    return ESP_OK;
}
