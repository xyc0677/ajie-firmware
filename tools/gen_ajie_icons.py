#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""生成 AJie 图标：4 倍超采样画线稿，缩到目标尺寸，输出 4 位灰度 C 头文件。

Generate AJie icons: draw line art at 4x, downsample to the target size and
write 4-bit grayscale arrays to main/ui/ajie_icons.h.

用法 / Usage: python3 tools/gen_ajie_icons.py [--png outdir]
"""
from __future__ import annotations

import argparse
import math
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "main/ui/ajie_icons.h"
SS = 4  # 超采样倍数 / supersampling factor


class Pen:
    """在 0..100 的设计坐标里作画。/ Draw in 0..100 design units."""

    def __init__(self, size: int, stroke: float):
        self.size = size
        self.k = size * SS / 100.0
        self.img = Image.new("L", (size * SS, size * SS), 0)
        self.d = ImageDraw.Draw(self.img)
        self.w = max(1, round(stroke * self.k))

    def p(self, x, y):
        return (x * self.k, y * self.k)

    def line(self, pts, w=None, closed=False):
        w = self.w if w is None else round(w * self.k)
        pts = [self.p(*q) for q in pts]
        if closed:
            pts = pts + [pts[0]]
        self.d.line(pts, fill=255, width=w, joint="curve")
        r = w / 2
        for x, y in pts:  # 圆头 / round caps
            self.d.ellipse((x - r, y - r, x + r, y + r), fill=255)

    def rrect(self, x0, y0, x1, y1, r, w=None, fill=False):
        w = self.w if w is None else round(w * self.k)
        box = (*self.p(x0, y0), *self.p(x1, y1))
        if fill:
            self.d.rounded_rectangle(box, radius=r * self.k, fill=255)
        else:
            self.d.rounded_rectangle(box, radius=r * self.k, outline=255, width=w)

    def circle(self, cx, cy, r, w=None, fill=False):
        w = self.w if w is None else round(w * self.k)
        box = (*self.p(cx - r, cy - r), *self.p(cx + r, cy + r))
        if fill:
            self.d.ellipse(box, fill=255)
        else:
            self.d.ellipse(box, outline=255, width=w)

    def arc(self, cx, cy, r, a0, a1, w=None):
        pts = []
        steps = 48
        for i in range(steps + 1):
            a = math.radians(a0 + (a1 - a0) * i / steps)
            pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
        self.line(pts, w)

    def poly(self, pts):
        self.d.polygon([self.p(*q) for q in pts], fill=255)

    def erase_circle(self, cx, cy, r):
        box = (*self.p(cx - r, cy - r), *self.p(cx + r, cy + r))
        self.d.ellipse(box, fill=0)

    def done(self) -> Image.Image:
        return self.img.resize((self.size, self.size), Image.LANCZOS)


# ---- 图标 / Icons（坐标 0..100）----

def ic_library(P):  # 书架：三本书立着 / shelf: three standing books
    P.rrect(14, 22, 32, 82, 3)
    P.rrect(36, 14, 54, 82, 3)
    P.line([(42, 28), (48, 28)])
    P.line([(60, 30), (76, 24), (90, 78), (74, 84), (60, 30)])
    P.line([(10, 88), (92, 88)])


def ic_weread(P):  # 打开的书 + 对话气泡 / open book with a bubble
    P.line([(50, 36), (50, 86)])
    P.line([(50, 36), (36, 30), (12, 30), (12, 80), (36, 80), (50, 86), (64, 80), (88, 80), (88, 52)])
    P.rrect(58, 8, 94, 36, 8)
    P.line([(66, 36), (62, 44), (74, 36)])
    P.line([(20, 44), (40, 44)], w=5)
    P.line([(20, 56), (40, 56)], w=5)
    P.line([(20, 68), (34, 68)], w=5)


def ic_transfer(P):  # 云 + 上箭头 / cloud with an up arrow
    P.arc(34, 54, 18, 90, 270)
    P.arc(54, 40, 22, 190, 340)
    P.arc(74, 58, 14, -90, 90)
    P.line([(34, 72), (40, 72)])
    P.line([(62, 72), (74, 72)])
    P.line([(50, 86), (50, 52)])
    P.line([(38, 62), (50, 50), (62, 62)])


def ic_settings(P):  # 齿轮 / gear
    for i in range(8):
        a = math.radians(i * 45)
        x0, y0 = 50 + 30 * math.cos(a), 50 + 30 * math.sin(a)
        x1, y1 = 50 + 42 * math.cos(a), 50 + 42 * math.sin(a)
        P.line([(x0, y0), (x1, y1)], w=13)
    P.circle(50, 50, 31, fill=True)
    P.erase_circle(50, 50, 22)
    P.circle(50, 50, 12)


def ic_screensaver(P):  # 画框 + 山 + 太阳 / frame with mountains and sun
    P.rrect(8, 16, 92, 84, 8)
    P.line([(16, 74), (40, 46), (56, 64), (66, 54), (84, 74)])
    P.circle(68, 34, 7)


def ic_font(P):  # 字母 A + a
    P.line([(8, 84), (32, 16), (56, 84)])
    P.line([(18, 60), (46, 60)])
    P.circle(76, 66, 14)
    P.line([(90, 50), (90, 84)])


def ic_storage(P):  # TF 卡 / micro SD card
    P.line([(26, 10), (66, 10), (80, 24), (80, 90), (20, 90), (20, 46), (26, 40), (26, 10)])
    for x in (38, 50, 62):
        P.line([(x, 20), (x, 32)], w=6)


def ic_sleep(P):  # 月亮 / moon
    P.circle(46, 52, 36, fill=True)
    P.erase_circle(66, 38, 30)
    P.line([(76, 72), (88, 72), (76, 86), (88, 86)], w=5)


def ic_refresh(P):  # 循环箭头 / circular arrows
    P.arc(50, 50, 32, 200, 340)
    P.arc(50, 50, 32, 20, 160)
    P.line([(76, 20), (80, 34), (66, 36)])
    P.line([(24, 80), (20, 66), (34, 64)])


def ic_home(P):
    P.line([(12, 48), (50, 14), (88, 48)])
    P.line([(22, 40), (22, 86), (78, 86), (78, 40)])
    P.rrect(42, 60, 58, 86, 3)


def ic_back(P):
    P.line([(62, 16), (28, 50), (62, 84)], w=10)


def ic_wifi(P):
    P.arc(50, 78, 62, 225, 315)
    P.arc(50, 78, 42, 225, 315)
    P.arc(50, 78, 22, 225, 315)
    P.circle(50, 80, 6, fill=True)


def ic_clock(P):
    P.circle(50, 50, 38)
    P.line([(50, 26), (50, 50), (68, 60)])


def ic_info(P):
    P.circle(50, 50, 38)
    P.circle(50, 30, 5, fill=True)
    P.line([(50, 44), (50, 72)], w=10)


def ic_power(P):
    P.arc(50, 54, 32, -60, 240)
    P.line([(50, 12), (50, 50)])


def ic_qrcode(P):
    for x, y in ((10, 10), (60, 10), (10, 60)):
        P.rrect(x, y, x + 30, y + 30, 4)
        P.rrect(x + 10, y + 10, x + 20, y + 20, 1, fill=True)
    for x, y in ((62, 62), (78, 62), (62, 78), (78, 78), (70, 70)):
        P.rrect(x, y, x + 10, y + 10, 1, fill=True)


def ic_play(P):  # 继续阅读的三角 / continue triangle
    P.poly([(30, 16), (84, 50), (30, 84)])


def ic_chevron(P):
    P.line([(36, 16), (70, 50), (36, 84)], w=10)


def ic_check(P):
    P.line([(16, 52), (40, 76), (86, 26)], w=12)


def ic_chart(P):  # 柱状图 / bar chart
    P.line([(12, 88), (90, 88)])
    P.rrect(18, 54, 32, 86, 3, fill=True)
    P.rrect(43, 30, 57, 86, 3, fill=True)
    P.rrect(68, 44, 82, 86, 3, fill=True)


def ic_trash(P):
    P.line([(14, 24), (86, 24)])
    P.line([(38, 24), (40, 12), (60, 12), (62, 24)])
    P.line([(22, 24), (28, 90), (72, 90), (78, 24)])
    P.line([(42, 40), (42, 74)], w=5)
    P.line([(58, 40), (58, 74)], w=5)


def ic_user(P):
    P.circle(50, 32, 18)
    P.arc(50, 96, 38, 200, 340)


def ic_widgets(P):
    P.rrect(10, 10, 44, 44, 8)
    P.rrect(56, 10, 90, 44, 8)
    P.rrect(10, 56, 44, 90, 8)
    P.circle(73, 73, 17)


def ic_textsize(P):
    P.line([(6, 86), (30, 22), (54, 86)])
    P.line([(16, 62), (44, 62)])
    P.line([(60, 86), (76, 46), (92, 86)], w=6)
    P.line([(66, 72), (86, 72)], w=6)


def ic_shake(P):
    P.rrect(30, 10, 70, 90, 8)
    P.line([(44, 78), (56, 78)], w=5)
    P.arc(50, 50, 46, 150, 210, w=5)
    P.arc(50, 50, 46, -30, 30, w=5)


def ic_lock(P):
    P.rrect(18, 44, 82, 90, 8)
    P.arc(50, 44, 20, 180, 360)
    P.line([(30, 44), (30, 36)])
    P.line([(70, 44), (70, 36)])
    P.circle(50, 66, 6, fill=True)


def ic_moon_clock(P):  # 时钟样式：表盘 / clock face
    P.circle(50, 50, 40)
    for i in range(12):
        a = math.radians(i * 30)
        P.line([(50 + 32 * math.cos(a), 50 + 32 * math.sin(a)), (50 + 36 * math.cos(a), 50 + 36 * math.sin(a))], w=5)
    P.line([(50, 50), (50, 26)])
    P.line([(50, 50), (66, 58)])


def ic_calendar(P):  # 万年历：日历页 / calendar page
    P.rrect(10, 18, 90, 88, 8)
    P.line([(10, 38), (90, 38)])
    P.line([(30, 8), (30, 26)])
    P.line([(70, 8), (70, 26)])
    for x in (28, 50, 72):
        for y in (54, 72):
            P.rrect(x - 5, y - 5, x + 5, y + 5, 2, fill=True)


def ic_countdown(P):  # 倒数日：沙漏 / hourglass
    P.line([(20, 10), (80, 10)])
    P.line([(20, 90), (80, 90)])
    P.line([(26, 10), (26, 22), (50, 50), (26, 78), (26, 90)])
    P.line([(74, 10), (74, 22), (50, 50), (74, 78), (74, 90)])
    P.poly([(34, 82), (66, 82), (50, 64)])


def ic_timer(P):  # 专注计时：秒表 / stopwatch
    P.circle(50, 56, 36)
    P.line([(40, 8), (60, 8)])
    P.line([(50, 8), (50, 20)])
    P.line([(80, 22), (86, 28)])
    P.line([(50, 56), (50, 34)])
    P.line([(50, 56), (64, 66)])


def ic_sudoku(P):  # 数独：九宫格 / 3x3 grid
    P.rrect(10, 10, 90, 90, 6)
    P.line([(37, 10), (37, 90)], w=5)
    P.line([(63, 10), (63, 90)], w=5)
    P.line([(10, 37), (90, 37)], w=5)
    P.line([(10, 63), (90, 63)], w=5)
    P.rrect(17, 17, 30, 30, 2, fill=True)
    P.rrect(44, 44, 56, 56, 2, fill=True)
    P.rrect(70, 70, 83, 83, 2, fill=True)


def ic_game2048(P):  # 2048：四块方砖 / four tiles
    P.rrect(10, 10, 46, 46, 8, fill=True)
    P.rrect(54, 10, 90, 46, 8)
    P.rrect(10, 54, 46, 90, 8)
    P.rrect(54, 54, 90, 90, 8, fill=True)


def ic_gomoku(P):  # 五子棋：棋盘与黑白子 / board with stones
    for v in (18, 50, 82):
        P.line([(v, 10), (v, 90)], w=4)
        P.line([(10, v), (90, v)], w=4)
    P.circle(34, 34, 13, fill=True)
    P.circle(66, 66, 13, fill=True)
    P.erase_circle(66, 66, 8)
    P.circle(66, 34, 13, fill=True)


def ic_apps(P):  # 应用：九个圆点 / nine dots
    for x in (22, 50, 78):
        for y in (22, 50, 78):
            P.rrect(x - 10, y - 10, x + 10, y + 10, 5, fill=True)


def ic_photo(P):  # 相册：两张叠放的照片 / stacked photos
    P.rrect(24, 10, 92, 66, 6)
    P.rrect(8, 30, 76, 90, 6)
    P.line([(16, 82), (34, 60), (48, 74), (56, 66), (68, 82)])
    P.circle(58, 46, 6)


def ic_weather(P):  # 天气：太阳与云 / sun and cloud
    P.circle(36, 36, 16)
    for i in range(3, 9):  # 只画不被云挡住的光芒 / only the rays the cloud does not cover
        a = math.radians(i * 45)
        P.line([(36 + 25 * math.cos(a), 36 + 25 * math.sin(a)), (36 + 31 * math.cos(a), 36 + 31 * math.sin(a))], w=6)
    P.erase_circle(62, 68, 30)
    P.arc(46, 70, 14, 90, 270)
    P.arc(62, 58, 18, 190, 340)
    P.arc(78, 72, 12, -90, 90)
    P.line([(46, 84), (78, 84)])


def ic_minesweeper(P):  # 扫雷：带尖刺的雷 / mine with spikes
    P.line([(50, 12), (50, 88)])
    P.line([(12, 50), (88, 50)])
    P.line([(24, 24), (76, 76)], w=6)
    P.line([(76, 24), (24, 76)], w=6)
    P.circle(50, 50, 26, fill=True)
    P.erase_circle(41, 41, 7)


def ic_sokoban(P):  # 推箱子：木箱与推的箭头 / crate and a push arrow
    P.rrect(38, 22, 92, 76, 4)
    P.line([(46, 30), (84, 68)], w=5)
    P.line([(84, 30), (46, 68)], w=5)
    P.line([(8, 49), (26, 49)])
    P.poly([(22, 37), (34, 49), (22, 61)])
    P.line([(30, 88), (96, 88)], w=5)


def ic_woodfish(P):  # 电子木鱼：圆身、鱼口、底座与木槌 / round body, mouth slot, base and mallet
    P.circle(44, 56, 32)
    P.rrect(22, 60, 66, 70, 5, fill=True)
    P.line([(12, 94), (76, 94)])
    P.line([(68, 26), (92, 4)], w=6)
    P.circle(64, 30, 10, fill=True)


def ic_calculator(P):  # 计算器：屏幕与按键 / display and keys
    P.rrect(16, 6, 84, 94, 8)
    P.rrect(26, 16, 74, 36, 3, fill=True)
    for x in (32, 50, 68):
        for y in (52, 68, 84):
            P.rrect(x - 5, y - 5, x + 5, y + 4, 2, fill=True)


ICONS = [
    ("LIBRARY", ic_library),
    ("WEREAD", ic_weread),
    ("TRANSFER", ic_transfer),
    ("SETTINGS", ic_settings),
    ("SCREENSAVER", ic_screensaver),
    ("FONT", ic_font),
    ("STORAGE", ic_storage),
    ("SLEEP", ic_sleep),
    ("REFRESH", ic_refresh),
    ("HOME", ic_home),
    ("BACK", ic_back),
    ("WIFI", ic_wifi),
    ("CLOCK", ic_clock),
    ("INFO", ic_info),
    ("POWER", ic_power),
    ("QRCODE", ic_qrcode),
    ("PLAY", ic_play),
    ("CHEVRON", ic_chevron),
    ("CHECK", ic_check),
    ("CHART", ic_chart),
    ("TRASH", ic_trash),
    ("USER", ic_user),
    ("WIDGETS", ic_widgets),
    ("TEXTSIZE", ic_textsize),
    ("SHAKE", ic_shake),
    ("LOCK", ic_lock),
    ("DIAL", ic_moon_clock),
    # 小应用（追加在末尾，旧图标编号不变）。/ Small apps (appended so existing numbers stay).
    ("CALENDAR", ic_calendar),
    ("COUNTDOWN", ic_countdown),
    ("TIMER", ic_timer),
    ("SUDOKU", ic_sudoku),
    ("GAME2048", ic_game2048),
    ("GOMOKU", ic_gomoku),
    ("APPS", ic_apps),
    ("PHOTO", ic_photo),
    ("WEATHER", ic_weather),
    # 小游戏与工具（追加在末尾）。/ Games and tools (appended at the end).
    ("MINESWEEPER", ic_minesweeper),
    ("SOKOBAN", ic_sokoban),
    ("WOODFISH", ic_woodfish),
    ("CALCULATOR", ic_calculator),
]
SIZES = [(64, 7.0), (40, 8.5)]


def pack4(img: Image.Image) -> bytes:
    # 每字节两个像素，高 4 位在前；值为“墨量” 0（白）..15（黑）。
    # Two pixels per byte, high nibble first; value is ink 0 (white)..15 (black).
    px = list(img.getdata())
    out = bytearray()
    for i in range(0, len(px), 2):
        a = round(px[i] * 15 / 255)
        b = round(px[i + 1] * 15 / 255) if i + 1 < len(px) else 0
        out.append((a << 4) | b)
    return bytes(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--png", type=Path)
    args = ap.parse_args()
    lines = [
        "// 由 tools/gen_ajie_icons.py 生成，勿手改。/ Generated by tools/gen_ajie_icons.py; do not edit.",
        "// SPDX-FileCopyrightText: 2026 ajie",
        "// SPDX-License-Identifier: Apache-2.0",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "typedef enum {",
    ]
    lines += [f"    AJ_ICON_{n}," for n, _ in ICONS]
    lines += ["    AJ_ICON_COUNT,", "} aj_icon_t;", ""]
    for size, stroke in SIZES:
        for name, fn in ICONS:
            P = Pen(size, stroke)
            fn(P)
            img = P.done()
            if args.png:
                args.png.mkdir(parents=True, exist_ok=True)
                Image.eval(img, lambda v: 255 - v).save(args.png / f"{name.lower()}_{size}.png")
            data = pack4(img)
            body = ",".join(str(b) for b in data)
            lines.append(f"static const uint8_t aj_icon_{name.lower()}_{size}[{len(data)}] = {{{body}}};")
        lines.append(f"static const uint8_t* const aj_icons_{size}[AJ_ICON_COUNT] = {{")
        lines += [f"    aj_icon_{n.lower()}_{size}," for n, _ in ICONS]
        lines += ["};", ""]
    OUT.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"wrote {OUT} ({len(ICONS)} icons x {len(SIZES)} sizes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
