#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
#
# AJie 真机冒烟测试：刷机后自动走一遍关键页面并断言日志。
# 用法：python3 tools/smoke/smoke.py [--port /dev/cu.usbmodem2101] [--book <TF 卡上的书路径>] [--json out.json]
#       python3 tools/smoke/smoke.py --offline <日志文件>     只分析一份已有日志（不碰板子）
#       python3 tools/smoke/smoke.py --selftest               用模拟板子自测脚本本身（不需要硬件）
# 需要 pyserial（ESP-IDF 环境的 python 自带）；板子要唤醒、插着 USB。退出码：0 通过，1 有断言失败，2 基础设施问题（没串口、没开机）。
# 设备端的命令口说明见 main/ajie_debug_console.h，只在开机 60 秒内握手后生效。
#
# AJie on-device smoke test: after flashing, walk the key pages automatically and assert on the log.
# Usage: see above. Needs pyserial (bundled with the ESP-IDF python); the board must be awake and on USB.
# Exit codes: 0 pass, 1 assertion failed, 2 infrastructure problem (no port, no boot).
import argparse
import glob
import json
import os
import re
import statistics
import sys
import threading
import time

try:
    import serial  # pyserial
except ImportError:  # --offline / --selftest work without it
    serial = None

# ---------------------------------------------------------------------------------------------------------------------
# 阈值（可用命令行改）/ Thresholds (overridable on the command line)
# ---------------------------------------------------------------------------------------------------------------------
DEFAULTS = dict(
    boot_ms=5000,          # 复位到 "UI ready"
    turn_max_ms=300,       # 翻页准备耗时 turn= 的最大值
    turn_p95_ms=120,       # turn= 的 95 分位
    int_free_min=40000,    # 空闲内部堆下限（字节）
    int_largest_min=25000, # 最大连续内部块下限
    flips=30,
    flip_gap_s=1.0,
)

PANIC_RE = re.compile(r"Guru Meditation|abort\(\)|\bpanic|Task watchdog|task_wdt|Backtrace:|stack overflow|"
                      r"assert failed|LoadProhibited|StoreProhibited|InstrFetchProhibited|Rebooting\.\.\.|brownout", re.I)
ERR_RE = re.compile(r"^E \((\d+)\) ([\w.:-]+): (.*)$")
TS_RE = re.compile(r"^[IWEDV] \((\d+)\) ")
TURN_RE = re.compile(r"reader time turn .*?turn=(\d+) .*?visible=(\d+) ms")
TURN2_RE = re.compile(r"reader time turn ripple .*?turn=(\d+) anim=\d+ land=\d+ visible=(\d+) ms")
STATE_RE = re.compile(r"(\w+)=(\"[^\"]*\"|\S+)")
# 已知无害的 E 级日志（出现也不算失败，但会列在报告里）/ Known harmless E-level lines (listed, not failed)
E_ALLOW = [
    re.compile(r"CST836U read failed"),   # 触摸芯片偶发读失败，主循环已处理 / occasional touch read error, handled by the loop
]


def parse_state(line):
    d = {}
    for k, v in STATE_RE.findall(line):
        d[k] = v.strip('"')
    return d


# ---------------------------------------------------------------------------------------------------------------------
# 板子抽象：真串口与模拟板子共用同一套步骤 / Board abstraction: real serial and the simulated board run the same steps
# ---------------------------------------------------------------------------------------------------------------------
class Board:
    def __init__(self, port, logpath):
        if serial is None:
            raise SystemExit("缺少 pyserial：请在 ESP-IDF 环境里运行（. ~/esp/esp-idf-v6.1/export.sh）")
        self.port = port
        self.ser = serial.Serial(port, 115200, timeout=0.05)
        self.lines = []          # (本机时间, 行)
        self.lock = threading.Lock()
        self.stop = False
        self.logf = open(logpath, "w", encoding="utf-8")
        self.t = threading.Thread(target=self._reader, daemon=True)
        self.t.start()

    def _reader(self):
        buf = b""
        while not self.stop:
            try:
                chunk = self.ser.read(4096)
            except Exception:
                time.sleep(0.3)
                try:
                    self.ser.close()
                    cand = glob.glob("/dev/cu.usbmodem*") or [self.port]
                    self.ser = serial.Serial(cand[0], 115200, timeout=0.05)
                except Exception:
                    pass
                continue
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", "replace").rstrip("\r")
                with self.lock:
                    self.lines.append((time.time(), line))
                self.logf.write(line + "\n")
                self.logf.flush()

    def reset(self):
        self.ser.dtr = False
        self.ser.rts = True
        time.sleep(0.1)
        self.ser.rts = False

    def send(self, cmd):
        self.ser.write((cmd + "\n").encode())

    def mark(self):
        with self.lock:
            return len(self.lines)

    def since(self, idx):
        with self.lock:
            return [ln for _, ln in self.lines[idx:]]

    def close(self):
        self.stop = True
        time.sleep(0.1)
        try:
            self.ser.close()
        except Exception:
            pass
        self.logf.close()


class Runner:
    def __init__(self, board, th):
        self.b = board
        self.th = th
        self.results = []   # dict(name, ok, detail)
        self.turns = []     # (turn_ms, visible_ms)

    # -- 命令与等待 / commands and waiting --
    def cmd(self, text, timeout=4.0):
        idx = self.b.mark()
        self.b.send("!aj " + text)
        end = time.time() + timeout
        while time.time() < end:
            for ln in self.b.since(idx):
                if ln.startswith("AJ "):
                    return ln[3:]
            time.sleep(0.03)
        return None

    def state(self):
        # state 会等刷屏结束再取堆（遍历堆关中断，刷屏时做会让 epdiy 欠载），夜间切换这类整屏刷新后可能慢几秒；
        # 安静空闲时串口命令偶尔也会隔几秒才被处理，所以夜间/收尾的等待给足 25 s。
        # state waits out a push before sampling the heap (a heap walk masks interrupts and starves epdiy), so it can be slow
        # after a full-screen night flip; on a quiet idle board a serial command is occasionally handled seconds late, hence 25 s below.
        r = self.cmd("state", timeout=5.0)
        return parse_state(r) if r and r.startswith("STATE") else None

    def wait_state(self, pred, timeout=15.0):
        end = time.time() + timeout
        st = None
        while time.time() < end:
            st = self.state()
            if st and pred(st):
                return st
            time.sleep(0.5)
        return st

    def check(self, name, ok, detail=""):
        self.results.append(dict(name=name, ok=bool(ok), detail=detail))
        print(("  PASS  " if ok else "  FAIL  ") + name + (f"  ({detail})" if detail else ""), flush=True)
        return ok

    def collect_turns(self, lines):
        for ln in lines:
            m = TURN_RE.search(ln) or TURN2_RE.search(ln)
            if m:
                self.turns.append((int(m.group(1)), int(m.group(2))))

    # -- 步骤 / steps --
    def boot(self):
        print("== 复位并等待开机 / reset and wait for boot ==", flush=True)
        idx = self.b.mark()
        self.b.reset()
        end = time.time() + 25
        boot_ms = None
        while time.time() < end:
            for ln in self.b.since(idx):
                if "UI ready" in ln:
                    m = TS_RE.match(ln)
                    boot_ms = int(m.group(1)) if m else None
                    return boot_ms if boot_ms is not None else 0
            time.sleep(0.1)
        return None

    def handshake(self):
        for _ in range(8):
            r = self.cmd("hello", timeout=2.0)
            if r and r.startswith("OK hello"):
                return r
            time.sleep(1.0)
        return None

    def run(self, book=None):
        th = self.th
        boot_ms = self.boot()
        if boot_ms is None:
            print("没等到 UI ready：板子没开机或不在 USB 上。", file=sys.stderr)
            return 2
        self.check("开机到 UI ready", boot_ms <= th["boot_ms"], f"{boot_ms} ms（上限 {th['boot_ms']}）")
        hello = self.handshake()
        if hello is None:
            self.check("调试控制台握手", False, "没收到 AJ OK hello（固件没带控制台，或已超过开机 60 秒窗口）")
            return 2
        self.check("调试控制台握手", True, hello)
        st = self.state()
        self.check("读到状态", bool(st), (st or {}).get("ver", ""))
        version = (st or {}).get("ver", "?")

        print("== 页面巡检 / page tour ==", flush=True)
        self.cmd("goto home")
        st = self.wait_state(lambda s: "Home" in s.get("page", "") or "首页" in s.get("page", ""), 8)
        self.check("首页", st and ("Home" in st.get("page", "") or "首页" in st.get("page", "")), (st or {}).get("page", ""))
        self.cmd("goto settings")
        st = self.wait_state(lambda s: "设置" in s.get("page", "") or "Settings" in s.get("page", ""), 8)
        self.check("设置页", st and ("设置" in st.get("page", "") or "Settings" in st.get("page", "")), (st or {}).get("page", ""))
        self.cmd("key 3")   # 返回键 / back
        time.sleep(1.5)
        self.cmd("goto shelf")
        st = self.wait_state(lambda s: "书架" in s.get("page", "") or "Shelf" in s.get("page", ""), 8)
        self.check("书架页", st and ("书架" in st.get("page", "") or "Shelf" in st.get("page", "")), (st or {}).get("page", ""))
        time.sleep(1.0)

        print("== 打开书并翻页 / open a book and turn pages ==", flush=True)
        path = book
        if not path:
            r = self.cmd("books", timeout=3.0)
            # 回复是多行：先拿 BOOKS 行，再从日志里找 BOOK 行 / multi-line reply: BOOKS first, BOOK lines follow
            time.sleep(0.5)
            idx = max(0, self.b.mark() - 40)
            for ln in self.b.since(idx):
                m = re.match(r"AJ BOOK \d+ (/\S.*)$", ln)
                if m and not m.group(1).lower().endswith((".cbz", ".pdf")) and os.path.splitext(m.group(1))[1].lower() in (
                        ".txt", ".epub", ".mobi", ".azw3", ".azw", ".fb2", ".md", ".html", ".htm", ".docx", ".rtf"):
                    path = m.group(1)
                    break
        if not path:
            self.check("找到一本书", False, "TF 卡上没有可读的书（或书库还没扫描）；跳过阅读相关检查")
        else:
            self.check("找到一本书", True, path)
            self.cmd(f"goto book {path}")
            st = self.wait_state(lambda s: s.get("reader") == "1", 20)
            ok = st and st.get("reader") == "1"
            self.check("打开书进入阅读", ok, (st or {}).get("path", (st or {}).get("page", "")))
            if ok:
                st0 = st
                idx = self.b.mark()
                for i in range(th["flips"]):
                    self.cmd("key pwr", timeout=2.0)
                    time.sleep(th["flip_gap_s"])
                time.sleep(1.0)
                self.collect_turns(self.b.since(idx))
                st1 = self.wait_state(lambda s: s.get("reader") == "1", 5) or {}
                # 状态里的 rchapter/rpage 前后对比 + 日志里的翻页行数 / state rchapter/rpage before and after, plus turn lines in the log
                turned = sum(1 for ln in self.b.since(idx) if re.search(r"book: turn chapter=\d+ page=\d+/\d+", ln))
                try:
                    moved = (int(st1.get("rchapter", 0)) - int(st0.get("rchapter", 0))) != 0 or \
                            int(st1.get("rpage", 0)) != int(st0.get("rpage", 0))
                except Exception:
                    moved = False
                self.check("阅读位置确实前进了", moved, f"章 {st0.get('rchapter')}→{st1.get('rchapter')}，页 {st0.get('rpage')}→{st1.get('rpage')}")
                self.check(f"电源键翻页 {th['flips']} 次", turned >= int(th["flips"] * 0.8), f"日志里翻了 {turned} 页")
                if self.turns:
                    tv = sorted(t for t, _ in self.turns)
                    vis = sorted(v for _, v in self.turns)
                    p95 = tv[min(len(tv) - 1, int(len(tv) * 0.95))]
                    self.check("翻页准备耗时最大值", max(tv) <= th["turn_max_ms"], f"{max(tv)} ms（上限 {th['turn_max_ms']}），共 {len(tv)} 次")
                    self.check("翻页准备耗时 P95", p95 <= th["turn_p95_ms"], f"{p95} ms（上限 {th['turn_p95_ms']}）")
                    print(f"        可见耗时 visible：中位 {int(statistics.median(vis))} ms，最大 {max(vis)} ms", flush=True)
                else:
                    self.check("翻页耗时日志", False, "没看到 'reader time turn' 行")
                # 工具栏 / toolbar
                self.cmd("key 2")  # 中键开关工具栏，不依赖工具栏按钮的位置 / the middle key toggles the toolbar, independent of tile positions
                time.sleep(1.0)  # 真人点按的节奏；连点会制造不真实的并发 / human pace; rapid taps create unrealistic overlap
                st = self.wait_state(lambda x: x.get("toolbar") == "1", 10.0) or {}
                self.check("工具栏打开", st.get("toolbar") == "1", f"toolbar={st.get('toolbar')}")
                time.sleep(1.0)
                self.cmd("key 2")  # 中键开关工具栏，不依赖工具栏按钮的位置 / the middle key toggles the toolbar, independent of tile positions
                time.sleep(1.0)
                st = self.wait_state(lambda x: x.get("toolbar") == "0", 10.0) or {}
                self.check("工具栏收起", st.get("toolbar") == "0", f"toolbar={st.get('toolbar')}")

        print("== 夜间模式 / night mode ==", flush=True)
        self.cmd("goto home")
        time.sleep(2.0)
        self.cmd("night 1")
        st = self.wait_state(lambda x: x.get("night") == "1", 25.0) or {}
        self.check("夜间模式开", st.get("night") == "1", f"night={st.get('night')}")
        self.cmd("night 0")
        st = self.wait_state(lambda x: x.get("night") == "0", 25.0) or {}
        self.check("夜间模式关", st.get("night") == "0", f"night={st.get('night')}")

        print("== 收尾断言 / final assertions ==", flush=True)
        st = self.wait_state(lambda x: "int_free" in x, 25.0) or {}
        try:
            ifree, ilarge = int(st["int_free"]), int(st["int_largest"])
            self.check("内部堆余量", ifree >= th["int_free_min"], f"free {ifree}（下限 {th['int_free_min']}）")
            self.check("内部最大连续块", ilarge >= th["int_largest_min"], f"largest {ilarge}（下限 {th['int_largest_min']}）")
        except Exception:
            self.check("堆状态", False, "state 里没有 int_free")
        self.cmd("goto home")
        time.sleep(1.0)
        self.analyze_log([ln for _, ln in self.b.lines])
        self.summary = dict(version=version, boot_ms=boot_ms)
        return 0

    # -- 日志断言 / log assertions --
    def analyze_log(self, lines):
        panics = [ln for ln in lines if PANIC_RE.search(ln)]
        # 开机阶段的 "Rebooting..." 之类来自复位本身，只看复位后的内容（lines 已从复位后开始）。
        self.check("无 panic / abort / 看门狗", not panics, panics[0][:120] if panics else "")
        errs = []
        allowed = []
        for ln in lines:
            m = ERR_RE.match(ln)
            if not m:
                continue
            (allowed if any(a.search(ln) for a in E_ALLOW) else errs).append(ln)
        self.check("无 E 级日志", not errs, f"{len(errs)} 条，首条：{errs[0][:120]}" if errs else (f"忽略已知无害 {len(allowed)} 条" if allowed else ""))


# ---------------------------------------------------------------------------------------------------------------------
# 模拟板子（--selftest）/ Simulated board (--selftest)
# ---------------------------------------------------------------------------------------------------------------------
class FakeBoard:
    def __init__(self):
        self.lines = []
        self.lock = threading.Lock()
        self.stop = False
        self.page = "首页 Home"
        self.reader = False
        self.toolbar = 0
        self.night = 0
        self.chap, self.pg = 3, 10
        self.t0 = time.time()
        self.enabled = False

    def _log(self, text):
        with self.lock:
            self.lines.append((time.time(), text))

    def reset(self):
        self.enabled = False
        self._log("I (2800) app_loop: UI ready on 首页 Home")

    def mark(self):
        with self.lock:
            return len(self.lines)

    def since(self, idx):
        with self.lock:
            return [ln for _, ln in self.lines[idx:]]

    def send(self, line):
        assert line.startswith("!aj ")
        c = line[4:].split(" ", 1)
        cmd, arg = c[0], (c[1] if len(c) > 1 else "")
        if cmd == "hello":
            self.enabled = True
            self._log("AJ OK hello ver=0.0.0-selftest")
        elif not self.enabled:
            self._log("AJ ERR locked")
        elif cmd == "state":
            rd = (f"reader=1 rchapter={self.chap} rpage={self.pg} rtotal=40 toolbar={self.toolbar} comic=0 path=\"/sdcard/books/x.txt\""
                  if self.reader else "reader=0 view=0")
            self._log(f"AJ STATE ver=0.0.0-selftest up_ms=9999 page=\"{self.page}\" int_free=98000 int_largest=55000 psram_free=3000000 "
                      f"psram_largest=2900000 ghost=100 du_streak=3 night={self.night} tcatch=0/0/0 queue=0 {rd}")
        elif cmd == "goto":
            w = arg.split(" ", 1)[0]
            self.reader = w == "book"
            self.page = {"home": "首页 Home", "shelf": "书架 Shelf", "settings": "设置 Settings", "book": "图书 Books"}[w]
            self._log(f"AJ OK goto {w}")
        elif cmd == "key" and arg == "pwr":
            self.pg += 1
            self._log(f"I (5000) book: turn chapter={self.chap} page={self.pg}/40 pct=1")
            self._log("I (5001) book: reader time turn mode=text rapid=0 gap=900 turn=11 land=266 visible=277 ms")
            self._log("AJ OK key pwr")
        elif cmd == "key":
            self._log(f"AJ OK key {arg}")
        elif cmd == "tap":
            self.toolbar ^= 1
            self._log("AJ OK tap")
        elif cmd == "night":
            self.night = int(arg)
            self._log("AJ OK night " + arg)
        elif cmd == "books":
            self._log("AJ BOOKS n=1")
            self._log("AJ BOOK 0 /sdcard/books/x.txt")
        else:
            self._log("AJ ERR unknown command")

    def close(self):
        pass


# ---------------------------------------------------------------------------------------------------------------------
def report(runner, args, exit_code, version_info):
    fails = [r for r in runner.results if not r["ok"]]
    summary = dict(
        version=version_info.get("version", "?"),
        boot_ms=version_info.get("boot_ms"),
        checks=runner.results,
        turn_count=len(runner.turns),
        turn_max_ms=max((t for t, _ in runner.turns), default=None),
        passed=exit_code == 0 and not fails,
    )
    print("\n==== 冒烟测试结果 ====")
    print(f"版本 {summary['version']}   开机 {summary['boot_ms']} ms   检查 {len(runner.results)} 项，失败 {len(fails)} 项")
    for r in fails:
        print(f"  失败：{r['name']}  {r['detail']}")
    print("结论：" + ("通过" if summary["passed"] else "未通过"))
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(summary, f, ensure_ascii=False, indent=2)
    return 0 if summary["passed"] else (exit_code if exit_code else 1)


def offline(path, th):
    lines = open(path, encoding="utf-8", errors="replace").read().splitlines()
    r = Runner(None, th)
    r.analyze_log(lines)
    r.collect_turns(lines)
    if r.turns:
        tv = sorted(t for t, _ in r.turns)
        vis = sorted(v for _, v in r.turns)
        p95 = tv[min(len(tv) - 1, int(len(tv) * 0.95))]
        r.check("翻页准备耗时最大值", max(tv) <= th["turn_max_ms"], f"{max(tv)} ms，共 {len(tv)} 次")
        r.check("翻页准备耗时 P95", p95 <= th["turn_p95_ms"], f"{p95} ms")
        print(f"        可见耗时 visible：中位 {int(statistics.median(vis))} ms，最大 {max(vis)} ms")
    return r


def main():
    ap = argparse.ArgumentParser(description="AJie 真机冒烟测试 / AJie on-device smoke test")
    ap.add_argument("--port", default=None, help="串口，默认自动找 /dev/cu.usbmodem*")
    ap.add_argument("--book", default=None, help="TF 卡上要打开的书路径；不给就用书库里第一本可读的")
    ap.add_argument("--json", default=None, help="把汇总写成 JSON")
    ap.add_argument("--log", default="smoke-serial.log", help="完整串口日志保存位置")
    ap.add_argument("--offline", default=None, help="只分析这份日志文件")
    ap.add_argument("--selftest", action="store_true", help="用模拟板子自测脚本")
    for k, v in DEFAULTS.items():
        ap.add_argument("--" + k.replace("_", "-"), type=type(v), default=v)
    args = ap.parse_args()
    th = {k: getattr(args, k) for k in DEFAULTS}

    if args.offline:
        r = offline(args.offline, th)
        return report(r, args, 0, dict(version="offline"))
    if args.selftest:
        fb = FakeBoard()
        r = Runner(fb, dict(th, flip_gap_s=0.01))
        code = r.run()
        return report(r, args, code, getattr(r, "summary", {}))

    port = args.port
    if not port:
        cand = sorted(glob.glob("/dev/cu.usbmodem*"))
        if not cand:
            print("找不到串口 /dev/cu.usbmodem*：板子在深睡或没插线。请唤醒后重试。", file=sys.stderr)
            return 2
        port = cand[0]
    board = Board(port, args.log)
    try:
        r = Runner(board, th)
        code = r.run(book=args.book)
    finally:
        board.close()
    return report(r, args, code, getattr(r, "summary", {}))


if __name__ == "__main__":
    sys.exit(main())
