/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 资源镜像格式的纯函数：CRC32、头校验、按名字找条目。不碰 flash，主机测试直接编译这个文件。
 * Pure functions for the assets image format: CRC32, header checks, entry lookup by name. No flash access;
 * host tests compile this file directly.
 */
#include <string.h>

#include "ajie_assets.h"

static uint32_t rd16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// 4 位查表：表只有 16 项，放 flash 也不占地方；1.2 MB 开机校验约几十毫秒。
// Nibble table: only 16 entries; verifying 1.2 MB at boot takes a few tens of milliseconds.
static const uint32_t k_crc_nibble[16] = {
    0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
    0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
};

uint32_t ajie_assets_crc32(uint32_t crc, const void* data, size_t n) {
    const uint8_t* p = data;
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ k_crc_nibble[crc & 15];
        crc = (crc >> 4) ^ k_crc_nibble[crc & 15];
    }
    return ~crc;
}

bool ajie_assets_is_image(const uint8_t* head, size_t have) {
    return head != NULL && have >= AJIE_ASSETS_MAGIC_LEN && memcmp(head, AJIE_ASSETS_MAGIC, AJIE_ASSETS_MAGIC_LEN) == 0;
}

int ajie_assets_parse_header(const uint8_t* head, size_t have, size_t capacity, ajie_assets_info_t* out) {
    if (out != NULL) memset(out, 0, sizeof(*out));
    if (head == NULL || have < AJIE_ASSETS_HDR_SIZE) return AJIE_ASSETS_SHORT;
    if (!ajie_assets_is_image(head, have)) return AJIE_ASSETS_BAD_MAGIC;
    ajie_assets_info_t info = {
        .format = (uint16_t)rd16(head + 8),
        .hdr_size = (uint16_t)rd16(head + 10),
        .count = (uint16_t)rd16(head + 12),
        .total = rd32(head + 16),
        .hdr_crc = rd32(head + 20),
        .data_crc = rd32(head + 24),
    };
    if (info.format != AJIE_ASSETS_FORMAT) return AJIE_ASSETS_BAD_VERSION;
    if (info.count < 1 || info.count > AJIE_ASSETS_MAX_ENTRIES
        || info.hdr_size != AJIE_ASSETS_HDR_SIZE + AJIE_ASSETS_ENTRY_SIZE * info.count) {
        return AJIE_ASSETS_BAD_TABLE;
    }
    if (info.total < info.hdr_size) return AJIE_ASSETS_BAD_TABLE;
    if (capacity != 0 && info.total > capacity) return AJIE_ASSETS_TOO_LARGE;
    if (have < info.hdr_size) return AJIE_ASSETS_SHORT;
    // 头 CRC：第 20..23 字节按 0 计。/ Header CRC: bytes 20..23 count as zero.
    static const uint8_t zero[4] = {0};
    uint32_t crc = ajie_assets_crc32(0, head, 20);
    crc = ajie_assets_crc32(crc, zero, 4);
    crc = ajie_assets_crc32(crc, head + 24, info.hdr_size - 24);
    if (crc != info.hdr_crc) return AJIE_ASSETS_BAD_HDR_CRC;
    for (unsigned i = 0; i < info.count; i++) {
        const uint8_t* e = head + AJIE_ASSETS_HDR_SIZE + AJIE_ASSETS_ENTRY_SIZE * i;
        const uint32_t off = rd32(e + 32), len = rd32(e + 36);
        if (e[0] == 0 || memchr(e, 0, AJIE_ASSETS_NAME_MAX) == NULL) return AJIE_ASSETS_BAD_ENTRY;
        if (off < info.hdr_size || off % AJIE_ASSETS_ALIGN || off > info.total || len > info.total - off) {
            return AJIE_ASSETS_BAD_ENTRY;
        }
    }
    size_t t = 0;
    while (t < 16 && head[28 + t] != 0) {
        const uint8_t c = head[28 + t];
        info.tag[t++] = (char)(c >= 32 && c < 127 ? c : '?');
    }
    info.tag[t] = '\0';
    if (out != NULL) *out = info;
    return AJIE_ASSETS_OK;
}

bool ajie_assets_entry(const uint8_t* head, const ajie_assets_info_t* info, const char* name,
                       uint32_t* offset, uint32_t* length, uint32_t* crc) {
    if (head == NULL || info == NULL || name == NULL) return false;
    for (unsigned i = 0; i < info->count; i++) {
        const uint8_t* e = head + AJIE_ASSETS_HDR_SIZE + AJIE_ASSETS_ENTRY_SIZE * i;
        if (strncmp((const char*)e, name, AJIE_ASSETS_NAME_MAX) != 0) continue;
        if (offset != NULL) *offset = rd32(e + 32);
        if (length != NULL) *length = rd32(e + 36);
        if (crc != NULL) *crc = rd32(e + 40);
        return true;
    }
    return false;
}

const char* ajie_assets_status_text(int status) {
    switch (status) {
    case AJIE_ASSETS_OK: return "资源镜像有效";
    case AJIE_ASSETS_SHORT: return "文件太小，不是完整的资源镜像";
    case AJIE_ASSETS_BAD_MAGIC: return "不是 AJie 资源镜像";
    case AJIE_ASSETS_BAD_VERSION: return "资源镜像格式版本不受支持，请换用与固件配套的 assets.bin";
    case AJIE_ASSETS_BAD_TABLE: return "资源镜像条目表损坏";
    case AJIE_ASSETS_TOO_LARGE: return "资源镜像超过资源分区容量";
    case AJIE_ASSETS_BAD_HDR_CRC: return "资源镜像头校验失败（文件损坏）";
    case AJIE_ASSETS_BAD_ENTRY: return "资源镜像条目越界（文件损坏）";
    case AJIE_ASSETS_BAD_DATA_CRC: return "资源镜像数据校验失败（文件不完整或已损坏）";
    case AJIE_ASSETS_NO_PARTITION: return "设备上没有资源分区";
    case AJIE_ASSETS_MAP_FAILED: return "资源分区映射失败";
    case AJIE_ASSETS_MISSING_ENTRY: return "资源镜像缺少内置字体";
    case AJIE_ASSETS_WRITING: return "资源分区正在写入";
    default: return "资源镜像校验失败";
    }
}
