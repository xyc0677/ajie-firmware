// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 主机上模拟 ESP-IDF 的 EMBED_FILES 符号（从仓库根目录编译）。
// Emulate ESP-IDF EMBED_FILES symbols on the host (compiled from the repo root).
__asm__(
    ".section __DATA,__const\n"
    ".globl _binary_poems_txt_start\n"
    "_binary_poems_txt_start:\n"
    ".incbin \"main/assets/poems.txt\"\n"
    ".globl _binary_poems_txt_end\n"
    "_binary_poems_txt_end:\n"
    ".byte 0\n");
