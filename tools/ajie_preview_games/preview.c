/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 小游戏主机预览：扫雷、推箱子、电子木鱼、计算器的真实绘制代码，方块与简约两种风格各出一套 PGM。
 * 每个游戏在自己的翻译单元里直接包含页面源文件，好摆出棋局。不验证刷新与触摸时序。
 *
 * AJie games host preview: the real drawing code of minesweeper, sokoban, woodfish and calculator,
 * one PGM set per style (Blocks and Simple). Each game includes its page source in its own
 * translation unit to set up positions. Refresh and touch timing are not exercised.
 */
#include <stdio.h>

#include "ajie_prefs.h"
#include "host.h"

void pv_minesweeper(const char* dir, const char* sfx);
void pv_sokoban(const char* dir, const char* sfx);
void pv_woodfish(const char* dir, const char* sfx);
void pv_calculator(const char* dir, const char* sfx);

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: preview builtin.ttf outdir\n"); return 2; }
    host_font_load(argv[1]);
    ajie_prefs_init();
    for (int style = 0; style < 2; style++) {
        ajie_prefs_set_style(style);
        const char* sfx = style ? "-simple" : "";
        host_rng_seed(2026);
        pv_minesweeper(argv[2], sfx);
        pv_sokoban(argv[2], sfx);
        pv_woodfish(argv[2], sfx);
        pv_calculator(argv[2], sfx);
    }
    return 0;
}
