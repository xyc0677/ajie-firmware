/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 传书后处理：多本书的 ZIP 压缩包导入，以及按书里的书名和作者给上传的书改名（设置里开）。
 * 由传书网页的 HTTP 任务调用。
 *
 * Post-upload helpers: importing a multi-book ZIP, and renaming an uploaded book from its title and author (a setting).
 * Called from the transfer page's HTTP task.
 */
#include "ajie_book_import.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_prefs.h"
#include "book_progress.h"
#include "book_source.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "transfer_name.h"
#include "zip_reader.h"

static const char* TAG = "book_import";

// 压缩包炸弹护栏：条目数、解出总量、单条大小（zip_reader 本身每条最多 4 MiB）。
// Zip-bomb guards: entry count, total output and per-entry size (zip_reader itself caps an entry at 4 MiB).
#define IMPORT_MAX_ENTRIES 400
#define IMPORT_MAX_TOTAL (256U * 1024U * 1024U)

static const char* base_of(const char* path) {
    const char* a = strrchr(path, '/');
    const char* b = strrchr(path, '\\');
    const char* s = a > b ? a : b;
    return s ? s + 1 : path;
}

static bool write_file(const char* path, const void* data, size_t n) {
    char tmp[320];
    if (snprintf(tmp, sizeof(tmp), "%s.part", path) >= (int)sizeof(tmp)) return false;
    FILE* f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    return true;
}

int ajie_book_import_zip(const char* zip_path, const char* dest_dir, char* report, size_t report_cap, void* ctx) {
    (void)ctx;
    if (report && report_cap) report[0] = 0;
    zip_reader_t* z = NULL;
    if (zip_open(zip_path, &z) != ESP_OK || !z) {
        if (report) snprintf(report, report_cap, "压缩包打不开或已损坏");
        return -1;
    }
    size_t count = zip_entry_count(z);
    int imported = 0, skipped_big = 0, skipped_other = 0;
    size_t total = 0;
    uint8_t* buf = NULL;
    size_t buf_cap = 0;
    for (size_t i = 0; i < count && i < IMPORT_MAX_ENTRIES; i++) {
        const char* entry = zip_entry_name(z, (int)i);
        if (!entry || !*entry) continue;
        size_t el = strlen(entry);
        if (entry[el - 1] == '/') continue;  // 目录条目 / directory entry
        // 只取最后一段文件名，丢弃任何目录部分（含 ../ 路径穿越）。/ Keep only the last path segment (drops any ../ traversal).
        char name[TRANSFER_NAME_MAX + 8];
        transfer_name_sanitize(base_of(entry), name, sizeof(name));
        if (!transfer_name_book_ext_ok(name)) { skipped_other++; continue; }
        size_t size = zip_entry_size(z, (int)i);
        if (size == 0) { skipped_other++; continue; }
        if (size > ZIP_OUTPUT_MAX) { skipped_big++; continue; }
        if (total + size > IMPORT_MAX_TOTAL) { skipped_other++; break; }
        if (size > buf_cap) {
            free(buf);
            buf = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            buf_cap = buf ? size : 0;
            if (!buf) break;
        }
        if (zip_extract(z, (int)i, buf, size) != ESP_OK) { skipped_other++; continue; }
        char unique[TRANSFER_NAME_MAX + 8], path[320];
        if (!transfer_name_unique(dest_dir, name, unique, sizeof(unique))) { skipped_other++; continue; }
        if (snprintf(path, sizeof(path), "%s/%s", dest_dir, unique) >= (int)sizeof(path)) { skipped_other++; continue; }
        if (write_file(path, buf, size)) {
            total += size;
            imported++;
            (void)book_progress_forget(path);
        } else {
            ESP_LOGW(TAG, "write failed: %s (errno %d)", unique, errno);
            skipped_other++;
        }
    }
    free(buf);
    zip_close(z);
    if (report) {
        if (skipped_big) snprintf(report, report_cap, "已导入 %d 本；%d 本超过 4 MB 未导入，请单独传", imported, skipped_big);
        else if (skipped_other) snprintf(report, report_cap, "已导入 %d 本；%d 个文件不是图书或已跳过", imported, skipped_other);
        else snprintf(report, report_cap, "已导入 %d 本", imported);
    }
    ESP_LOGI(TAG, "zip import: %d books, %d too big, %d other", imported, skipped_big, skipped_other);
    return imported > 0 || skipped_big > 0 || skipped_other == 0 ? imported : -2;
}

bool ajie_book_post_upload(const char* path, char* new_name, size_t cap, void* ctx) {
    (void)ctx;
    if (!ajie_prefs_rename_by_title() || !path || !new_name || cap < TRANSFER_NAME_MAX + 1) return false;
    char title[96] = "", author[64] = "";
    // 只读元数据，不取封面。/ Metadata only, no cover.
    if (book_any_info(path, title, sizeof(title), author, sizeof(author), NULL, NULL, 0) != ESP_OK || !title[0]) return false;
    const char* dot = strrchr(base_of(path), '.');
    if (!dot) return false;
    char ext[16];
    snprintf(ext, sizeof(ext), "%s", dot);
    if (!strcasecmp(ext, ".zip")) snprintf(ext, sizeof(ext), ".fb2.zip");  // 理论上不会到这里 / not expected here
    char want[200];
    if (author[0]) snprintf(want, sizeof(want), "%s - %s%s", title, author, ext);
    else snprintf(want, sizeof(want), "%s%s", title, ext);
    char tidy[TRANSFER_NAME_MAX + 8];
    transfer_name_sanitize(want, tidy, sizeof(tidy));
    const char* old_base = base_of(path);
    if (!strcmp(tidy, old_base)) return false;
    char dir[300];
    size_t dl = (size_t)(old_base - path);
    if (dl == 0 || dl >= sizeof(dir)) return false;
    memcpy(dir, path, dl - 1);  // 去掉结尾的 '/' / drop the trailing '/'
    dir[dl - 1] = 0;
    char unique[TRANSFER_NAME_MAX + 8], to[320];
    if (!transfer_name_unique(dir, tidy, unique, sizeof(unique))) return false;
    if (snprintf(to, sizeof(to), "%s/%s", dir, unique) >= (int)sizeof(to)) return false;
    if (rename(path, to) != 0) return false;
    (void)book_progress_forget(path);
    (void)book_progress_forget(to);
    snprintf(new_name, cap, "%s", unique);
    return true;
}
