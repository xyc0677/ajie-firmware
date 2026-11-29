/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie USB 传书：把 TF 卡当 U 盘交给电脑（ESP32-S3 原生 USB OTG + TinyUSB MSC）。
 *   - 开始：先停掉联网会话和订阅后台、卸下卡上字体，再卸载设备侧 FAT（两边同时写会毁文件系统），
 *     自己初始化 SDMMC，把 USB PHY 从 USB-Serial-JTAG 切到 OTG 并装 TinyUSB。
 *   - 结束：卸 TinyUSB、把内部 PHY 切回 USB-Serial-JTAG（调试串口与 USB 刷机恢复），释放 SDMMC，重新挂载 TF
 *     并让书库重扫。PHY 选择在 RTC 寄存器里、软件复位不清，所以开机后主循环第一轮再检查一次，留在 OTG 就切回；
 *     断电（PMU 关机 / 深睡）则硬件复位回默认的 USB-Serial-JTAG。
 *   - 期间调试串口没有输出，也不能用 USB 刷机（离开本页即恢复）。
 * 只在主循环调用。/ Main loop only.
 *
 * AJie USB transfer: hand the TF card to a computer as a USB drive (ESP32-S3 USB OTG + TinyUSB MSC).
 *   - Start: stop the network session and feed worker, drop card fonts, unmount the device-side FAT (writes from
 *     both sides would corrupt it), init SDMMC ourselves, switch the USB PHY from USB-Serial-JTAG to OTG and
 *     install TinyUSB.
 *   - Stop: uninstall TinyUSB, route the internal PHY back to USB-Serial-JTAG (console and USB flashing come
 *     back), free SDMMC, remount the TF card and let the library rescan. The PHY select lives in RTC registers that
 *     survive software resets, so the first main-loop tick after boot checks again and routes it back if left on
 *     OTG; a power cut (PMU off / deep sleep) resets it to the USB-Serial-JTAG default.
 *   - Meanwhile the console is silent and USB flashing is unavailable (restored on leaving the page).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AJ_MSC_OFF = 0,     ///< 没在用 / Not in use
    AJ_MSC_WAITING,     ///< 已交给 USB，等电脑 / Exposed, waiting for the host
    AJ_MSC_CONNECTED,   ///< 电脑已挂上 / Host mounted
    AJ_MSC_FAILED,      ///< 启动失败，见 msg / Start failed, see msg
} aj_msc_state_t;

typedef struct {
    aj_msc_state_t state;
    uint64_t capacity;  ///< 字节 / Bytes
    char msg[96];
} aj_msc_status_t;

/// 本固件是否带 USB 传书（sdkconfig 里 CONFIG_TINYUSB_MSC_ENABLED）。/ Whether this build has USB transfer.
bool ajie_usbmsc_supported(void);
/// 开始（阻塞约 1 秒）。/ Start (blocks about a second).
esp_err_t ajie_usbmsc_start(void);
/// 结束并恢复调试串口、重新挂载 TF。重复调用无害。/ Stop, restore the console and remount TF. Idempotent.
void ajie_usbmsc_stop(void);
void ajie_usbmsc_status(aj_msc_status_t* out);
bool ajie_usbmsc_active(void);
/// 开机检查：PHY 若停在 OTG（上次传书中崩溃重启），切回 USB-Serial-JTAG。/ Boot check: route a PHY left on OTG back.
void ajie_usbmsc_boot_check(void);

#ifdef __cplusplus
}
#endif
