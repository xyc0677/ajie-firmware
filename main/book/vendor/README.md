# stb_image

`stb_image.h` v2.30 is an unmodified upstream file from
[nothings/stb](https://github.com/nothings/stb/blob/master/stb_image.h).
Its MIT/public-domain dual-license notice is retained at the end of the header.
`book_image.c` enables JPEG/PNG only and supplies a bounded PSRAM allocator.

`stb_image.h` v2.30 为未修改的上游文件，文件末尾保留 MIT/公共领域双许可声明。
`book_image.c` 仅启用 JPEG/PNG，并提供有总量限制的 PSRAM 分配器。

`tjpgd.c` and `tjpgd.h` are TJpgDec R0.03 sources from
[Espressif esp_jpeg](https://github.com/espressif/idf-extra-components/tree/master/esp_jpeg/tjpgd).
ChaN's original redistribution notice is retained in `tjpgd.c`.
`tjpgdcnf.h` is the local configuration: grayscale output, scaling enabled,
512-byte input buffer, optimization level 2, no default Huffman tables.

AJie local change (marked `AJie` in `tjpgd.c`): at optimization level 2 the
Y samples stay unclipped 16-bit values, so the two grayscale output paths
(normal and 1/8) clip them with `BYTECLIP`. This avoids luminance wraparound
and lets the decoder skip chroma IDCT and color conversion entirely.

`tjpgd.c` 与 `tjpgd.h` 保留上游原文和 ChaN 的再分发声明。
`tjpgdcnf.h` 是本地配置：灰度输出、启用缩小、512字节输入缓冲、二级优化、不补缺失的霍夫曼表。
AJie 本地改动（`tjpgd.c` 中标 `AJie`）：二级优化时亮度保持未饱和的 16 位值，两条灰度输出路径（常规与 1/8）
用 `BYTECLIP` 饱和，避免亮度溢出回绕，同时让解码器完全跳过色度 IDCT 与转色。
