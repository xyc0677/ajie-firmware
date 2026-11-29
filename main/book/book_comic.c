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

#include "book_enc.h"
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
    if (!p) return -1;  // 字典里没有这个键 / the key is absent from the dictionary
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
        if (next <= off) return false;  // 偏移表乱了 / a corrupt offset table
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
    const size_t hn = read_at(off, head, sizeof(head));
    if (hn < 4) return false;
    const char* p = ws(head, head + hn);
    if ((size_t)(head + hn - p) >= 4 && !memcmp(p, "xref", 4)) return xref_table(off + (long)(p - head), depth);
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
static bool s_keep_xref;   // 文字模式：open_pdf 结束后保留 xref 与页对象号 / text mode: keep the xref and page objects after open_pdf
static bool s_text_ok;     // 这份 PDF 是文字型（没有 JPEG 页）/ this PDF is a text PDF (no JPEG page)
static int* s_pobj;        // 每页的页对象号 / per-page page object number
static int* s_pres;        // 每页资源字典所在对象（可能是祖先页树节点）/ per-page object holding the resources (maybe an ancestor)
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
        const size_t before = s_pages;
        add_page(&pick);
        if (s_pobj && s_pages > before) {
            s_pobj[before] = num;
            s_pres[before] = has_res ? num : res_holder;
        }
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
    s_nobj = 0; s_root_obj = 0; s_encrypted = false; s_nonjpeg = 0; s_text_ok = false;
    if (s_keep_xref) { s_pobj = ps_alloc(sizeof(int) * BOOK_COMIC_PAGES_MAX); s_pres = ps_alloc(sizeof(int) * BOOK_COMIC_PAGES_MAX); }
    esp_err_t err = ESP_OK;
    if (!s_xoff || !s_xidx || !s_xtype || !s_ppage || (s_keep_xref && (!s_pobj || !s_pres))) { s_error = "内存不足"; err = ESP_ERR_NO_MEM; goto done; }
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
    s_text_ok = !jpeg && !s_nonjpeg && s_pages > 0;
done:
    if (s_keep_xref && s_text_ok) return err;  // 文字型 PDF：留着 xref 给抽取用 / text PDF: keep the xref for extraction
    free(s_xoff); free(s_xidx); free(s_xtype);
    s_xoff = NULL; s_xidx = NULL; s_xtype = NULL;
    free(s_stm_buf); s_stm_buf = NULL; s_stm_num = -1;
    free(s_pobj); free(s_pres); s_pobj = NULL; s_pres = NULL;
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

/* ---- 文字型 PDF：抽取可复制文字 / Text PDF: extract the copyable text ----
 * 思路：页树给出每页的内容流；内容流里按 Tf、Td、Tm、T 星号、Tj、TJ 等文字操作符取字符串，字体编码用 ToUnicode（CMap 的 bfchar/bfrange）、
 * WinAnsi 或 MacRoman 转 Unicode；按纵坐标变化分行，再把行合并成段。位置、栏、表格、图片都丢弃。没有 ToUnicode 的 Type0/CID 字体取不出字。
 * Idea: the page tree gives each page's content streams; the text operators yield strings, which a font's ToUnicode CMap (bfchar/bfrange), WinAnsi or
 * MacRoman turns into Unicode; lines split on vertical movement and merge into paragraphs. Layout, columns, tables and images are dropped.
 * Type0/CID fonts without a ToUnicode map yield no text. The PDF structure follows section 7 and 9 of the PDF 1.7 specification. */
#ifndef BOOK_PDF_TEXT
#define BOOK_PDF_TEXT 1
#endif
#if BOOK_PDF_TEXT
static const uint16_t k_mac[128] = {
    0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9, 0x00E8,
    0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC,
    0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8,
    0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8,
    0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, 0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4,
    0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7,
};
static const uint16_t k_cp1252[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

#define PDFT_PAGE_TEXT_MAX (1024u * 1024u)
#define PF_CACHE 24
#define PF_RANGES_MAX 20000
typedef struct { uint32_t lo, hi, dst; } cmap_rng_t;
typedef struct {
    int obj;
    uint8_t kind;      ///< 0 WinAnsi/Latin-1，1 MacRoman，2 没有 ToUnicode 的 CID 字体（取不出字）/ 0 WinAnsi, 1 MacRoman, 2 CID without ToUnicode
    uint8_t clen;      ///< 字符码字节数：1 或 2 / bytes per character code: 1 or 2
    cmap_rng_t* rng;
    size_t nrng;
} pfont_t;
static pfont_t s_pf[PF_CACHE];
static unsigned s_npf;
static bool s_tmode;
static char s_tpath[256];
static size_t s_undecoded;  // 取不出字的字符码个数（统计用）/ count of character codes that could not be decoded

typedef struct { char* p; size_t len, cap; bool failed; } tbuf_t;
static void tb_add(tbuf_t* b, const char* s, size_t n) {
    if (b->failed || !n) return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap < b->len + n + 1) cap *= 2;
        if (cap > PDFT_PAGE_TEXT_MAX * 2) { b->failed = true; return; }
        char* np = heap_caps_realloc(b->p, cap, PSRAM);
        if (!np) { b->failed = true; return; }
        b->p = np;
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}
static void tb_cp(tbuf_t* b, uint32_t cp) {
    if (cp == 0 || cp == 0xFEFF || (cp < 0x20 && cp != '\t')) return;
    if (cp == 0xA0 || cp == '\t') cp = ' ';
    if (cp >= 0xFB00 && cp <= 0xFB06) {  // 连字拆开 / expand ligatures
        static const char* const lig[] = {"ff", "fi", "fl", "ffi", "ffl", "st", "st"};
        tb_add(b, lig[cp - 0xFB00], strlen(lig[cp - 0xFB00]));
        return;
    }
    char u[4];
    size_t n = book_enc_put_utf8(cp, u);
    tb_add(b, u, n);
}

static void pf_free_all(void) {
    for (unsigned i = 0; i < s_npf; i++) free(s_pf[i].rng);
    memset(s_pf, 0, sizeof(s_pf));
    s_npf = 0;
}

static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
// "<....>" 十六进制串，返回数值（至多 8 位）与位数。 / A "<....>" hex string: its value (at most 8 digits) and the digit count.
static const char* cmap_hex(const char* p, const char* e, uint32_t* v, int* digits) {
    p = ws(p, e);
    if (p >= e || *p != '<') return NULL;
    ++p;
    uint32_t x = 0;
    int dg = 0;
    while (p < e && *p != '>') {
        int h = hex_digit(*p);
        if (h >= 0) { if (dg < 8) x = x << 4 | (uint32_t)h; dg++; }
        ++p;
    }
    if (p >= e) return NULL;
    *v = x;
    *digits = dg;
    return p + 1;
}
// UTF-16BE 的十六进制目标（一个或两个码元）取第一个码点。 / A UTF-16BE hex destination (one or two units): the first code point.
static uint32_t cmap_dst(uint32_t v, int digits) {
    if (digits > 4) {
        uint32_t hi = v >> 16, lo = v & 0xFFFF;
        if (hi >= 0xD800 && hi < 0xDC00 && lo >= 0xDC00 && lo < 0xE000) return 0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00);
        return hi;
    }
    return v;
}
static int rng_cmp(const void* a, const void* b) {
    const cmap_rng_t *x = a, *y = b;
    return x->lo < y->lo ? -1 : x->lo > y->lo ? 1 : 0;
}

// 解析 ToUnicode CMap：bfchar、bfrange（含数组形式）和 codespacerange（决定字符码是 1 还是 2 字节）。
// Parse a ToUnicode CMap: bfchar, bfrange (array form too) and codespacerange (it decides whether codes are 1 or 2 bytes).
static void cmap_parse(pfont_t* f, const char* d, size_t n) {
    const char* e = d + n;
    f->rng = ps_alloc(sizeof(cmap_rng_t) * PF_RANGES_MAX);
    if (!f->rng) return;
    const char* p = d;
    while (p < e) {
        const char* q = NULL;
        if ((q = memchr(p, 'b', (size_t)(e - p))) == NULL) break;
        p = q;
        if (e - p > 11 && !memcmp(p, "beginbfchar", 11)) {
            p += 11;
            for (;;) {
                uint32_t a, b;
                int da, db;
                const char* r = cmap_hex(p, e, &a, &da);
                if (!r) break;
                r = cmap_hex(r, e, &b, &db);
                if (!r) break;
                if (f->nrng < PF_RANGES_MAX) { f->rng[f->nrng++] = (cmap_rng_t){a, a, cmap_dst(b, db)}; }
                p = r;
            }
        } else if (e - p > 12 && !memcmp(p, "beginbfrange", 12)) {
            p += 12;
            for (;;) {
                uint32_t lo, hi, dst;
                int dl, dh, dd;
                const char* r = cmap_hex(p, e, &lo, &dl);
                if (!r) break;
                r = cmap_hex(r, e, &hi, &dh);
                if (!r) break;
                r = ws(r, e);
                if (r < e && *r == '[') {
                    ++r;
                    for (uint32_t c = lo; c <= hi && c - lo < 65536; c++) {
                        const char* r2 = cmap_hex(r, e, &dst, &dd);
                        if (!r2) break;
                        if (f->nrng < PF_RANGES_MAX) f->rng[f->nrng++] = (cmap_rng_t){c, c, cmap_dst(dst, dd)};
                        r = r2;
                    }
                    while (r < e && *r != ']') ++r;
                    p = r < e ? r + 1 : e;
                } else {
                    r = cmap_hex(r, e, &dst, &dd);
                    if (!r) break;
                    if (f->nrng < PF_RANGES_MAX && hi >= lo) f->rng[f->nrng++] = (cmap_rng_t){lo, hi, cmap_dst(dst, dd)};
                    p = r;
                }
            }
        } else if (e - p > 19 && !memcmp(p, "begincodespacerange", 19)) {
            p += 19;
            uint32_t a, b;
            int da, db;
            const char* r = cmap_hex(p, e, &a, &da);
            if (r && cmap_hex(r, e, &b, &db)) f->clen = da <= 2 ? 1 : 2;
        } else p++;
    }
    qsort(f->rng, f->nrng, sizeof(cmap_rng_t), rng_cmp);
}

static uint32_t cmap_lookup(const pfont_t* f, uint32_t code) {
    size_t lo = 0, hi = f->nrng;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (f->rng[mid].hi < code) lo = mid + 1; else hi = mid;
    }
    // 范围可能重叠（后来的覆盖）：向后找第一个包含 code 的 / ranges may overlap: take the first that contains the code
    for (; lo < f->nrng && f->rng[lo].lo <= code; lo++) if (code >= f->rng[lo].lo && code <= f->rng[lo].hi) return f->rng[lo].dst + (code - f->rng[lo].lo);
    return 0;
}

// 取字体对象的编码信息（缓存）。 / Fetch a font object's encoding information (cached).
static pfont_t* pdf_font(int obj) {
    for (unsigned i = 0; i < s_npf; i++) if (s_pf[i].obj == obj) return &s_pf[i];
    if (s_npf >= PF_CACHE) pf_free_all();
    pfont_t* f = &s_pf[s_npf];
    memset(f, 0, sizeof(*f));
    f->obj = obj;
    f->clen = 1;
    pdf_obj_t o;
    if (!obj_get(obj, &o)) { s_npf++; return f; }
    const bool type0 = name_is(dict_get(o.body, o.end, "/Subtype"), o.end, "/Type0");
    const char* enc = dict_get(o.body, o.end, "/Encoding");
    if (enc && name_is(enc, o.end, "/MacRomanEncoding")) f->kind = 1;
    if (type0) { f->clen = 2; f->kind = 2; }
    const char* tuv = dict_get(o.body, o.end, "/ToUnicode");
    int tu = tuv ? ref_at(tuv, o.end) : -1;
    obj_free(&o);
    if (tu > 0) {
        pdf_obj_t to;
        if (obj_get(tu, &to)) {
            size_t n = 0;
            uint8_t* d = stream_bytes(&to, 4u * 1024u * 1024u, &n);
            obj_free(&to);
            if (d) {
                if (type0) f->clen = 2;
                cmap_parse(f, (const char*)d, n);
                free(d);
                if (f->nrng) f->kind = 3;  // 以 ToUnicode 为准 / ToUnicode rules
            }
        }
    }
    s_npf++;
    return f;
}

// 字符串里的一个字符码 → Unicode。 / One character code of a string → Unicode.
static void show_code(tbuf_t* out, const pfont_t* f, uint32_t code) {
    uint32_t cp = 0;
    if (f && f->kind == 3) {
        cp = cmap_lookup(f, code);
        if (!cp && code < 0x100 && f->clen == 1) cp = code >= 0x20 ? code : 0;
    } else if (f && f->kind == 2) { s_undecoded++; return; }
    else if (f && f->kind == 1) cp = code >= 0x80 ? k_mac[code - 0x80] : code;
    else cp = code >= 0x80 && code < 0xA0 ? k_cp1252[code - 0x80] : code;
    if (!cp) { s_undecoded++; return; }
    tb_cp(out, cp);
}

// 字面串 (...) 或十六进制串 <...> 的原始字节。 / The raw bytes of a literal (...) or hex <...> string.
static size_t pdf_str_bytes(const uint8_t* s, size_t n, bool hex, uint8_t* out, size_t cap) {
    size_t o = 0;
    if (hex) {
        int hi = -1;
        for (size_t i = 0; i < n && o < cap; i++) {
            int h = hex_digit((char)s[i]);
            if (h < 0) continue;
            if (hi < 0) hi = h; else { out[o++] = (uint8_t)(hi << 4 | h); hi = -1; }
        }
        if (hi >= 0 && o < cap) out[o++] = (uint8_t)(hi << 4);
        return o;
    }
    for (size_t i = 0; i < n && o < cap; i++) {
        uint8_t c = s[i];
        if (c != '\\') { out[o++] = c; continue; }
        if (++i >= n) break;
        c = s[i];
        switch (c) {
        case 'n': out[o++] = '\n'; break;
        case 'r': out[o++] = '\r'; break;
        case 't': out[o++] = '\t'; break;
        case 'b': out[o++] = '\b'; break;
        case 'f': out[o++] = '\f'; break;
        case '\r': if (i + 1 < n && s[i + 1] == '\n') ++i; break;
        case '\n': break;
        default:
            if (c >= '0' && c <= '7') {
                unsigned v = (unsigned)(c - '0');
                for (int k = 0; k < 2 && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '7'; k++) v = v * 8 + (unsigned)(s[++i] - '0');
                out[o++] = (uint8_t)v;
            } else out[o++] = c;
        }
    }
    return o;
}

typedef struct { char k; double d; const uint8_t* p; size_t n; } ptok_t;
#define PT_STACK 600
typedef struct {
    tbuf_t out;
    pfont_t* font;
    double fsize, scale, x, y, lead, last_y, last_gap, prev_x, prev_est;
    bool have_y, new_run;
    size_t run_chars;
    // 页面资源里的字体字典（可能在祖先节点里）。 / The font dictionary of the page resources (maybe on an ancestor node).
    pdf_obj_t res_obj, fonts_obj;
    const char* fonts_body;
    const char* fonts_end;
} pctx_t;

static bool is_cjk_cp(uint32_t cp) { return (cp >= 0x2E80 && cp <= 0xA4CF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF00 && cp <= 0xFFEF); }

static double eff_size(const pctx_t* c) { double s = c->fsize * (c->scale > 0 ? c->scale : 1.0); return s > 0 ? s : 10.0; }

// 开始新一段文字前：按纵坐标变化决定换行/换段，同一行里隔得远就补空格。
// Before a run of text: vertical movement decides a line or paragraph break; a big horizontal gap on one line adds a space.
static void before_show(pctx_t* c) {
    if (!c->new_run) return;
    c->new_run = false;
    const double eff = eff_size(c);
    if (!c->have_y) { c->have_y = true; c->last_y = c->y; c->prev_x = c->x; c->run_chars = 0; return; }
    double dy = c->y - c->last_y;
    if (dy < 0) dy = -dy;
    if (dy > 0.4 * eff) {
        bool para = c->last_gap > 0 && dy > 1.7 * c->last_gap && dy > 1.3 * eff;
        tb_add(&c->out, para ? "\x02" : "\x01", 1);
        c->last_gap = dy;
    } else if (c->out.len && c->out.p[c->out.len - 1] != ' ' && c->out.p[c->out.len - 1] != '\x01' && c->out.p[c->out.len - 1] != '\x02') {
        double gap = c->x - c->prev_x;
        if (gap > c->prev_est * 1.3 + 0.15 * eff) tb_add(&c->out, " ", 1);
    }
    c->last_y = c->y;
    c->prev_x = c->x;
    c->run_chars = 0;
}

static void show_string(pctx_t* c, const ptok_t* t) {
    uint8_t buf[2048];
    size_t n = pdf_str_bytes(t->p, t->n, t->k == 'h', buf, sizeof(buf));
    before_show(c);
    const size_t clen = c->font ? c->font->clen : 1;
    const size_t before = c->out.len;
    for (size_t i = 0; i + clen <= n; i += clen) {
        uint32_t code = clen == 2 ? (uint32_t)buf[i] << 8 | buf[i + 1] : buf[i];
        show_code(&c->out, c->font, code);
    }
    // 估计这一段的宽度（拉丁字约 0.5 em，汉字 1 em）。 / Estimate the run width (Latin about 0.5 em, CJK 1 em).
    double w = 0;
    for (size_t k = before; k < c->out.len;) {
        uint32_t cp;
        size_t q = book_enc_next(BOOK_ENC_UTF8, (const uint8_t*)c->out.p + k, c->out.len - k, &cp);
        if (!q) break;
        w += is_cjk_cp(cp) ? 1.0 : 0.5;
        k += q;
    }
    c->prev_est = w * eff_size(c);
}

static bool pdf_font_by_name(pctx_t* c, const uint8_t* name, size_t n) {
    char key[40];
    if (!c->fonts_body || n + 2 >= sizeof(key)) return false;
    key[0] = '/';
    memcpy(key + 1, name, n);
    key[n + 1] = 0;
    const char* v = dict_get(c->fonts_body, c->fonts_end, key);
    int ref = v ? ref_at(v, c->fonts_end) : -1;
    if (ref <= 0) return false;
    c->font = pdf_font(ref);
    return true;
}

static void pdf_run(pctx_t* c, const uint8_t* d, size_t n) {
    ptok_t* st = ps_alloc(sizeof(ptok_t) * PT_STACK);
    if (!st) return;
    size_t sp = 0, i = 0;
    while (i < n && !c->out.failed) {
        uint8_t ch = d[i];
        if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t' || ch == '\f' || ch == 0) { i++; continue; }
        if (ch == '%') { while (i < n && d[i] != '\n' && d[i] != '\r') i++; continue; }
        if (ch == '(') {
            size_t j = i + 1;
            int depth = 1;
            while (j < n && depth) {
                if (d[j] == '\\') { j += 2; continue; }
                if (d[j] == '(') depth++;
                else if (d[j] == ')') depth--;
                j++;
            }
            if (sp < PT_STACK) st[sp++] = (ptok_t){'s', 0, d + i + 1, j > i + 2 ? j - i - 2 : 0};
            i = j;
            continue;
        }
        if (ch == '<' && i + 1 < n && d[i + 1] == '<') {  // 字典：整个跳过 / a dictionary: skipped whole
            int depth = 0;
            while (i + 1 < n) {
                if (d[i] == '<' && d[i + 1] == '<') { depth++; i += 2; }
                else if (d[i] == '>' && d[i + 1] == '>') { depth--; i += 2; if (!depth) break; }
                else i++;
            }
            sp = 0;
            continue;
        }
        if (ch == '<') {
            size_t j = i + 1;
            while (j < n && d[j] != '>') j++;
            if (sp < PT_STACK) st[sp++] = (ptok_t){'h', 0, d + i + 1, j - i - 1};
            i = j + 1;
            continue;
        }
        if (ch == '[' || ch == ']') { if (sp < PT_STACK) st[sp++] = (ptok_t){(char)ch, 0, NULL, 0}; i++; continue; }
        if (ch == '/') {
            size_t j = i + 1;
            while (j < n && !is_delim((char)d[j])) j++;
            if (sp < PT_STACK) st[sp++] = (ptok_t){'/', 0, d + i + 1, j - i - 1};
            i = j;
            continue;
        }
        if (ch == '{' || ch == '}' || ch == ')' || ch == '>') { i++; continue; }
        size_t j = i;
        while (j < n && !is_delim((char)d[j])) j++;
        if (j == i) { i++; continue; }
        const char* w = (const char*)d + i;
        const size_t wl = j - i;
        if (isdigit((unsigned char)w[0]) || w[0] == '-' || w[0] == '+' || w[0] == '.') {
            char nb[32];
            size_t l = wl < sizeof(nb) - 1 ? wl : sizeof(nb) - 1;
            memcpy(nb, w, l);
            nb[l] = 0;
            if (sp < PT_STACK) st[sp++] = (ptok_t){'n', strtod(nb, NULL), NULL, 0};
            i = j;
            continue;
        }
        i = j;
        // 运算符 / an operator
        #define OP(s2) (wl == sizeof(s2) - 1 && !memcmp(w, s2, wl))
        if (OP("BT")) { c->new_run = true; }
        else if (OP("Tf") && sp >= 2 && st[sp - 2].k == '/') {
            pdf_font_by_name(c, st[sp - 2].p, st[sp - 2].n);
            c->fsize = st[sp - 1].d < 0 ? -st[sp - 1].d : st[sp - 1].d;
        } else if ((OP("Td") || OP("TD")) && sp >= 2) {
            c->x += st[sp - 2].d;
            c->y += st[sp - 1].d;
            if (OP("TD")) c->lead = -st[sp - 1].d;
            c->new_run = true;
        } else if (OP("Tm") && sp >= 6) {
            c->x = st[sp - 2].d;
            c->y = st[sp - 1].d;
            double d4 = st[sp - 3].d;
            c->scale = d4 < 0 ? -d4 : d4;
            c->new_run = true;
        } else if (OP("T*")) { c->y -= c->lead; c->new_run = true; }
        else if (OP("TL") && sp >= 1) c->lead = st[sp - 1].d;
        else if (OP("Tj") && sp >= 1 && (st[sp - 1].k == 's' || st[sp - 1].k == 'h')) show_string(c, &st[sp - 1]);
        else if ((OP("'") || OP("\"")) && sp >= 1 && (st[sp - 1].k == 's' || st[sp - 1].k == 'h')) {
            c->y -= c->lead;
            c->new_run = true;
            show_string(c, &st[sp - 1]);
        } else if (OP("TJ")) {
            size_t a = sp;
            while (a > 0 && st[a - 1].k != '[') a--;
            for (size_t k = a; k < sp; k++) {
                if (st[k].k == 's' || st[k].k == 'h') show_string(c, &st[k]);
                else if (st[k].k == 'n' && st[k].d < -250 && c->out.len && c->out.p[c->out.len - 1] != ' ') tb_add(&c->out, " ", 1);
            }
        } else if (OP("BI")) {  // 内嵌图片：跳到 EI / an inline image: skip to EI
            while (i + 2 < n && !(isspace(d[i]) && d[i + 1] == 'E' && d[i + 2] == 'I')) i++;
        }
        #undef OP
        sp = 0;
    }
    free(st);
}

// 解出页 idx 的全部内容流（拼起来，调用方 free）。 / The decompressed content streams of page idx, concatenated (caller frees).
static uint8_t* pdf_page_content(int pageobj, size_t* out_len) {
    *out_len = 0;
    pdf_obj_t o;
    if (!obj_get(pageobj, &o)) return NULL;
    const char* cv = dict_get(o.body, o.end, "/Contents");
    int refs[64];
    int nrefs = 0;
    if (cv) {
        int r = ref_at(cv, o.end);
        if (r > 0) {
            pdf_obj_t co;
            if (obj_get(r, &co)) {
                const char* p = ws(co.body, co.end);
                if (p < co.end && *p == '[') {  // /Contents 是引用到数组的间接对象 / an indirect object holding the array
                    ++p;
                    for (;;) { p = ws(p, co.end); if (p >= co.end || *p == ']' || nrefs >= 64) break; int rr = ref_at(p, co.end); p = skip_obj(p, co.end); if (rr > 0) refs[nrefs++] = rr; }
                } else refs[nrefs++] = r;
                obj_free(&co);
            }
        } else {
            const char* p = ws(cv, o.end);
            if (p < o.end && *p == '[') {
                ++p;
                for (;;) { p = ws(p, o.end); if (p >= o.end || *p == ']' || nrefs >= 64) break; int rr = ref_at(p, o.end); p = skip_obj(p, o.end); if (rr > 0) refs[nrefs++] = rr; }
            }
        }
    }
    obj_free(&o);
    uint8_t* all = NULL;
    size_t len = 0, cap = 0;
    for (int k = 0; k < nrefs; k++) {
        pdf_obj_t so;
        if (!obj_get(refs[k], &so)) continue;
        size_t n = 0;
        uint8_t* d = stream_bytes(&so, 4u * 1024u * 1024u, &n);
        obj_free(&so);
        if (!d) continue;
        if (len + n + 2 > cap) {
            size_t nc = (len + n + 2) * 2;
            uint8_t* na = heap_caps_realloc(all, nc, PSRAM);
            if (!na) { free(d); break; }
            all = na;
            cap = nc;
        }
        memcpy(all + len, d, n);
        len += n;
        all[len++] = '\n';
        free(d);
    }
    *out_len = len;
    return all;
}

// 把带 \x01（换行）和 \x02（换段）标记的原始文字整理成“段落以 \n 分隔”的 UTF-8。
// Turn the raw text with \x01 (line break) and \x02 (paragraph break) markers into UTF-8 with one paragraph per \n.
static void pdf_paragraphs(const char* raw, size_t n, tbuf_t* out) {
    // 先量行长：行内字符数的最大值，用来判断“短行 = 段末”。 / First the longest line, to treat short lines as paragraph ends.
    size_t maxc = 0, cur = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c == 1 || c == 2) { if (cur > maxc) maxc = cur; cur = 0; }
        else if ((c & 0xC0) != 0x80) cur++;
    }
    if (cur > maxc) maxc = cur;
    size_t line_start = 0, line_chars = 0;
    for (size_t i = 0; i <= n; i++) {
        unsigned char c = i < n ? (unsigned char)raw[i] : 1;
        if (c != 1 && c != 2 && i < n) { if ((c & 0xC0) != 0x80) line_chars++; continue; }
        // 一行结束：[line_start, i)。 / A line ends: [line_start, i).
        size_t ls = line_start, le = i;
        while (ls < le && raw[ls] == ' ') ls++;
        while (le > ls && raw[le - 1] == ' ') le--;
        if (le > ls) {
            // 与上一行的连接：连字符行尾去掉连字符直接接，汉字与汉字直接接，其余补一个空格。
            // Join to the previous line: drop a trailing hyphen, join CJK directly, otherwise add a space.
            if (out->len && out->p[out->len - 1] != '\n') {
                char last = out->p[out->len - 1];
                uint32_t nxt;
                size_t q = book_enc_next(BOOK_ENC_UTF8, (const uint8_t*)raw + ls, le - ls, &nxt);
                bool cjk_join = (unsigned char)last >= 0x80 && q && is_cjk_cp(nxt);
                if (last == '-' && out->len >= 2 && isalpha((unsigned char)out->p[out->len - 2]) && q && nxt < 128 && islower((int)nxt)) out->len--;
                else if (!cjk_join && last != ' ') tb_add(out, " ", 1);
            }
            tb_add(out, raw + ls, le - ls);
            // 本行之后是否分段：显式换段标记，或本行明显比最长行短。 / Break after this line: an explicit marker, or it is clearly shorter than the longest line.
            bool brk = c == 2 || (maxc >= 12 && line_chars * 10 < maxc * 6);
            if (i >= n) brk = true;
            if (brk) tb_add(out, "\n", 1);
        }
        line_start = i + 1;
        line_chars = 0;
    }
}

esp_err_t book_pdf_text_page(size_t i, char** utf8, size_t* len) {
    *utf8 = NULL;
    *len = 0;
    if (!s_tmode || i >= s_pages) return ESP_ERR_INVALID_ARG;
    size_t cn = 0;
    uint8_t* content = pdf_page_content(s_pobj[i], &cn);
    pctx_t c;
    memset(&c, 0, sizeof(c));
    c.lead = 12;
    c.scale = 1;
    c.new_run = true;
    // 页面资源 -> /Font 字典 / page resources -> the /Font dictionary
    pdf_obj_t holder;
    if (obj_get(s_pres[i], &holder)) {
        const char* rv = dict_get(holder.body, holder.end, "/Resources");
        const char* rb = rv;
        const char* re = holder.end;
        int rr = rv ? ref_at(rv, holder.end) : -1;
        if (rr > 0 && obj_get(rr, &c.res_obj)) { rb = c.res_obj.body; re = c.res_obj.end; }
        const char* fv = rb ? dict_get(rb, re, "/Font") : NULL;
        if (fv) {
            int fr = ref_at(fv, re);
            if (fr > 0 && obj_get(fr, &c.fonts_obj)) { c.fonts_body = c.fonts_obj.body; c.fonts_end = c.fonts_obj.end; }
            else { c.fonts_body = fv; c.fonts_end = re; }
        }
        // 字体字典的指针借自 holder/res_obj/fonts_obj 的缓冲，整页处理完再放。 / The font dict pointers borrow those buffers; freed after the page.
        if (content && cn) pdf_run(&c, content, cn);
        obj_free(&c.fonts_obj);
        obj_free(&c.res_obj);
        obj_free(&holder);
    }
    free(content);
    tbuf_t res = {0};
    if (c.out.p) pdf_paragraphs(c.out.p, c.out.len, &res);
    free(c.out.p);
    if (c.out.failed || res.failed) { free(res.p); return ESP_ERR_NO_MEM; }
    if (!res.p) { res.p = ps_alloc(1); if (res.p) res.p[0] = 0; }
    *utf8 = res.p;
    *len = res.len;
    return res.p ? ESP_OK : ESP_ERR_NO_MEM;
}

void book_pdf_text_close(void) {
    if (!s_tmode) return;
    s_tmode = false;
    pf_free_all();
    free(s_xoff); free(s_xidx); free(s_xtype);
    s_xoff = NULL; s_xidx = NULL; s_xtype = NULL;
    free(s_stm_buf); s_stm_buf = NULL; s_stm_num = -1;
    free(s_pobj); free(s_pres); s_pobj = NULL; s_pres = NULL;
    s_tpath[0] = 0;
    book_comic_close();
}

esp_err_t book_pdf_text_open(const char* path) {
    if (!path) return ESP_ERR_INVALID_ARG;
    if (s_tmode && !strcmp(s_tpath, path)) return ESP_OK;  // probe 已经打开了 / the probe already opened it
    book_pdf_text_close();
    book_comic_close();
    s_error = "";
    snprintf(s_root, sizeof(s_root), "%s", path);
    s_keep_xref = true;
    esp_err_t err = open_pdf(path);
    s_keep_xref = false;
    if (!s_text_ok) {
        const char* e = s_error;
        s_tmode = true;  // 让 close 释放 open_pdf 留下的东西 / let close release what open_pdf left behind
        book_pdf_text_close();
        s_error = e;
        return err == ESP_OK ? ESP_ERR_NOT_SUPPORTED : err;
    }
    s_tmode = true;
    snprintf(s_tpath, sizeof(s_tpath), "%s", path);
    s_undecoded = 0;
    return ESP_OK;
}

size_t book_pdf_text_pages(void) { return s_tmode ? s_pages : 0; }
size_t book_pdf_text_undecoded(void) { return s_undecoded; }

bool book_pdf_text_probe(const char* path) {
    const char* ext = path ? strrchr(path, '.') : NULL;
    if (!ext || strcasecmp(ext, ".pdf")) return false;
    if (book_pdf_text_open(path) != ESP_OK) return false;
    // 前几页里至少有一页取得出字，否则按图片书处理。 / At least one of the first pages must yield text, else treat it as a picture book.
    for (size_t i = 0; i < s_pages && i < 6; i++) {
        char* t = NULL;
        size_t n = 0;
        if (book_pdf_text_page(i, &t, &n) == ESP_OK) {
            bool has = n > 2;
            free(t);
            if (has) return true;
        }
    }
    book_pdf_text_close();
    return false;
}
#else
void book_pdf_text_close(void) {}
esp_err_t book_pdf_text_open(const char* path) { (void)path; return ESP_ERR_NOT_SUPPORTED; }
size_t book_pdf_text_pages(void) { return 0; }
size_t book_pdf_text_undecoded(void) { return 0; }
esp_err_t book_pdf_text_page(size_t i, char** utf8, size_t* len) { (void)i; *utf8 = NULL; *len = 0; return ESP_ERR_NOT_SUPPORTED; }
bool book_pdf_text_probe(const char* path) { (void)path; return false; }
#endif
