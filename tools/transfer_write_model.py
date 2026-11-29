#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""
传书写卡路径的主机模型（不需要硬件）。按 FatFs f_write 的真实分支统计 SD 命令：
扇区边界上整扇区直写（多块，遇簇尾截断），不足一扇区的经 512 B 窗口、窗口写满才单块写回；
ESP32-S3 上源缓冲在 PSRAM 时 sdmmc 驱动按 16 扇区（8 KB）分段经内部 DMA 缓冲转写。
再用一个保守的 TF 卡时间模型（1 线 40 MHz）估算写卡耗时，并叠加 TCP 窗口估算整体吞吐。

Host model of the upload write path (no hardware). Counts SD commands following FatFs f_write's real
branches: whole sectors at a sector boundary are written directly (multi-block, clipped at cluster end);
partial sectors go through the 512 B window and are written back one block at a time when it fills. On the
ESP32-S3 a PSRAM source is split by the sdmmc driver into 16-sector (8 KB) bounces through internal DMA RAM.
A conservative TF timing model (1-bit, 40 MHz) then gives card time, combined with the TCP window for
end-to-end throughput.

用法 / Usage: python3 tools/transfer_write_model.py [--mb 20]
"""
import argparse

SECTOR = 512
CLUSTER = 64          # 32 KB 簇（常见 FAT32 TF 卡）/ 32 KB clusters (typical FAT32 TF card)
BOUNCE = 16           # PSRAM 源缓冲的 DMA 分段扇区数 / DMA bounce sectors for a PSRAM source
# TF 时间模型（毫秒），偏保守 / TF timing model (ms), conservative
BUS_MS_PER_SECTOR = 512 / 4.5e6 * 1e3   # 1 线 40 MHz 实效约 4.5 MB/s / 1-bit 40 MHz ≈ 4.5 MB/s effective
SINGLE_OVERHEAD_MS = 0.9                 # CMD24 + 卡内编程忙等 + 驱动开销 / CMD24 + card busy + driver
MULTI_OVERHEAD_MS = 0.6                  # CMD25/CMD12 + 结尾忙等 + 驱动开销 / CMD25/CMD12 + final busy + driver


def fatfs_writes(chunks):
    """返回 (单块写次数, 多块写 [(扇区数)])。/ Return (single-block writes, multi-block writes [sectors])."""
    fptr = 0
    dirty = False
    singles = 0
    multis = []
    for btw in chunks:
        while btw > 0:
            if fptr % SECTOR == 0:
                if dirty:
                    singles += 1
                    dirty = False
                csect = (fptr // SECTOR) % CLUSTER
                cc = btw // SECTOR
                if cc:
                    cc = min(cc, CLUSTER - csect)
                    multis.append(cc)
                    fptr += cc * SECTOR
                    btw -= cc * SECTOR
                    continue
            w = min(SECTOR - fptr % SECTOR, btw)
            fptr += w
            btw -= w
            dirty = True
    if dirty:
        singles += 1  # f_close 时写回 / flushed on close
    return singles, multis


def card_ms(singles, multis, psram_source, single_ms=SINGLE_OVERHEAD_MS):
    t = 0.0
    for n in multis:
        parts = [BOUNCE] * (n // BOUNCE) + ([n % BOUNCE] if n % BOUNCE else []) if psram_source else [n]
        for p in parts:
            t += MULTI_OVERHEAD_MS + p * BUS_MS_PER_SECTOR if p > 1 else single_ms + BUS_MS_PER_SECTOR
    t += singles * (single_ms + BUS_MS_PER_SECTOR)
    return t


def chunks_of(total, size):
    out = []
    while total > 0:
        out.append(min(size, total))
        total -= size
    return out


def end_to_end(total, chunk, card_total_ms, window, link_mbps, rtt_ms):
    """按应用的写卡单位 chunk 循环。网络速率 R = min(链路, 窗口/RTT)；写卡 T_w 期间 lwIP 最多先收
    min(窗口, R×T_w)，写完后剩余部分按 R 到达。返回 KB/s。
    Cycle per application write unit. Network rate R = min(link, window/RTT); during the card write T_w lwIP
    pre-receives at most min(window, R*T_w); the rest then arrives at R. Returns KB/s."""
    link = link_mbps * 1e6 / 8 / 1e3          # 字节/毫秒 / bytes per ms
    net_rate = min(link, window / rtt_ms)
    t_w = card_total_ms * chunk / total
    prefetched = min(window, net_rate * t_w, chunk)
    cycle = t_w + (chunk - prefetched) / net_rate
    return chunk / cycle * 1000 / 1024


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mb", type=int, default=20)
    a = ap.parse_args()
    total = a.mb * 1024 * 1024
    print(f"file {a.mb} MB, cluster {CLUSTER * SECTOR // 1024} KB, SD 1-bit 40 MHz model")
    cases = [
        ("旧 old: fwrite 每段 1436 B / per 1436 B segment", 1436, True, 5760, "AP"),
        ("旧 old: fwrite 每段 5760 B（窗口满）/ window-sized reads", 5760, True, 5760, "AP"),
        ("新 new: 攒满 64 KB 对齐写 / batched 64 KB aligned", 65536, True, 32768, "AP"),
    ]
    for name, chunk, psram, window, _ in cases:
        s, m = fatfs_writes(chunks_of(total, chunk))
        print(f"\n{name}\n  single-block writes={s}  multi-block writes={len(m)}")
        for card, single in (("一般卡 typical card (single-block 0.9 ms)", SINGLE_OVERHEAD_MS),
                             ("慢卡 slow card (single-block 2.5 ms)", 2.5)):
            ms = card_ms(s, m, psram, single)
            print(f"  {card}: card time={ms / 1000:.1f} s, card-only={total / ms * 1000 / 1024:.0f} KB/s")
            for label, mbps, rtt in (("PS none, 20 Mbit/s, RTT 4 ms", 20, 4.0),
                                     ("PS MIN_MODEM, RTT ~100 ms (DTIM)", 20, 100.0)):
                print(f"    {label}: ≈ {end_to_end(total, chunk, ms, window, mbps, rtt):.0f} KB/s")

if __name__ == "__main__":
    main()
