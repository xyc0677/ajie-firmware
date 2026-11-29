// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
// 用系统 ICU 农历导出 1900-01-31..2100-12-31 逐日对照表，供 ajie_lunar_host_test 比对（只在 macOS 上用）。
// Dump a day-by-day table from the system ICU Chinese calendar for ajie_lunar_host_test (macOS only).
// 用法 / Usage: swift tools/ajie_lunar_oracle.swift out.txt
import Foundation
var g = Calendar(identifier: .gregorian); g.timeZone = TimeZone(identifier: "Asia/Shanghai")!
var c = Calendar(identifier: .chinese); c.timeZone = TimeZone(identifier: "Asia/Shanghai")!
var d = g.date(from: DateComponents(year: 1900, month: 1, day: 31, hour: 12))!
let end = g.date(from: DateComponents(year: 2101, month: 1, day: 1, hour: 12))!
var out = ""
while d < end {
    let gc = g.dateComponents([.year, .month, .day], from: d)
    let cc = c.dateComponents([.year, .month, .day, .isLeapMonth], from: d)
    out += "\(gc.year!) \(gc.month!) \(gc.day!) \(cc.year!) \(cc.month!) \(cc.day!) \(cc.isLeapMonth! ? 1 : 0)\n"
    d = g.date(byAdding: .day, value: 1, to: d)!
}
try! out.write(toFile: CommandLine.arguments[1], atomically: true, encoding: .utf8)
