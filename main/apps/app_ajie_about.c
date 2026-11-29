/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 关于本机：固件与设备信息列表，底部进入设备自检和官方存储卡页。
 * AJie about: firmware and device info, with entries to the device self-test and the official card page.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_i18n.h"
#include "ajie_common.h"
#include "ajie_reliability.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_registry.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "read_pico_board.h"
#include "read_pico_pmu.h"
#include "read_pico_sd.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

static EpdRect s_selftest, s_card, s_diag, s_perf;
// AJie（A14）：性能页。/ AJie (A14): performance page.
extern const app_desc_t app_ajie_perf;

static void about_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "关于本机", true, NULL);

    // 顶部字标卡片。/ Wordmark card on top.
    // 高 176（原 200）给“性能”一行腾位置。/ 176 tall (was 200) to make room for the Performance row.
    EpdRect card = { AJ_MARGIN, AJ_BODY_TOP + 4, AJ_W - 2 * AJ_MARGIN, 176 };
    aj_round_fill(fb, card, AJ_RADIUS, AJ_INK);
    const esp_app_desc_t* d = esp_app_get_description();
    char v[64];
    aj_text_t(fb, card.x + 36, card.y + 24, 80, "AJie", true, 15, 0);
    snprintf(v, sizeof(v), aj_tr("版本 %s  ·  %s"), d->version, d->date);
    aj_text_t(fb, card.x + 40, card.y + 128, AJ_PX_SMALL, v, false, 11, 0);

    int y = card.y + card.height + 16;
    y = aj_section(fb, y, "设备");
    aj_list_row(fb, y, AJ_ICON_INFO, "型号", READ_PICO_DEVICE_NAME, false, false, NULL);
    y += AJ_ROW_H;
    const pmu_snapshot_t* p = read_pico_pmu_ready() ? read_pico_pmu_get() : NULL;
    if (p && p->status_ok) snprintf(v, sizeof(v), "%d%%  ·  %u.%02u V", p->soc_permille / 10, p->battery_mv / 1000, (p->battery_mv % 1000) / 10);
    else snprintf(v, sizeof(v), "—");
    y = aj_list_row(fb, y, AJ_ICON_POWER, "电池", v, false, false, NULL);
    read_pico_sd_info_t sd = {0};
    if (read_pico_sd_get_info(&sd) == ESP_OK && sd.mounted && sd.capacity_bytes) {
        snprintf(v, sizeof(v), aj_tr("剩余 %.1f / %.1f GB"), sd.free_bytes / 1073741824.0, sd.capacity_bytes / 1073741824.0);
    } else snprintf(v, sizeof(v), sd.present ? "未挂载" : "未插卡");
    y = aj_list_row(fb, y, AJ_ICON_STORAGE, "存储卡", v, true, false, &s_card);
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(v, sizeof(v), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    y = aj_list_row(fb, y, AJ_ICON_WIFI, "Wi-Fi 地址", v, false, true, NULL);

    y = aj_section(fb, y, "维护");
    y = aj_list_row(fb, y, AJ_ICON_CHECK, "设备自检", NULL, true, false, &s_selftest);
    y = aj_list_row(fb, y, AJ_ICON_CHART, "性能", "上屏耗时", true, false, &s_perf);
    // AJie：最近一次崩溃时间，点进诊断与恢复页（许可信息挪到页脚）。/ AJie: latest crash time, opening the
    // diagnostics page (license info moved to the footer).
    char crash[40];
    if (ajie_rel_last_crash(crash, sizeof(crash))) snprintf(v, sizeof(v), aj_tr("最近崩溃 %s"), crash);
    else snprintf(v, sizeof(v), "无崩溃记录");
    y = aj_list_row(fb, y, AJ_ICON_INFO, "诊断与恢复", v, true, true, &s_diag);
    aj_text_center_t(fb, AJ_W / 2, AJ_H - 60, AJ_PX_TINY, "基于小纸 Pico 官方固件与 CrossMux · Apache-2.0/MIT/OFL",
                     false, AJ_T_HINT, 15);
    (void)y;
}

static void about_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (read_pico_pmu_ready()) read_pico_pmu_refresh();
}

static void about_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t about_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) ctx->request_return = true;
    else if (ui_rect_hit(s_selftest, ev->x0, ev->y0)) ctx->request_app = app_selftest_page();
    else if (ui_rect_hit(s_card, ev->x0, ev->y0)) ctx->request_app = &app_sd;
    else if (ui_rect_hit(s_perf, ev->x0, ev->y0)) ctx->request_app = &app_ajie_perf;
    else if (ui_rect_hit(s_diag, ev->x0, ev->y0)) ctx->request_app = &app_ajie_safe;
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_about = {
    .title = "关于 About",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = about_enter,
    .on_exit = about_exit,
    .render = about_render,
    .on_gesture = about_gesture,
};
