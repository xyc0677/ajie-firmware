#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""
显示自检报告：读设备串口日志（serlog.py / idf.py monitor 抓下来的文本），统计刷新方式。
Display log report: reads a device serial log and summarises how the panel was driven.

用法 / Usage:
    python3 tools/display_log_report.py LOG [LOG ...]      # 一份或多份日志 / one or more logs
    python3 tools/display_log_report.py --json LOG         # 机器可读 / machine readable
    cat LOG | python3 tools/display_log_report.py -        # 标准输入 / stdin

统计内容 / What it counts:
  - 每种刷新方式（perf 行里的 mode=）的次数、平均/最大推屏耗时；
  - GC16（整屏黑白闪）次数、占全部推屏的比例、相邻两次 GC16 之间的推屏次数与时间间隔；
  - 自动升级：`promote to GC16`、`promote DU to GL16` 次数；
  - 智能刷新：`smart present:` 选了 DU/GL16、区域/整屏、原因分布、跳过次数；
  - 静置整理：`settle:` 次数；
  - 阅读器落定：`reader time land mode=… <how>` 的次数；
  - 面板温度：日志里出现的 `NNC` / temperature=NNC。
日志行格式 / Line format: `I (12345) tag: message` （括号里是开机后毫秒数）。
"""
import argparse
import collections
import json
import re
import sys

LINE = re.compile(r"^[IWEDV] \((\d+)\) ([^:]+): (.*)$")
PERF = re.compile(r"perf page=(.*?) render=([\d.]+) push=([\d.]+) mode=(\S+)")
SMART = re.compile(
    r"smart present: (DU|GL16) (region|whole) changed=(\d+) permille rect=(\d+) permille gray=(\d) ghost=(\d+) (-?\d+)C reason=(.*)$"
)
SMART_SKIP = re.compile(r"smart present: skip, no change \(ghost (\d+), (-?\d+)C\)")
SMART_SETTLE_NOOP = re.compile(r"smart present: GL16 whole, no change, settle ghost \((-?\d+)C\)")
LAND = re.compile(r"reader time land mode=(\S+) (\S+)")
SETTLE = re.compile(r"settle: GL16 whole screen, ghost (\d+) -> (\d+), (-?\d+)C")
TEMP = re.compile(r"temperature=(-?\d+)C")


def pct(a, b):
    return 0.0 if not b else 100.0 * a / b


def parse(lines):
    r = {
        "pushes": 0,
        "modes": collections.defaultdict(lambda: {"n": 0, "ms": 0.0, "max": 0.0}),
        "gc16_gaps_s": [],
        "gc16_gap_pushes": [],
        "promote_gc16": 0,
        "promote_du": 0,
        "smart": collections.Counter(),
        "smart_reason": collections.Counter(),
        "smart_skip": 0,
        "smart_settle_noop": 0,
        "settle": 0,
        "settle_ghost": [],
        "land": collections.Counter(),
        "temps": [],
    }
    since_gc16 = 0
    last_t = -1
    last_gc16_t = None
    for raw in lines:
        m = LINE.match(raw.strip())
        if not m:
            continue
        t_ms, _tag, msg = int(m.group(1)), m.group(2), m.group(3)
        if t_ms + 1000 < last_t:  # 时间倒退 = 换了一份日志或重启 / time went backwards: another log or a reboot
            last_gc16_t = None
            since_gc16 = 0
        last_t = t_ms
        p = PERF.search(msg)
        if p:
            mode, push = p.group(4), float(p.group(3))
            r["pushes"] += 1
            d = r["modes"][mode]
            d["n"] += 1
            d["ms"] += push
            d["max"] = max(d["max"], push)
            since_gc16 += 1
            if mode.startswith("GC16"):
                if last_gc16_t is not None:
                    r["gc16_gaps_s"].append((t_ms - last_gc16_t) / 1000.0)
                    r["gc16_gap_pushes"].append(since_gc16)
                last_gc16_t = t_ms
                since_gc16 = 0
            continue
        if "promote to GC16" in msg:
            r["promote_gc16"] += 1
            continue
        if "promote DU to GL16" in msg:
            r["promote_du"] += 1
            continue
        s = SMART.search(msg)
        if s:
            r["smart"][(s.group(1), s.group(2))] += 1
            r["smart_reason"][s.group(8)] += 1
            r["temps"].append(int(s.group(7)))
            continue
        if SMART_SKIP.search(msg):
            r["smart_skip"] += 1
            continue
        if SMART_SETTLE_NOOP.search(msg):
            r["smart_settle_noop"] += 1
            continue
        st = SETTLE.search(msg)
        if st:
            r["settle"] += 1
            r["settle_ghost"].append((int(st.group(1)), int(st.group(2))))
            r["temps"].append(int(st.group(3)))
            continue
        ln = LAND.search(msg)
        if ln:
            r["land"][(ln.group(1), ln.group(2))] += 1
            continue
        tp = TEMP.search(msg)
        if tp:
            r["temps"].append(int(tp.group(1)))
    return r


def summarise(r):
    out = {}
    out["pushes"] = r["pushes"]
    out["modes"] = {
        k: {"n": v["n"], "avg_ms": round(v["ms"] / v["n"], 1) if v["n"] else 0, "max_ms": v["max"]}
        for k, v in sorted(r["modes"].items(), key=lambda kv: -kv[1]["n"])
    }
    gc = sum(v["n"] for k, v in r["modes"].items() if k.startswith("GC16"))
    out["gc16"] = {
        "count": gc,
        "share_percent": round(pct(gc, r["pushes"]), 1),
        "avg_pushes_between": round(sum(r["gc16_gap_pushes"]) / len(r["gc16_gap_pushes"]), 1)
        if r["gc16_gap_pushes"]
        else None,
    }
    if r["gc16_gaps_s"]:
        gaps = r["gc16_gaps_s"]
        out["gc16"]["avg_seconds_between"] = round(sum(gaps) / len(gaps), 1)
        out["gc16"]["min_seconds_between"] = round(min(gaps), 1)
    out["promote"] = {"to_gc16": r["promote_gc16"], "du_to_gl16": r["promote_du"]}
    out["smart"] = {
        "region_vs_whole": {f"{k[0]}/{k[1]}": v for k, v in r["smart"].items()},
        "skipped_no_change": r["smart_skip"],
        "settled_no_change": r["smart_settle_noop"],
        "reasons": dict(r["smart_reason"]),
    }
    out["idle_settle"] = {"count": r["settle"], "ghost_before_after": r["settle_ghost"][:20]}
    out["reader_land"] = {f"{k[0]} {k[1]}": v for k, v in r["land"].most_common()}
    if r["temps"]:
        out["temperature_c"] = {"min": min(r["temps"]), "max": max(r["temps"]), "last": r["temps"][-1]}
    return out


def render_text(o):
    L = []
    L.append(f"推屏总数 / pushes: {o['pushes']}")
    L.append("")
    L.append("刷新方式 / mode              次数    平均ms    最大ms")
    for k, v in o["modes"].items():
        L.append(f"  {k:<26}{v['n']:>5}  {v['avg_ms']:>8}  {v['max_ms']:>8}")
    g = o["gc16"]
    L.append("")
    L.append(f"GC16（整屏黑闪）: {g['count']} 次，占 {g['share_percent']}%")
    if g.get("avg_pushes_between") is not None:
        L.append(f"  平均每 {g['avg_pushes_between']} 次推屏一次", )
    if "avg_seconds_between" in g:
        L.append(f"  平均间隔 {g['avg_seconds_between']} s，最短 {g['min_seconds_between']} s")
    L.append(f"自动升级 / promote: 升 GC16 {o['promote']['to_gc16']} 次，DU 升整屏 GL16 {o['promote']['du_to_gl16']} 次")
    s = o["smart"]
    L.append("")
    L.append("智能刷新 / smart present:")
    for k, v in sorted(s["region_vs_whole"].items(), key=lambda kv: -kv[1]):
        L.append(f"  {k:<14}{v:>5}")
    L.append(f"  没变化而跳过 {s['skipped_no_change']} 次；没变化借机整理 {s['settled_no_change']} 次")
    for k, v in sorted(s["reasons"].items(), key=lambda kv: -kv[1]):
        L.append(f"  原因 {k}: {v}")
    L.append(f"静置整理 / idle settle: {o['idle_settle']['count']} 次")
    if o["reader_land"]:
        L.append("")
        L.append("阅读器落定 / reader landings:")
        for k, v in o["reader_land"].items():
            L.append(f"  {k:<24}{v:>5}")
    if "temperature_c" in o:
        t = o["temperature_c"]
        L.append("")
        L.append(f"面板温度 / panel temperature: {t['min']}~{t['max']} °C（最近 {t['last']} °C）")
        if t["min"] < 15:
            L.append("  注意：低于 15 °C，残影权重已加倍，整屏清洁会更勤。")
    return "\n".join(L)


def main():
    ap = argparse.ArgumentParser(description="Summarise display behaviour from a serial log.")
    ap.add_argument("logs", nargs="+", help="log files, or - for stdin")
    ap.add_argument("--json", action="store_true", help="print JSON")
    a = ap.parse_args()
    lines = []
    for p in a.logs:
        if p == "-":
            lines.extend(sys.stdin.read().splitlines())
        else:
            with open(p, encoding="utf-8", errors="replace") as f:
                lines.extend(f.read().splitlines())
    o = summarise(parse(lines))
    print(json.dumps(o, ensure_ascii=False, indent=2) if a.json else render_text(o))


if __name__ == "__main__":
    main()
