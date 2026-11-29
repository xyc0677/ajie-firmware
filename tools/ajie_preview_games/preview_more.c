/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 第二批小游戏主机预览：华容道、24 点、俄罗斯方块、成语接龙的真实绘制代码，各出一套 PGM，顺带跑规则自测。
 * AJie second-batch games host preview: real drawing code of Klotski, Make 24, Tetris and the idiom chain,
 * one PGM set each, plus rule self-tests.
 */
#include <stdio.h>

#include "ajie_prefs.h"
#include "host.h"

void pv_klotski(const char* dir, const char* sfx);
void pv_24(const char* dir, const char* sfx);
void pv_tetris(const char* dir, const char* sfx);
void pv_idioms(const char* dir, const char* sfx);

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview_more builtin.ttf outdir\n"); return 2; }
    host_font_load(argv[1]);
    ajie_prefs_init();
    host_rng_seed(2026);
    pv_klotski(argv[2], "");
    pv_24(argv[2], "");
    pv_tetris(argv[2], "");
    pv_idioms(argv[2], "");
    return 0;
}
