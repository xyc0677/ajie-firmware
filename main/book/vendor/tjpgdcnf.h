/* SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 * 中文：TJpgDec 分块缩小配置。AJie：直接输出灰度（跳过色度 IDCT 与转色），哈夫曼查表加速；工作区约 9.5 KB。
 * English: TJpgDec block scaling. AJie: grayscale output (skips chroma IDCT and color conversion) and table-driven
 * Huffman decoding; the work area needs about 9.5 KB.
 */
#define JD_SZBUF 512
#define JD_FORMAT 2
#define JD_USE_SCALE 1
#define JD_TBLCLIP 0
#define JD_FASTDECODE 2
#define JD_DEFAULT_HUFFMAN 0
