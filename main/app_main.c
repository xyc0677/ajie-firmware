/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 只做开机装配：拉起板级硬件、读设置、定 VCOM、放开机图、开字体；
 * 未标定则先拦住进设定页。然后把控制权交给 app_loop。
 *
 * Boot wiring only: board init, settings, VCOM, splash, fonts. If VCOM
 * is unset, the factory page blocks first. Then control goes to app_loop.
 *
 * AJie：开机图换成方块风格的开机画面（标题、随机诗文、方格进度），进度跟着真实的开机步骤走。
 * AJie: the splash is the Blocks boot screen (title, random poem, cell progress); progress follows real boot steps.
 */

#include <stdint.h>

#include "ajie_assets.h"
#include "ajie_common.h"
#include "ajie_heapdiag.h"
#include "ajie_assets_rescue.h"
#include "ajie_prefs.h"
#include "ajie_reliability.h"
#include "ajie_update.h"
#include "ajie_stats.h"
#include "ajie_weather.h"
#include "ajie_countdown.h"
#include "ajie_reader_extras.h"
#include "ajie_i18n.h"
#include "ajie_splash.h"
#include "ajie_time.h"
#include "app_loop.h"
#include "app_registry.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "epd_highlevel.h"
#include "epdiy.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "pmu_selftest.h"
#include "read_pico_board.h"
#include "read_pico_init.h"
#include "read_pico_pmu.h"
#include "settings.h"
#include "sleep.h"
#include "ttf_font.h"
#include "ui_kit.h"
#include "vcom_setup.h"

static const char* TAG = "ajie";

extern const uint8_t lock_4bpp_bin_start[] asm("_binary_lock_4bpp_bin_start");
extern const uint8_t lock_4bpp_bin_end[] asm("_binary_lock_4bpp_bin_end");

// 已标定则开机读一次喂给 epdiy。未标定先用板级默认出开机图，随后拦住进标定页。
// Load VCOM once when set. Otherwise keep the board default for the splash,
// then gate into the setup page.
static bool resolve_vcom_at_boot(void) {
    int mv = 0;
    for (int i = 0; i < 3; i++) {
        if (read_pico_pmu_vcom_get(&mv) == ESP_OK) {
            epd_set_vcom((uint16_t)mv);
            ESP_LOGI(TAG, "panel VCOM loaded from PMU");
            return true;
        }
    }
    ESP_LOGW(TAG, "panel VCOM unset, keeping board default until setup");
    return false;
}

// AJie：扩展 NVS 分区 nvs_ext 先只初始化，暂不迁移数据。页满或版本不对时只擦 nvs_ext，从不碰主 NVS；
// 旧分区表（0.7.x 网页 OTA 升上来）没有这一项，记一行日志就算了。
// AJie: the extra NVS partition nvs_ext is only initialized for now; no data is migrated. On "no free pages" or a
// new version only nvs_ext is erased, never the main NVS; an old table (web OTA from 0.7.x) lacks it, so just log.
static void init_nvs_ext(void) {
    esp_err_t err = nvs_flash_init_partition("nvs_ext");
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "nvs_ext: %s, erasing nvs_ext only", esp_err_to_name(err));
        err = nvs_flash_erase_partition("nvs_ext");
        if (err == ESP_OK) err = nvs_flash_init_partition("nvs_ext");
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "nvs_ext unavailable: %s", esp_err_to_name(err));
}

// 开机图和锁屏图是预先转好的 4bpp 全屏位图，尺寸对不上说明资源和面板不匹配。
// Splash and lock images are pre-baked 4bpp full-frames. A size mismatch
// means the assets do not match the panel.
static bool images_match_panel(void) {
    size_t lock_size = (size_t)(lock_4bpp_bin_end - lock_4bpp_bin_start);
    size_t expected = (size_t)epd_width() * epd_height() / 2;
    if (lock_size == expected) return true;
    ESP_LOGE(
        TAG, "Image size mismatch: lock %u expected %u",
        (unsigned)lock_size, (unsigned)expected
    );
    return false;
}

void app_main(void) {
    // 记下上次重启原因，方便区分崩溃和正常开机。/ Log the reset reason to tell crashes from normal boots.
    ESP_LOGI(TAG, "reset reason %d (1=上电 3=软件 4=崩溃 5/6/7=看门狗 8=深睡)", (int)esp_reset_reason());
    read_pico_handle_t hw;
    if (read_pico_init(&hw) != ESP_OK) return;
    app_settings_init();
    init_nvs_ext();
    // AJie 可靠性：重启原因、连续崩溃计数与安全模式、OTA 待确认、coredump（要在字体初始化之前，安全模式用内置字体）。
    // AJie reliability: reset reason, crash counter and safe mode, OTA pending, coredump (before fonts: safe mode
    // uses the built-in font).
    ajie_rel_boot();
    ajie_heapdiag_start();  // 开机 30 s / 150 s / 300 s 各打一行内存与栈余量 / one memory + stack line at 30 s, 150 s and 300 s
    ajie_update_init();
    ajie_prefs_init();
    ajie_i18n_init();  // 界面语言与大小 / UI language and size
    aj_rx_register_forget_hook();  // 删书时顺手清逐书排版与阅读计划 / clear per-book typesetting and reading plan on delete
    display_set_deghost(ajie_prefs_deghost());
    display_set_invert(ajie_prefs_night());  // 夜间模式开机即生效 / night mode applies from boot
    const bool vcom_ok = resolve_vcom_at_boot();
    pmu_selftest_bind(hw.sensor);
    app_sleep_bind(hw.touch, hw.sensor);
    const bool st_resume = pmu_selftest_boot_resume();

    if (!images_match_panel()) return;

    EpdiyHighlevelState hl = hw.hl;
    uint8_t* framebuffer = hw.framebuffer;

    epd_poweron();
    read_pico_i2c_census_take();
    // 不再先 epd_clear（3 轮黑白闪，约 1.3 s）：下面的开机画面走 GC16-from-white，其 15→x 表头 18 相压黑，不管屏上原来是什么，
    // 每个像素都会先被推到黑再到目标，所以开机只剩这一次清洁的整屏刷新。
    // No epd_clear first (3 black/white cycles, ~1.3 s): the splash below is a GC16 from white, whose 15->x rows start with 18 dark
    // phases, so whatever the panel held every pixel is driven to black and then to its target; boot shows a single clean refresh.
    epd_hl_set_all_white(&hl);

    // AJie：内置字体在 assets 分区；缺失或损坏时进英文+拼音提示页（不返回），用户在传书网页补传 assets.bin。
    // AJie: the built-in font lives in the assets partition; when it is missing or broken show the English + pinyin
    // prompt page (never returns) so the user can upload assets.bin from the transfer page.
    if (ajie_assets_init() != AJIE_ASSETS_OK) ajie_assets_rescue_run(&hl, framebuffer);

    ttf_font_init();
    ajie_splash_draw(framebuffer, 2);
    update_display_from_white(&hl);

    if (!hw.touch_ready) {
        ESP_LOGE(TAG, "No touch controller, UI cannot run");
        return;
    }

    if (hw.pmu_ready && !vcom_ok) {
        vcom_setup_run(&hl, framebuffer, hw.touch);
        ajie_splash_draw(framebuffer, 4);
        update_display_full(&hl);
    }
    // 开机画面的最后一格进度不再单独推屏（0.23 s）：首页马上接着刷。/ The last splash progress cell is no longer pushed on its own (0.23 s): the home page follows at once.

    // 开机画面推出去之后再初始化统计、天气、倒数日（它们读卡/NVS，不影响开机画面，放前面只会让画面晚出来）。
    // Init stats, weather and countdowns after the splash is on the panel (they read the card/NVS and the splash does not need them).
    ajie_stats_init();
    ajie_weather_init();
    ajie_countdown_init();
    ajie_time_start();

    app_loop_run(&(app_loop_config_t){
        .hl = &hl,
        .fb = framebuffer,
        .acc = hw.sensor,
        .tp = hw.touch,
        .sensor_ready = hw.sensor_ready,
        // 自检跑到一半断电的话，重新上电直接回自检页接着跑。
        // Resume the self-test page if a power-cut interrupted it.
        // AJie 安全模式：开机先进安全模式页（不自动打开上次的书）。/ AJie safe mode: boot into the safe-mode page
        // (no automatic book).
        .first_app = st_resume ? app_selftest_page() : ajie_rel_safe_mode() ? &app_ajie_safe : ajie_onboard_needed() ? &app_ajie_onboard : app_home_page(),
    });
}
