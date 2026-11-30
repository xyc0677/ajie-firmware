#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
#
# 复现“开书瞬间 epdiy 行缓冲欠载”：复位 → 握手 → 循环 N 次（书架 → 打开书 → 等待 → 回书架），统计 E 级欠载次数、
# 发生的阶段、像素时钟是否被降到 12 MHz。需要 pyserial（ESP-IDF 环境的 python）、板子醒着、插着 USB、卡上有书。
# 用法：python3 tools/repro_open_underrun.py [-n 10] [--book 路径] [--no-reset] [--log 文件]
#
# Reproduce the "epdiy line buffer underrun when a book opens": reset, handshake, then N times (shelf -> open the book ->
# wait -> back to the shelf); count the E-level underruns, the stage they happen in and whether the pixel clock was
# dropped to 12 MHz. Needs pyserial, an awake board on USB and at least one book on the card.
import argparse
import glob
import re
import sys
import time

import serial


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-n", type=int, default=10, help="循环次数 / cycles")
    ap.add_argument("--book", default=None, help="书路径；默认用 !aj books 的第一本 / book path; default the first of !aj books")
    ap.add_argument("--port", default=None)
    ap.add_argument("--no-reset", action="store_true", help="不复位（假设已握手）/ do not reset (assume the handshake is done)")
    ap.add_argument("--settle", type=float, default=5.0, help="开书后等待秒数 / seconds to wait after opening")
    ap.add_argument("--log", default="repro-open-underrun.log")
    ap.add_argument("--shelf-wait", type=float, default=2.5, help="进书架后到开书的等待秒数 / seconds between entering the shelf and opening the book")
    ap.add_argument("--scale", type=float, default=1.0, help="巡检各步等待时间的缩放，0.4 约等于冒烟的节奏 / scale of the tour waits; 0.4 is about the smoke pace")
    ap.add_argument("--poll", action="store_true", help="开书期间每 0.5 s 查一次 !aj state（和冒烟一样）/ poll !aj state every 0.5 s while opening, like the smoke test")
    ap.add_argument("--tour", action="store_true", help="先走 首页→设置→返回→书架（和冒烟一样）/ first walk home -> settings -> back -> shelf like the smoke test")
    a = ap.parse_args()

    port = a.port or (glob.glob("/dev/cu.usbmodem*") or [None])[0]
    if not port:
        print("没找到串口 / no serial port (is the board awake?)")
        return 2
    s = serial.Serial(port, 115200, timeout=0.1)
    lines = []

    def reopen():
        nonlocal s
        for _ in range(40):
            try:
                s.close()
            except Exception:
                pass
            try:
                s = serial.Serial((glob.glob("/dev/cu.usbmodem*") or [port])[0], 115200, timeout=0.1)
                return True
            except Exception:
                time.sleep(0.25)
        return False

    def pump(sec):
        # 复位后 USB 串口会重新枚举，读失败就重新打开。/ The USB serial re-enumerates after a reset; reopen on a read error.
        end = time.time() + sec
        while time.time() < end:
            try:
                ln = s.readline().decode(errors="ignore").rstrip()
            except Exception:
                reopen()
                continue
            if ln:
                lines.append((time.time(), ln))

    def send(cmd, wait=0.6):
        mark = len(lines)
        try:
            s.write(("!aj " + cmd + "\n").encode())
        except Exception:
            reopen()
            s.write(("!aj " + cmd + "\n").encode())
        pump(wait)
        return [ln for _, ln in lines[mark:]]

    def boot():
        # 降到 12 MHz 后同一次开机里不会再欠载，所以每个循环都复位一次。
        # After the drop to 12 MHz the same boot cannot underrun again, so every cycle resets.
        reopen()  # 每次复位都用全新的串口句柄 / a fresh handle for every reset
        try:
            s.dtr = False
            s.rts = True
            time.sleep(0.1)
            s.rts = False
        except Exception:
            reopen()
        t0 = time.time()
        mark = len(lines)
        while time.time() - t0 < 30:
            pump(0.2)
            if any("UI ready" in ln for _, ln in lines[mark:]):
                send("hello", 1.0)
                return True
        return False

    book = a.book
    if a.no_reset:
        pass
    elif not boot():
        print("开机没等到 UI ready")
        return 2
    if not book:
        for ln in send("books", 1.5):
            m = re.match(r"AJ BOOK \d+ (.+)$", ln)
            if m:
                book = m.group(1)
                break
    if not book:
        print("没有书 / no book on the card")
        return 2
    print("book:", book)

    hits = []
    for i in range(a.n):
        if i > 0 and not a.no_reset and not boot():
            print("cycle %d: 开机失败" % (i + 1))
            continue
        if a.tour:
            send("state", 1.0 * a.scale)
            send("goto home", 2.0 * a.scale)
            send("goto settings", 2.0 * a.scale)
            send("key 3", 2.0 * a.scale)
        send("goto shelf", a.shelf_wait)
        if a.tour:
            send("state", 1.0 * a.scale)
            send("books", 1.5 * a.scale)
        mark = len(lines)
        send("goto book " + book, 0.0 if a.poll else 0.3)
        if a.poll:
            end = time.time() + a.settle
            while time.time() < end:
                send("state", 0.5)
        else:
            pump(a.settle)
        seg = [ln for _, ln in lines[mark:]]
        under = [k for k, ln in enumerate(seg) if "line buffer underrun" in ln or "line queue underrun" in ln]
        if under:
            k = under[0]
            ctx = [x[:150] for x in seg[max(0, k - 4):k + 3]]
            hits.append((i, ctx))
        print("cycle %2d: %s" % (i + 1, "UNDERRUN" if under else "ok"), flush=True)
    clk12 = sum(1 for _, ln in lines if "pclk back to 12 MHz" in ln)
    e_total = sum(1 for _, ln in lines if "line buffer underrun" in ln)
    print("== 欠载 E 级日志 %d 次，其中有欠载的循环 %d/%d，pclk 降到 12 MHz 的提示 %d 次 ==" % (e_total, len(hits), a.n, clk12))
    for i, ctx in hits[:3]:
        print("-- cycle %d context:" % (i + 1))
        for x in ctx:
            print("   ", x)
    with open(a.log, "w") as f:
        for t, ln in lines:
            f.write(ln + "\n")
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
