/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 相册：浏览 TF 卡 screensaver 和 pictures 文件夹里的 JPG / PNG，全屏铺满。
 * 左右滑或 KEY1 / KEY3 换图，点一下显示 / 隐藏信息条，信息条里可返回。
 *
 * AJie album: browse JPG / PNG in the TF screensaver and pictures folders, full screen.
 * Swipe or KEY1 / KEY3 to change, tap to toggle the info bar, which also has a back button.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_common.h"
#include "ajie_ui.h"
#include "display.h"
#include "app.h"
#include "book_image.h"
#include "esp_heap_caps.h"
#include "read_pico_sd.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

extern const app_desc_t app_ajie_frame;

#define MAX_IMAGES 200
#define NAME_MAX_LEN 120

static char (*s_names)[NAME_MAX_LEN + 140];  // 目录最长 130 + "/" + 文件名最长 120 / folder up to 130 + "/" + name up to 120
static int s_count, s_index;
static uint8_t* s_px;
static uint16_t s_w, s_h;
static bool s_overlay = true;
static bool s_failed;

static bool is_image(const char* n) {
    const char* e = strrchr(n, '.');
    return e && (!strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".png"));
}

static void scan_dir(const char* dir) {
    DIR* d = opendir(dir);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) && s_count < MAX_IMAGES) {
        if (e->d_name[0] == '.' || !is_image(e->d_name) || strlen(e->d_name) > NAME_MAX_LEN) continue;
        snprintf(s_names[s_count++], NAME_MAX_LEN + 140, "%.130s/%.*s", dir, NAME_MAX_LEN, e->d_name);
    }
    closedir(d);
}

static void load(void) {
    free(s_px);
    s_px = NULL;
    s_failed = false;
    if (s_index < 0 || s_index >= s_count) return;
    struct stat st;
    const char* path = s_names[s_index];
    if (stat(path, &st) != 0 || st.st_size <= 0 || st.st_size > 2 * 1024 * 1024) { s_failed = true; return; }
    uint8_t* data = heap_caps_malloc((size_t)st.st_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    FILE* f = data ? fopen(path, "rb") : NULL;
    bool ok = f && fread(data, (size_t)st.st_size, 1, f) == 1;
    if (f) fclose(f);
    if (ok) ok = book_image_decode(data, (size_t)st.st_size, 648u * 1000u, &s_px, &s_w, &s_h) && s_px;
    free(data);
    s_failed = !ok;
}

// 居中裁剪铺满全屏（逐行放大）。/ Center-crop to fill the screen, upscaling row by row.
static void blit_fill(uint8_t* fb) {
    static uint8_t row[AJ_W];
    display_note_image_page(1000);
    int sw = s_w, sh = s_h, cx = 0, cy = 0, cw = sw, ch = sh;
    if ((int64_t)sw * AJ_H > (int64_t)sh * AJ_W) { cw = (int)((int64_t)sh * AJ_W / AJ_H); cx = (sw - cw) / 2; }
    else { ch = (int)((int64_t)sw * AJ_H / AJ_W); cy = (sh - ch) / 2; }
    for (int y = 0; y < AJ_H; y++) {
        int sy = cy + (int)((int64_t)y * ch / AJ_H);
        for (int x = 0; x < AJ_W; x++) row[x] = s_px[sy * sw + cx + (int)((int64_t)x * cw / AJ_W)];
        aj_blit_gray(fb, 0, y, AJ_W, 1, row, AJ_W);
    }
}

static void album_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    if (s_count == 0) {
        aj_status_bar(fb, true);
        aj_header(fb, "相册", true, NULL);
        const int cy = AJ_H / 2 - 120;
        aj_icon(fb, (AJ_W - 64) / 2, cy, AJ_ICON_SCREENSAVER, 64, AJ_INK, AJ_WHITE);
        aj_text_center_t(fb, AJ_W / 2, cy + 96, AJ_PX_H2, "还没有图片", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, cy + 156, AJ_PX_SMALL, "在传书网页「屏保」里上传", false, AJ_T_SUB, 15);
        return;
    }
    if (s_px) blit_fill(fb);
    else aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 20, AJ_PX_BODY, s_failed ? "这张图片打不开" : "", false, AJ_T_SUB, 15);
    if (!s_overlay) return;
    EpdRect bar = { AJ_MARGIN, AJ_H - 150, AJ_W - 2 * AJ_MARGIN, 110 };
    aj_card(fb, bar);
    aj_icon(fb, bar.x + 24, bar.y + 30, AJ_ICON_BACK, 40, AJ_INK, AJ_WHITE);
    const char* name = strrchr(s_names[s_index], '/');
    name = name ? name + 1 : s_names[s_index];
    char pos[24];
    snprintf(pos, sizeof(pos), "%d / %d", s_index + 1, s_count);
    aj_text_fit_t(fb, bar.x + 90, bar.y + 34, bar.width - 400, AJ_PX_SMALL, name, false, AJ_T_INK, 15);
    // 相框入口（轮播、定时换图）。/ Photo-frame entry (slideshow, timed switching).
    aj_button(fb, (EpdRect){ bar.x + bar.width - 290, bar.y + 22, 120, 64 }, "相框", false);
    aj_text_right_t(fb, bar.x + bar.width - 34, bar.y + 34, AJ_PX_SMALL, pos, true, AJ_T_INK, 15);
}

static void album_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_names) s_names = heap_caps_malloc(sizeof(*s_names) * MAX_IMAGES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_count = 0;
    s_overlay = true;
    read_pico_sd_info_t info = {0};
    if (s_names && read_pico_sd_get_info(&info) == ESP_OK && info.mounted) {
        scan_dir("/sdcard/screensaver");
        scan_dir("/sdcard/pictures");
    }
    if (s_index >= s_count) s_index = 0;
    load();
}

static void album_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    free(s_px);
    s_px = NULL;
}

static app_redraw_t step(int d) {
    if (s_count < 2) return APP_REDRAW_NONE;
    s_index = (s_index + d + s_count) % s_count;
    load();
    return APP_REDRAW_FULL;
}

static app_redraw_t album_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_L) return step(1);
    if (ev->type == UI_GESTURE_SWIPE_R) return step(-1);
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (s_count == 0) {
        if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    if (s_overlay && ev->y0 > AJ_H - 150 && ev->x0 < AJ_MARGIN + 120) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (s_overlay && ev->y0 > AJ_H - 150 && ev->x0 >= AJ_W - AJ_MARGIN - 290 && ev->x0 < AJ_W - AJ_MARGIN - 170) {
        ctx->request_app = &app_ajie_frame;
        return APP_REDRAW_NONE;
    }
    s_overlay = !s_overlay;
    return APP_REDRAW_PAGE;
}

static app_redraw_t album_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    if (key == UI_KEY_1) return step(-1);
    if (key == UI_KEY_3) return step(1);
    return APP_REDRAW_NONE;  // 中键交给全局（回首页）/ The middle key goes to the global handler (home)
}
AJ_NAV_POWER(album, album_gesture, s_count >= 2)

const app_desc_t app_ajie_album = {
    .title = "相册 Album",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .nav_keys = true,
    .wants_power_clicks = album_pwant,
    .on_power_click = album_pclick,
    .on_enter = album_enter,
    .on_exit = album_exit,
    .render = album_render,
    .on_gesture = album_gesture,
    .on_key = album_key,
};
