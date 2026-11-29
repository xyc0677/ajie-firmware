/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 资源分区：内置字体等大块只读资源不再编进程序，而是放在 flash 的 assets 数据分区里的“资源镜像”中。
 * 开机用 esp_partition_mmap 只读映射（走 flash cache，不占 PSRAM/内部 RAM），校验头和 CRC 后按名字取条目。
 * 网页“固件升级”可以上传新的资源镜像，经 ajie_assets_write_* 写回分区。
 *
 * 镜像格式（小端，tools/mk_assets.py 生成并校验）：
 *   头 64 字节：magic "AJASSETS"、u16 格式版本、u16 头+条目表字节数、u16 条目数、u16 标志、u32 镜像总长、
 *   u32 头 CRC32（本字段按 0 计）、u32 数据区 CRC32（[头长, 总长)）、char tag[16]（生成时的固件版本）、保留 20 字节。
 *   条目 48 字节：char name[32]、u32 偏移（相对镜像开头，4 KB 对齐）、u32 长度、u32 CRC32、u32 标志。
 *
 * AJie assets partition: large read-only resources such as the built-in font are no longer compiled into the
 * app; they live in an "assets image" in the flash `assets` data partition. At boot the image is mapped read-only
 * with esp_partition_mmap (through the flash cache, using no PSRAM/internal RAM), its header and CRCs are checked,
 * and entries are looked up by name. The web "firmware update" can upload a new image through ajie_assets_write_*.
 *
 * Image format (little-endian, built and checked by tools/mk_assets.py):
 *   64-byte header: magic "AJASSETS", u16 format version, u16 header+table bytes, u16 entry count, u16 flags,
 *   u32 image length, u32 header CRC32 (this field taken as 0), u32 data CRC32 over [header length, total),
 *   char tag[16] (firmware version that built it), 20 reserved bytes.
 *   48-byte entry: char name[32], u32 offset (from image start, 4 KB aligned), u32 length, u32 CRC32, u32 flags.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AJIE_ASSETS_MAGIC "AJASSETS"
#define AJIE_ASSETS_MAGIC_LEN 8
#define AJIE_ASSETS_FORMAT 1
#define AJIE_ASSETS_HDR_SIZE 64
#define AJIE_ASSETS_ENTRY_SIZE 48
#define AJIE_ASSETS_MAX_ENTRIES 32
#define AJIE_ASSETS_ALIGN 4096
#define AJIE_ASSETS_NAME_MAX 32
// 分区：名字、子类型、旧分区表（0.7.x，没有这一项）时按固定位置补登记。
// Partition: label, subtype, and the fixed spot registered at runtime under an old (0.7.x) table that lacks it.
#define AJIE_ASSETS_LABEL "assets"
#define AJIE_ASSETS_SUBTYPE 0x40
#define AJIE_ASSETS_OFFSET 0xD20000
#define AJIE_ASSETS_SIZE 0x290000
// 条目名。/ Entry names.
#define AJIE_ASSET_FONT "builtin.ttf"

typedef enum {
    AJIE_ASSETS_OK = 0,
    AJIE_ASSETS_SHORT,        ///< 数据不够一个头 / Not enough bytes for a header
    AJIE_ASSETS_BAD_MAGIC,    ///< 不是资源镜像 / Not an assets image
    AJIE_ASSETS_BAD_VERSION,  ///< 格式版本不认识 / Unknown format version
    AJIE_ASSETS_BAD_TABLE,    ///< 条目表大小不对 / Bad entry table size
    AJIE_ASSETS_TOO_LARGE,    ///< 超过分区 / Larger than the partition
    AJIE_ASSETS_BAD_HDR_CRC,  ///< 头 CRC 不对 / Header CRC mismatch
    AJIE_ASSETS_BAD_ENTRY,    ///< 条目越界或名字不对 / Entry out of range or bad name
    AJIE_ASSETS_BAD_DATA_CRC, ///< 数据 CRC 不对 / Data CRC mismatch
    AJIE_ASSETS_NO_PARTITION, ///< 找不到也补不上分区 / Partition missing and could not be registered
    AJIE_ASSETS_MAP_FAILED,   ///< 映射失败 / mmap failed
    AJIE_ASSETS_MISSING_ENTRY,///< 缺少必需条目（字体）/ A required entry (the font) is missing
    AJIE_ASSETS_WRITING,      ///< 正在重写分区 / The partition is being rewritten
} ajie_assets_status_t;

typedef struct {
    uint16_t format;
    uint16_t hdr_size;
    uint16_t count;
    uint32_t total;
    uint32_t hdr_crc;
    uint32_t data_crc;
    char tag[17];
} ajie_assets_info_t;

/* ---- 纯函数（主机测试可用）/ Pure functions (usable in host tests) ---- */

/// zlib 兼容的 CRC-32，可分段：crc = ajie_assets_crc32(crc, ...)，初值 0。
/// zlib-compatible CRC-32, incremental: crc = ajie_assets_crc32(crc, ...), starting from 0.
uint32_t ajie_assets_crc32(uint32_t crc, const void* data, size_t n);
/// 开头是不是资源镜像的魔数。/ Whether the bytes start with the assets magic.
bool ajie_assets_is_image(const uint8_t* head, size_t have);
/// 校验头与条目表（have 至少要到头长），不碰数据区。/ Verify header and entry table (have must reach hdr_size); data untouched.
int ajie_assets_parse_header(const uint8_t* head, size_t have, size_t capacity, ajie_assets_info_t* out);
/// 在已校验的头里按名字找条目。/ Find an entry by name in a verified header.
bool ajie_assets_entry(const uint8_t* head, const ajie_assets_info_t* info, const char* name,
                       uint32_t* offset, uint32_t* length, uint32_t* crc);
/// 给网页用的中文错误。/ Chinese error text for the web page.
const char* ajie_assets_status_text(int status);

#ifndef AJIE_ASSETS_HOST_TEST
#include "esp_err.h"
#include "esp_partition.h"

/* ---- 设备端 / Device side ---- */

/// 找分区、映射、校验；重复调用直接返回结果。/ Find, map and verify; repeated calls return the cached result.
int ajie_assets_init(void);
/// 资源可用（已映射并校验通过、没在重写）。/ Assets usable (mapped, verified, not being rewritten).
bool ajie_assets_ready(void);
/// 最近一次的状态码。/ The latest status code.
int ajie_assets_status(void);
/// 按名字取映射后的只读数据；资源不可用返回 false。/ Mapped read-only data by name; false when unusable.
bool ajie_assets_find(const char* name, const uint8_t** data, size_t* len);
/// 映射的数据还能读（重写分区期间返回 false）。热路径可调。
/// Whether mapped data may still be read (false while the partition is rewritten). Hot-path safe.
bool ajie_assets_readable(void);
/// 资源分区（可能是运行时补登记的），找不到为 NULL。/ The assets partition (possibly registered at runtime), or NULL.
const esp_partition_t* ajie_assets_partition(void);
/// 已校验镜像的信息，无效时 NULL。/ Info of the verified image, NULL when invalid.
const ajie_assets_info_t* ajie_assets_info(void);

/// 流式写入新镜像：begin 校验头（head 须含完整头与条目表）并先擦掉旧镜像的头；write 按序追加；
/// end 核对长度与数据 CRC、回读校验，最后写头。中途失败分区留在“无效”状态，开机进提示页。
/// Stream a new image: begin verifies the header (head must hold the whole header and table) and erases the old
/// header first; write appends in order; end checks length and data CRC, reads back, then writes the header last.
/// A failure midway leaves the partition invalid, so the next boot shows the assets-missing page.
typedef struct {
    const esp_partition_t* part;
    uint8_t* first;       ///< 第一个 4 KB 扇区（头），最后写 / First 4 KB sector (header), written last
    uint32_t total;
    uint32_t pos;
    uint32_t erased;      ///< 已擦到的偏移 / Erased up to this offset
    uint32_t crc;         ///< 数据区滚动 CRC / Running data CRC
    ajie_assets_info_t info;
} ajie_assets_writer_t;

esp_err_t ajie_assets_write_begin(ajie_assets_writer_t* w, const uint8_t* head, size_t have, size_t total, int* status);
esp_err_t ajie_assets_write(ajie_assets_writer_t* w, const void* data, size_t n);
esp_err_t ajie_assets_write_end(ajie_assets_writer_t* w, int* status);
void ajie_assets_write_abort(ajie_assets_writer_t* w);
#endif

#ifdef __cplusplus
}
#endif
