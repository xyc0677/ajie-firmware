/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 热点与已有WiFi、HTTP接收和临时文件提交；容量策略由页面注入。
 * AP/STA networking, HTTP reception and file commit; page injects capacity policy.
 * 冻结：图书 TXT/EPUB；为完整字库部署增加独立 TF 字体目录的 TTF 上传。
 * Frozen: TXT/EPUB books; deploy complete fonts through TTF uploads to a separate TF font directory.
 * 冻结：UTF-8 名字不转写；先验限额，字体提交前校验，失败清理临时文件。
 * Frozen: Preserve UTF-8 names; check limits first, validate fonts before commit and remove failed parts.
 * 冻结：热点网页或停服设备触屏可配置网络，不自动切模式；凭据只存单个NVS blob，状态不含密码。
 * Frozen: AP webpage or stopped-service device UI may provision without switching mode; one NVS blob holds secrets outside public status.
 * 图书可下载与改名（改名清新旧路径进度）；TF 卡根另管屏保 JPG/PNG（≤2 MB）的列表、上传、删除和读取。
 * Books may be downloaded and renamed (rename forgets old and new progress); a TF root also manages ≤2 MB JPG/PNG screensaver images.
 */
#include "read_pico_search.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <sys/stat.h>
#include <dirent.h>
#include "transfer_font.h"
#include "transfer_name.h"

/* ---- 请求与存储 / Requests and storage ---- */
static int hex_value(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 名字类别：图书 TXT/EPUB、字体 TTF、屏保 JPG/PNG。/ Name kinds: TXT/EPUB books, TTF fonts, JPG/PNG screensaver images.
enum { NAME_BOOK, NAME_FONT, NAME_IMAGE };
#define TRANSFER_SAVER_MAX (2U * 1024U * 1024U)

static bool name_ext_ok(const char *ext, int kind) {
    if (!ext) return false;
    if (kind == NAME_FONT) return !strcasecmp(ext, ".ttf");
    if (kind == NAME_IMAGE) return !strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg") || !strcasecmp(ext, ".png");
    // AJie：文本阅读器能打开的格式（与 main/book/book_formats.c 一致）。.fb2.zip 的扩展名是 .zip，由文件名后缀另判。
    // AJie: formats the text reader opens (kept in step with main/book/book_formats.c); .fb2.zip arrives as .zip and is judged by its name suffix.
    static const char *const k_ext[] = {".txt", ".epub", ".mobi", ".azw", ".azw3", ".prc", ".fb2", ".html", ".htm", ".xhtml",
                                        ".md", ".markdown", ".rtf", ".docx", ".pdf", ".cbz"};
    for (size_t i = 0; i < sizeof(k_ext) / sizeof(k_ext[0]); i++) if (!strcasecmp(ext, k_ext[i])) return true;
    return false;
}

static bool is_image_name(const char *name) {
    return name_ext_ok(strrchr(name, '.'), NAME_IMAGE);
}

static bool decode_name_kind(const char *encoded, char *out, size_t cap, int kind) {
    if (!cap) return false;
    size_t n = 0;
    while (*encoded) {
        unsigned char c = (unsigned char)*encoded++;
        if (c == '%') {
            if (!encoded[0] || !encoded[1]) return false;
            int a = hex_value(encoded[0]), b = hex_value(encoded[1]);
            if (a < 0 || b < 0) return false;
            c = (unsigned char)((a << 4) | b); encoded += 2;
        }
        if (n + 1 >= cap || c < 32 || c == 127 || strchr("/\\:*?\"<>|", c)) return false;
        out[n++] = (char)c;
    }
    out[n] = 0;
    if (!n || out[0] == '.' || out[0] == ' ' || out[n - 1] == ' ' || strstr(out, "..")) return false;
    if (!name_ext_ok(strrchr(out, '.'), kind)) {
        // .fb2.zip 的扩展名是 .zip，按整个后缀放行（只对图书）。/ .fb2.zip ends in .zip: allow it by the whole suffix (books only).
        const size_t ol = strlen(out);
        if (!(kind == NAME_BOOK && ol > 8 && !strcasecmp(out + ol - 8, ".fb2.zip"))) return false;
    }
    // 拒绝非规范 UTF-8、代理项与越界码点。/ Reject noncanonical UTF-8, surrogates and out-of-range code points.
    for (size_t i = 0; i < n;) {
        uint32_t cp; unsigned more; unsigned char c = (unsigned char)out[i++];
        if (c < 128) continue;
        if (c >= 0xc2 && c <= 0xdf) { cp = c & 31; more = 1; }
        else if (c >= 0xe0 && c <= 0xef) { cp = c & 15; more = 2; }
        else if (c >= 0xf0 && c <= 0xf4) { cp = c & 7; more = 3; }
        else return false;
        unsigned width = more;
        while (more--) {
            if (i == n || ((unsigned char)out[i] & 0xc0) != 0x80) return false;
            cp = (cp << 6) | ((unsigned char)out[i++] & 63);
        }
        if ((width == 2 && cp < 0x800) || (width == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return false;
    }
    return true;
}


// AJie：只做百分号解码（不校验长度和字符），之后交给 transfer_name_sanitize 整理；坏转义、超长或含 NUL 返回 false。
// AJie: percent-decode only (no length or character checks); transfer_name_sanitize tidies the result. False on a bad escape,
// overflow or an embedded NUL.
static bool percent_decode_raw(const char *encoded, char *out, size_t cap) {
    size_t n = 0;
    while (*encoded) {
        unsigned char c = (unsigned char)*encoded++;
        if (c == '%') {
            if (!encoded[0] || !encoded[1]) return false;
            int a = hex_value((unsigned char)encoded[0]), b = hex_value((unsigned char)encoded[1]);
            if (a < 0 || b < 0) return false;
            c = (unsigned char)((a << 4) | b); encoded += 2;
            if (!c) return false;
        }
        if (n + 1 >= cap) return false;
        out[n++] = (char)c;
    }
    out[n] = 0;
    return n > 0;
}

static bool decode_name_type(const char *encoded, char *out, size_t cap, bool font) {
    return decode_name_kind(encoded, out, cap, font ? NAME_FONT : NAME_BOOK);
}
static bool decode_name_limit(const char *encoded, char *out, size_t cap) { return decode_name_type(encoded, out, cap, false); }
static bool decode_name(const char *encoded, char out[121]) { return decode_name_limit(encoded, out, 121); }
static bool decode_font_name(const char *encoded, char out[121]) { return decode_name_type(encoded, out, 121, true); }
static bool decode_image_name(const char *encoded, char out[121]) { return decode_name_kind(encoded, out, 121, NAME_IMAGE); }

static bool raw_name_kind(const char *entry, char *name, size_t cap, int kind) {
    size_t len = strlen(entry);
    if (!len || len >= cap || len > 255) return false;
    static const char digits[] = "0123456789ABCDEF";
    char encoded[766];
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)entry[i];
        encoded[i * 3] = '%'; encoded[i * 3 + 1] = digits[c >> 4]; encoded[i * 3 + 2] = digits[c & 15];
    }
    encoded[len * 3] = 0;
    return decode_name_kind(encoded, name, cap, kind);
}
static bool raw_book_name(const char *entry, char *name, size_t cap) { return raw_name_kind(entry, name, cap, NAME_BOOK); }

// 两个存储根都是FAT；变更使用目录真实拼写，不明别名拒绝操作，避免漏清阅读记录。
// Both storage roots use FAT; use directory spelling and reject unknown aliases to protect progress identity.
static bool ascii_name_equal(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char x = (unsigned char)*a++, y = (unsigned char)*b++;
        if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
        if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
        if (x != y) return false;
    }
    return *a == *b;
}

static int resolve_mutation_path(const char *root, const char *name,
                                 char *path, size_t cap) {
    if (snprintf(path, cap, "%s/%s", root, name) >= (int)cap) return 400;
    // 主文件优先；只有备份的中断状态也保留原始名字。/ Prefer the main file; preserve spelling when only a backup remains.
    for (int pass = 0; pass < 2; ++pass) {
        DIR *dir = opendir(root);
        if (!dir) return 507;
        bool found = false;
        int result = 0;
        struct dirent *entry;
        while (errno = 0, (entry = readdir(dir)) != NULL) {
            const char *suffix = ".rename-backup";
            size_t len = strlen(entry->d_name), tail = pass ? strlen(suffix) : 0;
            if (len <= tail || len - tail > 255 || (pass && strcmp(entry->d_name + len - tail, suffix))) continue;
            char actual[256]; memcpy(actual, entry->d_name, len - tail); actual[len - tail] = 0;
            if (!ascii_name_equal(actual, name)) continue;
            if (found || snprintf(path, cap, "%s/%s", root, actual) >= (int)cap) { result = 400; break; }
            found = true;
        }
        if (!entry && errno) result = 507;
        if (closedir(dir)) result = 507;
        if (result || found) return result;
        if (!pass) {
            struct stat st;
            if (!stat(path, &st)) return 400;
            if (errno != ENOENT) return 507;
        }
    }
    struct stat st;
    if (!stat(path, &st)) return 400;
    if (errno != ENOENT) return 507;
    if (strlen(name) + strlen(".rename-backup") <= 255) {
        char backup[480];
        if (snprintf(backup, sizeof(backup), "%s.rename-backup", path) >= (int)sizeof(backup)) return 400;
        if (!stat(backup, &st)) return 400;
        if (errno != ENOENT) return 507;
    }
    return 0;
}

static int check_length(size_t total, size_t limit, uint64_t available) {
    if (!total) return 400;
    if (limit && total > limit) return 413;
    if (total > available) return 507;
    return 0;
}

static bool temporary_basename(const char *entry, const char *suffix, char name[121]) {
    size_t len = strlen(entry), tail = strlen(suffix);
    if (len <= tail || len - tail > 120 || strcmp(entry + len - tail, suffix)) return false;
    // 目录项已解码；重新百分号编码后复用校验，保留文件名里的字面百分号。
    // Directory entries are already decoded; encode before validation to preserve literal percent signs.
    static const char digits[] = "0123456789ABCDEF";
    char encoded[361];
    for (size_t i = 0; i < len - tail; ++i) {
        unsigned char c = (unsigned char)entry[i];
        encoded[i * 3] = '%'; encoded[i * 3 + 1] = digits[c >> 4]; encoded[i * 3 + 2] = digits[c & 15];
    }
    encoded[(len - tail) * 3] = 0;
    return decode_name(encoded, name) || decode_font_name(encoded, name) || decode_image_name(encoded, name);
}

// 屏保图片只认 JPEG/PNG 文件头；扩展名已由名字校验限定。/ Screensaver images must carry JPEG/PNG magic; names already restrict extensions.
static bool valid_image(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    unsigned char head[8] = {0};
    size_t n = fread(head, 1, sizeof(head), f);
    fclose(f);
    static const unsigned char png[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    return (n >= 3 && head[0] == 0xff && head[1] == 0xd8 && head[2] == 0xff) || (n == 8 && !memcmp(head, png, 8));
}

static int cleanup_interrupted(const char *root, unsigned *removed, unsigned *restored) {
    *removed = *restored = 0;
    // 先恢复缺失的旧书，再删未提交片段；不递归、不删除已有完整书或其备份。
    // Restore missing old books before removing uncommitted parts; never recurse or delete complete books or their backups.
    for (int pass = 0; pass < 2; ++pass) {
        DIR *dir = opendir(root);
        if (!dir) return -1;
        int result = 0;
        struct dirent *entry;
        while (errno = 0, (entry = readdir(dir)) != NULL) {
            char name[121], path[320], target[288];
            if (!temporary_basename(entry->d_name, pass ? ".part" : ".rename-backup", name)) continue;
            if (snprintf(path, sizeof(path), "%s/%s", root, entry->d_name) >= (int)sizeof(path) ||
                snprintf(target, sizeof(target), "%s/%s", root, name) >= (int)sizeof(target)) { result = -1; break; }
            struct stat st;
            if (stat(path, &st)) { result = -1; break; }
            if (!S_ISREG(st.st_mode)) continue;
            if (!pass) {
                if (!stat(target, &st)) continue;
                if (errno != ENOENT || rename(path, target)) { result = -1; break; }
                ++*restored;
            } else {
                if (remove(path)) { result = -1; break; }
                ++*removed;
            }
        }
        if (!entry && errno) result = -1;
        if (closedir(dir)) result = -1;
        if (result) return result;
    }
    return 0;
}

static int commit_file(const char *part, const char *path) {
    if (rename(part, path) == 0) return 0;
    // FatFs 不支持直接覆盖；保留旧书直至新文件成功就位。/ FatFs cannot replace directly; retain the old book until commit.
    if (errno != EEXIST && errno != EACCES) return -1;
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode)) return -1;
    char backup[320];
    if (snprintf(backup, sizeof(backup), "%s.rename-backup", path) >= (int)sizeof(backup)) return -1;
    if (!stat(backup, &st) || errno != ENOENT) return -1;
    if (rename(path, backup)) return -1;
    if (rename(part, path)) { rename(backup, path); return -1; }
    // 新书已提交；备份删除失败只能报告警告，不能跳过进度失效回调。
    // The new book is committed; failed backup removal is a warning and must not skip progress invalidation.
    return remove(backup) ? 1 : 0;
}

typedef int (*receive_cb_t)(void *, char *, size_t);
typedef void (*progress_cb_t)(size_t);
enum { TRANSFER_COMMITTED_BACKUP_RETAINED = 299 };
// AJie 提速：网络收到的小块（每次 1–6 KB）先攒满整个缓冲再一次写盘。写入偏移总是缓冲大小的整数倍，
// FatFs 走整扇区多块直写，不再每块经过 512 B 扇区窗口逐扇区单块写（那是 TF 卡上传慢的主因）。
// stdio 缓冲关掉，免得 newlib 再多拷一遍。
// AJie speed-up: small network reads (1–6 KB each) are gathered until the whole buffer is full and written
// at once. Write offsets are always multiples of the buffer size, so FatFs issues direct multi-sector writes
// instead of one single-block write per 512 B sector through its window (the main cause of slow TF uploads).
// stdio buffering is off so newlib does not copy the data again.
static int receive_file(const char *path, const char *part, size_t total, char *buf,
                        size_t cap, receive_cb_t recv, void *ctx, progress_cb_t progress) {
    FILE *f = fopen(part, "wb");
    if (!f) return 507;
    setvbuf(f, NULL, _IONBF, 0);
    int error = 0;
    size_t done = 0, fill = 0;
    while (done < total) {
        size_t room = cap - fill;
        size_t n = total - done < room ? total - done : room;
        int got = recv(ctx, buf + fill, n);
        if (got <= 0 || (size_t)got > n) { error = 408; break; }
        fill += (size_t)got;
        done += (size_t)got;
        if (fill == cap || done == total) {
            if (fwrite(buf, 1, fill, f) != fill) { error = 507; break; }
            fill = 0;
        }
        if (progress) progress(done);
    }
    if (fclose(f) != 0) error = 507;
    const char *ext = strrchr(path, '.');
    if (!error && ext && !strcasecmp(ext, ".ttf") && !valid_ttf(part)) error = 422;
    if (!error && is_image_name(path) && !valid_image(part)) error = 422;
    if (!error) {
        int committed = commit_file(part, path);
        if (committed < 0) error = 507;
        else if (committed > 0) return TRANSFER_COMMITTED_BACKUP_RETAINED;
    }
    if (error) remove(part);
    return error;
}

typedef int (*file_changed_cb_t)(const char *);
typedef struct {
    int status;
    bool changed, progress_cleanup_failed, storage_cleanup_failed;
} file_result_t;

static file_result_t changed_result(const char *path, file_changed_cb_t callback) {
    bool failed = callback && callback(path) != 0;
    return (file_result_t){.status = failed ? 500 : 200, .changed = true, .progress_cleanup_failed = failed};
}

static void record_file_change(unsigned *count, file_result_t result, bool retry) {
    if (result.changed || (retry && result.status == 200)) ++*count;
}

static int destination_status(const char *path, bool overwrite) {
    struct stat st;
    if (!stat(path, &st)) return !S_ISREG(st.st_mode) ? 400 : overwrite ? 0 : 409;
    return errno == ENOENT ? 0 : 507;
}

static file_result_t upload_managed(const char *path, const char *part, size_t total, size_t limit,
        uint64_t available, bool overwrite, char *buf, size_t cap, receive_cb_t recv, void *ctx,
        progress_cb_t progress, file_changed_cb_t changed) {
    int status = destination_status(path, overwrite);
    if (!status) status = check_length(total, limit, available);
    if (!status) status = receive_file(path, part, total, buf, cap, recv, ctx, progress);
    if (status && status != TRANSFER_COMMITTED_BACKUP_RETAINED) return (file_result_t){.status = status};
    file_result_t result = changed_result(path, changed);
    result.storage_cleanup_failed = status == TRANSFER_COMMITTED_BACKUP_RETAINED;
    return result;
}

static file_result_t delete_managed(const char *path, file_changed_cb_t changed) {
    struct stat st;
    bool exists = stat(path, &st) == 0;
    if (!exists && errno != ENOENT) return (file_result_t){.status = 507};
    if (exists && !S_ISREG(st.st_mode)) return (file_result_t){.status = 400};
    char backup[480];
    const char *name = strrchr(path, '/'); name = name ? name + 1 : path;
    // 后缀会超过文件名上限时不探测备份，避免长书名删除被ENAMETOOLONG阻止。
    // Skip impossible backup names so ENAMETOOLONG cannot prevent deleting a long book name.
    if (strlen(name) + strlen(".rename-backup") <= 255) {
        if (snprintf(backup, sizeof(backup), "%s.rename-backup", path) >= (int)sizeof(backup)) return (file_result_t){.status = 400};
        bool backed_up = stat(backup, &st) == 0;
        if (!backed_up && errno != ENOENT) return (file_result_t){.status = 507};
        if (backed_up) {
            if (!S_ISREG(st.st_mode)) return (file_result_t){.status = 400};
            if (exists) {
                if (remove(backup)) return (file_result_t){.status = 507};
            } else {
                if (rename(backup, path)) return (file_result_t){.status = 507};
                exists = true;
            }
        }
    }
    if (!exists) return (file_result_t){.status = 404};
    if (remove(path)) return (file_result_t){.status = 507};
    return changed_result(path, changed);
}

// 同目录改名：目标须不存在；旧路径与新路径都清阅读进度，避免旧进度被同名新书继承。
// Same-directory rename: the target must not exist; forget progress for both paths so no later same-named book inherits it.
static file_result_t rename_managed(const char *from, const char *to, file_changed_cb_t changed) {
    if (!strcmp(from, to)) return (file_result_t){.status = 409};
    struct stat st;
    if (stat(from, &st)) return (file_result_t){.status = errno == ENOENT ? 404 : 507};
    if (!S_ISREG(st.st_mode)) return (file_result_t){.status = 400};
    int status = destination_status(to, false);
    if (status) return (file_result_t){.status = status};
    // 主文件仍在时残留备份是旧版本；先删掉，免得下次启动按旧名恢复。
    // A leftover backup next to a present main file is an old version; drop it so startup cannot restore it under the old name.
    const char *base = strrchr(from, '/'); base = base ? base + 1 : from;
    if (strlen(base) + strlen(".rename-backup") <= 255) {
        char backup[480];
        if (snprintf(backup, sizeof(backup), "%s.rename-backup", from) >= (int)sizeof(backup)) return (file_result_t){.status = 400};
        if (!stat(backup, &st)) {
            if (!S_ISREG(st.st_mode)) return (file_result_t){.status = 400};
            if (remove(backup)) return (file_result_t){.status = 507};
        } else if (errno != ENOENT) return (file_result_t){.status = 507};
    }
    if (rename(from, to)) return (file_result_t){.status = 507};
    bool failed = false;
    if (changed) {
        failed = changed(from) != 0;
        if (changed(to) != 0) failed = true;
    }
    return (file_result_t){.status = failed ? 500 : 200, .changed = true, .progress_cleanup_failed = failed};
}

#define BOOK_LIST_PAGE_SIZE 16
#define BOOK_SORT_MAX 4096
enum { BOOK_SORT_NONE, BOOK_SORT_NAME, BOOK_SORT_TIME };
typedef struct { char name[256]; uint64_t size; int64_t mtime; } transfer_book_entry_t;
typedef struct {
    transfer_book_entry_t items[BOOK_LIST_PAGE_SIZE];
    size_t count, total;
    uint64_t bytes; ///< 全部匹配图书的总字节 / Total bytes of every matching book
} transfer_book_page_t;

static bool name_contains(const char *name, const char *query) {
    return read_pico_search_match(name, query);
}

static int list_books(const char *root, const char *query, size_t page, transfer_book_page_t *out) {
    memset(out, 0, sizeof(*out));
    if (page > SIZE_MAX / BOOK_LIST_PAGE_SIZE) return 400;
    DIR *dir = opendir(root);
    if (!dir) return 507;
    int status = 0;
    struct dirent *entry;
    while (errno = 0, (entry = readdir(dir)) != NULL) {
        char name[256], path[448];
        if (!raw_book_name(entry->d_name, name, sizeof(name)) || !name_contains(name, query)) continue;
        if (snprintf(path, sizeof(path), "%s/%s", root, name) >= (int)sizeof(path)) { status = 507; break; }
        struct stat st;
        if (stat(path, &st)) { status = 507; break; }
        if (!S_ISREG(st.st_mode) || st.st_size < 0) continue;
        size_t index = out->total++;
        out->bytes += (uint64_t)st.st_size;
        if (index >= page * BOOK_LIST_PAGE_SIZE && out->count < BOOK_LIST_PAGE_SIZE) {
            transfer_book_entry_t *item = &out->items[out->count++];
            strcpy(item->name, name); item->size = (uint64_t)st.st_size; item->mtime = (int64_t)st.st_mtime;
        }
    }
    if (!entry && errno) status = 507;
    if (closedir(dir)) status = 507;
    return status;
}

typedef struct { char *name; uint64_t size; int64_t mtime; } book_sort_item_t;

// 名称按 ASCII 不区分大小写、其余按 UTF-8 码点；时间新者在前，同刻按名称。
// Names compare ASCII case-insensitively and otherwise by UTF-8 code point; newest first by time, ties by name.
static int compare_book_name(const void *a, const void *b) {
    const char *x = ((const book_sort_item_t *)a)->name, *y = ((const book_sort_item_t *)b)->name;
    int c = strcasecmp(x, y);
    return c ? c : strcmp(x, y);
}

static int compare_book_time(const void *a, const void *b) {
    int64_t x = ((const book_sort_item_t *)a)->mtime, y = ((const book_sort_item_t *)b)->mtime;
    if (x != y) return x > y ? -1 : 1;
    return compare_book_name(a, b);
}

// 排序需整目录快照；超过上限退回目录顺序，保证列表总能返回。
// Sorting needs a whole-directory snapshot; beyond the cap fall back to directory order so listing always answers.
static int list_books_sorted(const char *root, const char *query, size_t page, int sort, transfer_book_page_t *out) {
    if (sort == BOOK_SORT_NONE) return list_books(root, query, page, out);
    memset(out, 0, sizeof(*out));
    if (page > SIZE_MAX / BOOK_LIST_PAGE_SIZE) return 400;
    DIR *dir = opendir(root);
    if (!dir) return 507;
    book_sort_item_t *items = NULL;
    size_t count = 0, cap = 0;
    int status = 0;
    bool overflow = false;
    struct dirent *entry;
    while (errno = 0, (entry = readdir(dir)) != NULL) {
        char name[256], path[448];
        if (!raw_book_name(entry->d_name, name, sizeof(name)) || !name_contains(name, query)) continue;
        if (snprintf(path, sizeof(path), "%s/%s", root, name) >= (int)sizeof(path)) { status = 507; break; }
        struct stat st;
        if (stat(path, &st)) { status = 507; break; }
        if (!S_ISREG(st.st_mode) || st.st_size < 0) continue;
        if (count == BOOK_SORT_MAX) { overflow = true; break; }
        if (count == cap) {
            size_t next = cap ? cap * 2 : 64;
            book_sort_item_t *grown = realloc(items, next * sizeof(*items));
            if (!grown) { status = 507; break; }
            items = grown; cap = next;
        }
        char *copy = strdup(name);
        if (!copy) { status = 507; break; }
        items[count++] = (book_sort_item_t){.name = copy, .size = (uint64_t)st.st_size, .mtime = (int64_t)st.st_mtime};
    }
    if (!status && !overflow && !entry && errno) status = 507;
    if (closedir(dir)) status = 507;
    if (!status && !overflow) {
        qsort(items, count, sizeof(*items), sort == BOOK_SORT_TIME ? compare_book_time : compare_book_name);
        out->total = count;
        for (size_t i = 0; i < count; ++i) out->bytes += items[i].size;
        for (size_t i = page * BOOK_LIST_PAGE_SIZE; i < count && out->count < BOOK_LIST_PAGE_SIZE; ++i) {
            transfer_book_entry_t *item = &out->items[out->count++];
            strcpy(item->name, items[i].name); item->size = items[i].size; item->mtime = items[i].mtime;
        }
    }
    for (size_t i = 0; i < count; ++i) free(items[i].name);
    free(items);
    if (overflow) return list_books(root, query, page, out);
    return status;
}

/* ---- 固件头校验 / Firmware header validation ---- */
// 应用镜像开头：镜像头 24 字节、首段头 8 字节，随后是 256 字节 esp_app_desc_t。
// An app image starts with the 24-byte image header and the 8-byte first segment header, then the 256-byte esp_app_desc_t.
#define FW_HEAD_BYTES 288
#define FW_DESC_OFFSET 32
enum { FW_OK, FW_EMPTY, FW_TOO_LARGE, FW_SHORT, FW_NOT_APP, FW_WRONG_CHIP, FW_NO_DESC, FW_WRONG_PROJECT };
typedef struct { char version[33], project[33]; } firmware_info_t;

static void fw_text(char out[33], const unsigned char *src) {
    size_t n = 0;
    while (n < 32 && src[n]) { out[n] = (char)(src[n] >= 32 && src[n] < 127 ? src[n] : '?'); ++n; }
    out[n] = 0;
}

// 纯函数：只看已收到的开头，不碰 flash。/ Pure: inspects only the received head, never touches flash.
static int firmware_check(const unsigned char *head, size_t have, size_t total, size_t capacity,
                          const char *project, unsigned chip_id, firmware_info_t *out) {
    memset(out, 0, sizeof(*out));
    if (!total) return FW_EMPTY;
    if (capacity && total > capacity) return FW_TOO_LARGE;
    if (total < FW_HEAD_BYTES || have < FW_HEAD_BYTES) return FW_SHORT;
    if (head[0] != 0xE9 || !head[1] || head[1] > 16) return FW_NOT_APP;
    if ((unsigned)(head[12] | head[13] << 8) != chip_id) return FW_WRONG_CHIP;
    const unsigned char *desc = head + FW_DESC_OFFSET;
    uint32_t magic = (uint32_t)desc[0] | (uint32_t)desc[1] << 8 | (uint32_t)desc[2] << 16 | (uint32_t)desc[3] << 24;
    if (magic != 0xABCD5432u) return FW_NO_DESC;
    fw_text(out->version, desc + 16); fw_text(out->project, desc + 48);
    if (strcmp(out->project, project)) return FW_WRONG_PROJECT;
    return FW_OK;
}

static int firmware_http_status(int code) {
    return code == FW_TOO_LARGE ? 413 : code == FW_EMPTY || code == FW_SHORT || code == FW_NOT_APP ? 400 : 422;
}

static const char *firmware_error_text(int code) {
    switch (code) {
    case FW_EMPTY: return "固件文件为空";
    case FW_TOO_LARGE: return "固件超过升级分区容量";
    case FW_SHORT: return "文件太小，不是完整的固件";
    case FW_NOT_APP: return "不是 ESP 应用固件（请选择编译产物里的 AJie.bin，不要选合并镜像或引导程序）";
    case FW_WRONG_CHIP: return "固件不是为 ESP32-S3 编译的";
    case FW_NO_DESC: return "固件缺少应用描述，无法识别版本";
    case FW_WRONG_PROJECT: return "这不是 AJie 固件，已拒绝";
    default: return "固件校验失败";
    }
}

/* ---- 倒数日字段 / Countdown fields ---- */
#define COUNTDOWN_MAX_ITEMS 12
#define COUNTDOWN_NAME_MAX 24
// 日期须为 YYYY-MM-DD 且是真实公历日（农历项同样按此格式存月日）。/ Dates must be real YYYY-MM-DD days (lunar items use the same shape).
static bool countdown_date_ok(const char *d) {
    if (!d || strlen(d) != 10 || d[4] != '-' || d[7] != '-') return false;
    for (int i = 0; i < 10; ++i) if (i != 4 && i != 7 && (d[i] < '0' || d[i] > '9')) return false;
    int y = (d[0] - '0') * 1000 + (d[1] - '0') * 100 + (d[2] - '0') * 10 + (d[3] - '0');
    int m = (d[5] - '0') * 10 + (d[6] - '0'), day = (d[8] - '0') * 10 + (d[9] - '0');
    static const int mdays[12] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (y < 1900 || y > 2199 || m < 1 || m > 12 || day < 1 || day > mdays[m - 1]) return false;
    return !(m == 2 && day == 29 && !((y % 4 == 0 && y % 100) || y % 400 == 0));
}

// 名字：1..24 字节、无控制字符的合法 UTF-8。/ Names: 1..24 bytes of valid UTF-8 without control characters.
static bool countdown_name_ok(const char *name) {
    size_t n = name ? strlen(name) : 0;
    if (!n || n > COUNTDOWN_NAME_MAX) return false;
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)name[i++];
        if (c < 32 || c == 127) return false;
        if (c < 128) continue;
        unsigned more = c >= 0xc2 && c <= 0xdf ? 1 : c >= 0xe0 && c <= 0xef ? 2 : c >= 0xf0 && c <= 0xf4 ? 3 : 0;
        if (!more) return false;
        while (more--) if (i == n || ((unsigned char)name[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

#ifndef READ_PICO_TRANSFER_HOST_TEST
#include "read_pico_transfer.h"
#include "transfer_policy.h"
#include "transfer_credentials_store.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_ota_ops.h"
#include "ajie_assets.h"
#include "esp_system.h"
#include "esp_random.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static read_pico_transfer_status_t s_status;
static read_pico_transfer_cfg_t s_cfg;
static char s_root[160];
static char s_font_root[160];
static char s_saver_root[160];
// 透明叠图屏保的图片目录：同一组接口加 dir=overlay 参数。/ Folder of the transparent-overlay saver images: same endpoints with dir=overlay.
#define TRANSFER_OVERLAY_DIR "/sdcard/.ajie/overlay"
static const char *image_root_for(const char *query) {
    char dir[12];
    if (s_saver_root[0] && query && httpd_query_key_value(query, "dir", dir, sizeof(dir)) == ESP_OK && !strcmp(dir, "overlay")) return TRANSFER_OVERLAY_DIR;
    return s_saver_root;
}
static httpd_handle_t s_http;
static esp_netif_t *s_netif;
static esp_event_handler_instance_t s_events, s_ip_events;
static bool s_wifi, s_started, s_loop_owned;
static char *s_buffer;
// 收发共用 I/O 缓冲（PSRAM，按 64 B 缓存行对齐）。64 KB 是 128 个扇区：上传每满一次写一次卡。
// Shared I/O buffer (PSRAM, 64 B cache-line aligned). 64 KB is 128 sectors: uploads hit the card once per fill.
#define TRANSFER_IO_BUF (64U * 1024U)
static bool s_stopping, s_upload_active;
static bool s_config_busy;
static transfer_connection_t s_connection;
static read_pico_transfer_hooks_t s_hooks;
static bool s_reboot_pending;
static esp_timer_handle_t s_restart_timer;
// AJie 升级码：每次开服随机生成，错 5 次后本次服务不再接受固件上传。/ AJie update code: random per service start;
// after 5 wrong tries firmware uploads are refused until the service restarts.
#define OTA_CODE_TRIES 5
static unsigned s_ota_fails;
extern const char upload_start[] asm("_binary_upload_html_start");
extern const char upload_end[] asm("_binary_upload_html_end");

void read_pico_transfer_get_status(read_pico_transfer_status_t *out) {
    if (!out) return;
    portENTER_CRITICAL(&s_lock); *out = s_status; portEXIT_CRITICAL(&s_lock);
}

static bool claim_config(void) {
    portENTER_CRITICAL(&s_lock);
    bool available = !s_config_busy;
    if (available) s_config_busy = true;
    portEXIT_CRITICAL(&s_lock);
    return available;
}

static void release_config(void) {
    portENTER_CRITICAL(&s_lock); s_config_busy = false; portEXIT_CRITICAL(&s_lock);
}

static void publish_credentials(const transfer_credentials_t *c) {
    portENTER_CRITICAL(&s_lock);
    s_status.wifi_configured = c && c->version == 1;
    memset(s_status.wifi_ssid, 0, sizeof(s_status.wifi_ssid));
    if (s_status.wifi_configured) memcpy(s_status.wifi_ssid, c->ssid, sizeof(s_status.wifi_ssid));
    portEXIT_CRITICAL(&s_lock);
}

esp_err_t read_pico_transfer_get_saved_wifi(char ssid[33], bool *configured) {
    if (!ssid || !configured) return ESP_ERR_INVALID_ARG;
    ssid[0] = 0; *configured = false;
    if (!claim_config()) return ESP_ERR_INVALID_STATE;
    transfer_credentials_t saved;
    esp_err_t err = load_credentials(&saved);
    if (err == ESP_OK && saved.version == 1) { memcpy(ssid, saved.ssid, 33); *configured = true; }
    clear_secret(&saved, sizeof(saved)); release_config();
    return err;
}

esp_err_t read_pico_transfer_save_wifi(const char *ssid, const char *password) {
    read_pico_transfer_status_t status;
    read_pico_transfer_get_status(&status);
    if (s_wifi || s_http || s_netif || status.state != READ_PICO_TRANSFER_STOPPED) return ESP_ERR_INVALID_STATE;
    transfer_credentials_t next;
    if (!credentials_from_text(ssid, password, &next)) return ESP_ERR_INVALID_ARG;
    if (!claim_config()) { clear_secret(&next, sizeof(next)); return ESP_ERR_INVALID_STATE; }
    esp_err_t err = store_credentials(&next);
    if (err == ESP_OK) {
        publish_credentials(&next);
        ESP_LOGI("transfer", "wifi saved configured=1");
    }
    clear_secret(&next, sizeof(next)); release_config(); return err;
}

esp_err_t read_pico_transfer_scan_wifi(read_pico_transfer_network_t out[READ_PICO_TRANSFER_SCAN_MAX], size_t *count) {
    if (!out || !count) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out) * READ_PICO_TRANSFER_SCAN_MAX); *count = 0;
    read_pico_transfer_status_t status;
    read_pico_transfer_get_status(&status);
    if (s_wifi || s_http || s_netif || status.state != READ_PICO_TRANSFER_STOPPED) return ESP_ERR_INVALID_STATE;
    bool loop_owned = false, initialized = false, started = false;
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) return err;
    err = esp_event_loop_create_default();
    if (err == ESP_OK) loop_owned = true;
    else if (err != ESP_ERR_INVALID_STATE) return err;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init); if (err != ESP_OK) goto cleanup;
    initialized = true;
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM); if (err != ESP_OK) goto cleanup;
    err = esp_wifi_set_mode(WIFI_MODE_STA); if (err != ESP_OK) goto cleanup;
    // 仅驱动扫描，不创建STA网络接口或注册自动连接回调。/ Driver-only scan: no STA netif or automatic-connect callback.
    err = esp_wifi_start(); if (err != ESP_OK) goto cleanup;
    started = true;
    wifi_scan_config_t scan = {.show_hidden = false, .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active = {.min = 100, .max = 200}};
    err = esp_wifi_scan_start(&scan, true); if (err != ESP_OK) goto cleanup;
    uint16_t found = 0;
    err = esp_wifi_scan_get_ap_num(&found); if (err != ESP_OK) goto cleanup;
    for (uint16_t i = 0; i < found; ++i) {
        wifi_ap_record_t ap;
        err = esp_wifi_scan_get_ap_record(&ap); if (err != ESP_OK) goto cleanup;
        read_pico_transfer_network_t item = {.rssi = ap.rssi, .authmode = (uint8_t)ap.authmode,
            .requires_password = ap.authmode != WIFI_AUTH_OPEN && ap.authmode != WIFI_AUTH_OWE};
        memcpy(item.ssid, ap.ssid, sizeof(item.ssid) - 1);
        item.supported = ap.authmode == WIFI_AUTH_OPEN || ap.authmode == WIFI_AUTH_WPA2_PSK ||
            ap.authmode == WIFI_AUTH_WPA_WPA2_PSK || ap.authmode == WIFI_AUTH_WPA3_PSK ||
            ap.authmode == WIFI_AUTH_WPA2_WPA3_PSK;
        scan_offer(out, count, &item);
    }
cleanup:
    if (started) { esp_wifi_scan_stop(); esp_wifi_clear_ap_list(); }
    if (started) {
        esp_err_t stop_err = esp_wifi_stop();
        if (err == ESP_OK && stop_err != ESP_OK) err = stop_err;
    }
    if (initialized) {
        esp_err_t deinit_err = esp_wifi_deinit();
        if (err == ESP_OK && deinit_err != ESP_OK) err = deinit_err;
    }
    if (loop_owned) {
        esp_err_t loop_err = esp_event_loop_delete_default();
        if (err == ESP_OK && loop_err != ESP_OK) err = loop_err;
    }
    if (err != ESP_OK) { memset(out, 0, sizeof(*out) * READ_PICO_TRANSFER_SCAN_MAX); *count = 0; }
    ESP_LOGI("transfer", "wifi scan result=%s count=%u", esp_err_to_name(err), (unsigned)*count);
    return err;
}

esp_err_t read_pico_transfer_forget_wifi(void) {
    read_pico_transfer_status_t status;
    read_pico_transfer_get_status(&status);
    if (status.state == READ_PICO_TRANSFER_UPLOADING ||
        (status.state != READ_PICO_TRANSFER_STOPPED && status.mode == READ_PICO_TRANSFER_MODE_STA)) return ESP_ERR_INVALID_STATE;
    if (!claim_config()) return ESP_ERR_INVALID_STATE;
    esp_err_t err = store_credentials(NULL);
    if (err == ESP_OK) {
        publish_credentials(NULL);
        ESP_LOGI("transfer", "wifi saved configured=0");
    }
    release_config(); return err;
}

static void set_error(esp_err_t err) {
    portENTER_CRITICAL(&s_lock);
    if (s_status.mode == READ_PICO_TRANSFER_MODE_STA && s_connection.failed) err = ESP_ERR_TIMEOUT;
    s_status.last_error = err;
    s_status.state = err == ESP_OK ? (s_status.network_ready ? READ_PICO_TRANSFER_READY : READ_PICO_TRANSFER_STARTING) : READ_PICO_TRANSFER_ERROR;
    portEXIT_CRITICAL(&s_lock);
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    int64_t now = esp_timer_get_time() / 1000;
    bool disconnected = false;
    portENTER_CRITICAL(&s_lock);
    if (!s_stopping && base == WIFI_EVENT) {
        if (id == WIFI_EVENT_AP_STACONNECTED) s_status.sta_count++;
        if (id == WIFI_EVENT_AP_STADISCONNECTED && s_status.sta_count) s_status.sta_count--;
        if (s_status.mode == READ_PICO_TRANSFER_MODE_STA && id == WIFI_EVENT_STA_DISCONNECTED) {
            disconnected = true;
            connection_lost(&s_connection, now);
            s_status.network_ready = false; s_status.url[0] = 0;
            if (s_status.state != READ_PICO_TRANSFER_UPLOADING && !s_connection.failed)
                s_status.state = READ_PICO_TRANSFER_STARTING;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    if (disconnected) {
        const wifi_event_sta_disconnected_t *event = data;
        ESP_LOGW("transfer", "sta disconnected reason=%u", event ? (unsigned)event->reason : 0);
    }
}

static void ip_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg; (void)base;
    if (id == IP_EVENT_STA_LOST_IP) {
        int64_t now = esp_timer_get_time() / 1000;
        portENTER_CRITICAL(&s_lock);
        bool reconnect = !s_stopping && !s_connection.failed;
        if (reconnect) {
            connection_lost(&s_connection, now);
            s_status.network_ready = false; s_status.url[0] = 0;
            if (s_status.state != READ_PICO_TRANSFER_UPLOADING) s_status.state = READ_PICO_TRANSFER_STARTING;
        }
        portEXIT_CRITICAL(&s_lock);
        if (reconnect) {
            ESP_LOGW("transfer", "sta lost IP");
            esp_wifi_disconnect();
        }
        return;
    }
    if (id != IP_EVENT_STA_GOT_IP) return;
    ip_event_got_ip_t *event = data;
    if (event->esp_netif != s_netif) return;
    char url[64]; snprintf(url, sizeof(url), "http://" IPSTR, IP2STR(&event->ip_info.ip));
    portENTER_CRITICAL(&s_lock);
    bool accepted = !s_stopping && !s_connection.failed;
    if (accepted) {
        s_connection.online = true; s_connection.pending = false;
        s_status.network_ready = true; strcpy(s_status.url, url);
        s_status.last_error = ESP_OK;
        if (s_status.state != READ_PICO_TRANSFER_UPLOADING) s_status.state = READ_PICO_TRANSFER_READY;
    }
    portEXIT_CRITICAL(&s_lock);
    if (accepted) ESP_LOGI("transfer", "sta ready url=%s", url);
}

void read_pico_transfer_service_poll(void) {
    if (!s_started || s_cfg.mode != READ_PICO_TRANSFER_MODE_STA) return;
    int64_t now = esp_timer_get_time() / 1000;
    portENTER_CRITICAL(&s_lock);
    int action = s_stopping ? 0 : connection_poll(&s_connection, now);
    unsigned attempts = s_connection.attempts;
    if (action < 0) {
        s_status.network_ready = false; s_status.url[0] = 0;
        if (s_status.state != READ_PICO_TRANSFER_UPLOADING) s_status.state = READ_PICO_TRANSFER_ERROR;
        s_status.last_error = ESP_ERR_TIMEOUT;
    }
    portEXIT_CRITICAL(&s_lock);
    if (action < 0) {
        ESP_LOGW("transfer", "sta connection timeout attempts=%u", attempts);
        esp_wifi_disconnect();
    }
    if (action == 1) {
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) {
            portENTER_CRITICAL(&s_lock);
            connection_lost(&s_connection, now); s_status.last_error = err;
            portEXIT_CRITICAL(&s_lock);
        }
    }
}

// AJie：早早拒绝的请求，先把不大的请求体读掉再回包；否则浏览器还在发送时连接被关，只看到“连接中断”，读不到 JSON 原因。
// 超过 1 MiB 的不读（太慢），靠网页上传前的容量/大小预检避免。
// AJie: for a request rejected early, drain a modest body before replying; otherwise the connection closes while the browser
// is still sending and it only sees a network error instead of the JSON reason. Bodies over 1 MiB are not drained (too slow);
// the page pre-checks size and free space before uploading to avoid that case.
static void drain_request_body(httpd_req_t *req) {
    if (req->content_len == 0 || req->content_len > (1U << 20)) return;
    char scratch[512];
    size_t guard = 0;
    for (;;) {
        int got = httpd_req_recv(req, scratch, sizeof(scratch));
        if (got <= 0) break;
        if (++guard > 4096) break;
    }
}

static esp_err_t respond_error(httpd_req_t *req, int code) {
    ESP_LOGW("transfer", "request failed status=%d", code);
    if (code == 400 || code == 409 || code == 413 || code == 415 || code == 507) drain_request_body(req);
    const char *status = code == 415 ? "415 Unsupported Media Type" : code == 422 ? "422 Unprocessable Content" : code == 413 ? "413 Content Too Large" : code == 507 ? "507 Insufficient Storage" :
                         code == 408 ? "408 Request Timeout" : code == 409 ? "409 Conflict" :
                         code == 404 ? "404 Not Found" : code == 500 ? "500 Internal Server Error" : "400 Bad Request";
    const char *body = code == 415 ? "{\"error\":\"不支持的文件格式：图书支持 TXT / EPUB / MOBI / AZW3 / FB2 / HTML / MD / RTF / DOCX / PDF / CBZ，也可传 ZIP 压缩包\",\"code\":\"format\"}" :
                       code == 422 ? "{\"error\":\"字体校验失败，需要完整的 TrueType TTF（不支持 OTF/CFF、TTC 或 WOFF）\"}" :
                       code == 413 ? "{\"error\":\"文件超过单文件上限\",\"code\":\"size\"}" :
                       code == 507 ? "{\"error\":\"存储空间不足或写入失败\",\"code\":\"space\"}" :
                       code == 408 ? "{\"error\":\"连接中断或接收超时，请重试\",\"code\":\"timeout\"}" :
                       code == 409 ? "{\"error\":\"同名文件已存在，请明确选择替换或跳过\",\"conflict\":true,\"code\":\"conflict\"}" :
                       code == 404 ? "{\"error\":\"文件不存在\"}" :
                       code == 500 ? "{\"error\":\"操作失败，请重试\"}" : "{\"error\":\"文件名或请求无效，请检查文件名和格式（字体仅 TTF，屏保仅 JPG/PNG）\",\"code\":\"name\"}";
    set_error(code == 408 ? ESP_ERR_TIMEOUT : code == 507 ? ESP_FAIL : ESP_ERR_INVALID_ARG);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_sendstr(req, body);
    // 未消费的请求体不得被解析为下一个请求。/ Never parse an unread body as the next request.
    return ESP_FAIL;
}

static esp_err_t index_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, upload_start, upload_end - upload_start - 1);
}

static esp_err_t info_handler(httpd_req_t *req) {
    read_pico_transfer_status_t status;
    read_pico_transfer_get_status(&status);
    cJSON *json = cJSON_CreateObject();
    if (!json) return ESP_ERR_NO_MEM;
    cJSON_AddBoolToObject(json, "is_flash", s_cfg.is_flash);
    cJSON_AddNumberToObject(json, "free_bytes", (double)s_cfg.free_bytes_cb(s_cfg.free_bytes_ctx));
    cJSON_AddNumberToObject(json, "file_limit", (double)s_cfg.file_limit);
    cJSON_AddStringToObject(json, "mode", status.mode == READ_PICO_TRANSFER_MODE_AP ? "ap" : "sta");
    cJSON_AddBoolToObject(json, "wifi_configured", status.wifi_configured);
    cJSON_AddStringToObject(json, "wifi_ssid", status.wifi_ssid);
    cJSON_AddStringToObject(json, "root", s_root);
    cJSON_AddBoolToObject(json, "fonts_enabled", s_font_root[0] != 0);
    cJSON_AddStringToObject(json, "font_root", s_font_root);
    cJSON_AddNumberToObject(json, "font_limit", TRANSFER_FONT_MAX);
    cJSON_AddBoolToObject(json, "screensaver_enabled", s_saver_root[0] != 0);
    cJSON_AddStringToObject(json, "screensaver_root", s_saver_root);
    cJSON_AddNumberToObject(json, "screensaver_limit", TRANSFER_SAVER_MAX);
    const esp_app_desc_t *app = esp_app_get_description();
    cJSON_AddStringToObject(json, "firmware", app->project_name);
    cJSON_AddStringToObject(json, "version", app->version);
    // AJie：资源镜像缺失时网页自动切到“设备”页提示上传。/ AJie: with assets missing the page jumps to the device tab.
    cJSON_AddBoolToObject(json, "assets_ok", ajie_assets_ready());
    // 容量取根目录所在挂载点；查询失败只省略字段。/ Capacity comes from the root's mount point; failures just omit the field.
    char mount[40] = {0};
    const char *slash = strchr(s_root + 1, '/');
    size_t mount_len = slash ? (size_t)(slash - s_root) : strlen(s_root);
    uint64_t total_bytes = 0, fat_free = 0;
    if (mount_len < sizeof(mount)) {
        memcpy(mount, s_root, mount_len);
        if (esp_vfs_fat_info(mount, &total_bytes, &fat_free) == ESP_OK && total_bytes)
            cJSON_AddNumberToObject(json, "total_bytes", (double)total_bytes);
    }
    char *body = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (!body) return ESP_ERR_NO_MEM;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, body);
    cJSON_free(body); return err;
}

static esp_err_t wifi_response(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_status(req, status);
    httpd_resp_sendstr(req, body);
    return ESP_FAIL;
}

static bool management_request(httpd_req_t *req) {
    char origin[96], host[64], host_port[72], origin_port[72];
    read_pico_transfer_status_t status;
    read_pico_transfer_get_status(&status);
    if (!status.network_ready || strncmp(status.url, "http://", 7)) return false;
    snprintf(host_port, sizeof(host_port), "%.56s:80", status.url + 7);
    snprintf(origin_port, sizeof(origin_port), "%.63s:80", status.url);
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK ||
        (strcmp(host, status.url + 7) && strcmp(host, host_port))) return false;
    if (httpd_req_get_hdr_value_len(req, "Origin")) {
        if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK ||
            (strcmp(origin, status.url) && strcmp(origin, origin_port))) return false;
    }
    return true;
}

static bool provisioning_request(httpd_req_t *req) {
    if (s_cfg.mode != READ_PICO_TRANSFER_MODE_AP || !management_request(req)) return false;
    char content_type[80];
    return httpd_req_get_hdr_value_str(req, "Content-Type", content_type, sizeof(content_type)) == ESP_OK &&
        !strncasecmp(content_type, "application/json", 16) &&
        (!content_type[16] || content_type[16] == ';' || content_type[16] == ' ');
}

static bool receive_stopped(void *ctx) {
    (void)ctx;
    portENTER_CRITICAL(&s_lock); bool stopping = s_stopping; portEXIT_CRITICAL(&s_lock);
    return stopping;
}

static int64_t receive_now(void *ctx) { (void)ctx; return esp_timer_get_time() / 1000; }
static int receive_body(void *ctx, char *buf, size_t n) { return httpd_req_recv(ctx, buf, n); }

static esp_err_t wifi_handler(httpd_req_t *req) {
    if (!provisioning_request(req))
        return wifi_response(req, "403 Forbidden", "{\"error\":\"请在设备热点页面配置网络\"}");
    if (req->method == HTTP_DELETE) {
        if (req->content_len) return wifi_response(req, "400 Bad Request", "{\"error\":\"遗忘请求不应包含正文\"}");
        esp_err_t err = read_pico_transfer_forget_wifi();
        return wifi_response(req, err == ESP_OK ? "200 OK" : "500 Internal Server Error",
            err == ESP_OK ? "{\"ok\":true}" : "{\"error\":\"无法遗忘网络，请重试\"}");
    }
    if (!req->content_len || req->content_len > 256)
        return wifi_response(req, "400 Bad Request", "{\"error\":\"网络配置正文长度无效\"}");
    char body[257] = {0};
    if (!receive_credentials_body(body, req->content_len, receive_body, receive_stopped, receive_now, req)) {
        clear_secret(body, sizeof(body));
        return wifi_response(req, "408 Request Timeout", "{\"error\":\"接收配置超时，请重试\"}");
    }
    transfer_credentials_t next;
    bool valid = parse_credentials(body, req->content_len, &next);
    clear_secret(body, sizeof(body));
    if (!valid) return wifi_response(req, "400 Bad Request", "{\"error\":\"SSID须为1至32字节；密码留空，或8至63个ASCII字符、64位十六进制密钥\"}");
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (claim_config()) {
        err = store_credentials(&next);
        if (err == ESP_OK) {
            publish_credentials(&next);
            ESP_LOGI("transfer", "wifi saved configured=1");
        }
        release_config();
    }
    clear_secret(&next, sizeof(next));
    return wifi_response(req, err == ESP_OK ? "200 OK" : "500 Internal Server Error",
        err == ESP_OK ? "{\"ok\":true}" : "{\"error\":\"保存网络失败，原配置未主动清除，请重试\"}");
}

static int receive_http(void *ctx, char *buf, size_t n) {
    portENTER_CRITICAL(&s_lock); bool stopping = s_stopping; portEXIT_CRITICAL(&s_lock);
    if (stopping) return -1;
    return httpd_req_recv(ctx, buf, n);
}

static void upload_progress(size_t n) {
    portENTER_CRITICAL(&s_lock); s_status.cur_bytes = n; portEXIT_CRITICAL(&s_lock);
}

static bool decode_query(const char *src, char out[121]) {
    size_t n = 0;
    while (*src) {
        unsigned char c = (unsigned char)*src++;
        if (c == '%') {
            if (!src[0] || !src[1]) return false;
            int a = hex_value(src[0]), b = hex_value(src[1]);
            if (a < 0 || b < 0) return false;
            c = (unsigned char)((a << 4) | b); src += 2;
        }
        if (!c || n == 64) return false;
        out[n++] = (char)c;
    }
    out[n] = 0; return true;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *json) {
    if (!json) return ESP_ERR_NO_MEM;
    char *body = cJSON_PrintUnformatted(json); cJSON_Delete(json);
    if (!body) return ESP_ERR_NO_MEM;
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, body); cJSON_free(body); return err;
}

static esp_err_t file_response(httpd_req_t *req, file_result_t result, bool deletion, const char *path) {
    if (result.progress_cleanup_failed || result.storage_cleanup_failed) {
        set_error(result.progress_cleanup_failed ? ESP_FAIL : ESP_OK);
        cJSON *json = cJSON_CreateObject();
        if (!json) return ESP_ERR_NO_MEM;
        const char *name = strrchr(path, '/');
        cJSON_AddStringToObject(json, "name", name ? name + 1 : path);
        cJSON_AddBoolToObject(json, deletion ? "deleted" : "committed", true);
        cJSON_AddBoolToObject(json, "ok", !result.progress_cleanup_failed);
        if (result.progress_cleanup_failed) {
            cJSON_AddBoolToObject(json, "progress_cleanup_failed", true);
            cJSON_AddStringToObject(json, "error", deletion ? "文件已删除，但阅读进度清理失败；请重试清理进度" :
                "文件已保存，但旧阅读进度清理失败；请重试清理进度");
            httpd_resp_set_status(req, "500 Internal Server Error");
        }
        if (result.storage_cleanup_failed) {
            cJSON_AddBoolToObject(json, "storage_cleanup_failed", true);
            cJSON_AddStringToObject(json, "warning", "文件已保存，旧文件备份清理失败；备份已保留，请勿重复上传");
            ESP_LOGW("transfer", "committed with retained backup");
        }
        return send_json(req, json);
    }
    if (result.status != 200) return respond_error(req, result.status);
    set_error(ESP_OK);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t books_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    char query[1024] = {0}, encoded[766], name[256] = {0}, path[448];
    if (httpd_req_get_url_query_len(req) && httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) return respond_error(req, 400);
    esp_err_t name_err = httpd_query_key_value(query, "name", encoded, sizeof(encoded));
    if (name_err != ESP_OK && name_err != ESP_ERR_NOT_FOUND) return respond_error(req, 400);
    bool named = name_err == ESP_OK;
    if (named && !decode_name_limit(encoded, name, sizeof(name))) return respond_error(req, 400);
    snprintf(path, sizeof(path), "%s/%s", s_root, name);
    if (req->method == HTTP_GET) {
        cJSON *json = cJSON_CreateObject();
        if (!json) return ESP_ERR_NO_MEM;
        cJSON_AddStringToObject(json, "root", s_root);
        cJSON_AddStringToObject(json, "root_label", s_cfg.is_flash ? "内置存储" : "TF 卡");
        if (named) {
            struct stat st;
            if (stat(path, &st)) {
                int result = errno == ENOENT ? 404 : 507; cJSON_Delete(json);
                if (result == 404) return wifi_response(req, "404 Not Found", "{\"error\":\"图书不存在\"}");
                return respond_error(req, result);
            }
            if (!S_ISREG(st.st_mode)) { cJSON_Delete(json); return respond_error(req, 400); }
            cJSON *item = cJSON_AddObjectToObject(json, "item");
            cJSON_AddStringToObject(item, "name", name); cJSON_AddNumberToObject(item, "size", (double)st.st_size);
        } else {
            char search[121] = {0}, page_text[16] = "0";
            esp_err_t search_err = httpd_query_key_value(query, "q", encoded, sizeof(encoded));
            if ((search_err != ESP_OK && search_err != ESP_ERR_NOT_FOUND) || (search_err == ESP_OK && !decode_query(encoded, search))) {
                cJSON_Delete(json); return respond_error(req, 400);
            }
            esp_err_t page_err = httpd_query_key_value(query, "page", page_text, sizeof(page_text));
            if (page_err != ESP_OK && page_err != ESP_ERR_NOT_FOUND) { cJSON_Delete(json); return respond_error(req, 400); }
            char *end; unsigned long page = strtoul(page_text, &end, 10);
            if (!page_text[0] || *end || page_text[0] == '-' || page > 1000000) { cJSON_Delete(json); return respond_error(req, 400); }
            // 可选排序 name/time；缺省保持目录顺序。/ Optional name/time sort; absent keeps directory order.
            char sort_text[8] = {0};
            esp_err_t sort_err = httpd_query_key_value(query, "sort", sort_text, sizeof(sort_text));
            if (sort_err != ESP_OK && sort_err != ESP_ERR_NOT_FOUND) { cJSON_Delete(json); return respond_error(req, 400); }
            int sort = !strcmp(sort_text, "name") ? BOOK_SORT_NAME : !strcmp(sort_text, "time") ? BOOK_SORT_TIME : BOOK_SORT_NONE;
            transfer_book_page_t *entries = calloc(1, sizeof(*entries));
            if (!entries) { cJSON_Delete(json); return ESP_ERR_NO_MEM; }
            int result = list_books_sorted(s_root, search, page, sort, entries);
            if (result) { free(entries); cJSON_Delete(json); return respond_error(req, result); }
            cJSON_AddNumberToObject(json, "page", page); cJSON_AddNumberToObject(json, "total", entries->total);
            cJSON_AddNumberToObject(json, "pages", (entries->total + BOOK_LIST_PAGE_SIZE - 1) / BOOK_LIST_PAGE_SIZE);
            cJSON_AddNumberToObject(json, "bytes", (double)entries->bytes);
            cJSON *items = cJSON_AddArrayToObject(json, "items");
            for (size_t i = 0; i < entries->count; ++i) {
                cJSON *item = cJSON_CreateObject(); cJSON_AddItemToArray(items, item);
                cJSON_AddStringToObject(item, "name", entries->items[i].name); cJSON_AddNumberToObject(item, "size", (double)entries->items[i].size);
                cJSON_AddNumberToObject(item, "mtime", (double)entries->items[i].mtime);
            }
            free(entries);
        }
        return send_json(req, json);
    }
    if (!named || req->content_len) return respond_error(req, 400);
    char action[32];
    bool has_action = req->method == HTTP_POST && httpd_query_key_value(query, "action", action, sizeof(action)) == ESP_OK;
    bool retry = has_action && !strcmp(action, "retry_progress");
    bool renaming = has_action && !strcmp(action, "rename");
    if (req->method != HTTP_DELETE && !retry && !renaming) return respond_error(req, 400);
    int resolved = resolve_mutation_path(s_root, name, path, sizeof(path));
    if (resolved) return respond_error(req, resolved);
    // 改名：新名须是合法图书名且扩展名不变；目标同样解析真实拼写以拒绝别名。
    // Rename: the new name must be a valid book name with the same extension; resolve its spelling too to reject aliases.
    char to_encoded[361], to_name[121], to_path[448];
    if (renaming) {
        if (httpd_query_key_value(query, "to", to_encoded, sizeof(to_encoded)) != ESP_OK || !decode_name(to_encoded, to_name))
            return respond_error(req, 400);
        if (strcasecmp(strrchr(name, '.'), strrchr(to_name, '.')))
            return wifi_response(req, "400 Bad Request", "{\"error\":\"改名不能修改扩展名\"}");
        resolved = resolve_mutation_path(s_root, to_name, to_path, sizeof(to_path));
        if (resolved) return respond_error(req, resolved);
    }
    portENTER_CRITICAL(&s_lock);
    bool accepted = admission_begin(s_stopping, &s_upload_active);
    portEXIT_CRITICAL(&s_lock);
    if (!accepted) return wifi_response(req, "409 Conflict", "{\"error\":\"正在上传或切换网络，请稍后重试\"}");
    file_result_t result = retry ? (file_result_t){.status = !s_cfg.file_changed_cb || s_cfg.file_changed_cb(path) == ESP_OK ? 200 : 500} :
        renaming ? rename_managed(path, to_path, s_cfg.file_changed_cb) : delete_managed(path, s_cfg.file_changed_cb);
    portENTER_CRITICAL(&s_lock);
    record_file_change(&s_status.changed_count, result, retry);
    s_upload_active = false;
    portEXIT_CRITICAL(&s_lock);
    if (renaming) {
        if (result.status == 409) return wifi_response(req, "409 Conflict", "{\"error\":\"已有同名图书，请换一个名字\",\"conflict\":true}");
        if (result.status == 404) return wifi_response(req, "404 Not Found", "{\"error\":\"图书不存在\"}");
        if (result.status == 200 && !result.progress_cleanup_failed) {
            set_error(ESP_OK);
            cJSON *json = cJSON_CreateObject();
            if (!json) return ESP_ERR_NO_MEM;
            cJSON_AddBoolToObject(json, "ok", true);
            cJSON_AddStringToObject(json, "name", strrchr(to_path, '/') + 1);
            return send_json(req, json);
        }
        return file_response(req, result, false, to_path);
    }
    return file_response(req, result, true, path);
}

/* ---- 下载与屏保 / Downloads and screensaver images ---- */
// 流式发送整个文件；占用文件操作准入，停服时中断。/ Stream a whole file under file-operation admission; abort when stopping.
static esp_err_t serve_file(httpd_req_t *req, const char *path, const char *type, const char *disposition) {
    struct stat st;
    if (stat(path, &st)) {
        if (errno == ENOENT) return wifi_response(req, "404 Not Found", "{\"error\":\"文件不存在\"}");
        return respond_error(req, 507);
    }
    if (!S_ISREG(st.st_mode)) return respond_error(req, 400);
    portENTER_CRITICAL(&s_lock);
    bool accepted = admission_begin(s_stopping, &s_upload_active);
    portEXIT_CRITICAL(&s_lock);
    if (!accepted) return wifi_response(req, "409 Conflict", "{\"error\":\"正在上传或切换网络，请稍后重试\"}");
    FILE *f = fopen(path, "rb");
    esp_err_t err = ESP_OK;
    if (f) {
        httpd_resp_set_type(req, type);
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        if (disposition) httpd_resp_set_hdr(req, "Content-Disposition", disposition);
        size_t n;
        while ((n = fread(s_buffer, 1, 16384, f)) > 0) {
            if (receive_stopped(NULL)) { err = ESP_FAIL; break; }
            err = httpd_resp_send_chunk(req, s_buffer, n);
            if (err != ESP_OK) break;
        }
        if (err == ESP_OK && ferror(f)) err = ESP_FAIL;
        fclose(f);
        // 中途失败返回错误让服务器关闭连接，浏览器得到截断而非错误文件。
        // Mid-stream failure returns an error so the server closes the socket: the browser sees truncation, not a wrong file.
        if (err == ESP_OK) err = httpd_resp_send_chunk(req, NULL, 0);
        if (err != ESP_OK) ESP_LOGW("transfer", "send file failed: %s", esp_err_to_name(err));
    }
    portENTER_CRITICAL(&s_lock); s_upload_active = false; portEXIT_CRITICAL(&s_lock);
    if (!f) return respond_error(req, 507);
    return err;
}

static esp_err_t download_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    char query[1024] = {0}, encoded[766], name[256], path[448];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "name", encoded, sizeof(encoded)) != ESP_OK ||
        !decode_name_limit(encoded, name, sizeof(name))) return respond_error(req, 400);
    int resolved = resolve_mutation_path(s_root, name, path, sizeof(path));
    if (resolved) return respond_error(req, resolved);
    // RFC 6266：ASCII 回退名加 UTF-8 百分号编码原名。/ RFC 6266: ASCII fallback plus the percent-encoded UTF-8 name.
    const char *actual = strrchr(path, '/') + 1;
    static const char digits[] = "0123456789ABCDEF";
    char disposition[1100];
    size_t at = (size_t)snprintf(disposition, sizeof(disposition), "attachment; filename=\"");
    for (const unsigned char *p = (const unsigned char *)actual; *p && at < 300; ++p)
        disposition[at++] = (*p < 128 && *p != '"' && *p != '\\' && *p != '%') ? (char)*p : '_';
    at += (size_t)snprintf(disposition + at, sizeof(disposition) - at, "\"; filename*=UTF-8''");
    for (const unsigned char *p = (const unsigned char *)actual; *p && at + 4 < sizeof(disposition); ++p) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || strchr("-._~", *p)) disposition[at++] = (char)*p;
        else { disposition[at++] = '%'; disposition[at++] = digits[*p >> 4]; disposition[at++] = digits[*p & 15]; }
    }
    disposition[at] = 0;
    return serve_file(req, path, "application/octet-stream", disposition);
}

static esp_err_t saver_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    if (!s_saver_root[0]) return wifi_response(req, "409 Conflict", "{\"error\":\"屏保图片需要 TF 卡，请挂载后重新进入传书\"}");
    char query[512] = {0}, encoded[361], name[121], path[288];
    if (httpd_req_get_url_query_len(req) && httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) return respond_error(req, 400);
    esp_err_t name_err = httpd_query_key_value(query, "name", encoded, sizeof(encoded));
    if (name_err != ESP_OK && name_err != ESP_ERR_NOT_FOUND) return respond_error(req, 400);
    const char *root = image_root_for(query);
    bool named = name_err == ESP_OK;
    if (named && !decode_image_name(encoded, name)) return respond_error(req, 400);
    if (req->method == HTTP_GET && !named) {
        cJSON *json = cJSON_CreateObject();
        if (!json) return ESP_ERR_NO_MEM;
        cJSON_AddStringToObject(json, "root", root);
        cJSON_AddNumberToObject(json, "limit", TRANSFER_SAVER_MAX);
        cJSON *items = cJSON_AddArrayToObject(json, "items");
        unsigned total = 0;
        DIR *dir = opendir(root);
        // 目录尚未创建等同空列表。/ A directory not yet created is an empty list.
        if (!dir && errno != ENOENT) { cJSON_Delete(json); return respond_error(req, 507); }
        struct dirent *entry;
        while (dir && (entry = readdir(dir)) != NULL) {
            char item_name[121], item_path[288];
            if (!raw_name_kind(entry->d_name, item_name, sizeof(item_name), NAME_IMAGE)) continue;
            if (snprintf(item_path, sizeof(item_path), "%s/%s", root, item_name) >= (int)sizeof(item_path)) continue;
            struct stat st;
            if (stat(item_path, &st) || !S_ISREG(st.st_mode) || st.st_size < 0) continue;
            if (++total > 300) continue;
            cJSON *item = cJSON_CreateObject(); cJSON_AddItemToArray(items, item);
            cJSON_AddStringToObject(item, "name", item_name); cJSON_AddNumberToObject(item, "size", (double)st.st_size);
        }
        if (dir) closedir(dir);
        cJSON_AddNumberToObject(json, "total", total);
        return send_json(req, json);
    }
    if (!named || req->content_len) return respond_error(req, 400);
    int resolved = resolve_mutation_path(root, name, path, sizeof(path));
    if (resolved) return respond_error(req, resolved);
    if (req->method == HTTP_GET) {
        const char *ext = strrchr(path, '.');
        return serve_file(req, path, !strcasecmp(ext, ".png") ? "image/png" : "image/jpeg", NULL);
    }
    portENTER_CRITICAL(&s_lock);
    bool accepted = admission_begin(s_stopping, &s_upload_active);
    portEXIT_CRITICAL(&s_lock);
    if (!accepted) return wifi_response(req, "409 Conflict", "{\"error\":\"正在上传或切换网络，请稍后重试\"}");
    file_result_t result = delete_managed(path, NULL);
    portENTER_CRITICAL(&s_lock); s_upload_active = false; portEXIT_CRITICAL(&s_lock);
    return file_response(req, result, true, path);
}

static esp_err_t upload_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    char query[512], encoded[361], name[121], path[288], part[296], replace[8];
    // user_ctx 区分类别：空为图书，1 字体，2 屏保图片。/ user_ctx selects the kind: NULL book, 1 font, 2 screensaver image.
    int kind = (int)(intptr_t)req->user_ctx;
    bool font = kind == NAME_FONT, image = kind == NAME_IMAGE;
    if (font && !s_font_root[0]) return wifi_response(req, "409 Conflict", "{\"error\":\"字体需要 TF 卡，请挂载后重新进入传书\"}");
    if (image && !s_saver_root[0]) return wifi_response(req, "409 Conflict", "{\"error\":\"屏保图片需要 TF 卡，请挂载后重新进入传书\"}");
    bool book_zip = false, renamed_by_tidy = false;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "name", encoded, sizeof(encoded)) != ESP_OK)
        return respond_error(req, 400);
    if (kind == NAME_BOOK) {
        // AJie：图书名不拒绝，整理成设备能存的名字（过长、非法字符、站点标记）；只在格式不支持时才拒绝。
        // AJie: book names are not rejected; they are tidied into something the device can store (too long, illegal
        // characters, site tags). Only an unsupported format is refused.
        char raw[361];
        if (!percent_decode_raw(encoded, raw, sizeof(raw))) return respond_error(req, 400);
        renamed_by_tidy = transfer_name_sanitize(raw, name, sizeof(name));
        book_zip = transfer_name_is_book_zip(name);
        if (!transfer_name_book_ext_ok(name) && !book_zip) return respond_error(req, 415);
        if (book_zip && (!s_cfg.hooks || !s_cfg.hooks->book_import_zip)) return respond_error(req, 415);
    } else if (!decode_name_kind(encoded, name, sizeof(name), kind)) {
        return respond_error(req, 400);
    }
    const char *root = font ? s_font_root : image ? image_root_for(query) : s_root;
    struct stat root_st;
    if (image && root == (const char *)TRANSFER_OVERLAY_DIR) (void)mkdir("/sdcard/.ajie", 0755);
    if (image && (mkdir(root, 0755) && errno != EEXIST)) return respond_error(req, 507);
    if (image && (stat(root, &root_st) || !S_ISDIR(root_st.st_mode))) return respond_error(req, 507);
    bool overwrite = httpd_query_key_value(query, "overwrite", replace, sizeof(replace)) == ESP_OK && !strcmp(replace, "1");
    if (book_zip) {
        // 压缩包先存成临时文件，导入后删除；名字固定，不占书架。/ The archive is stored as a temp file and deleted after import.
        snprintf(name, sizeof(name), ".import.zip");
        overwrite = true;
    } else if (kind == NAME_BOOK && renamed_by_tidy) {
        // 整理过的名字撞上了另一本不同大小的书：另起一个名字，绝不替换它。大小相同视为同一本，走原来的“替换或跳过”流程。
        // A tidied name that collides with a different-sized book gets a fresh name so it never replaces it; the same size is
        // treated as the same book and goes through the usual replace-or-skip flow.
        char probe[320]; struct stat pst;
        if (snprintf(probe, sizeof(probe), "%s/%s", root, name) < (int)sizeof(probe) && !stat(probe, &pst) &&
            (size_t)pst.st_size != req->content_len) {
            char fresh[121];
            if (transfer_name_unique(root, name, fresh, sizeof(fresh))) snprintf(name, sizeof(name), "%s", fresh);
        }
    }
    int resolved = resolve_mutation_path(root, name, path, sizeof(path));
    if (resolved) return respond_error(req, resolved);
    snprintf(part, sizeof(part), "%s.part", path);
    portENTER_CRITICAL(&s_lock);
    if (!admission_begin(s_stopping, &s_upload_active)) {
        portEXIT_CRITICAL(&s_lock);
        return wifi_response(req, "503 Service Unavailable", "{\"error\":\"网络正在切换，请连接后重试\"}");
    }
    s_status.state = READ_PICO_TRANSFER_UPLOADING; s_status.last_error = ESP_OK;
    memcpy(s_status.cur_name, name, strlen(name) + 1);
    s_status.cur_bytes = 0; s_status.cur_total = req->content_len;
    portEXIT_CRITICAL(&s_lock);
    int64_t started = esp_timer_get_time();
    ESP_LOGI("transfer", "receive name=%s bytes=%u", name, (unsigned)req->content_len);
    file_result_t result = upload_managed(path, part, req->content_len,
        font ? TRANSFER_FONT_MAX : image ? TRANSFER_SAVER_MAX : s_cfg.file_limit,
        s_cfg.free_bytes_cb(s_cfg.free_bytes_ctx), overwrite, s_buffer, TRANSFER_IO_BUF, receive_http, req, upload_progress,
        kind == NAME_BOOK && !book_zip ? s_cfg.file_changed_cb : NULL);
    portENTER_CRITICAL(&s_lock);
    s_upload_active = false;
    if (result.changed) { s_status.done_count++; s_status.changed_count++; }
    portEXIT_CRITICAL(&s_lock);
    if (result.changed) {
        // 真机测速用：KB/s 与本次期间内部内存最低点。/ For on-device measurement: KB/s and the internal-RAM low-water mark.
        const int64_t ms = (esp_timer_get_time() - started) / 1000;
        ESP_LOGI("transfer", "committed name=%s bytes=%u elapsed_ms=%lld kbps=%u int_min=%u", name,
                 (unsigned)req->content_len, ms, (unsigned)(ms > 0 ? (uint64_t)req->content_len / (uint64_t)ms : 0),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    }
    if (image && result.status == 422) {
        set_error(ESP_ERR_INVALID_ARG);
        return wifi_response(req, "422 Unprocessable Content", "{\"error\":\"图片校验失败，仅支持 JPG / PNG\"}");
    }
    if (image && result.status == 413) {
        set_error(ESP_ERR_INVALID_ARG);
        return wifi_response(req, "413 Content Too Large", "{\"error\":\"图片超过 2 MB\"}");
    }
    if (kind == NAME_BOOK && result.status == 200 && !result.progress_cleanup_failed && !result.storage_cleanup_failed) {
        cJSON *json = cJSON_CreateObject();
        if (!json) return ESP_ERR_NO_MEM;
        cJSON_AddBoolToObject(json, "ok", true);
        if (book_zip) {
            // 导入压缩包里的书，然后删掉临时文件。/ Import the books inside, then delete the temp file.
            char report[120] = "";
            int imported = s_cfg.hooks->book_import_zip(path, root, report, sizeof(report), s_cfg.hooks->ctx);
            unlink(path);
            if (imported < 0) {
                cJSON_Delete(json);
                set_error(ESP_ERR_INVALID_ARG);
                httpd_resp_set_status(req, "422 Unprocessable Content");
                httpd_resp_set_type(req, "application/json; charset=utf-8");
                httpd_resp_sendstr(req, "{\"error\":\"压缩包里没有可导入的图书，或压缩包损坏\",\"code\":\"zip\"}");
                return ESP_OK;
            }
            if (imported > 0) { portENTER_CRITICAL(&s_lock); s_status.changed_count += (unsigned)imported; portEXIT_CRITICAL(&s_lock); }
            cJSON_AddNumberToObject(json, "imported", imported);
            cJSON_AddStringToObject(json, "report", report);
            return send_json(req, json);
        }
        const char *base = strrchr(path, '/');
        char saved[121];
        snprintf(saved, sizeof(saved), "%.120s", base ? base + 1 : path);
        // 可选：按书名改名（设置里开）。/ Optional rename from the book's metadata (a setting).
        char retitled[121];
        if (s_cfg.hooks && s_cfg.hooks->book_post_upload &&
            s_cfg.hooks->book_post_upload(path, retitled, sizeof(retitled), s_cfg.hooks->ctx)) {
            snprintf(saved, sizeof(saved), "%.120s", retitled);
            cJSON_AddBoolToObject(json, "retitled", true);
        }
        cJSON_AddStringToObject(json, "name", saved);
        if (renamed_by_tidy) cJSON_AddBoolToObject(json, "tidied", true);
        set_error(ESP_OK);
        return send_json(req, json);
    }
    return file_response(req, result, false, path);
}

static esp_err_t font_info_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    if (!s_font_root[0]) return wifi_response(req, "409 Conflict", "{\"error\":\"字体需要 TF 卡，请挂载后重新进入传书\"}");
    char query[512], encoded[361], name[121], path[288];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "name", encoded, sizeof(encoded)) != ESP_OK || !decode_font_name(encoded, name))
        return respond_error(req, 400);
    int resolved = resolve_mutation_path(s_font_root, name, path, sizeof(path));
    if (resolved) return respond_error(req, resolved);
    struct stat st;
    if (stat(path, &st)) return respond_error(req, errno == ENOENT ? 404 : 507);
    if (!S_ISREG(st.st_mode) || st.st_size < 0) return respond_error(req, 400);
    cJSON *json = cJSON_CreateObject();
    if (!json) return ESP_ERR_NO_MEM;
    cJSON_AddStringToObject(json, "name", strrchr(path, '/') + 1);
    cJSON_AddNumberToObject(json, "size", (double)st.st_size);
    return send_json(req, json);
}

/* ---- 固件升级 / Firmware update ---- */
_Static_assert(sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) == FW_DESC_OFFSET, "app desc offset");
_Static_assert(FW_DESC_OFFSET + sizeof(esp_app_desc_t) == FW_HEAD_BYTES, "firmware head size");
_Static_assert(offsetof(esp_image_header_t, chip_id) == 12, "chip id offset");
_Static_assert(offsetof(esp_app_desc_t, version) == 16 && offsetof(esp_app_desc_t, project_name) == 48, "app desc layout");

// 错误正文经 cJSON 转义；关闭连接，未读的请求体不会被当成下一个请求。
// Error bodies are escaped by cJSON; the connection closes so an unread body is never parsed as a request.
static esp_err_t json_error(httpd_req_t *req, const char *status, const char *message, esp_err_t state) {
    ESP_LOGW("transfer", "request failed status=%s", status);
    if (state != ESP_OK) set_error(state);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    cJSON *json = cJSON_CreateObject();
    char *body = NULL;
    if (json && cJSON_AddStringToObject(json, "error", message)) body = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    httpd_resp_sendstr(req, body ? body : "{\"error\":\"操作失败\"}");
    cJSON_free(body);
    return ESP_FAIL;
}

static const char *http_status_line(int code) {
    return code == 413 ? "413 Content Too Large" : code == 422 ? "422 Unprocessable Content" :
           code == 408 ? "408 Request Timeout" : code == 409 ? "409 Conflict" : code == 500 ? "500 Internal Server Error" : "400 Bad Request";
}

static void restart_now(void *arg) { (void)arg; esp_restart(); }

// 失败时归还准入并退出上传状态；随后的 json_error 再记录具体错误。/ On failure return admission and leave the uploading state; json_error then records the error.
static void release_firmware_admission(void) {
    portENTER_CRITICAL(&s_lock); s_upload_active = false; s_status.cur_name[0] = 0; portEXIT_CRITICAL(&s_lock);
    set_error(ESP_OK);
}

static esp_err_t firmware_info_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    const esp_app_desc_t *app = esp_app_get_description();
    const esp_partition_t *running = esp_ota_get_running_partition(), *next = esp_ota_get_next_update_partition(NULL);
    cJSON *json = cJSON_CreateObject();
    if (!json) return ESP_ERR_NO_MEM;
    cJSON *run = cJSON_AddObjectToObject(json, "running");
    cJSON_AddStringToObject(run, "label", running ? running->label : "");
    cJSON_AddStringToObject(run, "version", app->version);
    cJSON_AddStringToObject(run, "project", app->project_name);
    esp_ota_img_states_t state;
    bool pending = running && esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
    cJSON_AddBoolToObject(run, "pending_verify", pending);
    cJSON_AddBoolToObject(json, "need_code", true);  // AJie：上传要带设备屏上的升级码 / AJie: uploads need the on-screen code
    if (next) {
        cJSON *n = cJSON_AddObjectToObject(json, "next");
        cJSON_AddStringToObject(n, "label", next->label);
        cJSON_AddNumberToObject(n, "size", (double)next->size);
    } else cJSON_AddNullToObject(json, "next");
#ifdef CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    cJSON_AddBoolToObject(json, "rollback_enabled", true);
#else
    cJSON_AddBoolToObject(json, "rollback_enabled", false);
#endif
    portENTER_CRITICAL(&s_lock); bool rebooting = s_reboot_pending; portEXIT_CRITICAL(&s_lock);
    cJSON_AddBoolToObject(json, "rebooting", rebooting);
    // AJie：资源分区（内置字体等）的状态。/ AJie: state of the assets partition (built-in font etc.).
    const esp_partition_t *ap = ajie_assets_partition();
    const ajie_assets_info_t *ai = ajie_assets_info();
    int ast = ajie_assets_status();
    cJSON *as = cJSON_AddObjectToObject(json, "assets");
    if (as) {
        cJSON_AddBoolToObject(as, "ok", ai != NULL);
        cJSON_AddStringToObject(as, "status", ajie_assets_status_text(ast));
        cJSON_AddNumberToObject(as, "size", ap ? (double)ap->size : 0);
        if (ai) {
            cJSON_AddStringToObject(as, "tag", ai->tag);
            cJSON_AddNumberToObject(as, "total", (double)ai->total);
            cJSON_AddNumberToObject(as, "crc", (double)ai->data_crc);
        }
    }
    return send_json(req, json);
}

/* ---- AJie 资源镜像升级 / AJie assets image update ---- */
// 请求体开头是 "AJASSETS" 时走这里：补收完整的头与条目表，校验后流式写进 assets 分区（头最后写），回读核对，成功即重启。
// 写的过程中旧资源已失效；失败时设备下次开机进“资源缺失”提示页，可以再传一次。
// Bodies starting with "AJASSETS" come here: receive the full header and table, verify, stream into the assets
// partition (header last), read back, and restart on success. The old assets are invalid while writing; after a
// failure the next boot shows the assets-missing page, from where the upload can be retried.
static esp_err_t assets_upload(httpd_req_t *req, size_t total, size_t have) {
    const esp_partition_t *part = ajie_assets_partition();
    if (!part) {
        release_firmware_admission();
        return json_error(req, "409 Conflict", "设备上没有资源分区，请用网页安装或 USB 刷机重新安装 AJie", ESP_OK);
    }
    if (total > part->size) {
        release_firmware_admission();
        return json_error(req, "413 Content Too Large", ajie_assets_status_text(AJIE_ASSETS_TOO_LARGE), ESP_ERR_INVALID_ARG);
    }
    // 先收到 64 字节的头，按头里的长度再收条目表。/ Receive the 64-byte header first, then the table it sizes.
    size_t want = AJIE_ASSETS_HDR_SIZE;
    for (int pass = 0; pass < 2; ++pass) {
        if (want > total) want = total;
        while (have < want) {
            int got = receive_http(req, s_buffer + have, want - have);
            if (got <= 0) break;
            have += (size_t)got;
        }
        if (have < want) { release_firmware_admission(); return json_error(req, "408 Request Timeout", "连接中断或接收超时，请重试", ESP_ERR_TIMEOUT); }
        if (pass == 0 && have >= AJIE_ASSETS_HDR_SIZE) {
            size_t hdr = (size_t)((unsigned char)s_buffer[10] | (unsigned char)s_buffer[11] << 8);
            if (hdr > AJIE_ASSETS_HDR_SIZE + AJIE_ASSETS_ENTRY_SIZE * AJIE_ASSETS_MAX_ENTRIES) hdr = AJIE_ASSETS_HDR_SIZE;
            want = hdr;
        }
    }
    ajie_assets_writer_t w;
    int st = AJIE_ASSETS_OK;
    esp_err_t err = ajie_assets_write_begin(&w, (const uint8_t *)s_buffer, have, total, &st);
    if (err != ESP_OK) {
        release_firmware_admission();
        if (st != AJIE_ASSETS_OK) return json_error(req, "422 Unprocessable Content", ajie_assets_status_text(st), ESP_ERR_INVALID_ARG);
        return json_error(req, "500 Internal Server Error", "无法开始写入资源分区，请重试", ESP_FAIL);
    }
    ESP_LOGI("transfer", "assets receive tag=%s bytes=%u", w.info.tag, (unsigned)total);
    portENTER_CRITICAL(&s_lock); strcpy(s_status.cur_name, "资源镜像"); portEXIT_CRITICAL(&s_lock);
    size_t done = have;
    bool lost = false;
    err = ajie_assets_write(&w, s_buffer, have);
    upload_progress(done);
    while (err == ESP_OK && done < total) {
        size_t n = total - done < 16384 ? total - done : 16384;
        int got = receive_http(req, s_buffer, n);
        if (got <= 0 || (size_t)got > n) { lost = true; break; }
        err = ajie_assets_write(&w, s_buffer, (size_t)got);
        done += (size_t)got;
        upload_progress(done);
    }
    if (lost || err != ESP_OK) {
        ajie_assets_write_abort(&w); release_firmware_admission();
        ESP_LOGW("transfer", "assets write failed lost=%d err=%s done=%u", lost, esp_err_to_name(err), (unsigned)done);
        return lost ? json_error(req, "408 Request Timeout", "连接中断或接收超时，资源镜像未写完，请重新上传", ESP_ERR_TIMEOUT) :
                      json_error(req, "500 Internal Server Error", "写入资源分区失败，请重新上传", ESP_FAIL);
    }
    err = ajie_assets_write_end(&w, &st);
    if (err != ESP_OK) {
        release_firmware_admission();
        char message[160];
        snprintf(message, sizeof(message), "%s，请重新上传", ajie_assets_status_text(st));
        return json_error(req, "422 Unprocessable Content", message, ESP_ERR_INVALID_ARG);
    }
    ESP_LOGI("transfer", "assets ready tag=%s, restarting", w.info.tag);
    portENTER_CRITICAL(&s_lock);
    s_reboot_pending = true;
    snprintf(s_status.cur_name, sizeof(s_status.cur_name), "资源镜像 %s，即将重启", w.info.tag);
    portEXIT_CRITICAL(&s_lock);
    if (!s_restart_timer) {
        const esp_timer_create_args_t args = {.callback = restart_now, .name = "fw_restart"};
        if (esp_timer_create(&args, &s_restart_timer) != ESP_OK) s_restart_timer = NULL;
    }
    cJSON *json = cJSON_CreateObject();
    if (json) {
        cJSON_AddBoolToObject(json, "ok", true);
        cJSON_AddStringToObject(json, "kind", "assets");
        cJSON_AddStringToObject(json, "tag", w.info.tag);
        cJSON_AddNumberToObject(json, "crc", (double)w.info.data_crc);
        cJSON_AddNumberToObject(json, "restart_ms", 1500);
    }
    httpd_resp_set_hdr(req, "Connection", "close");
    esp_err_t sent = send_json(req, json);
    if (!s_restart_timer || esp_timer_start_once(s_restart_timer, 1500 * 1000) != ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(1500)); esp_restart();
    }
    return sent;
}

// 原始请求体就是 app .bin：先收镜像头校验，再流式写入下一个 OTA 分区，只用 16 KB 共享缓冲。
// AJie：开头是资源镜像魔数（"AJASSETS"）的改写 assets 分区，见 assets_upload。
// The raw body is the app .bin: validate the head first, then stream into the next OTA slot through the shared 16 KB buffer.
// AJie: a body starting with the assets magic ("AJASSETS") rewrites the assets partition instead; see assets_upload.
// AJie：固件/资源镜像上传前核对设备屏上的升级码（请求头 X-AJie-Code），在收正文之前就拒绝。
// AJie: check the update code shown on the device (header X-AJie-Code) before any body is received.
static bool ota_code_ok(httpd_req_t *req, const char **why) {
    char code[8] = {0};
    portENTER_CRITICAL(&s_lock);
    bool locked = s_ota_fails >= OTA_CODE_TRIES;
    char expect[8];
    memcpy(expect, s_status.ota_code, sizeof(expect));
    portEXIT_CRITICAL(&s_lock);
    if (locked) { *why = "升级码错误次数过多，请在设备上重新打开传书后再试"; return false; }
    bool ok = expect[0] && httpd_req_get_hdr_value_str(req, "X-AJie-Code", code, sizeof(code)) == ESP_OK && !strcmp(code, expect);
    if (!ok) {
        portENTER_CRITICAL(&s_lock); s_ota_fails++; portEXIT_CRITICAL(&s_lock);
        ESP_LOGW("transfer", "firmware upload refused: wrong update code");
        *why = "升级码不对：请输入设备传书页上显示的 4 位升级码";
    }
    return ok;
}

static esp_err_t firmware_upload_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    const char *why = NULL;
    if (!ota_code_ok(req, &why)) return json_error(req, "403 Forbidden", why, ESP_OK);
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    size_t total = req->content_len;
    if (!total) return json_error(req, "400 Bad Request", firmware_error_text(FW_EMPTY), ESP_ERR_INVALID_ARG);
    // 这时还不知道是程序还是资源镜像，按两者中较大的容量先挡一次。/ The kind is not known yet; bound by the larger capacity.
    const esp_partition_t *assets = ajie_assets_partition();
    size_t cap = next ? next->size : 0;
    if (assets && assets->size > cap) cap = assets->size;
    if (!cap) return json_error(req, "409 Conflict", "当前分区表不支持网页升级，请先用 USB 刷写一次新版固件", ESP_OK);
    if (total > cap) return json_error(req, "413 Content Too Large", firmware_error_text(FW_TOO_LARGE), ESP_ERR_INVALID_ARG);
    portENTER_CRITICAL(&s_lock);
    bool accepted = !s_reboot_pending && admission_begin(s_stopping, &s_upload_active);
    if (accepted) {
        s_status.state = READ_PICO_TRANSFER_UPLOADING; s_status.last_error = ESP_OK;
        strcpy(s_status.cur_name, "固件升级");
        s_status.cur_bytes = 0; s_status.cur_total = total;
    }
    portEXIT_CRITICAL(&s_lock);
    if (!accepted) return json_error(req, "409 Conflict", "正在上传、即将重启或切换网络，请稍后重试", ESP_OK);
    size_t have = 0, want = total < FW_HEAD_BYTES ? total : FW_HEAD_BYTES;
    while (have < want) {
        int got = receive_http(req, s_buffer + have, want - have);
        if (got <= 0) break;
        have += (size_t)got;
    }
    if (have < want) { release_firmware_admission(); return json_error(req, "408 Request Timeout", "连接中断或接收超时，请重试", ESP_ERR_TIMEOUT); }
    if (ajie_assets_is_image((const uint8_t *)s_buffer, have)) return assets_upload(req, total, have);
    if (!next) {
        release_firmware_admission();
        return json_error(req, "409 Conflict", "当前分区表不支持网页升级，请先用 USB 刷写一次新版固件", ESP_OK);
    }
    const esp_app_desc_t *app = esp_app_get_description();
    firmware_info_t fw;
    int check = firmware_check((const unsigned char *)s_buffer, have, total, next->size, app->project_name, CONFIG_IDF_FIRMWARE_CHIP_ID, &fw);
    if (check != FW_OK) {
        release_firmware_admission();
        char message[200];
        if (check == FW_WRONG_PROJECT) snprintf(message, sizeof(message), "这不是 %s 固件（项目名“%s”），已拒绝", app->project_name, fw.project);
        else snprintf(message, sizeof(message), "%s", firmware_error_text(check));
        return json_error(req, http_status_line(firmware_http_status(check)), message, ESP_ERR_INVALID_ARG);
    }
    ESP_LOGI("transfer", "firmware receive version=%s bytes=%u slot=%s", fw.version, (unsigned)total, next->label);
    int64_t started = esp_timer_get_time();
    esp_ota_handle_t ota = 0;
    // 顺序写入时按需逐扇区擦除，避免一开始整区擦除超过接收超时。/ Sequential writes erase sector by sector, so no up-front erase outlasts the receive timeout.
    esp_err_t err = esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) {
        release_firmware_admission();
        ESP_LOGW("transfer", "ota begin failed: %s", esp_err_to_name(err));
        if (err == ESP_ERR_OTA_ROLLBACK_INVALID_STATE)
            return json_error(req, "409 Conflict", "当前固件还在试用期：请在设备上正常操作约 1 分钟后再升级", ESP_OK);
        return json_error(req, "500 Internal Server Error", "无法开始升级，请重试", ESP_FAIL);
    }
    size_t done = have;
    bool lost = false;
    err = esp_ota_write(ota, s_buffer, have);
    upload_progress(done);
    while (err == ESP_OK && done < total) {
        size_t n = total - done < 16384 ? total - done : 16384;
        int got = receive_http(req, s_buffer, n);
        if (got <= 0 || (size_t)got > n) { lost = true; break; }
        err = esp_ota_write(ota, s_buffer, (size_t)got);
        done += (size_t)got;
        upload_progress(done);
    }
    if (lost || err != ESP_OK) {
        esp_ota_abort(ota); release_firmware_admission();
        ESP_LOGW("transfer", "firmware write failed lost=%d err=%s done=%u", lost, esp_err_to_name(err), (unsigned)done);
        return lost ? json_error(req, "408 Request Timeout", "连接中断或接收超时，旧固件未改动，请重试", ESP_ERR_TIMEOUT) :
                      json_error(req, "500 Internal Server Error", "写入固件失败，旧固件未改动，请重试", ESP_FAIL);
    }
    err = esp_ota_end(ota);
    if (err == ESP_OK) err = esp_ota_set_boot_partition(next);
    if (err != ESP_OK) {
        release_firmware_admission();
        ESP_LOGW("transfer", "firmware commit failed: %s", esp_err_to_name(err));
        return err == ESP_ERR_OTA_VALIDATE_FAILED ?
            json_error(req, "422 Unprocessable Content", "固件校验失败（文件不完整或已损坏），旧固件未改动", ESP_ERR_INVALID_ARG) :
            json_error(req, "500 Internal Server Error", "无法切换启动分区，旧固件未改动，请重试", ESP_FAIL);
    }
    ESP_LOGI("transfer", "firmware ready version=%s elapsed_ms=%lld, restarting", fw.version, (esp_timer_get_time() - started) / 1000);
    // 保持文件操作准入直至重启，期间拒绝其他上传与空闲停服。/ Keep admission held until restart, refusing other uploads and idle stops.
    portENTER_CRITICAL(&s_lock);
    s_reboot_pending = true;
    snprintf(s_status.cur_name, sizeof(s_status.cur_name), "固件 %s，即将重启", fw.version);
    portEXIT_CRITICAL(&s_lock);
    if (!s_restart_timer) {
        const esp_timer_create_args_t args = {.callback = restart_now, .name = "fw_restart"};
        if (esp_timer_create(&args, &s_restart_timer) != ESP_OK) s_restart_timer = NULL;
    }
    cJSON *json = cJSON_CreateObject();
    if (json) {
        cJSON_AddBoolToObject(json, "ok", true);
        cJSON_AddStringToObject(json, "version", fw.version);
        cJSON_AddStringToObject(json, "slot", next->label);
        cJSON_AddNumberToObject(json, "restart_ms", 1500);
    }
    httpd_resp_set_hdr(req, "Connection", "close");
    esp_err_t sent = send_json(req, json);
    // 先发完响应再计时；定时器建不起来就直接重启，新固件已设为启动分区。
    // Start the timer after the response is sent; without a timer restart directly since the new slot is already selected.
    if (!s_restart_timer || esp_timer_start_once(s_restart_timer, 1500 * 1000) != ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(1500)); esp_restart();
    }
    return sent;
}

/* ---- 设备设置与阅读统计 / Device settings and reading stats ---- */
#define TRANSFER_SETTINGS_BODY_MAX 4096
// 回调返回 malloc 的 JSON；校验能解析成对象再原样发出。/ Hooks return malloc'd JSON; send it verbatim once it parses as an object.
static esp_err_t send_hook_json(httpd_req_t *req, char *text) {
    if (!text) return json_error(req, "500 Internal Server Error", "设备暂时无法提供数据，请重试", ESP_OK);
    cJSON *parsed = cJSON_Parse(text);
    bool valid = cJSON_IsObject(parsed);
    cJSON_Delete(parsed);
    if (!valid) { free(text); return json_error(req, "500 Internal Server Error", "设备返回的数据无效", ESP_OK); }
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, text);
    free(text);
    return err;
}

static bool json_content_type(httpd_req_t *req) {
    char content_type[80];
    return httpd_req_get_hdr_value_str(req, "Content-Type", content_type, sizeof(content_type)) == ESP_OK &&
        !strncasecmp(content_type, "application/json", 16) &&
        (!content_type[16] || content_type[16] == ';' || content_type[16] == ' ');
}

// 收取 1..4 KB 的 JSON 对象正文；失败时已发出错误响应并返回 NULL。/ Receive a 1..4 KB JSON object body; on failure the error is already sent and NULL returned.
static char *receive_json_object(httpd_req_t *req, const char *what) {
    char message[96];
    if (!json_content_type(req)) {
        snprintf(message, sizeof(message), "%s须以 JSON 提交", what);
        json_error(req, "415 Unsupported Media Type", message, ESP_OK); return NULL;
    }
    if (!req->content_len || req->content_len > TRANSFER_SETTINGS_BODY_MAX) {
        snprintf(message, sizeof(message), "%s正文长度无效（最多 4 KB）", what);
        json_error(req, "400 Bad Request", message, ESP_OK); return NULL;
    }
    portENTER_CRITICAL(&s_lock); bool rebooting = s_reboot_pending; portEXIT_CRITICAL(&s_lock);
    if (rebooting) { json_error(req, "409 Conflict", "设备即将重启，请稍后再试", ESP_OK); return NULL; }
    char *body = calloc(1, req->content_len + 1);
    if (!body) { json_error(req, "500 Internal Server Error", "内存不足，请重试", ESP_OK); return NULL; }
    if (!receive_credentials_body(body, req->content_len, receive_body, receive_stopped, receive_now, req)) {
        free(body); json_error(req, "408 Request Timeout", "接收超时，请重试", ESP_OK); return NULL;
    }
    // 只接受不含 NUL 的 JSON 对象。/ Accept only a JSON object without NULs.
    cJSON *parsed = strlen(body) == req->content_len ? cJSON_Parse(body) : NULL;
    bool valid = cJSON_IsObject(parsed);
    cJSON_Delete(parsed);
    if (!valid) {
        free(body); snprintf(message, sizeof(message), "%s格式无效", what);
        json_error(req, "400 Bad Request", message, ESP_OK); return NULL;
    }
    return body;
}

static esp_err_t hook_result(httpd_req_t *req, esp_err_t err, const char *what) {
    ESP_LOGI("transfer", "%s set result=%s", what, esp_err_to_name(err));
    if (err == ESP_ERR_INVALID_ARG) return json_error(req, "400 Bad Request", "数值无效或超出范围", ESP_OK);
    if (err != ESP_OK) return json_error(req, "500 Internal Server Error", "保存失败，请重试", ESP_OK);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t settings_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    if (!s_cfg.hooks || !s_hooks.settings_get) return wifi_response(req, "404 Not Found", "{\"error\":\"设备不支持网页设置\"}");
    if (req->method == HTTP_GET) return send_hook_json(req, s_hooks.settings_get(s_hooks.ctx));
    if (!s_hooks.settings_set) return wifi_response(req, "404 Not Found", "{\"error\":\"设备不支持网页设置\"}");
    char *body = receive_json_object(req, "设置");
    if (!body) return ESP_FAIL;
    // 未知键由回调忽略。/ The hook ignores unknown keys.
    esp_err_t err = s_hooks.settings_set(body, s_hooks.ctx);
    free(body);
    return hook_result(req, err, "settings");
}

// 整表替换前先校验结构：items 数组最多 12 项，名字与日期合法，标记为布尔。
// Validate the shape before replacing the whole list: at most 12 items, valid names and dates, boolean flags.
static bool countdown_list_ok(const char *text) {
    cJSON *root = cJSON_Parse(text), *items = cJSON_GetObjectItemCaseSensitive(root, "items");
    bool ok = cJSON_IsArray(items) && cJSON_GetArraySize(items) <= COUNTDOWN_MAX_ITEMS;
    cJSON *item;
    if (ok) cJSON_ArrayForEach(item, items) {
        cJSON *name = cJSON_GetObjectItemCaseSensitive(item, "name"), *date = cJSON_GetObjectItemCaseSensitive(item, "date");
        cJSON *lunar = cJSON_GetObjectItemCaseSensitive(item, "lunar"), *yearly = cJSON_GetObjectItemCaseSensitive(item, "yearly");
        if (!cJSON_IsObject(item) || !cJSON_IsString(name) || !countdown_name_ok(name->valuestring) ||
            !cJSON_IsString(date) || !countdown_date_ok(date->valuestring) ||
            (lunar && !cJSON_IsBool(lunar)) || (yearly && !cJSON_IsBool(yearly))) { ok = false; break; }
    }
    cJSON_Delete(root);
    return ok;
}

static esp_err_t countdown_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    if (!s_cfg.hooks || !s_hooks.countdown_get) return wifi_response(req, "404 Not Found", "{\"error\":\"设备不支持倒数日\"}");
    if (req->method == HTTP_GET) return send_hook_json(req, s_hooks.countdown_get(s_hooks.ctx));
    if (!s_hooks.countdown_set) return wifi_response(req, "404 Not Found", "{\"error\":\"设备不支持倒数日\"}");
    char *body = receive_json_object(req, "倒数日");
    if (!body) return ESP_FAIL;
    if (!countdown_list_ok(body)) {
        free(body);
        return json_error(req, "400 Bad Request", "倒数日列表无效：最多 12 项，名字 1–24 字节，日期为 YYYY-MM-DD", ESP_OK);
    }
    esp_err_t err = s_hooks.countdown_set(body, s_hooks.ctx);
    free(body);
    return hook_result(req, err, "countdown");
}

static esp_err_t stats_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    if (!s_cfg.hooks || !s_hooks.stats_get) return wifi_response(req, "404 Not Found", "{\"error\":\"设备不支持阅读统计\"}");
    return send_hook_json(req, s_hooks.stats_get(s_hooks.ctx));
}

// AJie 扩展数据：家居实体、书架分类、备份下载与上传。正文放 PSRAM，按块收，15 秒/块超时由 httpd 控制。
// AJie extension data: home entities, shelf categories, backup download and upload. Bodies go to PSRAM in chunks.
#define TRANSFER_EXT_BODY_MAX (3u * 1024u * 1024u)
static esp_err_t ext_handler(httpd_req_t *req) {
    if (!management_request(req)) return wifi_response(req, "403 Forbidden", "{\"error\":\"请从设备显示的地址打开管理页面\"}");
    char query[96] = {0}, name[32] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "k", name, sizeof(name)) != ESP_OK || !name[0] || strlen(name) > 24)
        return json_error(req, "400 Bad Request", "缺少名字", ESP_OK);
    for (const char *p = name; *p; ++p)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_')) return json_error(req, "400 Bad Request", "名字无效", ESP_OK);
    if (!s_cfg.hooks || !s_hooks.ext_get) return wifi_response(req, "404 Not Found", "{\"error\":\"设备不支持\"}");
    if (req->method == HTTP_GET) {
        char *text = s_hooks.ext_get(name, s_hooks.ctx);
        if (!text) return wifi_response(req, "404 Not Found", "{\"error\":\"没有这项数据\"}");
        httpd_resp_set_type(req, "application/json; charset=utf-8");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        esp_err_t err = httpd_resp_send(req, text, (ssize_t)strlen(text));
        free(text);
        return err;
    }
    if (!s_hooks.ext_set) return wifi_response(req, "404 Not Found", "{\"error\":\"设备不支持\"}");
    if (!req->content_len || req->content_len > TRANSFER_EXT_BODY_MAX) return json_error(req, "400 Bad Request", "正文长度无效（最多 3 MB）", ESP_OK);
    char *body = heap_caps_malloc(req->content_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) return json_error(req, "500 Internal Server Error", "内存不足，请重试", ESP_OK);
    size_t done = 0;
    while (done < req->content_len) {
        int got = httpd_req_recv(req, body + done, req->content_len - done);
        if (got == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (got <= 0) { free(body); return ESP_FAIL; }
        done += (size_t)got;
    }
    body[done] = 0;
    esp_err_t err = s_hooks.ext_set(name, body, done, s_hooks.ctx);
    free(body);
    if (err == ESP_ERR_NOT_FOUND) return wifi_response(req, "404 Not Found", "{\"error\":\"没有这项数据\"}");
    return hook_result(req, err, name);
}

/* ---- 生命周期 / Lifecycle ---- */
bool read_pico_transfer_try_stop_if_idle(void) {
    portENTER_CRITICAL(&s_lock);
    bool accepted = admission_stop(&s_stopping, s_upload_active);
    portEXIT_CRITICAL(&s_lock);
    if (accepted) read_pico_transfer_stop();
    return accepted;
}

void read_pico_transfer_stop(void) {
    portENTER_CRITICAL(&s_lock); s_stopping = true; portEXIT_CRITICAL(&s_lock);
    if (s_http) { httpd_stop(s_http); s_http = NULL; }
    if (s_started) { esp_wifi_set_ps(WIFI_PS_MIN_MODEM); esp_wifi_stop(); s_started = false; }
    if (s_events) { esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, s_events); s_events = NULL; }
    if (s_ip_events) { esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, s_ip_events); s_ip_events = NULL; }
    if (s_wifi) { esp_wifi_deinit(); s_wifi = false; }
    if (s_netif) { esp_netif_destroy_default_wifi(s_netif); s_netif = NULL; }
    if (s_loop_owned) { esp_event_loop_delete_default(); s_loop_owned = false; }
    free(s_buffer); s_buffer = NULL;
    portENTER_CRITICAL(&s_lock);
    s_status.state = READ_PICO_TRANSFER_STOPPED; s_status.sta_count = 0;
    s_status.network_ready = false; s_status.url[0] = 0;
    s_upload_active = false;
    memset(&s_connection, 0, sizeof(s_connection));
    portEXIT_CRITICAL(&s_lock);
}

esp_err_t read_pico_transfer_start(const read_pico_transfer_cfg_t *cfg) {
    if (!cfg || !cfg->root_dir || !cfg->free_bytes_cb || strlen(cfg->root_dir) >= sizeof(s_root) ||
        (cfg->font_dir && (cfg->is_flash || !cfg->font_dir[0] || strlen(cfg->font_dir) >= sizeof(s_font_root))) ||
        (cfg->mode != READ_PICO_TRANSFER_MODE_AP && cfg->mode != READ_PICO_TRANSFER_MODE_STA)) return ESP_ERR_INVALID_ARG;
    if (s_wifi || s_netif || s_http) return ESP_ERR_INVALID_STATE;
    s_cfg = *cfg; strcpy(s_root, cfg->root_dir); s_cfg.root_dir = s_root;
    snprintf(s_font_root, sizeof(s_font_root), "%s", cfg->font_dir ? cfg->font_dir : "");
    s_cfg.font_dir = s_font_root[0] ? s_font_root : NULL;
    // 屏保目录只在 TF 卡根启用；未指定时取设备读取的固定目录。
    // Screensaver images are enabled only on a TF root; default to the fixed directory the device reads.
    const char *saver = cfg->screensaver_dir;
    if (!saver && !cfg->is_flash && !strncmp(cfg->root_dir, "/sdcard/", 8)) saver = "/sdcard/screensaver";
    snprintf(s_saver_root, sizeof(s_saver_root), "%s", saver && !cfg->is_flash ? saver : "");
    s_cfg.screensaver_dir = s_saver_root[0] ? s_saver_root : NULL;
    // 回调表复制一份，调用方的结构体无须在服务期间保持有效。/ Copy the hook table so the caller's struct need not outlive start.
    memset(&s_hooks, 0, sizeof(s_hooks));
    if (cfg->hooks) s_hooks = *cfg->hooks;
    s_cfg.hooks = cfg->hooks ? &s_hooks : NULL;
    portENTER_CRITICAL(&s_lock);
    memset(&s_status, 0, sizeof(s_status)); s_status.state = READ_PICO_TRANSFER_STARTING;
    snprintf(s_status.ota_code, sizeof(s_status.ota_code), "%04u", (unsigned)(esp_random() % 10000u));
    s_ota_fails = 0;
    s_stopping = s_upload_active = false;
    s_status.mode = cfg->mode;
    portEXIT_CRITICAL(&s_lock);
    transfer_credentials_t saved = {0};
    wifi_config_t wifi = {0};
    esp_err_t err = load_credentials(&saved);
    if (err != ESP_OK && cfg->mode == READ_PICO_TRANSFER_MODE_STA) goto fail;
    publish_credentials(&saved);
    if (cfg->mode == READ_PICO_TRANSFER_MODE_STA && saved.version != 1) { err = ESP_ERR_NOT_FOUND; goto fail; }
    struct stat st;
    if (stat(cfg->root_dir, &st) || !S_ISDIR(st.st_mode)) { err = ESP_ERR_NOT_FOUND; goto fail; }
    unsigned removed = 0, restored = 0;
    if (cleanup_interrupted(cfg->root_dir, &removed, &restored)) {
        ESP_LOGW("transfer", "cleanup failed removed=%u restored=%u", removed, restored);
        err = ESP_FAIL; goto fail;
    }
    if (s_font_root[0]) {
        if ((mkdir(s_font_root, 0755) && errno != EEXIST) || stat(s_font_root, &st) || !S_ISDIR(st.st_mode) ||
            cleanup_interrupted(s_font_root, &removed, &restored)) { err = ESP_FAIL; goto fail; }
    }
    // 屏保目录按需创建；清理失败只影响图片，不阻止传书。/ The screensaver directory is created on demand; cleanup failure only affects images.
    if (s_saver_root[0] && !stat(s_saver_root, &st) && S_ISDIR(st.st_mode)) {
        unsigned saver_removed = 0, saver_restored = 0;
        if (cleanup_interrupted(s_saver_root, &saver_removed, &saver_restored))
            ESP_LOGW("transfer", "screensaver cleanup failed removed=%u restored=%u", saver_removed, saver_restored);
    }
    if (removed || restored) ESP_LOGI("transfer", "cleanup removed=%u restored=%u", removed, restored);
    err = esp_netif_init();
    if (err != ESP_OK) goto fail;
    err = esp_event_loop_create_default();
    if (err == ESP_OK) s_loop_owned = true;
    else if (err != ESP_ERR_INVALID_STATE) goto fail;
    s_netif = cfg->mode == READ_PICO_TRANSFER_MODE_AP ? esp_netif_create_default_wifi_ap() : esp_netif_create_default_wifi_sta();
    if (!s_netif) { err = ESP_ERR_NO_MEM; goto fail; }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init); if (err != ESP_OK) goto fail;
    s_wifi = true;
    if (cfg->mode == READ_PICO_TRANSFER_MODE_AP) {
        uint8_t mac[6];
        err = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP); if (err != ESP_OK) goto fail;
        snprintf((char *)wifi.ap.ssid, sizeof(wifi.ap.ssid), "ReadPico-%02X%02X", mac[4], mac[5]);
        strcpy((char *)wifi.ap.password, READ_PICO_TRANSFER_PASSWORD);
        wifi.ap.ssid_len = strlen((char *)wifi.ap.ssid); wifi.ap.channel = 1;
        wifi.ap.max_connection = 2; wifi.ap.authmode = WIFI_AUTH_WPA2_PSK;
        portENTER_CRITICAL(&s_lock); strcpy(s_status.ssid, (char *)wifi.ap.ssid); portEXIT_CRITICAL(&s_lock);
    } else {
        memcpy(wifi.sta.ssid, saved.ssid, strlen(saved.ssid));
        memcpy(wifi.sta.password, saved.password, strlen(saved.password));
        wifi.sta.threshold.authmode = saved.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        wifi.sta.pmf_cfg.capable = true;
        wifi.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    }
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL, &s_events);
    if (err != ESP_OK) goto fail;
    if (cfg->mode == READ_PICO_TRANSFER_MODE_STA) {
        err = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, ip_event, NULL, &s_ip_events);
        if (err != ESP_OK) goto fail;
    }
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM); if (err != ESP_OK) goto fail;
    err = esp_wifi_set_mode(cfg->mode == READ_PICO_TRANSFER_MODE_AP ? WIFI_MODE_AP : WIFI_MODE_STA); if (err != ESP_OK) goto fail;
    err = esp_wifi_set_config(cfg->mode == READ_PICO_TRANSFER_MODE_AP ? WIFI_IF_AP : WIFI_IF_STA, &wifi); if (err != ESP_OK) goto fail;
    clear_secret(&wifi, sizeof(wifi)); clear_secret(&saved, sizeof(saved));
    s_buffer = heap_caps_aligned_alloc(64, TRANSFER_IO_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_buffer) { err = ESP_ERR_NO_MEM; goto fail; }
    err = esp_wifi_start(); if (err != ESP_OK) goto fail;
    s_started = true;
    // AJie：开网页传书期间关掉 Wi-Fi 省电。默认的 MIN_MODEM 只在 DTIM 醒来收 AP 缓存的帧，上传的数据正是
    // 下行帧，吞吐会被拖到几百 KB/s 以下；停服时恢复。只连网不开网页（阅读时后台同步）的保持省电。
    // AJie: no Wi-Fi power save while the web transfer page runs. The default MIN_MODEM wakes only at DTIM to
    // fetch frames the AP buffered, and uploads are exactly such downlink frames, so throughput collapses to a
    // few hundred KB/s or less. Restored on stop; Wi-Fi-only sessions (background sync) keep power save.
    if (!cfg->no_http) esp_wifi_set_ps(WIFI_PS_NONE);
    if (!cfg->no_http) {
    httpd_config_t http = HTTPD_DEFAULT_CONFIG();
    // 当前注册 23 个路由（含 AJie 扩展 /ajie），留余量。/ 23 routes are registered (including AJie's /ajie); keep spare slots.
    http.stack_size = 12288; http.max_uri_handlers = 28; http.recv_wait_timeout = 5;
    http.lru_purge_enable = true;
    err = httpd_start(&s_http, &http); if (err != ESP_OK) goto fail;
    const httpd_uri_t routes[] = {
        { .uri = "/", .method = HTTP_GET, .handler = index_handler },
        { .uri = "/info", .method = HTTP_GET, .handler = info_handler },
        { .uri = "/upload", .method = HTTP_PUT, .handler = upload_handler },
        { .uri = "/fonts", .method = HTTP_PUT, .handler = upload_handler, .user_ctx = (void *)1 },
        { .uri = "/fonts", .method = HTTP_GET, .handler = font_info_handler },
        { .uri = "/books", .method = HTTP_GET, .handler = books_handler },
        { .uri = "/books", .method = HTTP_DELETE, .handler = books_handler },
        { .uri = "/books", .method = HTTP_POST, .handler = books_handler },
        { .uri = "/wifi", .method = HTTP_POST, .handler = wifi_handler },
        { .uri = "/wifi", .method = HTTP_DELETE, .handler = wifi_handler },
        { .uri = "/download", .method = HTTP_GET, .handler = download_handler },
        { .uri = "/screensaver", .method = HTTP_GET, .handler = saver_handler },
        { .uri = "/screensaver", .method = HTTP_PUT, .handler = upload_handler, .user_ctx = (void *)(intptr_t)NAME_IMAGE },
        { .uri = "/screensaver", .method = HTTP_DELETE, .handler = saver_handler },
        { .uri = "/firmware", .method = HTTP_GET, .handler = firmware_info_handler },
        { .uri = "/firmware", .method = HTTP_PUT, .handler = firmware_upload_handler },
        { .uri = "/settings", .method = HTTP_GET, .handler = settings_handler },
        { .uri = "/settings", .method = HTTP_POST, .handler = settings_handler },
        { .uri = "/stats", .method = HTTP_GET, .handler = stats_handler },
        { .uri = "/countdown", .method = HTTP_GET, .handler = countdown_handler },
        { .uri = "/countdown", .method = HTTP_PUT, .handler = countdown_handler },
        { .uri = "/ajie", .method = HTTP_GET, .handler = ext_handler },
        { .uri = "/ajie", .method = HTTP_POST, .handler = ext_handler },
    };
    for (size_t i = 0; i < sizeof(routes)/sizeof(*routes); ++i) {
        err = httpd_register_uri_handler(s_http, &routes[i]); if (err != ESP_OK) goto fail;
    }
    }  // !no_http
    if (cfg->mode == READ_PICO_TRANSFER_MODE_AP) {
        portENTER_CRITICAL(&s_lock);
        s_status.network_ready = true; strcpy(s_status.url, READ_PICO_TRANSFER_URL);
        portEXIT_CRITICAL(&s_lock);
        set_error(ESP_OK);
        ESP_LOGI("transfer", "ap ready url=%s", READ_PICO_TRANSFER_URL);
    } else {
        int64_t now = esp_timer_get_time() / 1000;
        portENTER_CRITICAL(&s_lock); connection_begin(&s_connection, now); portEXIT_CRITICAL(&s_lock);
        read_pico_transfer_service_poll();
    }
    return ESP_OK;
fail:
    clear_secret(&wifi, sizeof(wifi)); clear_secret(&saved, sizeof(saved));
    read_pico_transfer_stop(); set_error(err); return err;
}
#endif
