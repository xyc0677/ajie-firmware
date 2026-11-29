/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 主 NVS 抢救。见 ajie_nvs_rescue.h。只读解析按 ESP-IDF NVS 格式（nvs_flash/src/nvs_page.hpp、nvs_types.hpp）：
 * 每页 4096 字节 = 32 字节页头（状态、序号）+ 32 字节条目状态表（每条 2 位，0b10 = 已写入）+ 126 个 32 字节条目；
 * 条目 = 命名空间号、类型、跨度、块号、CRC32、16 字节键、8 字节数据；变长类型（字符串、blob 块）的正文接在后面的
 * span-1 个条目里，自带长度和 CRC。命名空间本身是 0 号命名空间里的 U8 条目（键 = 名字，值 = 编号）。
 *
 * AJie main-NVS rescue. See ajie_nvs_rescue.h. The read-only parse follows the ESP-IDF NVS format
 * (nvs_flash/src/nvs_page.hpp, nvs_types.hpp): a 4096-byte page = 32-byte header (state, sequence) + 32-byte entry
 * state table (2 bits each, 0b10 = written) + 126 entries of 32 bytes; an entry = namespace index, type, span,
 * chunk index, CRC32, 16-byte key, 8 data bytes; variable-length types (strings, blob chunks) carry their payload in
 * the following span-1 entries with their own length and CRC. Namespaces are U8 entries in namespace 0
 * (key = name, value = index).
 */
#include "ajie_nvs_rescue.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char* TAG = "ajie_nvs_rescue";

#define PAGE_SIZE 4096
#define ENTRIES 126
#define ST_ACTIVE 0xFFFFFFFEu
#define ST_FULL 0xFFFFFFFCu
#define ST_FREEING 0xFFFFFFF8u
#define MAX_PAGES 64
#define MAX_RECS 1024

enum {
    T_U8 = 0x01, T_I8 = 0x11, T_U16 = 0x02, T_I16 = 0x12, T_U32 = 0x04, T_I32 = 0x14, T_U64 = 0x08, T_I64 = 0x18,
    T_SZ = 0x21, T_BLOB = 0x41, T_BLOB_DATA = 0x42, T_BLOB_IDX = 0x48,
};

typedef struct {
    const uint8_t* data;  ///< 原始镜像里的正文 / Payload inside the raw image
    uint32_t len;         ///< 正文长度（BLOB_IDX 为整块长度）/ Payload length (whole blob length for BLOB_IDX)
    char key[16];
    uint8_t ns, type, chunk, count, start;
    bool live;
} rec_t;

static uint8_t* s_raw;
static size_t s_raw_len;
static bool s_ran;
static int s_restored, s_failed;

static uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }

// 与 Item::calculateCrc32 相同：跳过 CRC 字段本身。/ Same as Item::calculateCrc32: the CRC field itself is skipped.
static uint32_t item_crc(const uint8_t* it) {
    uint32_t r = 0xffffffff;
    r = esp_rom_crc32_le(r, it, 4);
    r = esp_rom_crc32_le(r, it + 8, 16);
    r = esp_rom_crc32_le(r, it + 24, 8);
    return r;
}

static int prim_size(uint8_t type) {
    switch (type) {
        case T_U8: case T_I8: return 1;
        case T_U16: case T_I16: return 2;
        case T_U32: case T_I32: return 4;
        case T_U64: case T_I64: return 8;
        default: return 0;
    }
}

typedef struct {
    rec_t* recs;
    int n;
    char (*ns)[16];  ///< 编号 → 名字 / Index -> name
} parse_t;

static void add_rec(parse_t* p, const rec_t* r) {
    // 后写的覆盖先写的（按页序号、条目顺序处理）。/ Later writes win (pages by sequence, entries in order).
    for (int i = 0; i < p->n; i++) {
        rec_t* o = &p->recs[i];
        if (o->live && o->ns == r->ns && o->type == r->type && !strcmp(o->key, r->key) &&
            (r->type != T_BLOB_DATA || o->chunk == r->chunk)) o->live = false;
    }
    if (p->n < MAX_RECS) p->recs[p->n++] = *r;
}

static void parse_page(parse_t* p, const uint8_t* pg) {
    const uint8_t* bm = pg + 32;
    for (int i = 0; i < ENTRIES;) {
        const int st = (get32(bm + (i / 16) * 4) >> ((i % 16) * 2)) & 3;
        if (st != 2) { i++; continue; }
        const uint8_t* it = pg + 64 + i * 32;
        const int span = it[2];
        if (span < 1 || i + span > ENTRIES || item_crc(it) != get32(it + 4)) { i++; continue; }
        rec_t r = { .ns = it[0], .type = it[1], .chunk = it[3], .live = true };
        memcpy(r.key, it + 8, 15);
        r.key[15] = 0;
        bool ok = true;
        if (prim_size(r.type)) {
            r.data = it + 24;
            r.len = (uint32_t)prim_size(r.type);
        } else if (r.type == T_SZ || r.type == T_BLOB || r.type == T_BLOB_DATA) {
            r.len = get16(it + 24);
            r.data = it + 32;
            ok = r.len <= (uint32_t)(span - 1) * 32 && esp_rom_crc32_le(0xffffffff, r.data, r.len) == get32(it + 28);
        } else if (r.type == T_BLOB_IDX) {
            r.len = get32(it + 24);
            r.count = it[28];
            r.start = it[29];
        } else ok = false;
        if (ok && r.ns == 0 && r.type == T_U8) {
            // 命名空间登记。/ A namespace registration.
            const uint8_t idx = it[24];
            if (idx && idx != 255) snprintf(p->ns[idx], 16, "%s", r.key);
        } else if (ok && r.ns != 0 && r.ns != 255 && r.key[0]) add_rec(p, &r);
        i += span;
    }
}

static esp_err_t write_rec(nvs_handle_t h, const parse_t* p, const rec_t* r) {
    const uint8_t* d = r->data;
    switch (r->type) {
        case T_U8: return nvs_set_u8(h, r->key, d[0]);
        case T_I8: return nvs_set_i8(h, r->key, (int8_t)d[0]);
        case T_U16: return nvs_set_u16(h, r->key, get16(d));
        case T_I16: return nvs_set_i16(h, r->key, (int16_t)get16(d));
        case T_U32: return nvs_set_u32(h, r->key, get32(d));
        case T_I32: return nvs_set_i32(h, r->key, (int32_t)get32(d));
        case T_U64: return nvs_set_u64(h, r->key, (uint64_t)get32(d) | (uint64_t)get32(d + 4) << 32);
        case T_I64: return nvs_set_i64(h, r->key, (int64_t)((uint64_t)get32(d) | (uint64_t)get32(d + 4) << 32));
        case T_SZ: {
            if (!r->len || d[r->len - 1] != 0) return ESP_ERR_INVALID_SIZE;
            return nvs_set_str(h, r->key, (const char*)d);
        }
        case T_BLOB: return nvs_set_blob(h, r->key, d, r->len);
        case T_BLOB_IDX: {
            // 按块号拼回整个 blob；缺块或长度不符就放弃这一项。/ Reassemble by chunk index; skip on a gap or length mismatch.
            uint8_t* buf = heap_caps_malloc(r->len ? r->len : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!buf) return ESP_ERR_NO_MEM;
            uint32_t have = 0;
            for (int c = r->start; c < r->start + r->count; c++) {
                const rec_t* part = NULL;
                for (int i = 0; i < p->n; i++) {
                    const rec_t* x = &p->recs[i];
                    if (x->live && x->type == T_BLOB_DATA && x->ns == r->ns && x->chunk == c && !strcmp(x->key, r->key)) { part = x; break; }
                }
                if (!part || have + part->len > r->len) { free(buf); return ESP_ERR_NOT_FOUND; }
                memcpy(buf + have, part->data, part->len);
                have += part->len;
            }
            esp_err_t err = have == r->len ? nvs_set_blob(h, r->key, buf, r->len) : ESP_ERR_INVALID_SIZE;
            free(buf);
            return err;
        }
        default: return ESP_ERR_NOT_SUPPORTED;  // BLOB_DATA 由 BLOB_IDX 带着写 / Chunks are written with their index
    }
}

static void restore_ns(const parse_t* p, int idx) {
    nvs_handle_t h;
    if (nvs_open(p->ns[idx], NVS_READWRITE, &h) != ESP_OK) { s_failed++; return; }
    for (int i = 0; i < p->n; i++) {
        const rec_t* r = &p->recs[i];
        if (!r->live || r->ns != idx || r->type == T_BLOB_DATA) continue;
        esp_err_t err = write_rec(h, p, r);
        if (err == ESP_OK) s_restored++;
        else { s_failed++; ESP_LOGW(TAG, "%s/%s: %s", p->ns[idx], r->key, esp_err_to_name(err)); }
    }
    nvs_commit(h);
    nvs_close(h);
}

static void restore(void) {
    parse_t p = {
        .recs = heap_caps_calloc(MAX_RECS, sizeof(rec_t), MALLOC_CAP_SPIRAM),
        .ns = heap_caps_calloc(256, 16, MALLOC_CAP_SPIRAM),
    };
    if (!p.recs || !p.ns) { free(p.recs); free(p.ns); return; }
    // 有效页按序号从旧到新处理。/ Process valid pages from the oldest sequence to the newest.
    int order[MAX_PAGES], n = 0;
    for (size_t off = 0; off + PAGE_SIZE <= s_raw_len && n < MAX_PAGES; off += PAGE_SIZE) {
        const uint32_t st = get32(s_raw + off);
        if (st == ST_ACTIVE || st == ST_FULL || st == ST_FREEING) order[n++] = (int)(off / PAGE_SIZE);
    }
    for (int a = 1; a < n; a++)
        for (int b = a; b > 0 && get32(s_raw + order[b - 1] * PAGE_SIZE + 4) > get32(s_raw + order[b] * PAGE_SIZE + 4); b--) {
            int t = order[b]; order[b] = order[b - 1]; order[b - 1] = t;
        }
    for (int i = 0; i < n; i++) parse_page(&p, s_raw + order[i] * PAGE_SIZE);
    // 关键数据先写，空间不够时也先保住它们。/ Critical data first so it survives even if space runs out.
    static const char* const k_first[] = { "rp_wifi", "weread", "ajsync", "sec", "read_pico", "ajie", "rp_books", "ajrel" };
    bool done[256] = { false };
    for (size_t k = 0; k < sizeof(k_first) / sizeof(k_first[0]); k++)
        for (int idx = 1; idx < 255; idx++)
            if (!done[idx] && !strcmp(p.ns[idx], k_first[k])) { restore_ns(&p, idx); done[idx] = true; }
    for (int idx = 1; idx < 255; idx++)
        if (!done[idx] && p.ns[idx][0]) restore_ns(&p, idx);
    ESP_LOGW(TAG, "restored %d entries, %d failed, from %d pages", s_restored, s_failed, n);
    free(p.recs);
    free(p.ns);
}

esp_err_t ajie_nvs_rescue_reinit(esp_err_t first_err) {
    ESP_LOGE(TAG, "nvs init %s: rescuing entries before the erase", esp_err_to_name(first_err));
    s_ran = true;
    const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS,
                                                           NVS_DEFAULT_PART_NAME);
    if (part) {
        s_raw = heap_caps_malloc(part->size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_raw && esp_partition_read(part, 0, s_raw, part->size) == ESP_OK) s_raw_len = part->size;
        else { free(s_raw); s_raw = NULL; }
    }
    esp_err_t err = nvs_flash_erase();
    if (err == ESP_OK) err = nvs_flash_init();
    if (err == ESP_OK && s_raw) restore();
    return err;
}

bool ajie_nvs_rescue_pending(void) { return s_raw != NULL; }

bool ajie_nvs_rescue_result(int* restored, int* failed) {
    if (restored) *restored = s_restored;
    if (failed) *failed = s_failed;
    return s_ran;
}

void ajie_nvs_rescue_export(void) {
    if (!s_raw) return;
    mkdir("/sdcard/.ajie", 0755);
    char path[64];
    const unsigned tag = (unsigned)(esp_random() & 0xffffff);
    snprintf(path, sizeof(path), "/sdcard/.ajie/nvs-rescue-%06x.bin", tag);
    FILE* f = fopen(path, "wb");
    if (!f) return;  // 卡还不能写，下次再试 / The card is not writable yet; retry later
    const bool ok = fwrite(s_raw, 1, s_raw_len, f) == s_raw_len;
    fclose(f);
    snprintf(path, sizeof(path), "/sdcard/.ajie/nvs-rescue-%06x.txt", tag);
    f = fopen(path, "w");
    if (f) {
        fprintf(f, "AJie NVS rescue\nraw image: nvs-rescue-%06x.bin (%u bytes)\nrestored entries: %d\nfailed entries: %d\n",
                tag, (unsigned)s_raw_len, s_restored, s_failed);
        fclose(f);
    }
    ESP_LOGI(TAG, "raw image saved (%s)", ok ? "ok" : "short write");
    free(s_raw);
    s_raw = NULL;
}
