/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 资源分区的设备端：找分区（旧分区表没有就按固定位置补登记）、只读映射、校验，以及网页升级时的流式重写。
 * 映射走 flash cache，不占 PSRAM/内部 RAM；映射一直保留到重启。
 *
 * Device side of the assets partition: find it (registering the fixed spot at runtime under an old table),
 * map it read-only, verify it, and stream-rewrite it for web updates. The map goes through the flash cache,
 * using no PSRAM/internal RAM, and stays until reboot.
 */
#include <string.h>

#include "ajie_assets.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"
#include "esp_system.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"

static const char* TAG = "ajie_assets";

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_inited;
static int s_status = AJIE_ASSETS_NO_PARTITION;
static volatile bool s_writing;
static const esp_partition_t* s_part;
static const uint8_t* s_base;
static esp_partition_mmap_handle_t s_map;
static ajie_assets_info_t s_info;

static const esp_partition_t* find_partition(void) {
    const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY,
                                                        AJIE_ASSETS_LABEL);
    if (p != NULL) return p;
    // 0.7.x 的分区表没有 assets：网页只升了程序时，分区表还是旧的。旧表在 0xD12000 之后是空的，
    // 按新表的位置补登记一个（不和已有分区重叠才会成功），这样网页也能把资源镜像写进来。
    // A 0.7.x table has no assets entry: a web update replaces only the app, not the table. The old table leaves
    // everything after 0xD12000 unused, so register the new table's spot at runtime (it only succeeds when it
    // overlaps nothing); then the web page can write the assets image there as well.
    esp_err_t err = esp_partition_register_external(NULL, AJIE_ASSETS_OFFSET, AJIE_ASSETS_SIZE, AJIE_ASSETS_LABEL,
                                                    ESP_PARTITION_TYPE_DATA, AJIE_ASSETS_SUBTYPE, &p);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no assets partition, register at 0x%X failed: %s", AJIE_ASSETS_OFFSET, esp_err_to_name(err));
        return NULL;
    }
    ESP_LOGW(TAG, "old partition table: registered assets at 0x%X (%u KB)", AJIE_ASSETS_OFFSET,
             (unsigned)(AJIE_ASSETS_SIZE / 1024));
    return p;
}

// 整段 CRC 约 240 ms。结果记在 NVS（键 "asv" = 通过校验的 data_crc）：同一份镜像下次开机直接信它，换了镜像（网页更新/USB 刷机）
// data_crc 变了就重新校验一次再记。注意：深睡/关机唤醒是 PMU 断电再上电，复位原因是 POWERON 而不是 DEEPSLEEP，所以不能靠复位原因判断。
// The full CRC costs about 240 ms. The passing data_crc is remembered in NVS (key "asv"): the same image is trusted on the next boot,
// and a new image (web update / USB flash) changes data_crc and is verified once more. Note the deep sleep / off wake is a PMU power cut
// and power on, whose reset reason is POWERON, not DEEPSLEEP, so the reset reason cannot be used.
#define ASV_NS "ajboot"
#define ASV_KEY "asv"
static bool crc_known_good(uint32_t crc) {
    nvs_handle_t h;
    uint32_t v = 0;
    if (!crc || nvs_open(ASV_NS, NVS_READONLY, &h) != ESP_OK) return false;
    const bool ok = nvs_get_u32(h, ASV_KEY, &v) == ESP_OK && v == crc;
    nvs_close(h);
    return ok;
}
static void crc_remember(uint32_t crc) {
    nvs_handle_t h;
    if (nvs_open(ASV_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, ASV_KEY, crc);
    nvs_commit(h);
    nvs_close(h);
}

static int verify_mapped(const uint8_t* base, size_t cap) {
    int st = ajie_assets_parse_header(base, cap, cap, &s_info);
    if (st != AJIE_ASSETS_OK) return st;
    if (!crc_known_good(s_info.data_crc)) {
        if (ajie_assets_crc32(0, base + s_info.hdr_size, s_info.total - s_info.hdr_size) != s_info.data_crc) {
            return AJIE_ASSETS_BAD_DATA_CRC;
        }
        crc_remember(s_info.data_crc);
    }
    uint32_t off, len;
    if (!ajie_assets_entry(base, &s_info, AJIE_ASSET_FONT, &off, &len, NULL) || len == 0) {
        return AJIE_ASSETS_MISSING_ENTRY;
    }
    return AJIE_ASSETS_OK;
}

int ajie_assets_init(void) {
    if (s_inited) return s_status;
    s_inited = true;
    s_part = find_partition();
    if (s_part == NULL) return s_status = AJIE_ASSETS_NO_PARTITION;
    // 先只映射第一个 64 KB 页读头，知道总长后再映射整个镜像。/ Map the first 64 KB page for the header, then the whole image.
    const void* p = NULL;
    esp_partition_mmap_handle_t h;
    const size_t probe = s_part->size < 0x10000 ? s_part->size : 0x10000;
    if (esp_partition_mmap(s_part, 0, probe, ESP_PARTITION_MMAP_DATA, &p, &h) != ESP_OK) {
        return s_status = AJIE_ASSETS_MAP_FAILED;
    }
    ajie_assets_info_t info;
    int st = ajie_assets_parse_header(p, probe, s_part->size, &info);
    esp_partition_munmap(h);
    if (st != AJIE_ASSETS_OK) {
        ESP_LOGE(TAG, "header invalid: %s", ajie_assets_status_text(st));
        return s_status = st;
    }
    if (esp_partition_mmap(s_part, 0, info.total, ESP_PARTITION_MMAP_DATA, &p, &s_map) != ESP_OK) {
        return s_status = AJIE_ASSETS_MAP_FAILED;
    }
    st = verify_mapped(p, info.total);
    if (st != AJIE_ASSETS_OK) {
        esp_partition_munmap(s_map);
        memset(&s_info, 0, sizeof(s_info));
        ESP_LOGE(TAG, "image invalid: %s", ajie_assets_status_text(st));
        return s_status = st;
    }
    s_base = p;
    ESP_LOGI(TAG, "assets %s: %u entries, %u KB at 0x%X", s_info.tag, (unsigned)s_info.count,
             (unsigned)(s_info.total / 1024), (unsigned)s_part->address);
    return s_status = AJIE_ASSETS_OK;
}

bool ajie_assets_readable(void) {
    return s_base != NULL && !s_writing;
}

bool ajie_assets_ready(void) {
    return ajie_assets_init() == AJIE_ASSETS_OK && ajie_assets_readable();
}

int ajie_assets_status(void) {
    if (s_writing) return AJIE_ASSETS_WRITING;
    return ajie_assets_init();
}

const esp_partition_t* ajie_assets_partition(void) {
    ajie_assets_init();
    return s_part;
}

const ajie_assets_info_t* ajie_assets_info(void) {
    return ajie_assets_ready() ? &s_info : NULL;
}

bool ajie_assets_find(const char* name, const uint8_t** data, size_t* len) {
    if (!ajie_assets_ready()) return false;
    uint32_t off, n;
    if (!ajie_assets_entry(s_base, &s_info, name, &off, &n, NULL)) return false;
    if (data != NULL) *data = s_base + off;
    if (len != NULL) *len = n;
    return true;
}

/* ---- 重写 / Rewrite ---- */

static void set_writing(bool on) {
    portENTER_CRITICAL(&s_lock);
    s_writing = on;
    portEXIT_CRITICAL(&s_lock);
}

// 按 64 KB 块往前擦，单次擦除时间短，不会超过网页接收超时。/ Erase ahead in 64 KB blocks so no single erase outlasts the receive timeout.
static esp_err_t erase_to(ajie_assets_writer_t* w, uint32_t end) {
    while (w->erased < end) {
        uint32_t next = (w->erased + 0x10000) & ~(uint32_t)0xFFFF;
        if (next > w->part->size) next = w->part->size;
        esp_err_t err = esp_partition_erase_range(w->part, w->erased, next - w->erased);
        if (err != ESP_OK) return err;
        w->erased = next;
    }
    return ESP_OK;
}

esp_err_t ajie_assets_write_begin(ajie_assets_writer_t* w, const uint8_t* head, size_t have, size_t total, int* status) {
    memset(w, 0, sizeof(*w));
    int st = AJIE_ASSETS_NO_PARTITION;
    w->part = ajie_assets_partition();
    if (w->part != NULL) {
        st = ajie_assets_parse_header(head, have, w->part->size, &w->info);
        if (st == AJIE_ASSETS_OK && w->info.total != total) st = AJIE_ASSETS_SHORT;
    }
    if (status != NULL) *status = st;
    if (st != AJIE_ASSETS_OK) return ESP_ERR_INVALID_ARG;
    w->first = heap_caps_malloc(AJIE_ASSETS_ALIGN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (w->first == NULL) return ESP_ERR_NO_MEM;
    memset(w->first, 0xFF, AJIE_ASSETS_ALIGN);
    w->total = (uint32_t)total;
    // 从这一刻起映射的数据不再可信：字体引擎读不到就当缺字，不会读到写了一半的内容。
    // From here the mapped data is not trustworthy: the font engine treats reads as missing glyphs instead of
    // seeing half-written data.
    set_writing(true);
    ESP_LOGI(TAG, "rewrite begin tag=%s bytes=%u", w->info.tag, (unsigned)total);
    // 先擦第一个块：旧镜像的头没了，断电也只会进提示页。/ Erase the first block first: with the old header gone a power cut only leads to the prompt page.
    esp_err_t err = erase_to(w, 0x10000 < w->total ? 0x10000 : AJIE_ASSETS_ALIGN);
    if (err != ESP_OK) ajie_assets_write_abort(w);
    return err;
}

esp_err_t ajie_assets_write(ajie_assets_writer_t* w, const void* data, size_t n) {
    if (w->first == NULL) return ESP_ERR_INVALID_STATE;
    if (n > w->total - w->pos) return ESP_ERR_INVALID_SIZE;
    const uint8_t* p = data;
    // 数据区 CRC 只算头后面的部分。/ The data CRC covers bytes after the header only.
    if (w->pos + n > w->info.hdr_size) {
        const uint32_t from = w->pos > w->info.hdr_size ? w->pos : w->info.hdr_size;
        w->crc = ajie_assets_crc32(w->crc, p + (from - w->pos), w->pos + n - from);
    }
    // 第一个扇区先留在内存里，最后才写。/ Keep the first sector in memory; it is written last.
    if (w->pos < AJIE_ASSETS_ALIGN) {
        size_t k = AJIE_ASSETS_ALIGN - w->pos;
        if (k > n) k = n;
        memcpy(w->first + w->pos, p, k);
        w->pos += (uint32_t)k;
        p += k;
        n -= k;
    }
    if (n == 0) return ESP_OK;
    esp_err_t err = erase_to(w, w->pos + (uint32_t)n);
    if (err == ESP_OK) err = esp_partition_write(w->part, w->pos, p, n);
    if (err == ESP_OK) w->pos += (uint32_t)n;
    return err;
}

esp_err_t ajie_assets_write_end(ajie_assets_writer_t* w, int* status) {
    int st = AJIE_ASSETS_SHORT;
    esp_err_t err = ESP_ERR_INVALID_SIZE;
    if (w->first != NULL && w->pos == w->total) {
        st = w->crc == w->info.data_crc ? AJIE_ASSETS_OK : AJIE_ASSETS_BAD_DATA_CRC;
        err = st == AJIE_ASSETS_OK ? ESP_OK : ESP_ERR_INVALID_CRC;
    }
    // 回读核对写进 flash 的数据，再写头。/ Read back what reached flash before writing the header.
    if (err == ESP_OK && w->total > AJIE_ASSETS_ALIGN) {
        uint8_t* buf = heap_caps_malloc(AJIE_ASSETS_ALIGN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        uint32_t crc = ajie_assets_crc32(0, w->first + w->info.hdr_size, AJIE_ASSETS_ALIGN - w->info.hdr_size);
        if (buf == NULL) err = ESP_ERR_NO_MEM;
        for (uint32_t off = AJIE_ASSETS_ALIGN; err == ESP_OK && off < w->total; off += AJIE_ASSETS_ALIGN) {
            const uint32_t k = w->total - off < AJIE_ASSETS_ALIGN ? w->total - off : AJIE_ASSETS_ALIGN;
            err = esp_partition_read(w->part, off, buf, k);
            if (err == ESP_OK) crc = ajie_assets_crc32(crc, buf, k);
        }
        heap_caps_free(buf);
        if (err == ESP_OK && crc != w->info.data_crc) {
            ESP_LOGE(TAG, "read-back CRC mismatch");
            st = AJIE_ASSETS_BAD_DATA_CRC;
            err = ESP_ERR_INVALID_CRC;
        }
    }
    if (err == ESP_OK) err = esp_partition_write(w->part, 0, w->first, AJIE_ASSETS_ALIGN);
    if (err == ESP_OK) {
        uint8_t* back = heap_caps_malloc(w->info.hdr_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        err = back == NULL ? ESP_ERR_NO_MEM : esp_partition_read(w->part, 0, back, w->info.hdr_size);
        if (err == ESP_OK && memcmp(back, w->first, w->info.hdr_size) != 0) err = ESP_ERR_INVALID_CRC;
        heap_caps_free(back);
    }
    if (status != NULL) *status = err == ESP_OK ? AJIE_ASSETS_OK : (st != AJIE_ASSETS_OK ? st : AJIE_ASSETS_BAD_DATA_CRC);
    ESP_LOGI(TAG, "rewrite end: %s", esp_err_to_name(err));
    heap_caps_free(w->first);
    w->first = NULL;
    // 无论成败映射都不再用：成功后要重启才映射新镜像。/ The old map stays unused either way; a restart maps the new image.
    return err;
}

void ajie_assets_write_abort(ajie_assets_writer_t* w) {
    if (w == NULL) return;
    heap_caps_free(w->first);
    w->first = NULL;
    ESP_LOGW(TAG, "rewrite aborted at %u/%u", (unsigned)w->pos, (unsigned)w->total);
}
