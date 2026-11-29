/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 资源镜像格式主机测试：用固件里同一份解析代码（components/ajie_assets/ajie_assets_format.c）校验
 * tools/mk_assets.py 生成的镜像，再逐项改坏确认都能拒绝。用法：tools/run_ajie_assets_host_test.sh
 *
 * Assets image host test: verify an image from tools/mk_assets.py with the firmware's own parser
 * (components/ajie_assets/ajie_assets_format.c), then corrupt it field by field and check each is rejected.
 * Usage: tools/run_ajie_assets_host_test.sh
 */
#ifndef AJIE_ASSETS_HOST_TEST
#define AJIE_ASSETS_HOST_TEST
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_assets.h"

static uint8_t* load(const char* path, size_t* n) {
    FILE* f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* p = malloc(*n);
    assert(p && fread(p, 1, *n, f) == *n);
    fclose(f);
    return p;
}

static int full_check(const uint8_t* img, size_t n) {
    ajie_assets_info_t info;
    int st = ajie_assets_parse_header(img, n, AJIE_ASSETS_SIZE, &info);
    if (st != AJIE_ASSETS_OK) return st;
    if (info.total != n) return AJIE_ASSETS_SHORT;
    if (ajie_assets_crc32(0, img + info.hdr_size, info.total - info.hdr_size) != info.data_crc) return AJIE_ASSETS_BAD_DATA_CRC;
    return AJIE_ASSETS_OK;
}

int main(int argc, char** argv) {
    assert(argc == 3);
    // zlib 的标准校验值。/ zlib's standard check value.
    assert(ajie_assets_crc32(0, "123456789", 9) == 0xCBF43926u);
    assert(ajie_assets_crc32(ajie_assets_crc32(0, "1234", 4), "56789", 5) == 0xCBF43926u);
    size_t n, fn;
    uint8_t* img = load(argv[1], &n);
    uint8_t* font = load(argv[2], &fn);
    assert(ajie_assets_is_image(img, n));
    assert(full_check(img, n) == AJIE_ASSETS_OK);
    ajie_assets_info_t info;
    assert(ajie_assets_parse_header(img, n, AJIE_ASSETS_SIZE, &info) == AJIE_ASSETS_OK);
    uint32_t off, len, crc;
    assert(ajie_assets_entry(img, &info, AJIE_ASSET_FONT, &off, &len, &crc));
    assert(len == fn && memcmp(img + off, font, fn) == 0 && ajie_assets_crc32(0, font, fn) == crc);
    assert(off % AJIE_ASSETS_ALIGN == 0);
    assert(!ajie_assets_entry(img, &info, "nope", NULL, NULL, NULL));
    printf("image ok: tag=%s total=%u entries=%u font off=0x%X len=%u\n", info.tag, (unsigned)info.total,
           (unsigned)info.count, (unsigned)off, (unsigned)len);

    // 逐项改坏。/ Corrupt field by field.
    uint8_t* bad = malloc(n);
    memcpy(bad, img, n); bad[0] ^= 1; assert(full_check(bad, n) == AJIE_ASSETS_BAD_MAGIC);
    memcpy(bad, img, n); bad[8] = 2; assert(full_check(bad, n) == AJIE_ASSETS_BAD_VERSION);
    memcpy(bad, img, n); bad[10] ^= 1; assert(full_check(bad, n) == AJIE_ASSETS_BAD_TABLE);
    memcpy(bad, img, n); bad[30] ^= 1; assert(full_check(bad, n) == AJIE_ASSETS_BAD_HDR_CRC);
    memcpy(bad, img, n); bad[n - 1] ^= 1; assert(full_check(bad, n) == AJIE_ASSETS_BAD_DATA_CRC);
    memcpy(bad, img, n); bad[off + len / 2] ^= 0x80; assert(full_check(bad, n) == AJIE_ASSETS_BAD_DATA_CRC);
    assert(full_check(img, n - 4096) == AJIE_ASSETS_SHORT);
    assert(ajie_assets_parse_header(img, 40, AJIE_ASSETS_SIZE, NULL) == AJIE_ASSETS_SHORT);
    assert(ajie_assets_parse_header(img, n, n - 1, NULL) == AJIE_ASSETS_TOO_LARGE);
    // 条目越界：改偏移并重算头 CRC，必须报条目错误而不是 CRC 错误。/ Entry out of range with a recomputed header CRC.
    memcpy(bad, img, n);
    const uint32_t big = info.total;
    memcpy(bad + AJIE_ASSETS_HDR_SIZE + 32, &big, 4);
    memset(bad + 20, 0, 4);
    uint32_t h = ajie_assets_crc32(0, bad, info.hdr_size);
    memcpy(bad + 20, &h, 4);
    assert(full_check(bad, n) == AJIE_ASSETS_BAD_ENTRY);
    // 网页把“AJie.bin”误当资源镜像时不会被识别。/ An app image is never taken for an assets image.
    const uint8_t app_head[8] = { 0xE9, 5, 2, 0x20, 0, 0, 0, 0 };
    assert(!ajie_assets_is_image(app_head, sizeof(app_head)));
    puts("ajie_assets host test: all checks pass");
    free(bad); free(img); free(font);
    return 0;
}
