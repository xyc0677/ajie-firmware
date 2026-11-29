/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书库。见 ajie_library.h。/ AJie library. See ajie_library.h.
 */
#include "ajie_library.h"

#include <dirent.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_cover_gen.h"
#include "ajie_prefs.h"
#include "ajie_userdata.h"
#include "book_comic.h"
#include "book_epub.h"
#include "book_source.h"
#include "book_image.h"
#include "book_progress.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "read_pico_sd.h"

static const char* TAG = "ajie_lib";

#define COVER_DIR "/sdcard/.ajie/covers"
#define COVER_BYTES (AJ_COVER_W * AJ_COVER_H)
#define RAM_SLOTS 12
#define COVER_SRC_MAX (2u * 1024u * 1024u)

typedef struct {
    char magic[4];
    uint32_t size;
    uint8_t has_cover;
    uint8_t pad[3];
    char title[120];
    char author[64];
    char series[64];
    char publisher[48];
} cover_head_t;

typedef struct {
    uint32_t key;
    uint32_t stamp;
    uint8_t* px;
} ram_slot_t;

static aj_book_t* s_books;
static uint8_t* s_state;  // aj_cover_state_t
static int s_count;
static int* s_recent_order;
static ram_slot_t s_ram[RAM_SLOTS];
static uint32_t s_stamp;

/* ---- AJie（A6）扫描缓存 / AJie (A6) scan cache ----
 * 只有“书可能变了”才真正重扫：书库版本（book_store_notify_changed）、文件变动计数（book_progress_forget，
 * 传书上传/改名/删除都会走到，含 HTTP 线程）、书目录根与卡容量签名、显式 ajie_library_invalidate()（拔插卡等）。
 * 只有进度变了（book_progress_save/clear 计数、换用户）就只重读进度并重排，不碰文件系统。
 * 重扫时按“路径 + 大小”复用上次的书名、作者和封面状态，已知的书不再逐本 fopen 封面缓存头。
 * Rescan only when books may have changed: the store revision (book_store_notify_changed), the file-change
 * counter (book_progress_forget: uploads, renames and deletes, HTTP thread included), the roots + card capacity
 * signature, or an explicit ajie_library_invalidate() (card swaps etc.). When only progress changed (save/clear
 * counter, user switch) reload progress and re-sort without touching the file system. A rescan reuses title,
 * author and cover state by path + size, so known books skip the per-book cover-header fopen. */
static atomic_bool s_dirty = true;
static bool s_valid;
static unsigned s_rev, s_forget_gen, s_prog_gen;
static char s_sig[2 * BOOK_STORE_PATH_MAX + 32];
static char s_user[64];
static int s_sorted_by = -1;

// 上次扫描结果（只在重扫期间存在），开放寻址表按 book_key 找。/ Previous result (only during a rescan), open-addressed by book_key.
static aj_book_t* s_old;
static uint8_t* s_old_state;
static int* s_old_tab;
static int s_old_mask;

// 按 UTF-8 边界截断拷贝。/ Copy with truncation at a UTF-8 boundary.
static void copy_utf8(char* dst, size_t cap, const char* src) {
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && (((unsigned char)src[n]) & 0xC0) == 0x80) n--;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void* psram(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

static uint32_t book_key(const aj_book_t* b) {
    uint32_t h = 2166136261u;
    for (const char* p = b->path; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    h = (h ^ b->size) * 16777619u;
    return h ? h : 1;
}

static bool sd_ready(void) {
    read_pico_sd_info_t info = {0};
    return read_pico_sd_get_info(&info) == ESP_OK && info.mounted;
}

static void cache_path(const aj_book_t* b, char* out, size_t n) {
    snprintf(out, n, COVER_DIR "/%08lx.ajc", (unsigned long)book_key(b));
}

static void ensure_dirs(void) {
    mkdir("/sdcard/.ajie", 0775);
    mkdir(COVER_DIR, 0775);
}

/* ---- 内存缓存 / RAM cache ---- */

static uint8_t* ram_find(uint32_t key) {
    for (int i = 0; i < RAM_SLOTS; i++) {
        if (s_ram[i].px && s_ram[i].key == key) {
            s_ram[i].stamp = ++s_stamp;
            return s_ram[i].px;
        }
    }
    return NULL;
}

static void ram_put(uint32_t key, const uint8_t* px) {
    int slot = 0;
    for (int i = 0; i < RAM_SLOTS; i++) {
        if (!s_ram[i].px) { slot = i; break; }
        if (s_ram[i].stamp < s_ram[slot].stamp) slot = i;
    }
    if (!s_ram[slot].px) s_ram[slot].px = psram(COVER_BYTES);
    if (!s_ram[slot].px) return;
    memcpy(s_ram[slot].px, px, COVER_BYTES);
    s_ram[slot].key = key;
    s_ram[slot].stamp = ++s_stamp;
}

/* ---- 扫描 / Scan ---- */

static void title_from_name(aj_book_t* b, const char* name) {
    copy_utf8(b->title, sizeof(b->title), name);
    char* dot = strrchr(b->title, '.');
    if (dot && dot != b->title) *dot = 0;
}

// 缓存头里 pad[0] = 1 表示缓存的是生成封面（不是书里的图）。/ pad[0] = 1 in the cache head marks a generated cover (not the book's own image).
#define COVER_GENERATED 1

static void read_cache_head(aj_book_t* b, uint8_t* state) {
    const bool gen = ajie_prefs_gen_cover();
    if (!b->epub && !gen) {
        *state = AJ_COVER_NONE;
        b->meta_ready = true;
        return;
    }
    // 没有可读元数据的格式（TXT 等）书名来自文件名，不需要解析；有缓存头就用，没有就等生成。
    // Formats without readable metadata (TXT...) take the title from the file name, nothing to parse; use the cache head when
    // there is one, otherwise wait to be generated.
    if (!b->epub) b->meta_ready = true;
    *state = AJ_COVER_PENDING;
    char path[64];
    cache_path(b, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (!f) return;
    cover_head_t h;
    if (fread(&h, sizeof(h), 1, f) == 1 && !memcmp(h.magic, "AJC2", 4) && h.size == b->size) {
        h.title[sizeof(h.title) - 1] = 0;
        h.author[sizeof(h.author) - 1] = 0;
        h.series[sizeof(h.series) - 1] = 0;
        h.publisher[sizeof(h.publisher) - 1] = 0;
        if (b->epub) {
            if (h.title[0]) copy_utf8(b->title, sizeof(b->title), h.title);
            copy_utf8(b->author, sizeof(b->author), h.author);
            copy_utf8(b->series, sizeof(b->series), h.series);
            copy_utf8(b->publisher, sizeof(b->publisher), h.publisher);
        }
        b->meta_ready = true;
        if (h.has_cover) *state = (h.pad[0] == COVER_GENERATED && !gen) ? AJ_COVER_NONE : AJ_COVER_IMAGE;
        else *state = gen ? AJ_COVER_PENDING : AJ_COVER_NONE;  // 没有封面图：开着“生成封面”就等着生成 / No image: wait to generate when enabled
    }
    fclose(f);
}

static int cmp_recent(const void* a, const void* b) {
    const aj_book_t* x = &s_books[*(const int*)a];
    const aj_book_t* y = &s_books[*(const int*)b];
    if (x->recent != y->recent) return x->recent > y->recent ? -1 : 1;
    return strcmp(x->title, y->title);
}

static int cmp_added(const void* a, const void* b) {
    const aj_book_t* x = &s_books[*(const int*)a];
    const aj_book_t* y = &s_books[*(const int*)b];
    if (x->added != y->added) return x->added > y->added ? -1 : 1;
    return strcmp(x->title, y->title);
}

void ajie_library_sort(void) {
    s_sorted_by = (int)ajie_prefs_sort();
    // 只有 0 或 1 本时也要填好最近阅读顺序，否则首页会读到未初始化的下标而崩溃。
    // Fill the recent order even with 0 or 1 book; otherwise the home page reads an uninitialized index and crashes.
    if (s_count <= 1) {
        if (s_count == 1) s_recent_order[0] = 0;
        return;
    }
    // 按下标数组排序后重排正文，封面状态跟着走。/ Sort an index array, then permute books and cover states together.
    int* order = malloc(sizeof(int) * (size_t)s_count);
    aj_book_t* books = psram(sizeof(aj_book_t) * (size_t)s_count);
    uint8_t* states = malloc((size_t)s_count);
    if (!order || !books || !states) { free(order); free(books); free(states); return; }
    for (int i = 0; i < s_count; i++) order[i] = i;
    if (ajie_prefs_sort() == AJ_SORT_RECENT) qsort(order, (size_t)s_count, sizeof(int), cmp_recent);
    else if (ajie_prefs_sort() == AJ_SORT_ADDED) qsort(order, (size_t)s_count, sizeof(int), cmp_added);
    else {
        for (int i = 1; i < s_count; i++) {  // 书名排序：插入排序足够。/ Title sort: insertion sort is enough.
            int v = order[i], j = i - 1;
            while (j >= 0 && strcmp(s_books[order[j]].title, s_books[v].title) > 0) { order[j + 1] = order[j]; j--; }
            order[j + 1] = v;
        }
    }
    for (int i = 0; i < s_count; i++) { books[i] = s_books[order[i]]; states[i] = s_state[order[i]]; }
    memcpy(s_books, books, sizeof(aj_book_t) * (size_t)s_count);
    memcpy(s_state, states, (size_t)s_count);
    free(order); free(books); free(states);
    // 最近阅读顺序单独保存。/ Keep the recent order separately.
    for (int i = 0; i < s_count; i++) s_recent_order[i] = i;
    qsort(s_recent_order, (size_t)s_count, sizeof(int), cmp_recent);
}

// 在上次结果里找同一本书（路径与大小都相同），找到就沿用书名、作者与封面状态。
// Look the book up in the previous result (same path and size); reuse title, author and cover state on a hit.
static bool reuse_old(aj_book_t* b, uint8_t* state) {
    if (!s_old_tab) return false;
    for (uint32_t i = book_key(b) & (uint32_t)s_old_mask;; i = (i + 1) & (uint32_t)s_old_mask) {
        const int k = s_old_tab[i];
        if (k < 0) return false;
        const aj_book_t* o = &s_old[k];
        if (o->size == b->size && !strcmp(o->path, b->path)) {
            memcpy(b->title, o->title, sizeof(b->title));
            memcpy(b->author, o->author, sizeof(b->author));
            memcpy(b->series, o->series, sizeof(b->series));
            memcpy(b->publisher, o->publisher, sizeof(b->publisher));
            b->meta_ready = o->meta_ready;
            *state = s_old_state[k];
            return true;
        }
    }
}

static void old_begin(void) {
    if (!s_valid || s_count <= 0) return;
    int cap = 16;
    while (cap < s_count * 2) cap <<= 1;
    s_old = psram(sizeof(aj_book_t) * (size_t)s_count);
    s_old_state = psram((size_t)s_count);
    s_old_tab = psram(sizeof(int) * (size_t)cap);
    if (!s_old || !s_old_state || !s_old_tab) {
        free(s_old); free(s_old_state); free(s_old_tab);
        s_old = NULL; s_old_state = NULL; s_old_tab = NULL;
        return;
    }
    memcpy(s_old, s_books, sizeof(aj_book_t) * (size_t)s_count);
    memcpy(s_old_state, s_state, (size_t)s_count);
    s_old_mask = cap - 1;
    for (int i = 0; i < cap; i++) s_old_tab[i] = -1;
    for (int k = 0; k < s_count; k++) {
        uint32_t i = book_key(&s_old[k]) & (uint32_t)s_old_mask;
        while (s_old_tab[i] >= 0) i = (i + 1) & (uint32_t)s_old_mask;
        s_old_tab[i] = k;
    }
}

static void old_end(void) {
    free(s_old); free(s_old_state); free(s_old_tab);
    s_old = NULL; s_old_state = NULL; s_old_tab = NULL;
}

// AJie 多书架：根目录下一层子目录里的书也收进来，子目录名就是分类（见 ajie_shelves.h）。
// AJie shelves: books one subfolder deep are included too; the subfolder name is the category (see ajie_shelves.h).
static void scan_dir(const char* path, int depth) {
    DIR* dir = opendir(path);
    if (!dir) return;
    struct dirent* ent;
    while ((ent = readdir(dir)) && s_count < AJ_LIBRARY_MAX) {
        if (ent->d_name[0] != '.' && ent->d_type == DT_DIR) {
            char sub[BOOK_STORE_PATH_MAX];
            int sl = snprintf(sub, sizeof(sub), "%s/%s", path, ent->d_name);
            if (sl <= 0 || (size_t)sl >= sizeof(sub) - 8) continue;
            // 含 JPG/PNG 的文件夹当作一本图片书（漫画），否则在根目录下当分类继续往下扫一层。
            // A folder holding JPG/PNG is one picture book (comic); otherwise, at the root, it is a category scanned one level down.
            if (book_comic_dir_has_images(sub)) {
                aj_book_t* b = &s_books[s_count];
                memset(b, 0, sizeof(*b));
                snprintf(b->path, sizeof(b->path), "%s", sub);
                copy_utf8(b->title, sizeof(b->title), ent->d_name);  // 文件夹名不去“扩展名” / Folder names keep their dots
                struct stat dst_;
                if (stat(sub, &dst_) == 0 && dst_.st_mtime > 0) b->added = (uint32_t)dst_.st_mtime;
                book_progress_t p;
                b->has_progress = book_progress_load(b->path, b->size, &p);
                b->pct = b->has_progress ? p.pct : 0;
                b->recent = b->has_progress ? p.last_open_s : 0;
                if (!reuse_old(b, &s_state[s_count])) read_cache_head(b, &s_state[s_count]);
                s_count++;
            } else if (depth == 0) {
                scan_dir(sub, 1);
            }
            continue;
        }
        {
            const char* ext = strrchr(ent->d_name, '.');
            // CBZ / PDF 只在书库里列出，打开交给阅读器。/ CBZ / PDF are listed only; the reader handles opening.
            if (!ext || !book_format_listable(book_format_of(ent->d_name))) continue;
            aj_book_t* b = &s_books[s_count];
            memset(b, 0, sizeof(*b));
            int len = snprintf(b->path, sizeof(b->path), "%s/%s", path, ent->d_name);
            if (len < 0 || (size_t)len >= sizeof(b->path)) continue;
            struct stat st;
            if (stat(b->path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            b->size = (uint32_t)st.st_size;
            b->added = st.st_mtime > 0 ? (uint32_t)st.st_mtime : 0;
            b->fmt = (uint8_t)book_format_of(ent->d_name);
            b->epub = book_format_has_meta((book_format_t)b->fmt);
            title_from_name(b, ent->d_name);
            book_progress_t p;
            b->has_progress = book_progress_load(b->path, b->size, &p);
            b->pct = b->has_progress ? p.pct : 0;
            b->recent = b->has_progress ? p.last_open_s : 0;
            if (!reuse_old(b, &s_state[s_count])) read_cache_head(b, &s_state[s_count]);
            s_count++;
        }
    }
    closedir(dir);
}

// 只重读进度（不碰文件系统），然后按偏好重排。/ Reload progress only (no file system), then re-sort.
static void refresh_progress(void) {
    for (int i = 0; i < s_count; i++) {
        aj_book_t* b = &s_books[i];
        book_progress_t p;
        b->has_progress = book_progress_load(b->path, b->size, &p);
        b->pct = b->has_progress ? p.pct : 0;
        b->recent = b->has_progress ? p.last_open_s : 0;
    }
}

void ajie_library_invalidate(void) { atomic_store(&s_dirty, true); }

static int scan(bool force) {
    if (!s_books) {
        s_books = psram(sizeof(aj_book_t) * AJ_LIBRARY_MAX);
        s_state = psram(AJ_LIBRARY_MAX);
        s_recent_order = psram(sizeof(int) * AJ_LIBRARY_MAX);
        if (!s_books || !s_state || !s_recent_order) return 0;
    }
    book_store_root_t roots[2];
    int n = 0;
    if (book_store_roots(roots, &n) != ESP_OK) n = 0;
    // 签名：书目录根 + 卡容量（换卡、拔卡、内置存储上线都会变）。/ Signature: roots + card capacity.
    char sig[sizeof(s_sig)];
    read_pico_sd_info_t info = {0};
    (void)read_pico_sd_get_info(&info);
    const bool gen = ajie_prefs_gen_cover();
    snprintf(sig, sizeof(sig), "%s|%s|%llu|%s|%d", n > 0 ? roots[0].path : "", n > 1 ? roots[1].path : "",
             (unsigned long long)(info.mounted ? info.capacity_bytes : 0), ajie_prefs_shelf_dir(), gen ? 1 : 0);
    const unsigned rev = book_store_revision(), fg = book_progress_forget_generation();
    const unsigned pg = book_progress_generation();
    const char* user = ajie_user_dir();
    const bool dirty = atomic_exchange(&s_dirty, false);
    if (!force && !dirty && s_valid && rev == s_rev && fg == s_forget_gen && !strcmp(sig, s_sig)) {
        if (pg != s_prog_gen || strcmp(user, s_user)) {
            const int64_t t0 = esp_timer_get_time();
            s_prog_gen = pg;
            snprintf(s_user, sizeof(s_user), "%s", user);
            refresh_progress();
            ajie_library_sort();
            ESP_LOGI(TAG, "library %d books, progress refreshed in %lld ms", s_count,
                     (long long)((esp_timer_get_time() - t0) / 1000));
            (void)t0;
        } else if (s_sorted_by != (int)ajie_prefs_sort()) {
            ajie_library_sort();
        }
        return s_count;
    }
    const int64_t t0 = esp_timer_get_time();
    // “生成封面”开关变了：上次的封面状态不能沿用，重新按缓存头判断。 / The generated-cover switch changed: the previous cover states cannot be reused.
    static int s_last_gen = -1;
    if (s_last_gen == (gen ? 1 : 0)) old_begin();
    s_last_gen = gen ? 1 : 0;
    const int reused_from = s_count;
    s_count = 0;
    for (int r = 0; r < n && s_count < AJ_LIBRARY_MAX; r++) scan_dir(roots[r].path, 0);
    // 指定的书架目录：当作额外的书目录；已经在书目录下的不重复扫。/ Custom shelf folder, unless it is already under a root.
    const char* xd = ajie_prefs_shelf_dir();
    if (xd[0] && s_count < AJ_LIBRARY_MAX) {
        bool dup = false;
        for (int r = 0; r < n; r++) {
            const size_t rl = strlen(roots[r].path);
            if (!strncmp(xd, roots[r].path, rl) && (xd[rl] == 0 || xd[rl] == '/')) dup = true;
        }
        if (!dup) scan_dir(xd, 0);
    }
    old_end();
    ajie_library_sort();
    s_valid = true;
    s_rev = rev;
    s_forget_gen = fg;
    s_prog_gen = pg;
    snprintf(s_sig, sizeof(s_sig), "%s", sig);
    snprintf(s_user, sizeof(s_user), "%s", user);
    ESP_LOGI(TAG, "library %d books (was %d), scanned in %lld ms", s_count, reused_from,
             (long long)((esp_timer_get_time() - t0) / 1000));
    (void)t0;
    (void)reused_from;
    return s_count;
}

int ajie_library_scan(void) { return scan(false); }

int ajie_library_rescan(void) { return scan(true); }

int ajie_library_count(void) { return s_count; }

const aj_book_t* ajie_library_at(int index) {
    return (index >= 0 && index < s_count) ? &s_books[index] : NULL;
}

const aj_book_t* ajie_library_recent(int n) {
    if (n < 0 || n >= s_count) return NULL;
    const aj_book_t* b = &s_books[s_recent_order[n]];
    return b->recent ? b : NULL;
}

const aj_book_t* ajie_library_last(void) {
    char path[BOOK_STORE_PATH_MAX];
    if (!book_progress_last_path(path, sizeof(path)) || !path[0]) return ajie_library_recent(0);
    for (int i = 0; i < s_count; i++) if (!strcmp(s_books[i].path, path)) return &s_books[i];
    return ajie_library_recent(0);
}

static int index_of(const aj_book_t* b) {
    return b ? (int)(b - s_books) : -1;
}

/* ---- 封面 / Covers ---- */

// 先按封面比例居中裁剪，再按块取平均缩放。/ Center-crop to the cover aspect, then box-average down.
void ajie_cover_fit(const uint8_t* src, int sw, int sh, uint8_t* out) {
    int cx = 0, cy = 0, cw = sw, ch = sh;
    if ((int64_t)sw * AJ_COVER_H > (int64_t)sh * AJ_COVER_W) {
        cw = (int)((int64_t)sh * AJ_COVER_W / AJ_COVER_H);
        cx = (sw - cw) / 2;
    } else {
        ch = (int)((int64_t)sw * AJ_COVER_H / AJ_COVER_W);
        cy = (sh - ch) / 2;
    }
    for (int y = 0; y < AJ_COVER_H; y++) {
        int y0 = cy + y * ch / AJ_COVER_H, y1 = cy + (y + 1) * ch / AJ_COVER_H;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < AJ_COVER_W; x++) {
            int x0 = cx + x * cw / AJ_COVER_W, x1 = cx + (x + 1) * cw / AJ_COVER_W;
            if (x1 <= x0) x1 = x0 + 1;
            uint32_t sum = 0, cnt = 0;
            for (int yy = y0; yy < y1 && yy < sh; yy++)
                for (int xx = x0; xx < x1 && xx < sw; xx++) { sum += src[yy * sw + xx]; cnt++; }
            out[y * AJ_COVER_W + x] = cnt ? (uint8_t)(sum / cnt) : 255;
        }
    }
}

bool ajie_cover_prepare(int index) {
    if (index < 0 || index >= s_count || s_state[index] != AJ_COVER_PENDING) return false;
    aj_book_t* b = &s_books[index];
    uint8_t* data = NULL;
    size_t len = 0;
    cover_head_t h = { .magic = { 'A', 'J', 'C', '2' }, .size = b->size };
    if (b->epub && !b->meta_ready) {
        esp_err_t err = book_epub_info_ex(b->path, h.title, sizeof(h.title), h.author, sizeof(h.author), h.series, sizeof(h.series),
                                          h.publisher, sizeof(h.publisher), &data, &len, COVER_SRC_MAX);
        if (err == ESP_OK) {
            if (h.title[0]) copy_utf8(b->title, sizeof(b->title), h.title);
            copy_utf8(b->author, sizeof(b->author), h.author);
            copy_utf8(b->series, sizeof(b->series), h.series);
            copy_utf8(b->publisher, sizeof(b->publisher), h.publisher);
        }
    } else {
        // 元数据已知（缓存里有，或这种格式没有元数据）：不用再解析书，只可能需要生成封面。
        // Metadata already known (from the cache, or none for this format): no need to parse the book; only a generated cover may be due.
        copy_utf8(h.title, sizeof(h.title), b->title);
        copy_utf8(h.author, sizeof(h.author), b->author);
        copy_utf8(h.series, sizeof(h.series), b->series);
        copy_utf8(h.publisher, sizeof(h.publisher), b->publisher);
    }
    b->meta_ready = true;
    uint8_t* cover = NULL;
    if (data) {
        uint8_t* px = NULL;
        uint16_t w = 0, hh = 0;
        if (book_image_decode(data, len, 648u * 1000u, &px, &w, &hh) && px) {
            cover = psram(COVER_BYTES);
            if (cover) ajie_cover_fit(px, w, hh, cover);
            free(px);
        }
        free(data);
    }
    bool generated = false;
    if (!cover && ajie_prefs_gen_cover()) {
        // 书里没有封面图：按书名和作者生成一张方块风格的封面。 / No cover image in the book: generate a block-style one from the title and author.
        cover = psram(COVER_BYTES);
        if (cover && ajie_cover_generate(b->title, b->author, cover)) generated = true;
        else { free(cover); cover = NULL; }
    }
    h.has_cover = cover != NULL;
    h.pad[0] = generated ? COVER_GENERATED : 0;
    s_state[index] = cover ? AJ_COVER_IMAGE : AJ_COVER_NONE;
    if (cover) ram_put(book_key(b), cover);
    if (sd_ready()) {
        ensure_dirs();
        char path[64];
        cache_path(b, path, sizeof(path));
        FILE* f = fopen(path, "wb");
        if (f) {
            bool ok = fwrite(&h, sizeof(h), 1, f) == 1;
            if (ok && cover) ok = fwrite(cover, COVER_BYTES, 1, f) == 1;
            fclose(f);
            if (!ok) remove(path);
        }
    }
    free(cover);
    ESP_LOGI(TAG, "cover %s: %s", h.has_cover ? (generated ? "generated" : "ok") : "none", b->title);
    return true;
}

aj_cover_state_t ajie_cover_get(int index, uint8_t* out) {
    if (index < 0 || index >= s_count) return AJ_COVER_NONE;
    if (s_state[index] != AJ_COVER_IMAGE) return (aj_cover_state_t)s_state[index];
    const aj_book_t* b = &s_books[index];
    uint32_t key = book_key(b);
    uint8_t* hit = ram_find(key);
    if (hit) {
        if (out) memcpy(out, hit, COVER_BYTES);
        return AJ_COVER_IMAGE;
    }
    char path[64];
    cache_path(b, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    bool ok = false;
    if (f) {
        uint8_t* px = psram(COVER_BYTES);
        if (px && fseek(f, sizeof(cover_head_t), SEEK_SET) == 0 && fread(px, COVER_BYTES, 1, f) == 1) {
            ram_put(key, px);
            if (out) memcpy(out, px, COVER_BYTES);
            ok = true;
        }
        free(px);
        fclose(f);
    }
    if (!ok) {
        // 缓存丢了就重新处理。/ The cache is gone; process again.
        s_state[index] = AJ_COVER_PENDING;
        return AJ_COVER_PENDING;
    }
    return AJ_COVER_IMAGE;
}

int ajie_library_index(const aj_book_t* b) { return index_of(b); }

esp_err_t ajie_library_delete(int index) {
    const aj_book_t* b = ajie_library_at(index);
    if (!b) return ESP_ERR_NOT_FOUND;
    char path[BOOK_STORE_PATH_MAX];
    snprintf(path, sizeof(path), "%s", b->path);
    // 封面缓存与微信读书进度附件一并清掉。/ Drop the cover cache and the WeRead progress sidecar too.
    const uint32_t key = book_key(b);
    char extra[BOOK_STORE_PATH_MAX + 16];
    cache_path(b, extra, sizeof(extra));
    unlink(extra);
    for (int i = 0; i < RAM_SLOTS; i++) {
        if (s_ram[i].px && s_ram[i].key == key) { free(s_ram[i].px); s_ram[i].px = NULL; }
    }
    bool removed = false;
    esp_err_t err;
    struct stat dst;
    if (stat(path, &dst) == 0 && S_ISDIR(dst.st_mode)) {
        // 图片书文件夹：只删里面的 JPG/PNG，删空了再删文件夹；还有别的文件就留着并报错。
        // Picture-book folder: delete only its JPG/PNG files, then the folder if empty; keep it and fail if other files remain.
        DIR* d = opendir(path);
        if (d) {
            struct dirent* e;
            char f[BOOK_STORE_PATH_MAX + 280];  // 路径 + 最长 255 的文件名 / path plus a name up to 255
            while ((e = readdir(d)) != NULL) {
                const char* x = strrchr(e->d_name, '.');
                if (!x || (strcasecmp(x, ".jpg") && strcasecmp(x, ".jpeg") && strcasecmp(x, ".png"))) continue;
                snprintf(f, sizeof(f), "%s/%s", path, e->d_name);
                unlink(f);
            }
            closedir(d);
        }
        removed = rmdir(path) == 0;
        if (!removed) return ESP_ERR_INVALID_STATE;
        book_progress_forget(path);
        book_store_notify_changed();
        return ESP_OK;
    }
    const char* rest = !strncmp(path, "/sdcard/books/", 14) ? path + 14 : !strncmp(path, "/flash/books/", 13) ? path + 13 : NULL;
    const char* xd = ajie_prefs_shelf_dir();
    const size_t xl = strlen(xd);
    const bool in_custom = xl && !strncmp(path, xd, xl) && path[xl] == '/' && !strstr(path, "..");
    if (in_custom || (rest && strchr(rest, '/') && !strstr(rest, ".."))) {
        // 分类子目录里的书：book_store_delete 只管根目录，这里直接删并清进度。
        // A book in a category subfolder: book_store_delete only handles the root, so remove it here and clear progress.
        removed = unlink(path) == 0 || errno == ENOENT;
        err = removed ? book_progress_forget(path) : ESP_FAIL;
    } else err = book_store_delete(path, &removed);
    if (!removed) return err == ESP_OK ? ESP_FAIL : err;
    snprintf(extra, sizeof(extra), "%s.weread.json", path);
    unlink(extra);
    book_store_notify_changed();
    return ESP_OK;
}

void ajie_library_release_cache(void) {
    for (int i = 0; i < RAM_SLOTS; i++) {
        free(s_ram[i].px);
        s_ram[i].px = NULL;
    }
}
