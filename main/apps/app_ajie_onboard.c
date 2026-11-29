/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 新手引导：5 步全屏引导（按键 → 传书 → 时区与屏保 → 刷新方式 → 完成），每步一个主按钮“下一步”，可跳过。
 * 首次开机（NVS 里没有引导标记，且没有任何旧设置）会自动进入；老用户的设备已有设置，视为已引导。
 * 设置 → 系统 → 新手引导可以重看。文字全部是中文源串，经 aj_tr 在英文下换成英文。
 *
 * AJie first-run guide: five full-screen steps (keys, adding books, time zone and screensaver, refresh modes, done), a
 * primary "Next" button on each, skippable. It opens on the first boot (no marker in NVS and no old settings at all);
 * a device that already holds settings counts as guided. Settings → System → Guide shows it again. All text is Chinese
 * source strings that aj_tr turns into English.
 *
 * 冻结：render 只画图并记命中区。/ Frozen: render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_prefs.h"
#include "ajie_common.h"
#include "ajie_i18n.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_registry.h"
#include "nvs.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define STEPS 5
#define NS "ajie_ob"

static int s_step;
static bool s_first;  // 本次是首次开机自动进入 / opened automatically on the first boot
static EpdRect s_next, s_skip;

static bool marker_set(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return false;
    uint8_t v = 0;
    const bool ok = nvs_get_u8(h, "done", &v) == ESP_OK && v;
    nvs_close(h);
    return ok;
}

static void mark_done(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "done", 1);
    nvs_commit(h);
    nvs_close(h);
}

// 命名空间里有“schema”以外的任何一项就算有旧设置（schema 是开机迁移框架自己写的版本号，新机上也有）。
// Any entry other than "schema" in the namespace means old settings exist (schema is the version marker the boot
// migration framework writes itself, even on a new device).
static bool ns_has_entries(const char* ns) {
    nvs_iterator_t it = NULL;
    esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, ns, NVS_TYPE_ANY, &it);
    bool found = false;
    while (err == ESP_OK && it) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        if (strcmp(info.key, "schema") != 0) { found = true; break; }
        err = nvs_entry_next(&it);
    }
    if (it) nvs_release_iterator(it);
    return found;
}

bool ajie_onboard_needed(void) {
    if (marker_set()) return false;
    // 老设备：已经有设置，直接记为已引导。/ An old device with settings: mark it as guided.
    if (ns_has_entries("ajie") || ns_has_entries("read_pico")) {
        mark_done();
        return false;
    }
    return true;
}

// 每步的正文行（中文源串）。/ Body lines per step (Chinese source strings).
static const char* const k_title[STEPS] = { "欢迎使用 AJie", "怎么传书", "时区与屏保", "刷新方式怎么选", "都准备好了" };
static const char* const k_body[STEPS][4] = {
    { "阅读时：单击下一页，双击上一页", "长按：电源菜单", NULL, NULL },
    { "1. 打开「传书」，设备会连上 Wi-Fi 并显示一个网址。", "2. 手机或电脑浏览器打开这个网址，把书拖进去。",
      "3. 也可以用数据线，把 TF 卡当 U 盘直接拷贝。", "支持 EPUB、MOBI、TXT、FB2、CBZ 等格式。" },
    { "到「设置」里选时区，首页的日期和时间才准。", "在「设置 → 屏保」里选休眠时显示的画面。",
      "休眠方式默认是深睡：省电，短按电源键唤醒。", NULL },
    { "清晰：纯黑白，翻页最快，字边稍硬。", "柔和：灰阶字边更顺，翻页稍慢。", "可以随时在「设置」里切换。", NULL },
    { "点「开始使用」进入首页。", "想再看一遍：设置 → 系统 → 新手引导。", NULL, NULL },
};

#define ILLU_Y (AJ_STATUS_H + 190)
#define ILLU_H 300

static void draw_illustration(uint8_t* fb, int step) {
    const int w = AJ_W - 2 * AJ_MARGIN;
    switch (step) {
        case 0: {  // 三个键 / three keys
            static const char* const key[3] = { "左键", "中键", "右键" };
            static const char* const act[3] = { "下拉面板", "回首页", "返回上一页" };
            const int bw = (w - 2 * 20) / 3;
            for (int i = 0; i < 3; i++) {
                const EpdRect r = { AJ_MARGIN + i * (bw + 20), ILLU_Y, bw, ILLU_H };
                aj_card(fb, r);
                aj_text_center_t(fb, r.x + r.width / 2 - 3, r.y + 64, AJ_PX_BODY, key[i], true, AJ_T_INK, 15);
                aj_hline(fb, r.x + 24, r.y + 140, r.width - 54, AJ_INK);
                aj_text_center_t(fb, r.x + r.width / 2 - 3, r.y + 170, AJ_PX_SMALL, act[i], false, AJ_T_INK, 15);
            }
            break;
        }
        case 1: {  // 传书 / transfer
            const EpdRect r = { AJ_MARGIN, ILLU_Y, w, ILLU_H };
            aj_card(fb, r);
            aj_icon(fb, r.x + r.width / 2 - 90, r.y + 60, AJ_ICON_TRANSFER, 180, AJ_INK, AJ_WHITE);
            break;
        }
        case 2: {  // 时区与屏保 / time zone and screensaver
            const int bw = (w - 20) / 2;
            const EpdRect a = { AJ_MARGIN, ILLU_Y, bw, ILLU_H }, b = { AJ_MARGIN + bw + 20, ILLU_Y, bw, ILLU_H };
            aj_card(fb, a);
            aj_card(fb, b);
            aj_icon(fb, a.x + a.width / 2 - 70, a.y + 80, AJ_ICON_CLOCK, 140, AJ_INK, AJ_WHITE);
            aj_icon(fb, b.x + b.width / 2 - 70, b.y + 80, AJ_ICON_SCREENSAVER, 140, AJ_INK, AJ_WHITE);
            break;
        }
        case 3: {  // 清晰 / 柔和 / Crisp and Soft
            const int bw = (w - 20) / 2;
            static const char* const name[2] = { "清晰", "柔和" };
            for (int i = 0; i < 2; i++) {
                const EpdRect r = { AJ_MARGIN + i * (bw + 20), ILLU_Y, bw, ILLU_H };
                aj_card(fb, r);
                aj_text_center_t(fb, r.x + r.width / 2 - 3, r.y + 40, AJ_PX_H2, name[i], true, AJ_T_INK, 15);
                aj_hline(fb, r.x + 24, r.y + 120, r.width - 54, AJ_INK);
                aj_text_center_t(fb, r.x + r.width / 2 - 3, r.y + 150, 72, "Aa 字", i == 0, AJ_T_INK, 15);
            }
            break;
        }
        default: {  // 完成 / done
            const EpdRect r = { AJ_MARGIN, ILLU_Y, w, ILLU_H };
            aj_card(fb, r);
            aj_icon(fb, r.x + r.width / 2 - 90, r.y + 60, AJ_ICON_CHECK, 180, AJ_INK, AJ_WHITE);
            break;
        }
    }
}

static void ob_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char t[40];
    snprintf(t, sizeof(t), aj_tr("第 %d / %d 步"), s_step + 1, STEPS);
    aj_text_t(fb, AJ_MARGIN, AJ_STATUS_H + 40, AJ_PX_SMALL, t, true, AJ_T_INK, 15);
    s_skip = (EpdRect){ 0, 0, 0, 0 };
    if (s_step < STEPS - 1) {
        const int sw = aj_text_w(AJ_PX_SMALL, "跳过", true);
        aj_text_right_t(fb, AJ_W - AJ_MARGIN, AJ_STATUS_H + 40, AJ_PX_SMALL, "跳过", true, AJ_T_INK, 15);
        s_skip = (EpdRect){ AJ_W - AJ_MARGIN - sw - 40, AJ_STATUS_H + 10, sw + 80, 90 };
    }
    char tt[96];
    ajie_prefs_brand(tt, sizeof(tt), aj_tr(k_title[s_step]));  // “欢迎使用 AJie”里的名字换成设备名称 / the name in "Welcome to AJie" becomes the device name
    const int tpx = aj_fit_px(tt, AJ_PX_H1, 30, AJ_W - 2 * AJ_MARGIN, true);
    aj_text_t(fb, AJ_MARGIN, AJ_STATUS_H + 100 + (AJ_PX_H1 - tpx) / 2, tpx, tt, true, AJ_T_INK, 15);
    draw_illustration(fb, s_step);
    int y = ILLU_Y + ILLU_H + 40;
    for (int i = 0; i < 4 && k_body[s_step][i]; i++)
        y = aj_text_wrap_t(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, AJ_PX_BODY, AJ_PX_BODY + 10, k_body[s_step][i], 2, false,
                           AJ_T_INK, 15) + 12;
    s_next = (EpdRect){ AJ_MARGIN, AJ_H - 70 - 100, AJ_W - 2 * AJ_MARGIN, 100 };
    aj_button(fb, s_next, s_step == STEPS - 1 ? "开始使用" : "下一步", true);
}

static void ob_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_step = 0;
    s_first = !marker_set();
}

static void ob_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t finish(app_ctx_t* ctx) {
    mark_done();
    if (s_first) ctx->request_app = app_home_page();
    else ctx->request_return = true;
    return APP_REDRAW_NONE;
}

static app_redraw_t ob_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (s_skip.width && ui_rect_hit(s_skip, ev->x0, ev->y0)) return finish(ctx);
    if (ui_rect_hit(s_next, ev->x0, ev->y0)) {
        if (s_step >= STEPS - 1) return finish(ctx);
        s_step++;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_onboard = {
    .title = "新手引导 Guide",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = ob_enter,
    .on_exit = ob_exit,
    .render = ob_render,
    .on_gesture = ob_gesture,
};
