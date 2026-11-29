/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie USB 传书（TinyUSB MSC）。说明见 ajie_usbmsc.h。
 * AJie USB transfer (TinyUSB MSC). See ajie_usbmsc.h.
 */
#include "ajie_usbmsc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"

#if CONFIG_TINYUSB_MSC_ENABLED

#include "ajie_library.h"
#include "ajie_session.h"
#include "ajie_subs.h"
#include "book_store.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/usb_serial_jtag_ll.h"
#include "soc/rtc_cntl_struct.h"
#include "read_pico_sd.h"
#include "sdmmc_cmd.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"
#include "ttf_font.h"

static const char* TAG = "ajie_usbmsc";

// 与 components/read_pico/read_pico_sd.c 相同的 1 线 SDMMC 引脚。/ Same 1-bit SDMMC pins as read_pico_sd.c.
#define SD_PIN_CLK GPIO_NUM_38
#define SD_PIN_CMD GPIO_NUM_42
#define SD_PIN_D0 GPIO_NUM_44

static aj_msc_status_t s_st;
static sdmmc_card_t* s_card;
static sdmmc_host_t s_host;
static tinyusb_msc_storage_handle_t s_storage;
static bool s_msc_driver, s_usb_driver, s_host_up;
static bool s_phy_taken;  ///< 试过装 TinyUSB（PHY 可能已切到 OTG）/ TinyUSB install attempted (PHY may be on OTG)
static volatile bool s_attached;

bool ajie_usbmsc_supported(void) { return true; }
bool ajie_usbmsc_active(void) { return s_usb_driver; }

static void usb_event(tinyusb_event_t* ev, void* arg) {
    (void)arg;
    if (ev->id == TINYUSB_EVENT_ATTACHED || ev->id == TINYUSB_EVENT_RESUMED) s_attached = true;
    else if (ev->id == TINYUSB_EVENT_DETACHED) s_attached = false;
}

void ajie_usbmsc_status(aj_msc_status_t* out) {
    if (s_usb_driver) s_st.state = s_attached && tud_mounted() ? AJ_MSC_CONNECTED : AJ_MSC_WAITING;
    *out = s_st;
}

// 内部 PHY 交回 USB-Serial-JTAG，并把 D+ 上拉断开一下让电脑重新枚举调试串口。
// Hand the internal PHY back to USB-Serial-JTAG and drop the D+ pull-up briefly so the host re-enumerates it.
static void restore_jtag_phy(void) {
    usb_serial_jtag_ll_phy_enable_external(false);
    usb_serial_jtag_ll_phy_enable_pad(true);
    const usb_serial_jtag_pull_override_vals_t off = { .dp_pu = false, .dm_pu = false, .dp_pd = false, .dm_pd = false };
    usb_serial_jtag_ll_phy_enable_pull_override(&off);
    vTaskDelay(pdMS_TO_TICKS(100));
    usb_serial_jtag_ll_phy_disable_pull_override();
}

void ajie_usbmsc_boot_check(void) {
    // RTC 寄存器在软件复位（含崩溃重启）后保留：上次停在 OTG 就切回 USB-Serial-JTAG。
    // RTC registers survive software resets (crash reboots too): if the PHY was left on OTG, route it back.
    if (s_usb_driver || s_phy_taken) return;
    if (RTCCNTL.usb_conf.sw_hw_usb_phy_sel && RTCCNTL.usb_conf.sw_usb_phy_sel) {
        ESP_LOGW(TAG, "USB PHY left on OTG; restoring USB-Serial-JTAG");
        restore_jtag_phy();
    }
}

static void card_release(void) {
    if (s_host_up) {
        sdmmc_host_deinit_slot(s_host.slot);
        sdmmc_host_deinit();
        s_host_up = false;
    }
    free(s_card);
    s_card = NULL;
}

static esp_err_t card_open(void) {
    s_host = (sdmmc_host_t)SDMMC_HOST_DEFAULT();
    s_host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = SD_PIN_CLK;
    slot.cmd = SD_PIN_CMD;
    slot.d0 = SD_PIN_D0;
    slot.d1 = slot.d2 = slot.d3 = slot.cd = slot.wp = GPIO_NUM_NC;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    s_card = calloc(1, sizeof(sdmmc_card_t));
    if (!s_card) return ESP_ERR_NO_MEM;
    esp_err_t err = sdmmc_host_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    s_host_up = true;
    err = sdmmc_host_init_slot(s_host.slot, &slot);
    if (err != ESP_OK) return err;
    err = sdmmc_card_init(&s_host, s_card);
    if (err == ESP_ERR_TIMEOUT) {
        // 和挂载时一样：首次协商偶尔超时，等一下再来。/ As when mounting: the first negotiation sometimes times out.
        vTaskDelay(pdMS_TO_TICKS(200));
        err = sdmmc_card_init(&s_host, s_card);
    }
    return err;
}

static void teardown(void) {
    if (s_usb_driver) {
        if (tinyusb_driver_uninstall() != ESP_OK) ESP_LOGW(TAG, "tinyusb uninstall failed");
        s_usb_driver = false;
    }
    if (s_storage) {
        if (tinyusb_msc_delete_storage(s_storage) != ESP_OK) ESP_LOGW(TAG, "delete storage failed");
        s_storage = NULL;
    }
    if (s_msc_driver) {
        tinyusb_msc_uninstall_driver();
        s_msc_driver = false;
    }
    // 只有 PHY 真被拿走过才切回，免得调试串口无故掉线。/ Switch back only if the PHY was taken, so the console does not drop needlessly.
    if (s_phy_taken) restore_jtag_phy();
    s_phy_taken = false;
    card_release();
    s_attached = false;
}

esp_err_t ajie_usbmsc_start(void) {
    if (s_usb_driver) return ESP_OK;
    memset(&s_st, 0, sizeof(s_st));
    read_pico_sd_info_t info = {0};
    read_pico_sd_get_info(&info);
    if (!info.present) {
        s_st.state = AJ_MSC_FAILED;
        snprintf(s_st.msg, sizeof(s_st.msg), "没有插 TF 卡");
        return ESP_ERR_NOT_FOUND;
    }
    // 先让所有用卡的人停手：联网会话（网页传书会写卡）、订阅后台、卡上字体。
    // Stop every card user first: the network session (web upload writes), the feed worker, card fonts.
    ajie_session_end();
    ajie_subs_cancel_wait(4000);
    if (ttf_font_any_sd()) ttf_font_unload();
    esp_err_t err = ESP_ERR_NOT_FINISHED;
    for (int i = 0; i < 30 && err == ESP_ERR_NOT_FINISHED; i++) {
        err = read_pico_sd_sync();  // 卸载设备侧 FAT / Unmount the device-side FAT
        if (err == ESP_ERR_NOT_FINISHED) vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (err == ESP_OK) err = card_open();
    if (err == ESP_OK) {
        const tinyusb_msc_driver_config_t dcfg = { .user_flags.auto_mount_off = 1 };
        err = tinyusb_msc_install_driver(&dcfg);
        s_msc_driver = err == ESP_OK;
    }
    if (err == ESP_OK) {
        const tinyusb_msc_storage_config_t scfg = {
            .medium.card = s_card,
            .fat_fs = { .do_not_format = true },
            .mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB,
        };
        err = tinyusb_msc_new_storage_sdmmc(&scfg, &s_storage);
    }
    if (err == ESP_OK) {
        const tinyusb_config_t tcfg = TINYUSB_DEFAULT_CONFIG(usb_event, NULL);
        s_phy_taken = true;
        err = tinyusb_driver_install(&tcfg);
        s_usb_driver = err == ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "start failed: %s", esp_err_to_name(err));
        teardown();
        read_pico_sd_remount();
        s_st.state = AJ_MSC_FAILED;
        snprintf(s_st.msg, sizeof(s_st.msg), "启动失败（%s）", esp_err_to_name(err));
        return err;
    }
    s_st.capacity = (uint64_t)s_card->csd.capacity * s_card->csd.sector_size;
    s_st.state = AJ_MSC_WAITING;
    return ESP_OK;
}

void ajie_usbmsc_stop(void) {
    if (!s_usb_driver && !s_storage && !s_card && !s_phy_taken) return;
    teardown();
    // 重新挂载并让书库、上传根重扫。/ Remount and let the library and upload root rescan.
    read_pico_sd_remount();
    ajie_library_invalidate();
    book_store_notify_changed();
    memset(&s_st, 0, sizeof(s_st));
    ESP_LOGI(TAG, "USB transfer ended; console restored");
}

#else  // !CONFIG_TINYUSB_MSC_ENABLED

bool ajie_usbmsc_supported(void) { return false; }
bool ajie_usbmsc_active(void) { return false; }
void ajie_usbmsc_boot_check(void) {}
esp_err_t ajie_usbmsc_start(void) { return ESP_ERR_NOT_SUPPORTED; }
void ajie_usbmsc_stop(void) {}
void ajie_usbmsc_status(aj_msc_status_t* out) {
    memset(out, 0, sizeof(*out));
    out->state = AJ_MSC_FAILED;
    snprintf(out->msg, sizeof(out->msg), "此固件未启用 USB 传书");
}

#endif
