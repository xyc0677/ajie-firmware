/* SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 主机小工具：读一个 update.json，用设备端的 ajie_upd_sig_message() 把“被签名消息”原样打到标准输出（测试用）。
 * Host helper: read an update.json and print the signed message built by the device's ajie_upd_sig_message() (for tests). */
#include <stdio.h>
#include <stdlib.h>

#include "ajie_update_src.h"
#include "cJSON.h"

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    FILE* f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) return 2;
    buf[n] = 0;
    fclose(f);
    cJSON* j = cJSON_Parse(buf);
    if (!j) return 3;
    static char out[16384];
    size_t len = ajie_upd_sig_message(j, out, sizeof(out));
    if (!len) return 4;
    fwrite(out, 1, len, stdout);
    cJSON_Delete(j);
    free(buf);
    return 0;
}
