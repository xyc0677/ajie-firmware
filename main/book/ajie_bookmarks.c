/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书签存储，格式见 ajie_bookmarks.h。/ AJie bookmark storage; format in ajie_bookmarks.h.
 */
#include "ajie_bookmarks.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_userdata.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#define BM_MAGIC "AJBM"
#define BM_VERSION 1
#define BM_PATH_MAX 288

static const char* TAG = "ajbm";

static aj_bookmark_t* s_list;     // PSRAM，AJ_BM_MAX 条 / PSRAM, AJ_BM_MAX entries
static int s_count;
static char* s_path;              // PSRAM，BM_PATH_MAX 字节 / PSRAM, BM_PATH_MAX bytes
static uint32_t s_size;
static bool s_loaded;
static bool s_unsaved;            // 内存里有没写到卡上的改动 / RAM holds changes not on the card
static int s_stale;               // 卡上旧文件（书已变）里的条数，首次保存时从总数里扣 / Count in a stale file, subtracted from the total on first save
static uint32_t s_seq;
static int s_total = -1;          // -1 未扫描 / -1 not scanned

static bool ensure_mem(void) {
    if (!s_list) s_list = heap_caps_malloc(sizeof(aj_bookmark_t) * AJ_BM_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_path) s_path = heap_caps_malloc(BM_PATH_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_list || !s_path) {
        free(s_list); free(s_path);
        s_list = NULL; s_path = NULL;
        return false;
    }
    return true;
}

// 多用户：每次按当前用户取目录（切换用户后自然分开）。/ Multi-user: resolve the folder per call (switching users splits data).
const char* ajie_bm_dir(void) {
    static char dir[96];
    ajie_user_path(dir, sizeof(dir), "bookmarks");
    return dir;
}

// FNV-1a，文件名只要稳定，碰撞由文件里的完整路径兜底。/ FNV-1a; collisions are caught by the full path stored in the file.
static void file_name(const char* path, char* out, size_t n, const char* ext) {
    uint32_t h = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)path; *p; ++p) h = (h ^ *p) * 16777619u;
    snprintf(out, n, "%s/%08lx.%s", AJ_BM_DIR, (unsigned long)h, ext);
}

static bool read_header(FILE* f, uint16_t* count, uint32_t* size, char* path, size_t cap) {
    uint8_t head[12];
    if (fread(head, 1, sizeof(head), f) != sizeof(head) || memcmp(head, BM_MAGIC, 4) || head[4] != BM_VERSION) return false;
    *count = (uint16_t)(head[6] | head[7] << 8);
    *size = (uint32_t)head[8] | (uint32_t)head[9] << 8 | (uint32_t)head[10] << 16 | (uint32_t)head[11] << 24;
    uint8_t len2[2];
    if (fread(len2, 1, 2, f) != 2) return false;
    size_t len = (size_t)(len2[0] | len2[1] << 8);
    if (!path) return fseek(f, (long)len, SEEK_CUR) == 0;
    if (len >= cap) return false;
    if (fread(path, 1, len, f) != len) return false;
    path[len] = 0;
    return true;
}

static esp_err_t save(void) {
    mkdir("/sdcard/.ajie", 0775);
    mkdir(AJ_BM_DIR, 0775);
    char final[64], tmp[64];
    file_name(s_path, final, sizeof(final), "bm");
    file_name(s_path, tmp, sizeof(tmp), "tmp");
    if (!s_count) {
        // 没有书签就不留文件。/ No bookmarks, no file.
        struct stat st;
        if (stat(final, &st) == 0 && remove(final) != 0) return ESP_FAIL;
        return ESP_OK;
    }
    FILE* f = fopen(tmp, "wb");
    if (!f) return ESP_FAIL;
    size_t len = strlen(s_path);
    uint8_t head[14] = { 'A', 'J', 'B', 'M', BM_VERSION, 0, (uint8_t)s_count, (uint8_t)(s_count >> 8),
                         (uint8_t)s_size, (uint8_t)(s_size >> 8), (uint8_t)(s_size >> 16), (uint8_t)(s_size >> 24),
                         (uint8_t)len, (uint8_t)(len >> 8) };
    bool ok = fwrite(head, 1, sizeof(head), f) == sizeof(head) && fwrite(s_path, 1, len, f) == len &&
              fwrite(s_list, sizeof(aj_bookmark_t), (size_t)s_count, f) == (size_t)s_count;
    ok = (fclose(f) == 0) && ok;
    if (!ok) { remove(tmp); return ESP_FAIL; }
    // FAT 上 rename 不覆盖已有文件，先删旧的。/ FAT rename does not replace, so remove the old file first.
    remove(final);
    if (rename(tmp, final) != 0) { remove(tmp); return ESP_FAIL; }
    return ESP_OK;
}

// 写卡；成功后把旧文件的条数从总数里扣掉一次。/ Write to the card; on success subtract the stale file's count once.
static esp_err_t persist(void) {
    if (save() != ESP_OK) {
        s_unsaved = true;
        ESP_LOGW(TAG, "bookmark save failed, kept in RAM");
        return ESP_ERR_INVALID_STATE;
    }
    s_unsaved = false;
    if (s_stale && s_total >= 0) s_total -= s_stale;
    s_stale = 0;
    return ESP_OK;
}

bool ajie_bookmarks_load(const char* path, uint32_t file_size) {
    if (!path || !ensure_mem()) return false;
    if (s_unsaved && !strcmp(s_path, path) && s_size == file_size) {
        // 同一本书还有没写下去的书签：沿用内存里的，并再试一次写卡。
        // Same book with unsaved bookmarks: keep the RAM list and retry the card.
        s_loaded = true;
        return persist() == ESP_OK;
    }
    if (s_unsaved) persist();  // 上一本没写下去的，卡回来了就补上。/ Flush the previous book if the card is back.
    s_unsaved = false;
    s_count = 0;
    s_stale = 0;
    snprintf(s_path, BM_PATH_MAX, "%s", path);
    s_size = file_size;
    s_loaded = true;
    char name[64];
    file_name(path, name, sizeof(name), "bm");
    FILE* f = fopen(name, "rb");
    if (!f) {
        // 目录能建就说明卡可写。/ The card is writable if the directory can be created.
        mkdir("/sdcard/.ajie", 0775);
        mkdir(AJ_BM_DIR, 0775);
        struct stat st;
        return stat(AJ_BM_DIR, &st) == 0;
    }
    uint16_t count = 0;
    uint32_t size = 0;
    char* stored = heap_caps_malloc(BM_PATH_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool ok = stored && read_header(f, &count, &size, stored, BM_PATH_MAX) && !strcmp(stored, path);
    free(stored);
    if (ok && size != file_size) {
        // 书换了：旧偏移不可信，按空列表处理。/ The book changed: offsets are stale; start empty.
        s_stale = count;
        ok = false;
    }
    if (ok) {
        if (count > AJ_BM_MAX) count = AJ_BM_MAX;
        s_count = (int)fread(s_list, sizeof(aj_bookmark_t), count, f);
        for (int i = 0; i < s_count; ++i) {
            s_list[i].snippet[AJ_BM_SNIPPET - 1] = 0;
            if (s_list[i].seq >= s_seq) s_seq = s_list[i].seq + 1;
        }
    }
    fclose(f);
    ESP_LOGI(TAG, "loaded %d bookmarks", s_count);
    return true;
}

void ajie_bookmarks_unload(void) {
    // 没写下去的保留在内存里，下次装载同一本时沿用。/ Unsaved entries stay in RAM for the next load of the same book.
    s_loaded = false;
    if (!s_unsaved) s_count = 0;
}

int ajie_bookmarks_count(void) { return s_loaded ? s_count : 0; }

const aj_bookmark_t* ajie_bookmarks_at(int index) {
    return s_loaded && index >= 0 && index < s_count ? &s_list[index] : NULL;
}

int ajie_bookmarks_find(uint16_t chapter, uint32_t off_lo, uint32_t off_hi) {
    if (!s_loaded) return -1;
    for (int i = 0; i < s_count; ++i)
        if (s_list[i].chapter == chapter && s_list[i].byte_off >= off_lo && s_list[i].byte_off < off_hi) return i;
    return -1;
}

esp_err_t ajie_bookmarks_add(const aj_bookmark_t* bm) {
    if (!s_loaded || !bm) return ESP_ERR_INVALID_ARG;
    if (s_count >= AJ_BM_MAX) return ESP_ERR_NO_MEM;
    if (s_total < 0) ajie_bookmarks_total();
    int at = 0;
    while (at < s_count && (s_list[at].chapter < bm->chapter ||
                            (s_list[at].chapter == bm->chapter && s_list[at].byte_off <= bm->byte_off))) ++at;
    memmove(&s_list[at + 1], &s_list[at], sizeof(aj_bookmark_t) * (size_t)(s_count - at));
    s_list[at] = *bm;
    s_list[at].seq = s_seq++;
    s_list[at].snippet[AJ_BM_SNIPPET - 1] = 0;
    ++s_count;
    if (s_total >= 0) ++s_total;
    return persist();
}

esp_err_t ajie_bookmarks_remove(int index) {
    if (!s_loaded || index < 0 || index >= s_count) return ESP_ERR_INVALID_ARG;
    if (s_total < 0) ajie_bookmarks_total();
    memmove(&s_list[index], &s_list[index + 1], sizeof(aj_bookmark_t) * (size_t)(s_count - index - 1));
    --s_count;
    if (s_total > 0) --s_total;
    return persist();
}

int ajie_bookmarks_total(void) {
    if (s_total >= 0) return s_total;
    int total = 0;
    DIR* dir = opendir(AJ_BM_DIR);
    if (dir) {
        struct dirent* ent;
        char name[300];
        while ((ent = readdir(dir))) {
            const char* ext = strrchr(ent->d_name, '.');
            if (!ext || strcasecmp(ext, ".bm")) continue;
            snprintf(name, sizeof(name), "%s/%s", AJ_BM_DIR, ent->d_name);
            FILE* f = fopen(name, "rb");
            if (!f) continue;
            uint16_t count;
            uint32_t size;
            if (read_header(f, &count, &size, NULL, 0)) total += count > AJ_BM_MAX ? AJ_BM_MAX : count;
            fclose(f);
        }
        closedir(dir);
    }
    // 只在内存里的（卡上没有）也算上。/ Count RAM-only entries too.
    if (s_unsaved) total += s_count;
    s_total = total;
    return s_total;
}

void ajie_bookmark_snippet(const char* text, size_t len, size_t off, char* out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (!text || off >= len) return;
    const unsigned char* p = (const unsigned char*)text + off;
    const unsigned char* end = (const unsigned char*)text + len;
    // 跳过开头的空白和全角空格。/ Skip leading blanks and ideographic spaces.
    for (;;) {
        if (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
        else if (end - p >= 3 && p[0] == 0xe3 && p[1] == 0x80 && p[2] == 0x80) p += 3;
        else break;
    }
    size_t n = 0;
    bool space = false;
    while (p < end && *p) {
        size_t step = *p < 0x80 ? 1 : *p < 0xe0 ? 2 : *p < 0xf0 ? 3 : 4;
        if ((size_t)(end - p) < step) break;
        if (*p < 0x20) {
            // 控制字符和换行并成一个空格。/ Collapse control characters and newlines into one space.
            if (!space && n + 1 < cap) { out[n++] = ' '; space = true; }
            ++p;
            continue;
        }
        if (n + step >= cap) break;
        memcpy(out + n, p, step);
        n += step;
        p += step;
        space = false;
    }
    while (n && out[n - 1] == ' ') --n;
    out[n] = 0;
}

// 读任意一本书的书签文件（不动当前装载的那本），笔记导出用。书文件大小变了也照读（只给导出看，不再用偏移）。
// Read any book's bookmark file without touching the loaded one, for the notes export. A changed book size is read
// anyway (the export only lists them; the offsets are no longer used).
int ajie_bookmarks_read_for(const char* path, aj_bookmark_t* out, int max) {
    if (!path || !out || max <= 0) return 0;
    char name[64];
    file_name(path, name, sizeof(name), "bm");
    FILE* f = fopen(name, "rb");
    if (!f) return 0;
    uint16_t count = 0;
    uint32_t size = 0;
    char* stored = heap_caps_malloc(BM_PATH_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int n = 0;
    if (stored && read_header(f, &count, &size, stored, BM_PATH_MAX) && !strcmp(stored, path)) {
        if (count > max) count = (uint16_t)max;
        n = (int)fread(out, sizeof(aj_bookmark_t), count, f);
        if (n < 0) n = 0;
    }
    free(stored);
    fclose(f);
    return n;
}

// 书签目录里某个 .bm 文件对应的书路径（读文件头），笔记导出找“只有书签的书”用。
// The book path a .bm file in the bookmark folder belongs to (reads the header); the notes export uses it to find
// books that have bookmarks only.
bool ajie_bookmarks_file_path(const char* file_name, char* path, size_t cap) {
    if (!file_name || !path || !cap) return false;
    char name[96];
    snprintf(name, sizeof(name), "%s/%s", AJ_BM_DIR, file_name);
    FILE* f = fopen(name, "rb");
    if (!f) return false;
    uint16_t count = 0;
    uint32_t size = 0;
    const bool ok = read_header(f, &count, &size, path, cap) && count > 0;
    fclose(f);
    return ok;
}
