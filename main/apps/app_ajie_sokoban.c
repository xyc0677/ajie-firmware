/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 * 推箱规则与 155 个内置关卡移植自 CrossMux（MIT 许可）的 SokobanBoard / levels_data.h。
 * Push rules and the 155 built-in levels are ported from CrossMux (MIT License) SokobanBoard / levels_data.h.
 *
 * AJie 推箱子：上下左右滑动、点方向键或点人物所在行列的格子移动，撤销最近 400 步，重来，选关。
 * 步数与推箱数显示在顶部；过关的关卡和当前关存 NVS（命名空间 "ajsokoban"），选关页里过关的关卡反白。
 * 关卡以标准 .sok 字符存放（# 墙 . 目标 $ 箱 * 箱在目标 @ 人 + 人在目标，行间用 |），只在 flash 里。
 *
 * AJie sokoban: move by swiping, the arrow pad, or tapping a cell along the player's row or column;
 * undo the last 400 moves, restart and pick a level. Moves and pushes are shown at the top; solved
 * levels and the current level are kept in NVS (namespace "ajsokoban") and solved levels are inverted
 * in the level picker. Levels are stored as standard .sok characters (# wall . goal $ box * box on goal
 * @ player + player on goal, rows split by |) and stay in flash.
 *
 * 冻结：右滑是移动不是返回，返回用页头箭头；render 只画图并记命中区；离页棋局留在内存。
 * Frozen: Swiping right moves rather than going back; use the header arrow. render paints and records
 * hit areas only. Leaving the page keeps the board in RAM.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "app.h"
#include "nvs.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define SK_NS "ajsokoban"
#define SK_MAX_CELLS 520  // 最大关卡 30×17 = 510 格 / The largest level is 30x17 = 510 cells
#define SK_MAX_SIDE 40
#define SK_HIST 400

// 来自 CrossMux levels_data.h，逐关转成 .sok 行。/ From CrossMux levels_data.h, converted to .sok rows per level.
static const char* const k_levels[] = {
    "####|# .#|#  ###|#*@  #|#  $ #|#  ###|####",
    "######|#    #|# #@ #|# $* #|# .* #|#    #|######",
    "  ####|###  ####|#     $ #|# #  #$ #|# . .#@ #|#########",
    "########|#      #|# .**$@#|#      #|#####  #|    ####",
    " #######| #     #| # .$. #|## $@$ #|#  .$. #|#      #|########",
    "###### #####|#    ###   #|# $$     #@#|# $ #...   #|#   ########|#####",
    "#######|#     #|# .$. #|# $.$ #|# .$. #|# $.$ #|#  @  #|#######",
    "  ######|  # ..@#|  # $$ #|  ## ###|   # #|   # #|#### #|#    ##|# #   #|#   # #|###   #|  #####",
    "#####|#.  ##|#@$$ #|##   #| ##  #|  ##.#|   ###",
    "      #####|      #.  #|      #.# #|#######.# #|# @ $ $ $ #|# # # # ###|#       #|#########",
    "  ######|  #    #|  # ##@##|### # $ #|# ..# $ #|#       #|#  ######|####",
    "#####|#   ##|# $  #|## $ ####| ###@.  #|  #  .# #|  #     #|  #######",
    "####|#. ##|#.@ #|#. $#|##$ ###| # $  #| #    #| #  ###| ####",
    "#######|#     #|# # # #|#. $*@#|#   ###|#####",
    "     ###|######@##|#    .* #|#   #   #|#####$# #|    #   #|    #####",
    " ####| #  ####| #     ##|## ##   #|#. .# @$##|#   # $$ #|#  .#    #|##########",
    "#####|# @ #|#...#|#$$$##|#    #|#    #|######",
    "#######|#     #|#. .  #|# ## ##|#  $ #|###$ #|  #@ #|  #  #|  ####",
    "########|#   .. #|#  @$$ #|##### ##|   #  #|   #  #|   #  #|   ####",
    "#######|#     ###|#  @$$..#|#### ## #|  #     #|  #  ####|  #  #|  ####",
    "####|#  ####|# . . #|# $$#@#|##    #| ######",
    "#####|#   ###|#. .  #|#   # #|## #  #| #@$$ #| #    #| #  ###| ####",
    "#######|#  *  #|#     #|## # ##| #$@.#| #   #| #####",
    "# #####|  #   #|###$$@#|#   ###|#     #|# . . #|#######",
    " ####| #  ###| # $$ #|##... #|#  @$ #|#   ###|#####",
    " #####| # @ #| #   #|###$ #|# ...#|# $$ #|###  #|  ####",
    "######|#   .#|# ## ##|#  $$@#|# #   #|#.  ###|#####",
    "#####|#   #|# @ #|# $$###|##. . #| #    #| ######",
    "     #####|     #   ##|     #    #| ######   #|##     #. #|# $ $ @  ##|# ######.#|#        #|##########",
    "####|#  ###|# $$ #|#... #|# @$ #|#   ##|#####",
    "  ####| ##  #|##@$.##|# $$  #|# . . #|###   #|  #####",
    " ####|##  ###|#     #|#.**$@#|#   ###|##  #| ####",
    "#######|#. #  #|#  $  #|#. $#@#|#  $  #|#. #  #|#######",
    "  ####|###  ####|#       #|#@$***. #|#       #|#########",
    " ####|##  #|#. $#|#.$ #|#.$ #|#.$ #|#. $##|#   @#|##   #| #####",
    "####|#  ############|# $ $ $ $ $ @ #|# .....       #|###############",
    "      ###|##### #.#|#   ###.#|#   $ #.#|# $  $  #|#####@# #|    #   #|    #####",
    "##########|#        #|# ##.### #|# # $$ . #|# . @$## #|#####    #|    ######",
    "#####|#   ####|# # # .#|#    $ ###|### #$.  #|#   #@   #|# # ######|#   #|#####",
    " #####| #   #|##   ##|# $$$ #|# .+. #|#######",
    "#######|#     #|#@$$$ ##|#  #...#|##    ##| ######",
    "   ####|   #  #|   #@ #|####$.#|#   $.#|# # $.#|#    ##|######",
    "     ####|     # @#|     #  #|###### .#|#   $  .#|#  $$# .#|#    ####|###  #|  ####",
    "#####|#@$.#|#####",
    "######|#... #|#  $ #|# #$##|#  $ #|#  @ #|######",
    " ######|##    #|#  ## #|# # $ #|#  * .#|## #@##| #   #| #####",
    "  #######|###     #|# $ $   #|# ### #####|# @ . .   #|#   ###   #|##### #####",
    "######|#  @ #|#  # ##|# .#  ##|# .$$$ #|# .#   #|####   #|   #####",
    "######|# @  #|# $# #|# $  #|# $ ##|### ####| #  #  #| #...  #| #     #| #######",
    "  ####|###  #####|#  $  @..#|# $    # #|### #### #|  #      #|  ########",
    "####|#  ###|#    ###|#  $*@ #|### .# #|  #    #|  ######",
    "  ####|### @#|#  $ #|#  *.#|#  *.#|#  $ #|###  #|  ####",
    " #####|##. .##|# * * #|#  #  #|# $ $ #|## @ ##| #####",
    "      ######|      #    #|  ##### .  #|###  ###.  #|# $  $  . ##|# @$$ # . #|##    #####| ######",
    "########|# @ #  #|#      #|#####$ #|    #  ###| ## #$ ..#| ## #  ###|    ####",
    "#####|#   ###|#  $  #|##* . #| #   @#| ######",
    "  ####|  #  #|  #@ #|  #  #|### ####|#    * #|#  $   #|#####. #|    ####",
    "####|#  ####|#.*$  #|# .$# #|## @  #| #   ##| #####",
    "############|#          #|# ####### @##|# #         #|# #  $   #  #|# $$ #####  #|###  # # ...#|  #### #    #|       ######",
    " #########| #       #|##@##### #|#  #   # #|#  #   $.#|#  ##$##.#|##$##  #.#|#   $  #.#|#   #  ###|########",
    "########|#      #|# #### #|# #...@#|# ###$###|# #     #|#  $$ $ #|####   ##|   #.###|   ###",
    "   ##########|####    ##  #|#  $$$....$@#|#      ###  #|#   #### ####|#####",
    "#####   ####|#   ##### .#|#       $  ########|###  #### .$    @ #|  #  #  #  ####   #|  ####  ####  #####",
    " ######|##    #|#   $ #|#  $$ #|### .#####|  ##.# @ #|   #.  $ #|   #. ####|   ####",
    "  ######|  #    #|  #  $ #| ####$ #|## $ $ #|#....# ##|#     @ #|##  #   #| ########",
    "   ###|   #@#| ###$###|##  .  ##|#  # #  #|# #   # #|# #   # #|# #   # #|#  # #  #|## $ $ ##| ##. .##|  #   #|  #   #|  #####",
    "#####|#   ##|# #  #|#@$*.##|##  . #| # $# #| ##   #|  #####",
    " ####| #  ######|##    $  #|# .# $   #|# .#$#####|# .@ #|######",
    "####  ####|#  ####  #|#  #  #  #|#  #    $##|#  . .#$  #|#@ ## # $ #|#   . #   #|###########",
    "#####|# @ ####|#      #|# $ $$ #|##$##  #|#   ####|# ..  #|##..  #| ###  #|   ####",
    "###########|#     #   ###|# $@$ # .  .#|# ## ### ## #|# #       # #|# #   #   # #|# ######### #|#           #|#############",
    "  ####| ##  #####| #  $  @ #| #  $#   #|#### #####|#  #   #|#    $ #|# ..#  #|#  .####|#  ##|####",
    "####|#  #####|# $$ $ #|#      #|## ## ##|#...#@#|# ### ##|#      #|#  #   #|########",
    " ####| #  #######| #$ @#   .#|## #$$   .#|#  $  ##..#|#   # #####|###   #|  #####",
    " #######|## ....##|#   ######|#   $ $ @#|###  $ $ #|  ###    #|    ######",
    " #####|##   #|#    #####|#  #.#   #|#@ #.# $ #|#  #.#  ##|#    #  #|##  ##$$#| ##     #|  #  ####|  ####",
    "##########|# @ .... #|#   ####$##|## #  $ $ #| # $      #| #   ######| #####",
    " #######|##     ##|#  $ $  #|# $ $ $ #|## ### ####| #@  .....#| ##     ###|  #######",
    " #########| #    #  #|## $#$#  #|#  .$.@  #|#  .#    #|##########",
    "####|#  #######|#  . ## .#|# $#    .#|## ## # .#| #    #  #| #### #  #|  # @$ ###|  # $$ #|  #    #|  ######",
    " #####| #   #| # . #|## * #|#  *##|#  @##|## $ #| #   #| #####",
    "#####|#   ###|# .   ##|##*#$  #|# .# $ #|# @## ##|#     #|#######",
    "######|#    ##|# $ $ ##|## $$  #| # #   #| # ## ##| #  . .#| # @. .#| #  ####| ####",
    "########|#  ... #|#  ### ##|#  # $  #|## #@$  #| # # $  #| # ### #####| #         #| #   ###   #| ##### #####",
    "       ####| #######  #| # $      #| #   $ $  #| # ########|## # .  #|#  # #  #|#  @ . ##|## # # #| #   . #| #######",
    "    ####|  ###  ##| ## $   #|## $  # #|# @#$$  #|# ..  ###|# ..###|#####",
    "     ####|######  #|#       #|#  ... .#|##$######|# $  #|#   $###|##  $  #| ## @  #|  ######",
    "     ####| # ###  #| # #    #| # #  # #| # #$ #.#| # #  # # #| # #$ #.# #|   #  # # #|####$ #.# #|# @     # #|#   #  ## #|########",
    "##########|#   ##   #|# $  $@# #|#### # $ #|   #.#  ##| # #.# $#| # #.   #| # #.   #|   ######",
    " ########| #  @   #| # $  $ #|### ## ###|#  $..$  #|#   ..   #|##########",
    "###########|#    .##  #|# $$@..$$ #|#   ##.   #|###########",
    "  ####|  #  #    #####|  #  #    #   #|  #  ######.# #|####  $    .  #|#   $$# ###.# #|#   #   # #   #|######### #@ ##|          #  #|          ####",
    " #########|##   #   ##|#    #    #|#  $ # $  #|#   *.*   #|####.@.####|#   *.*   #|#  $ # $  #|#    #    #|##   #   ##| #########",
    "#########|# @ #   #|# $ $   #|##$### ##|#  ...  #|#   #   #|######  #|     ####",
    "########|#@     #|# .$$. #|# $..$ #|# $..$ #|# .$$. #|#      #|########",
    "  ######|  #    #|  #    #|#####  #|#   #.#####|#   $@$   #|#####.#   #|   ## ## ##|   #   $.#|   #   ###|   #####",
    "   ####|   #  ########|#### $ $.....#|#   $   ######|#@### ###|#  $  #|# $ # #|## #  #| #    #| ######",
    "#####|#   ## ####|#  $ ### .#|# $   $  .#|## $#####.# ####|# $  # # .###  #|#    # # .#  @ #|###  # #       #|  #### ##     ##|        #######",
    "               #####|               #   #|#######  ####### # #|#     #  #  #      #|#  @  ####  #     ####|#  #    ....## ####  #|#    ##### ## $$ $ $ #|######   #           #|         #  ##########|         ####",
    "#######|# @#  #|#.$   #|#. # $##|#.$#   #|#. # $ #|#  #   #|########",
    "  #####|  #   #|  # # #######|  #  *  #   #|  ## ##   # #|  #     #*  #|### # # # ###|#  *#$+   #|# #   ## ##|#   #  *  #|####### # #|      #   #|      #####",
    "###########|#....#    #|#  #   $$ #|#  @  ##  #|#     ##$ #|######  $ #|     #    #|     ######",
    "  #####|  # . ##|### $  #|# . $#@#|# #$ . #|#  $ ###|## . #| #####",
    "    #####|#####   #|#    $  #|#  $#$#@#|### #   #|  # ... #|  ###  ##|    #  #|    ####",
    " #### ####|##  ###  ##|#   # #   #|#  *. .*  #|###$   $###| #   @   #|###$   $###|#  *. .*  #|#   # #   #|##  ###  ##| #### ####",
    " ########| #      #| #@   $ #|## ###$ #|# .....###|# $ $ $  #|###### # #|     #   #|     #####",
    "########|#      #|# $*** #|# *  * #|# *  * #|# ***. #|#     @#|########",
    "####     #####|#  ###   #   ##|#    #   #$ $ #|#..# ##### #  #|#  @    # $ $ #|#..#         ##|##   #########| #####",
    "  #######|# #     #|# # # # #|  # @ $ #|### ### #|#   ### #|# $  ##.#|## $  #.#| ## $  .#|# ## $#.#|## ## #.#|### #   #|### #####",
    "  ####|  #  #|  # $####|###. .  #|# $ # $ #|#  . .###|####$ #|   # @#|   ####",
    "######|#    ####|#    ...#|#    ...#|######  #|  #  #  #|  # $$ ##|  # @$  #|  # $$  #|  ## $# #|   #    #|   ######",
    " #####|##   ####|#  $$$  #|# #   $ #|#   $## ##|###  #.  #|  #  #   #| ##### ###| #   # ##| # @....#| #      #| #   #  #| ########",
    "   #####|  ##   #|###  # #|#    . #|#  ## #####|#  . . #  ##|#  # @ $   ###|#####. #  $  #|    ####  $  #|       ## $ ##|        #  ##|        #  #|        ####",
    "######|#    ###|#  # $ #|#  $ @ #|## ## #####|#  #......#|# $ $ $ $ #|##   ######| #####",
    "    #####|#####   ####|#     #    #|#  #.....  #|##  ## # ###| #$$@$$$ #| #     ###| #######",
    "     #####|   ###   #|####.....#|# @$$$$$ #|#     # ##|#####   #|    #####",
    " #### ####| #  ###  ##| #      @ #|##..###   #|#      #  #|#...#$  # #|# ## $$ $ #|#  $    ###|####  ###|   ####",
    " #####|##   ##|#  $  ##|# $ $  ##|###$# . ##|  # # .  #| ## ##.  #| # @  . ##| #   #  #| ########",
    "  ######|  #    ##| ## ##  #| # $$ # #| # @$ # #| #    # #|#### #  #|#  ... ##|#     ##|#######",
    "      ####|#######  #|# $      ##|# $#####  #|#  @#  #  #|## ##..   #|#  # ..####|# $  ###|# $###|#  #|####",
    " ######| # .  #|##$.# #|#  *  #|# ..###|##$ # #####|## ## #   #|#  #### # #|#   @ $ $ #|##  #     #| ##########",
    "#####|#   ###|# #$  #|# $   #|# $ $ #|# $#  #|#  @###|## ########|#      ...#|#         #|########..#|       ####",
    "########|#      #|# $ $$ ########|##### @##. .  #|    #$  # .   #|    #   #. . ##|    #$# ## # #|    #        #|    #  ###  ##|    #  # ####|    ####",
    "##############|#      #     #|# $@$$ # . ..#|## ## ### ## #| # #       # #| # #   #   # #| # ######### #| #           #| #############",
    "      #####|      #   ##|      # $  #|######## #@##|# .  # $ $  #|#        $# #|#...#####   #|#####   #####",
    " ###########|##.......  #|# $$$$$$$@ #|#   # # # ##|# # #     #|#   #######|#####",
    "## ####|####  ####| # $ $.  #|## #  .$ #|#   ##.###|#  $  . #|# @ #   #|#  ######|####",
    "  #########|###   #   #|# * $ . . #|#   $ ## ##|####*#   #| #  @  ###| #   ###| #####",
    "  #########|### @ #   #|# * $ *.. #|#   $ #   #|####*#  ###| #     ##| #   ###| #####",
    "#####  #####|#   ####.. #|# $$$      #|#   $#  .. #|### @#  ## #|  #  ##    #|  ##########",
    "#####|#   #|# . #|#.@.###|##.#  #|#  $  #|# $   #|##$$  #| #  ###| #  #| ####",
    "####|# @###|#.*  #####|#..#$$ $ #|##       #| # # ##  #| #   #####| #####",
    " #######| #  . .###| # . . . #|### #### #|#  @$  $ #|#  $$  $ #|####   ###|   #####",
    "        ####|#########  #|#   ## $   #|#  $   ##  #|### #. .# ##|  # #. .#$##|  # #   #  #|  # @ $    #|  #  #######|  ####",
    "#######|#     #####|# $$#@##..#|# #       #|#  $ # #  #|#### $  ..#|   ########",
    " #######| #     #|## ###$##|#.$   @ #|# .. #$ #|#.##  $ #|#    ####|######",
    "       ####|      ##  ###|####  #  $  #|#  #### $ $ #|#   ..# #$  #|#  #   @  ###|## #..# ###| # ## # #| #      #| ########",
    "  ####|###  #|#    ###|# # . .#|# @ ...####|# # # #   ##|#   # $$   #|#####  $ $ #|    ##$ # ##|     #    #|     ######",
    " ####|##  ####|#   ...#|#   ...#|#   # ##|#   #@ #### ####|##### $   ###  #|    #  ##$ $   #|   ###     $$  #|   # $  ##   ###|   #    ######|   ######",
    "######## #####|#  #   ###   #|#      ## $  #|#.# @ ## $  ##|#.#   # $  ##|#.#    $  ##|#. ## #####|##    #| ######",
    "  ########|  #  # . #|  #   .*.#|  #  # * #|####$##.##|#      $ #|# $ ## $ #|#   @#   #|##########",
    "  ####|  #  #|  #  ####|###$.$  #|#  .@.  #|#  $.$###|####  #|   #  #|   ####",
    "####|#  ####|# $   #|# .#  #|# $# ##|# .  #|#### #|   # #| ### ###| #  $  #|## #$# ##|# $ @ $ #|# ..#.. #|###   ###|  #####",
    "   ####| ###  #####| # $$ #   #| # $ . .$$##| # .. #. $ #|### #** .  #|#  . **# ###|# $ .# .. #|##$$.@. $ #| #   # $$ #| #####  ###|     ####",
    "   #####|   # @ #|  ##   ##|###.$$$.###|#  $...$  #|#  $.#.$  #|#  $...$  #|###.$$$.###|  ##   ##|   #   #|   #####",
    " #######|##  .  ##|# .$$$. #|# $. .$ #|#.$ @ $.#|# $. .$ #|# .$$$. #|##  .  ##| #######",
    "       #####|########   #|#.   .  @#.#|#  ###     #|## $  #    #| # $   #####| # $#  #| ## #  #|  #   ##|  #####",
    "###########|#  .  #   #|# #.  @   #|#  #..# #######|##  ## $$ $ $ #| ##           #|  #############",
    " ####|##  ###|#@$   #|### $ #| #  ######| #  $....#| #  # ####| ## # #| # $# #| #    #| #  ###| ####",
    "     ####| #####  #| #     $#######|## ## ..#  ...#|# $ $$#$  @   #|#        ###  #|#######  # ####|      ####",
    "   ####|   #  #| ###  #|##  $ #|#   # #|# #$$ ######|# #   #   .#|#  $  @   .#|###  ####..#|  ####  ####",
    "###### ####|#     #    #|#.##  #$##  #|#   #     #  #|#$  # ###  #  #|# #      #  # #|# # ####  # # #|#. @    $ * . #|###############",
    "#############|#.# @#  #   #|#.#$$   # $ #|#.#  # $#   #|#.# $#  # $##|#.#  # $#  #|#.# $#  # $#|#..  # $   #|#..  #  #  #|############",
    " ############################| #                          #| # ######################## #| # #                      # #| # # #################### # #| # # #                  # # #| # # # ################ # # #| # # # #              # # # #| # # # # ############ # # # #| # # # # #            # # # #| # # # # # ############ # # #| # # # # #              # # #| # # # # ################ # #| # # # #                  # #|##$# # #################### #|#. @ #                      #|#############################",
    "    ######               ####|#####*#  #################  ##|#   ###                      #|#        ########  ####  ##  #|### ####     #  ####  ####  ##|#*# # .# # # #     #     #   #|#*# #  #     # ##  # ##  ##  #|###    ### ###  # ##  # ##  ##| #   # #*#      #     # #    #| #   # ###  #####  #### #    #| #####   #####  ####### ######| #   # # #**#               #|## # #   #**#  #######  ##  #|#    #########  #    ##### ###|# #             # $        #*#|#   #########  ### @#####  #*#|#####       #### ####   ######",
};
#define SK_LEVELS ((int)(sizeof(k_levels) / sizeof(k_levels[0])))

// 每格标志位。/ Per-cell flags.
#define SK_WALL 0x01
#define SK_GOAL 0x02
#define SK_BOX 0x04
#define SK_IN 0x08  // 人能走到的内部 / Interior reachable by the player

typedef struct {
    uint8_t rows, cols;
    uint8_t pr, pc;  // 人的位置 / Player position
    uint16_t moves, pushes, hist_n;
    uint8_t cell[SK_MAX_CELLS];
    uint8_t hist[SK_HIST];  // 低 2 位方向，第 2 位推了箱 / Low 2 bits direction, bit 2 pushed a box
} sk_board_t;

// 方向：0 上 1 下 2 左 3 右。/ Directions: 0 up, 1 down, 2 left, 3 right.
static const int8_t k_dr[4] = { -1, 1, 0, 0 };
static const int8_t k_dc[4] = { 0, 0, -1, 1 };

/* ---- 规则 / Rules ---- */

static uint8_t* sk_at(sk_board_t* b, int r, int c) { return &b->cell[r * b->cols + c]; }

static bool sk_load(sk_board_t* b, int idx) {
    memset(b, 0, sizeof(*b));
    if (idx < 0 || idx >= SK_LEVELS) return false;
    const char* s = k_levels[idx];
    // 先量行列。/ Measure rows and columns first.
    int rows = 1, w = 0, cols = 0;
    for (const char* p = s; *p; p++) {
        if (*p == '|') { rows++; w = 0; continue; }
        if (++w > cols) cols = w;
    }
    if (cols > SK_MAX_SIDE || rows > SK_MAX_SIDE || rows * cols > SK_MAX_CELLS) return false;
    b->rows = (uint8_t)rows;
    b->cols = (uint8_t)cols;
    int r = 0, c = 0, players = 0;
    for (const char* p = s; *p; p++) {
        if (*p == '|') { r++; c = 0; continue; }
        uint8_t v = 0;
        switch (*p) {
            case '#': v = SK_WALL; break;
            case '.': v = SK_GOAL; break;
            case '$': v = SK_BOX; break;
            case '*': v = SK_BOX | SK_GOAL; break;
            default: break;
        }
        if (*p == '@' || *p == '+') {
            if (*p == '+') v = SK_GOAL;
            b->pr = (uint8_t)r;
            b->pc = (uint8_t)c;
            players++;
        }
        *sk_at(b, r, c++) |= v;
    }
    if (players != 1) return false;
    // 从人出发标出内部（反复扫到不再变化，不占栈），外面的空地不画。
    // Mark the interior from the player by repeated sweeps (no stack); outside floor is not drawn.
    *sk_at(b, b->pr, b->pc) |= SK_IN;
    for (bool grew = true; grew;) {
        grew = false;
        for (int i = 0; i < rows * cols; i++) {
            if (b->cell[i] & (SK_WALL | SK_IN)) continue;
            const int cr = i / cols, cc = i % cols;
            for (int d = 0; d < 4 && !(b->cell[i] & SK_IN); d++) {
                const int nr = cr + k_dr[d], nc = cc + k_dc[d];
                if (nr >= 0 && nc >= 0 && nr < rows && nc < cols && (*sk_at(b, nr, nc) & SK_IN)) {
                    b->cell[i] |= SK_IN;
                    grew = true;
                }
            }
        }
    }
    return true;
}

static bool sk_free(sk_board_t* b, int r, int c) {
    return r >= 0 && c >= 0 && r < b->rows && c < b->cols && !(*sk_at(b, r, c) & (SK_WALL | SK_BOX));
}

// 走一步：0 没动，1 走了，2 推了箱。/ One step: 0 blocked, 1 walked, 2 pushed a box.
static int sk_move(sk_board_t* b, int d) {
    const int nr = b->pr + k_dr[d], nc = b->pc + k_dc[d];
    if (nr < 0 || nc < 0 || nr >= b->rows || nc >= b->cols) return 0;
    uint8_t* n = sk_at(b, nr, nc);
    if (*n & SK_WALL) return 0;
    int pushed = 0;
    if (*n & SK_BOX) {
        const int br = nr + k_dr[d], bc = nc + k_dc[d];
        if (!sk_free(b, br, bc)) return 0;
        *n &= (uint8_t)~SK_BOX;
        *sk_at(b, br, bc) |= SK_BOX;
        b->pushes++;
        pushed = 1;
    }
    b->pr = (uint8_t)nr;
    b->pc = (uint8_t)nc;
    b->moves++;
    // 满了丢掉最旧的一步。/ When full, drop the oldest step.
    if (b->hist_n == SK_HIST) {
        memmove(b->hist, b->hist + 1, SK_HIST - 1);
        b->hist_n--;
    }
    b->hist[b->hist_n++] = (uint8_t)(d | (pushed << 2));
    return 1 + pushed;
}

static bool sk_undo(sk_board_t* b) {
    if (!b->hist_n) return false;
    const uint8_t h = b->hist[--b->hist_n];
    const int d = h & 3;
    const int r = b->pr, c = b->pc;
    if (h & 4) {
        *sk_at(b, r + k_dr[d], c + k_dc[d]) &= (uint8_t)~SK_BOX;
        *sk_at(b, r, c) |= SK_BOX;
        b->pushes--;
    }
    b->pr = (uint8_t)(r - k_dr[d]);
    b->pc = (uint8_t)(c - k_dc[d]);
    b->moves--;
    return true;
}

static bool sk_won(const sk_board_t* b) {
    for (int i = 0; i < b->rows * b->cols; i++)
        if ((b->cell[i] & SK_BOX) && !(b->cell[i] & SK_GOAL)) return false;
    return true;
}

/* ---- 页面状态 / Page state ---- */

typedef enum { V_PLAY = 0, V_PICK } sk_view_t;

static sk_board_t s_b;
static bool s_started;
static sk_view_t s_view;
static int s_cur, s_page;
static uint8_t s_solved[(SK_LEVELS + 7) / 8];
static EpdRect s_pick_btn, s_undo_btn, s_reset_btn, s_arrow[4], s_next_btn;
static EpdRect s_tile[30], s_page_btn[2];

#define PICK_COLS 5
#define PICK_ROWS 6
#define PICK_N (PICK_COLS * PICK_ROWS)
#define STAT_Y (AJ_BODY_TOP + 12)
#define STAT_H 100
#define PAD_H 96
#define PAD_Y2 (AJ_H - 18 - PAD_H)
#define PAD_Y1 (PAD_Y2 - 14 - PAD_H)
#define FIELD_Y (STAT_Y + STAT_H + 20)
#define FIELD_H (PAD_Y1 - 24 - FIELD_Y)
#define FIELD_W (AJ_W - 2 * AJ_MARGIN)

static bool solved(int i) { return (s_solved[i / 8] >> (i % 8)) & 1; }

static int solved_count(void) {
    int n = 0;
    for (int i = 0; i < SK_LEVELS; i++) n += solved(i);
    return n;
}

static void load_state(void) {
    nvs_handle_t h;
    if (nvs_open(SK_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v[sizeof(s_solved)];
    size_t n = sizeof(v);
    if (nvs_get_blob(h, "solved", v, &n) == ESP_OK && n == sizeof(v)) memcpy(s_solved, v, sizeof(v));
    uint16_t cur = 0;
    n = sizeof(cur);
    if (nvs_get_blob(h, "cur", &cur, &n) == ESP_OK && n == sizeof(cur) && cur < SK_LEVELS) s_cur = cur;
    nvs_close(h);
}

static void save_state(void) {
    nvs_handle_t h;
    if (nvs_open(SK_NS, NVS_READWRITE, &h) != ESP_OK) return;
    const uint16_t cur = (uint16_t)s_cur;
    if (nvs_set_blob(h, "solved", s_solved, sizeof(s_solved)) == ESP_OK && nvs_set_blob(h, "cur", &cur, sizeof(cur)) == ESP_OK)
        nvs_commit(h);
    nvs_close(h);
}

static void open_level(int i) {
    s_cur = (i % SK_LEVELS + SK_LEVELS) % SK_LEVELS;
    sk_load(&s_b, s_cur);
}

/* ---- 绘制 / Drawing ---- */

static void fill_disc(uint8_t* fb, int cx, int cy, int rad, uint8_t ink) {
    for (int dy = -rad; dy <= rad; dy++) {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= rad * rad) dx++;
        aj_fill(fb, (EpdRect){ cx - dx, cy + dy, 2 * dx + 1, 1 }, ink);
    }
}

// 实心三角箭头，dir 同移动方向。/ Solid triangle arrow; dir matches the move directions.
static void draw_arrow(uint8_t* fb, int cx, int cy, int s, int dir, uint8_t ink) {
    for (int k = 0; k < s; k++) {
        const int half = k * 9 / 10;
        switch (dir) {
            case 0: aj_fill(fb, (EpdRect){ cx - half, cy - s / 2 + k, 2 * half + 1, 1 }, ink); break;
            case 1: aj_fill(fb, (EpdRect){ cx - half, cy + s / 2 - k, 2 * half + 1, 1 }, ink); break;
            case 2: aj_fill(fb, (EpdRect){ cx - s / 2 + k, cy - half, 1, 2 * half + 1 }, ink); break;
            default: aj_fill(fb, (EpdRect){ cx + s / 2 - k, cy - half, 1, 2 * half + 1 }, ink); break;
        }
    }
}

static void stat_box(uint8_t* fb, EpdRect r, const char* label, int v) {
    aj_card(fb, r);
    const int sh = aj_style() == 0 ? 6 : 0;
    char t[12];
    snprintf(t, sizeof(t), "%d", v);
    aj_text_t(fb, r.x + 22, r.y + 12, AJ_PX_TINY, label, false, AJ_T_INK, 15);
    aj_text_fit_t(fb, r.x + 22, r.y + 42, r.width - sh - 36, AJ_PX_H2, t, true, AJ_T_INK, 15);
}

static int cell_px(void) {
    int s = FIELD_W / s_b.cols;
    if (FIELD_H / s_b.rows < s) s = FIELD_H / s_b.rows;
    return s > 72 ? 72 : s;
}

static bool is_wall(int r, int c) {
    return r >= 0 && c >= 0 && r < s_b.rows && c < s_b.cols && (s_b.cell[r * s_b.cols + c] & SK_WALL);
}

// 墙画成砖缝线，不涂实心，白底才不压成一大片黑。/ Walls are brick mortar lines, not solid fills, so they stay light.
static void draw_wall(uint8_t* fb, int x, int y, int s, int r, int c) {
    const int t = s >= 40 ? 3 : 2, h = s / 2;
    aj_fill(fb, (EpdRect){ x, y, s, t }, AJ_INK);
    aj_fill(fb, (EpdRect){ x, y + h, s, t }, AJ_INK);
    aj_fill(fb, (EpdRect){ x, y, t, h }, AJ_INK);
    aj_fill(fb, (EpdRect){ x + h, y + h, t, s - h }, AJ_INK);
    if (!is_wall(r + 1, c)) aj_fill(fb, (EpdRect){ x, y + s - t, s, t }, AJ_INK);
    if (!is_wall(r, c - 1)) aj_fill(fb, (EpdRect){ x, y, t, s }, AJ_INK);
    if (!is_wall(r, c + 1)) aj_fill(fb, (EpdRect){ x + s - t, y, t, s }, AJ_INK);
}

static void draw_cell(uint8_t* fb, int x, int y, int s, uint8_t v, bool player) {
    // 外面只画墙里嵌着的装饰箱。/ Outside, only decorative boxes set in walls are drawn.
    if (!(v & SK_IN) && !(v & SK_BOX)) return;
    const bool blocks = aj_style() == 0;
    const int cx = x + s / 2, cy = y + s / 2;
    if (v & SK_BOX) {
        const int in = s / 10 + 1, w = s >= 40 ? 4 : 3;
        EpdRect r = { x + in, y + in, s - 2 * in, s - 2 * in };
        if (v & SK_GOAL) {
            // 已就位：黑箱白芯。/ Placed: black box with a white core.
            aj_round_fill(fb, r, blocks ? 0 : s / 8, AJ_INK);
            aj_round_fill(fb, (EpdRect){ cx - s / 8, cy - s / 8, s / 4, s / 4 }, blocks ? 0 : s / 16, AJ_WHITE);
        } else {
            aj_round_fill(fb, r, blocks ? 0 : s / 8, AJ_WHITE);
            aj_round_stroke(fb, r, blocks ? 0 : s / 8, w, AJ_INK);
            for (int k = w; k < r.width - w; k++) {  // 箱面交叉木条 / Crossed planks
                aj_fill(fb, (EpdRect){ r.x + k, r.y + k * r.height / r.width, 2, 2 }, AJ_INK);
                aj_fill(fb, (EpdRect){ r.x + r.width - k - 2, r.y + k * r.height / r.width, 2, 2 }, AJ_INK);
            }
        }
        return;
    }
    if (v & SK_GOAL) {
        // 目标：空心圆环。/ Goal: an open ring.
        const int rad = s / 4;
        fill_disc(fb, cx, cy, rad, AJ_INK);
        fill_disc(fb, cx, cy, rad - (s >= 40 ? 4 : 3), AJ_WHITE);
    }
    if (player) {
        // 人：头 + 身子。/ Player: head and body.
        const int hr = s / 7 + 1;
        fill_disc(fb, cx, y + s * 30 / 100, hr, AJ_INK);
        const int bw = s * 44 / 100, bt = y + s * 46 / 100, bh = s * 40 / 100;
        aj_round_fill(fb, (EpdRect){ cx - bw / 2, bt, bw, bh }, bw / 3, AJ_INK);
    }
}

static void render_play(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    char title[24];
    snprintf(title, sizeof(title), "第 %d 关", s_cur + 1);
    aj_header(fb, "推箱子", true, solved(s_cur) ? "已过关" : NULL);
    const int gap = 20, bw = (FIELD_W - 2 * gap) / 3;
    stat_box(fb, (EpdRect){ AJ_MARGIN, STAT_Y, bw, STAT_H }, "步数", s_b.moves);
    stat_box(fb, (EpdRect){ AJ_MARGIN + bw + gap, STAT_Y, bw, STAT_H }, "推箱", s_b.pushes);
    s_pick_btn = (EpdRect){ AJ_MARGIN + 2 * (bw + gap), STAT_Y + 8, bw, 88 };
    aj_button(fb, s_pick_btn, title, false);

    const int s = cell_px(), w = s * s_b.cols, h = s * s_b.rows;
    const int bx = (AJ_W - w) / 2, by = FIELD_Y + (FIELD_H - h) / 2;
    for (int r = 0; r < s_b.rows; r++)
        for (int c = 0; c < s_b.cols; c++)
            if (s_b.cell[r * s_b.cols + c] & SK_WALL) draw_wall(fb, bx + c * s, by + r * s, s, r, c);
            else draw_cell(fb, bx + c * s, by + r * s, s, s_b.cell[r * s_b.cols + c], r == s_b.pr && c == s_b.pc);

    // 方向键 + 撤销 / 重来。/ Arrow pad plus undo and restart.
    const int pw = (FIELD_W - 2 * gap) / 3;
    s_undo_btn = (EpdRect){ AJ_MARGIN, PAD_Y1, pw, PAD_H };
    s_arrow[0] = (EpdRect){ AJ_MARGIN + pw + gap, PAD_Y1, pw, PAD_H };
    s_reset_btn = (EpdRect){ AJ_MARGIN + 2 * (pw + gap), PAD_Y1, pw, PAD_H };
    s_arrow[2] = (EpdRect){ AJ_MARGIN, PAD_Y2, pw, PAD_H };
    s_arrow[1] = (EpdRect){ AJ_MARGIN + pw + gap, PAD_Y2, pw, PAD_H };
    s_arrow[3] = (EpdRect){ AJ_MARGIN + 2 * (pw + gap), PAD_Y2, pw, PAD_H };
    aj_button(fb, s_undo_btn, "撤销", false);
    aj_button(fb, s_reset_btn, "重来", false);
    const int sh = aj_style() == 0 ? 6 : 0;
    for (int d = 0; d < 4; d++) {
        aj_button(fb, s_arrow[d], "", true);
        draw_arrow(fb, s_arrow[d].x + (pw - sh) / 2, s_arrow[d].y + (PAD_H - sh) / 2, 36, d, AJ_WHITE);
    }

    s_next_btn = (EpdRect){ 0, 0, 0, 0 };
    if (sk_won(&s_b)) {
        EpdRect o = { AJ_MARGIN + 50, FIELD_Y + FIELD_H / 2 - 140, FIELD_W - 100, 280 };
        aj_fill(fb, (EpdRect){ o.x - 16, o.y - 16, o.width + 32, o.height + 32 }, AJ_WHITE);
        aj_card_dark(fb, o);
        const int cx = o.x + (o.width - sh) / 2;
        aj_text_center_t(fb, cx, o.y + 30, AJ_PX_H1, "过关", true, 15, 0);
        char line[40];
        snprintf(line, sizeof(line), "%d 步 · 推箱 %d 次", s_b.moves, s_b.pushes);
        aj_text_center_t(fb, cx, o.y + 104, AJ_PX_BODY, line, false, 15, 0);
        s_next_btn = (EpdRect){ o.x + 60, o.y + 164, o.width - sh - 120, 88 };
        aj_button(fb, s_next_btn, "下一关", false);
    }
}

static void render_pick(uint8_t* fb) {
    char right[24];
    snprintf(right, sizeof(right), "已过 %d/%d", solved_count(), SK_LEVELS);
    aj_header(fb, "选关", true, right);
    const int gap = 16, tw = (FIELD_W - (PICK_COLS - 1) * gap) / PICK_COLS, th = 100;
    const int y0 = AJ_BODY_TOP + 20;
    const int sh = aj_style() == 0 ? 6 : 0;
    for (int k = 0; k < PICK_N; k++) {
        const int i = s_page * PICK_N + k;
        s_tile[k] = (EpdRect){ 0, 0, 0, 0 };
        if (i >= SK_LEVELS) continue;
        EpdRect r = { AJ_MARGIN + (k % PICK_COLS) * (tw + gap), y0 + (k / PICK_COLS) * (th + gap), tw, th };
        s_tile[k] = r;
        const bool done = solved(i);
        if (done) aj_card_dark(fb, r);
        else aj_card(fb, r);
        char t[12];
        snprintf(t, sizeof(t), "%d", i + 1);
        aj_text_center_t(fb, r.x + (r.width - sh) / 2, r.y + (th - sh - AJ_PX_H2) / 2 - 4, AJ_PX_H2, t, true, done ? 15 : AJ_T_INK, done ? 0 : 15);
        if (i == s_cur)  // 当前关：数字下加粗横线。/ Current level: a bold bar under the number.
            aj_fill(fb, (EpdRect){ r.x + (r.width - sh) / 2 - 22, r.y + th - sh - 20, 44, 5 }, done ? AJ_WHITE : AJ_INK);
    }
    const int pages = (SK_LEVELS + PICK_N - 1) / PICK_N;
    const int py = y0 + PICK_ROWS * (th + gap) + 20, pw = 200;
    s_page_btn[0] = (EpdRect){ AJ_MARGIN, py, pw, 96 };
    s_page_btn[1] = (EpdRect){ AJ_W - AJ_MARGIN - pw, py, pw, 96 };
    aj_button(fb, s_page_btn[0], "上一页", false);
    aj_button(fb, s_page_btn[1], "下一页", false);
    char pg[16];
    snprintf(pg, sizeof(pg), "%d / %d", s_page + 1, pages);
    aj_text_center_t(fb, AJ_W / 2, py + (96 - AJ_PX_BODY) / 2 - 4, AJ_PX_BODY, pg, true, AJ_T_INK, 15);
}

static void sk_render(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    if (s_view == V_PICK) render_pick(fb);
    else render_play(ctx, fb);
}

/* ---- 操作 / Actions ---- */

static app_redraw_t step(int d) {
    if (sk_won(&s_b) || !sk_move(&s_b, d)) return APP_REDRAW_NONE;
    if (sk_won(&s_b) && !solved(s_cur)) {
        s_solved[s_cur / 8] |= (uint8_t)(1u << (s_cur % 8));
        save_state();
    }
    return APP_REDRAW_PAGE;
}

static void flip_page(int delta) {
    const int pages = (SK_LEVELS + PICK_N - 1) / PICK_N;
    s_page = (s_page + delta + pages) % pages;
}

static app_redraw_t pick_gesture(const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_L) { flip_page(1); return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) { flip_page(-1); return APP_REDRAW_PAGE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { s_view = V_PLAY; return APP_REDRAW_PAGE; }
    for (int k = 0; k < 2; k++)
        if (ui_rect_hit(s_page_btn[k], x, y)) { flip_page(k ? 1 : -1); return APP_REDRAW_PAGE; }
    for (int k = 0; k < PICK_N; k++)
        if (s_tile[k].width && ui_rect_hit(s_tile[k], x, y)) {
            open_level(s_page * PICK_N + k);
            save_state();
            s_view = V_PLAY;
            return APP_REDRAW_PAGE;
        }
    return APP_REDRAW_NONE;
}

static app_redraw_t sk_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_view == V_PICK) return pick_gesture(ev);
    switch (ev->type) {
        case UI_GESTURE_SWIPE_U: return step(0);
        case UI_GESTURE_SWIPE_D: return step(1);
        case UI_GESTURE_SWIPE_L: return step(2);
        case UI_GESTURE_SWIPE_R: return step(3);
        case UI_GESTURE_TAP: break;
        default: return APP_REDRAW_NONE;
    }
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_pick_btn, x, y)) { s_view = V_PICK; s_page = s_cur / PICK_N; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_next_btn, x, y)) { open_level(s_cur + 1); save_state(); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(s_undo_btn, x, y)) return sk_undo(&s_b) ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    if (ui_rect_hit(s_reset_btn, x, y)) {
        if (!s_b.moves) return APP_REDRAW_NONE;
        sk_load(&s_b, s_cur);
        return APP_REDRAW_PAGE;
    }
    for (int d = 0; d < 4; d++)
        if (ui_rect_hit(s_arrow[d], x, y)) return step(d);
    // 点棋盘：朝点的方向走一步（取横竖较远的一轴）。/ Tap the board: one step toward the tap along the dominant axis.
    const int s = cell_px(), w = s * s_b.cols, h = s * s_b.rows;
    const int bx = (AJ_W - w) / 2, by = FIELD_Y + (FIELD_H - h) / 2;
    if (x < bx || y < by || x >= bx + w || y >= by + h) return APP_REDRAW_NONE;
    const int dc = (x - bx) / s - s_b.pc, dr = (y - by) / s - s_b.pr;
    if (!dc && !dr) return APP_REDRAW_NONE;
    if ((dr < 0 ? -dr : dr) >= (dc < 0 ? -dc : dc)) return step(dr < 0 ? 0 : 1);
    return step(dc < 0 ? 2 : 3);
}

// 三键：左 = 向左，右 = 向右，中 = 轮流向下 / 向上（卡住时再按一次换方向）；过关后中键 = 下一关；选关页左右 = 翻页。
// Keys: left / right = step left / right, middle = alternately down / up; after a win middle = next level; level picker: left / right flip pages.
static app_redraw_t sk_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    static bool s_mid_up;
    if (s_view == V_PICK) {
        if (key == UI_KEY_2) return APP_REDRAW_NONE;
        flip_page(key == UI_KEY_1 ? -1 : 1);
        return APP_REDRAW_PAGE;
    }
    if (sk_won(&s_b)) {
        if (key != UI_KEY_2) return APP_REDRAW_NONE;
        open_level(s_cur + 1);
        save_state();
        return APP_REDRAW_PAGE;
    }
    if (key == UI_KEY_1) return step(2);
    if (key == UI_KEY_3) return step(3);
    app_redraw_t r = step(s_mid_up ? 0 : 1);
    s_mid_up = !s_mid_up;
    return r;
}

static void sk_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_started) {
        s_started = true;
        load_state();
        open_level(s_cur);
    }
    s_view = V_PLAY;
}

static void sk_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

const app_desc_t app_ajie_sokoban = {
    .title = "推箱子 Sokoban",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = sk_enter,
    .on_exit = sk_exit,
    .render = sk_render,
    .on_gesture = sk_gesture,
    .owns_keys = true,
    .game_keys = true,
    .on_key = sk_key,
};
