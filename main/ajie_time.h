/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 对时：开机启动 SNTP；传书页连上 Wi-Fi 后拿到网络时间，主循环再把它写进 PMU 的 RTC
 * （PMU_CMD_TIME_SYNC），RTC 在睡眠中继续走时。官方固件不对时，状态行时间靠这里。
 *
 * AJie time sync: SNTP starts at boot; once Transfer joins Wi-Fi the network time arrives and
 * the main loop writes it into the PMU RTC (PMU_CMD_TIME_SYNC), which keeps running through sleep.
 * The official firmware never sets the clock; the status line relies on this.
 *
 * 冻结：PMU 的 I2C 只在主循环里访问，SNTP 回调只记下时间。
 * Frozen: PMU I2C is only touched from the main loop; the SNTP callback only records the time.
 */
#pragma once

/// 开机调用一次。/ Call once at boot.
void ajie_time_start(void);
/// 主循环每轮调用；有待写入的网络时间就写进 PMU。/ Call every loop tick; writes pending network time to the PMU.
void ajie_time_poll(void);
