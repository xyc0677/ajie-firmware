/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 备份与恢复：把设置、阅读进度、书签书摘、待办便签、订阅、背单词进度等打成一份 JSON，
 * 存到 TF 卡或传到 WebDAV；从 TF 卡或 WebDAV 列出备份（按时间），选一份恢复后自动重启。
 * “包含账号密码”默认关。传书网页「设备」里也能下载和上传备份文件。
 * 网络在工作任务里做，主循环只画图和读状态（结构同同步页）。恢复在主循环里做，做完直接重启。
 *
 * AJie backup and restore: settings, reading progress, bookmarks and notes, todos, subscriptions and
 * vocabulary progress in one JSON file, saved to the TF card or uploaded to WebDAV; list backups from
 * the TF card or WebDAV by time and restore one, then reboot. "Include accounts" is off by default.
 * The transfer page can also download and upload backup files. Networking runs in a worker; the loop
 * paints and reads state (same structure as the sync page). Restore runs in the loop, then reboots.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_backup.h"
#include "ajie_common.h"
#include "ajie_session.h"
#include "ajie_sync_cfg.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define ROW_H 96
#define PER_PAGE 8
#define HIT_MAX 14

typedef enum { V_HOME, V_LIST, V_CONFIRM, V_BUSY, V_RESULT, V_NO_WIFI, V_CONNECT, V_REBOOT } view_t;
typedef enum { CMD_NONE = 0, CMD_DAV_BACKUP, CMD_DAV_LIST, CMD_DAV_READ, CMD_TF_BACKUP } cmd_t;

static view_t s_view, s_back;
static bool s_dav_src;               ///< 列表来自 WebDAV / The list comes from WebDAV
static aj_backup_item_t* s_items;    // PSRAM
static int s_n, s_page, s_sel;
static char s_msg[120];
static volatile bool s_dirty, s_quit;
static char* volatile s_blob;        ///< 下载好的备份，等主循环恢复 / A downloaded backup awaiting restore in the loop
static volatile size_t s_blob_len;
static bool s_net, s_ready, s_restore_now;
static cmd_t s_wait;
static int64_t s_reboot_ms;
static TaskHandle_t s_task;
static QueueHandle_t s_queue;
static EpdRect s_hit[HIT_MAX];
static int s_hit_n;

static void set_view(view_t v, const char* msg) {
    if (msg) snprintf(s_msg, sizeof(s_msg), "%s", msg);
    s_view = v;
    s_dirty = true;
}

static void result(view_t back, const char* msg) {
    s_back = back;
    set_view(V_RESULT, msg);
}

static const char* err_text(esp_err_t err) {
    switch (err) {
        case ESP_ERR_INVALID_STATE: return "WebDAV 账号或密码不对";
        case ESP_ERR_NOT_SUPPORTED: return "还没设置 WebDAV，请先在传书网页里填写";
        case ESP_ERR_NOT_FOUND: return "没有找到这份备份";
        case ESP_ERR_NO_MEM: return "内存不足";
        case ESP_ERR_INVALID_SIZE: return "备份文件太大";
        case ESP_ERR_INVALID_ARG: return "这不是 AJie 的备份文件";
        case ESP_ERR_INVALID_RESPONSE: return "服务器返回了错误";
        case ESP_FAIL: return "写入失败，请检查存储卡";
        default: return "网络连接失败，请稍后重试";
    }
}

/* ---- 工作任务 / Worker ---- */

static void worker(void* arg) {
    (void)arg;
    while (!s_quit) {
        cmd_t cmd;
        if (xQueueReceive(s_queue, &cmd, pdMS_TO_TICKS(500)) != pdTRUE) continue;
        char name[AJ_BACKUP_NAME_MAX], m[120];
        esp_err_t err;
        switch (cmd) {
            case CMD_TF_BACKUP:
                set_view(V_BUSY, "正在备份到 TF 卡…");
                err = ajie_backup_to_tf(name, sizeof(name));
                snprintf(m, sizeof(m), "已备份到 TF 卡\n%s", name);
                result(V_HOME, err == ESP_OK ? m : err_text(err));
                break;
            case CMD_DAV_BACKUP:
                set_view(V_BUSY, "正在备份到 WebDAV…");
                err = ajie_backup_to_dav(name, sizeof(name));
                snprintf(m, sizeof(m), "已备份到 WebDAV\n%s", name);
                result(V_HOME, err == ESP_OK ? m : err_text(err));
                break;
            case CMD_DAV_LIST: {
                set_view(V_BUSY, "正在读取备份列表…");
                int n = 0;
                err = ajie_backup_list_dav(s_items, AJ_BACKUP_LIST_MAX, &n);
                if (err != ESP_OK) { result(V_HOME, err_text(err)); break; }
                s_n = n;
                s_page = 0;
                s_dav_src = true;
                set_view(V_LIST, "");
                break;
            }
            case CMD_DAV_READ: {
                set_view(V_BUSY, "正在下载备份…");
                char* data = NULL;
                size_t len = 0;
                err = ajie_backup_read_dav(s_items[s_sel].name, &data, &len);
                if (err != ESP_OK) { result(V_LIST, err_text(err)); break; }
                s_blob_len = len;
                s_blob = data;  // 主循环关网后恢复 / The loop restores after stopping Wi-Fi
                set_view(V_BUSY, "正在恢复…");
                break;
            }
            default: break;
        }
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static bool ensure_task(void) {
    if (!s_queue) s_queue = xQueueCreate(4, sizeof(cmd_t));
    if (!s_task && xTaskCreatePinnedToCore(worker, "ajie_bk", 8192, NULL, 4, &s_task, 1) != pdPASS) s_task = NULL;
    return s_queue && s_task;
}

static void send(cmd_t c) {
    if (!ensure_task()) { result(V_HOME, err_text(ESP_ERR_NO_MEM)); return; }
    xQueueSend(s_queue, &c, 0);
}

// 需要联网的命令：没连上先连。/ Network commands connect first.
static void run_net(cmd_t c) {
    if (s_ready) { send(c); return; }
    s_wait = c;
    if (!s_net) {
        aj_net_state_t st = ajie_session_begin();
        if (st == AJ_NET_NO_WIFI) { s_wait = CMD_NONE; s_view = V_NO_WIFI; return; }
        if (st == AJ_NET_FAILED) { s_wait = CMD_NONE; ajie_session_end(); result(V_HOME, "无法启动 Wi-Fi，请重试"); return; }
        s_net = true;
    }
    s_view = V_CONNECT;
}

static bool dav_set(void) {
    aj_src_cfg_t* c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
    bool ok = c && ajie_sync_cfg_get(AJ_SRC_DAV, c);
    if (c) memset(c, 0, sizeof(*c));
    free(c);
    return ok;
}

/* ---- 恢复 / Restore ---- */

// 主循环里恢复：先关网给 cJSON 腾内存，写完 NVS 和文件就准备重启。
// Restore in the loop: stop Wi-Fi to free memory for cJSON, write NVS and files, then get ready to reboot.
static void restore_blob(char* data, size_t len) {
    if (s_net) { ajie_session_end(); s_net = s_ready = false; }
    int keys = 0, files = 0;
    esp_err_t err = ajie_backup_apply(data, len, &keys, &files);
    free(data);
    if (err != ESP_OK) { result(V_LIST, err_text(err)); return; }
    snprintf(s_msg, sizeof(s_msg), "已恢复 %d 项设置和 %d 个文件\n正在重启…", keys, files);
    s_view = V_REBOOT;
    s_reboot_ms = 0;
    s_dirty = true;
}

/* ---- 绘制 / Drawing ---- */

static void hit(EpdRect r) { if (s_hit_n < HIT_MAX) s_hit[s_hit_n++] = r; }

static EpdRect pill(uint8_t* fb, int y, const char* label, bool primary) {
    EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 88 };
    aj_button(fb, r, label, primary);
    hit(r);
    return r;
}

static void center_note(uint8_t* fb, aj_icon_t icon, const char* title, const char* sub) {
    const int cy = AJ_H / 2 - 200;
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_INK, AJ_WHITE);
    // 消息里的换行分成两段：第一段大字，第二段小字。/ A newline splits the message: big first part, small second.
    char a[120];
    snprintf(a, sizeof(a), "%s", title);
    char* nl = strchr(a, '\n');
    if (nl) *nl = 0;
    int y = aj_text_wrap_t(fb, AJ_MARGIN, cy + 96, AJ_W - 2 * AJ_MARGIN, AJ_PX_H2, AJ_PX_H2 + 12, a, 3, true, AJ_T_INK, 15);
    if (nl) y = aj_text_wrap_t(fb, AJ_MARGIN, y + 16, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, nl + 1, 2, false, AJ_T_INK, 15);
    if (sub) aj_text_wrap_t(fb, AJ_MARGIN, y + 20, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, sub, 3, false, AJ_T_INK, 15);
}

static int row(uint8_t* fb, int y, aj_icon_t icon, const char* label, const char* value) {
    EpdRect r;
    y = aj_list_row(fb, y, icon, label, value, true, false, &r);
    hit(r);
    return y;
}

static void render_home(uint8_t* fb) {
    char v[64];
    int y = AJ_BODY_TOP;
    y = aj_section(fb, y, "备份");
    ajie_sync_cfg_label(AJ_SRC_DAV, v, sizeof(v));
    y = row(fb, y, AJ_ICON_STORAGE, "备份到 WebDAV", v);
    y = row(fb, y, AJ_ICON_STORAGE, "备份到 TF 卡", NULL);
    EpdRect r;
    const int sy = y;
    y = aj_list_row(fb, y, AJ_ICON_LOCK, "包含账号密码", NULL, false, false, &r);
    aj_switch(fb, AJ_W - AJ_MARGIN, sy + ROW_H / 2, ajie_backup_secrets());
    hit(r);
    y = aj_section(fb, y, "恢复");
    y = row(fb, y, AJ_ICON_REFRESH, "从 WebDAV 恢复", NULL);
    y = row(fb, y, AJ_ICON_REFRESH, "从 TF 卡恢复", NULL);
    aj_text_wrap_t(fb, AJ_MARGIN, y + 30, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                   "备份含设置、阅读进度、书签书摘、书架分类、订阅和背单词进度；恢复后自动重启。"
                   "传书网页「设备」里也能下载和上传备份文件", 4, false, AJ_T_INK, 15);
}

#define FOOT_Y (AJ_BODY_TOP + PER_PAGE * ROW_H + 30)

static void render_list(uint8_t* fb) {
    if (s_n == 0) {
        center_note(fb, AJ_ICON_STORAGE, "还没有备份", s_dav_src ? "先在上一页选「备份到 WebDAV」" : "先在上一页选「备份到 TF 卡」，或在传书网页上传");
        return;
    }
    const int pages = (s_n + PER_PAGE - 1) / PER_PAGE;
    if (s_page >= pages) s_page = pages - 1;
    for (int k = 0; k < PER_PAGE; k++) {
        const int i = s_page * PER_PAGE + k;
        if (i >= s_n) break;
        EpdRect r;
        aj_list_row(fb, AJ_BODY_TOP + k * ROW_H, AJ_ICON_CLOCK, s_items[i].label, i == 0 ? "最新" : NULL, true, false, &r);
        hit(r);
    }
    if (pages > 1) {
        char t[24];
        snprintf(t, sizeof(t), "%d / %d", s_page + 1, pages);
        aj_text_center_t(fb, AJ_W / 2, FOOT_Y + 24, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
        if (s_page > 0) aj_button(fb, (EpdRect){ AJ_MARGIN, FOOT_Y, 180, 80 }, "上一页", false);
        if (s_page + 1 < pages) aj_button(fb, (EpdRect){ AJ_W - AJ_MARGIN - 180, FOOT_Y, 180, 80 }, "下一页", false);
    }
}

static void render_confirm(uint8_t* fb) {
    render_list(fb);
    s_hit_n = 0;
    EpdRect d = { AJ_MARGIN, AJ_H / 2 - 240, AJ_W - 2 * AJ_MARGIN, 460 };
    aj_fill(fb, (EpdRect){ d.x - 12, d.y - 12, d.width + 24, d.height + 24 }, AJ_WHITE);
    aj_card(fb, d);
    aj_text_t(fb, d.x + 32, d.y + 40, AJ_PX_H2, "恢复这份备份？", true, AJ_T_INK, 15);
    aj_text_t(fb, d.x + 32, d.y + 104, AJ_PX_BODY, s_items[s_sel].label, true, AJ_T_INK, 15);
    aj_text_wrap_t(fb, d.x + 32, d.y + 160, d.width - 64, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                   "设置、进度、书签等会被备份里的内容覆盖，完成后自动重启", 3, false, AJ_T_INK, 15);
    const int w = (d.width - 3 * 32) / 2;
    EpdRect b0 = { d.x + 32, d.y + d.height - 32 - 88, w, 88 }, b1 = { d.x + 64 + w, d.y + d.height - 32 - 88, w, 88 };
    aj_button(fb, b0, "取消", false);
    aj_button(fb, b1, "恢复", true);
    hit(b0);
    hit(b1);
}

static void bk_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    s_hit_n = 0;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    const bool list = s_view == V_LIST || s_view == V_CONFIRM;
    aj_header(fb, list ? (s_dav_src ? "WebDAV 备份" : "TF 卡备份") : "备份与恢复", s_view != V_REBOOT, NULL);
    switch (s_view) {
        case V_HOME: render_home(fb); break;
        case V_LIST: render_list(fb); break;
        case V_CONFIRM: render_confirm(fb); break;
        case V_BUSY: center_note(fb, AJ_ICON_REFRESH, s_msg, NULL); break;
        case V_REBOOT: center_note(fb, AJ_ICON_CHECK, s_msg, NULL); break;
        case V_CONNECT: center_note(fb, AJ_ICON_WIFI, "正在连接 Wi-Fi…", NULL); break;
        case V_NO_WIFI:
            center_note(fb, AJ_ICON_WIFI, "还没有连过 Wi-Fi", "先在「传书」里选择网络并输入密码");
            pill(fb, AJ_H / 2 + 120, "去连接 Wi-Fi", true);
            break;
        case V_RESULT:
            center_note(fb, AJ_ICON_INFO, s_msg, NULL);
            pill(fb, AJ_H / 2 + 160, "好", true);
            break;
    }
}

/* ---- 生命周期 / Lifecycle ---- */

static void bk_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_items) s_items = heap_caps_calloc(AJ_BACKUP_LIST_MAX, sizeof(aj_backup_item_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_quit = false;
    s_net = s_ready = s_restore_now = false;
    s_wait = CMD_NONE;
    s_view = V_HOME;
    s_msg[0] = 0;
    s_n = s_page = 0;
}

static void bk_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    s_quit = true;
    for (int i = 0; i < 600 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));  // 上传可能要一分钟 / An upload may take a minute
    if (s_queue) xQueueReset(s_queue);
    if (s_net) ajie_session_end();
    s_net = s_ready = false;
    if (s_blob && !s_task) { free(s_blob); s_blob = NULL; }
}

static app_redraw_t bk_tick(app_ctx_t* ctx) {
    if (s_view == V_REBOOT) {
        // 先把“正在重启”画上屏，过一秒半再重启。/ Show "rebooting" first, then restart after 1.5 s.
        if (!s_reboot_ms) { s_reboot_ms = ctx->now_ms; return APP_REDRAW_NONE; }
        if (ctx->now_ms - s_reboot_ms > 1500) esp_restart();
        return APP_REDRAW_NONE;
    }
    if (s_blob) {
        char* data = s_blob;
        size_t len = s_blob_len;
        s_blob = NULL;
        restore_blob(data, len);
        return APP_REDRAW_FULL;
    }
    if (s_restore_now) {
        // TF 卡恢复：上一轮已画出“正在恢复”。/ TF restore: "restoring" was shown on the previous tick.
        s_restore_now = false;
        char* data = NULL;
        size_t len = 0;
        esp_err_t err = ajie_backup_read_tf(s_items[s_sel].name, &data, &len);
        if (err != ESP_OK) { result(V_LIST, err_text(err)); return APP_REDRAW_PAGE; }
        restore_blob(data, len);
        return APP_REDRAW_FULL;
    }
    if (s_net && !s_ready) {
        aj_net_state_t st = ajie_session_poll();
        if (st == AJ_NET_READY) {
            s_ready = true;
            if (s_wait != CMD_NONE) { cmd_t c = s_wait; s_wait = CMD_NONE; send(c); }
        } else if (st == AJ_NET_FAILED) {
            ajie_session_end();
            s_net = false;
            s_wait = CMD_NONE;
            result(V_HOME, "连不上 Wi-Fi，请检查网络后重试");
            return APP_REDRAW_PAGE;
        }
    } else if (s_net) ajie_session_poll();
    if (s_dirty && !(ctx->touch && ctx->touch->touched)) {
        s_dirty = false;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static int hit_at(uint16_t x, uint16_t y) {
    for (int i = 0; i < s_hit_n; i++) if (ui_rect_hit(s_hit[i], x, y)) return i;
    return -1;
}

static app_redraw_t bk_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const view_t v = s_view;
    if (v == V_LIST && (ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R)) {
        const int pages = (s_n + PER_PAGE - 1) / PER_PAGE;
        if (ev->type == UI_GESTURE_SWIPE_L && s_page + 1 < pages) { s_page++; return APP_REDRAW_PAGE; }
        if (ev->type == UI_GESTURE_SWIPE_R && s_page > 0) { s_page--; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    if (v != V_REBOOT && ui_rect_hit(aj_header_back_rect(), x, y)) {
        switch (v) {
            case V_LIST: case V_NO_WIFI: s_view = V_HOME; return APP_REDRAW_PAGE;
            case V_CONFIRM: s_view = V_LIST; return APP_REDRAW_PAGE;
            case V_RESULT: s_view = s_back; return APP_REDRAW_PAGE;
            case V_BUSY: case V_CONNECT: return APP_REDRAW_NONE;
            default: ctx->request_return = true; return APP_REDRAW_NONE;
        }
    }
    const int b = hit_at(x, y);
    switch (v) {
        case V_HOME:
            if (b == 0) { if (dav_set()) run_net(CMD_DAV_BACKUP); else result(V_HOME, err_text(ESP_ERR_NOT_SUPPORTED)); }
            else if (b == 1) send(CMD_TF_BACKUP);
            else if (b == 2) ajie_backup_set_secrets(!ajie_backup_secrets());
            else if (b == 3) { if (dav_set()) run_net(CMD_DAV_LIST); else result(V_HOME, err_text(ESP_ERR_NOT_SUPPORTED)); }
            else if (b == 4) {
                s_n = s_items ? ajie_backup_list_tf(s_items, AJ_BACKUP_LIST_MAX) : 0;
                s_page = 0;
                s_dav_src = false;
                s_view = V_LIST;
            } else return APP_REDRAW_NONE;
            return APP_REDRAW_PAGE;
        case V_LIST: {
            const int pages = (s_n + PER_PAGE - 1) / PER_PAGE;
            if (y >= FOOT_Y && y < FOOT_Y + 80 && pages > 1) {
                if (x < AJ_W / 2 && s_page > 0) { s_page--; return APP_REDRAW_PAGE; }
                if (x >= AJ_W / 2 && s_page + 1 < pages) { s_page++; return APP_REDRAW_PAGE; }
                return APP_REDRAW_NONE;
            }
            if (b < 0 || s_page * PER_PAGE + b >= s_n) return APP_REDRAW_NONE;
            s_sel = s_page * PER_PAGE + b;
            s_view = V_CONFIRM;
            return APP_REDRAW_PAGE;
        }
        case V_CONFIRM:
            if (b == 1) {
                if (s_dav_src) run_net(CMD_DAV_READ);
                else { set_view(V_BUSY, "正在恢复…"); s_restore_now = true; }
            } else if (b == 0) s_view = V_LIST;
            else return APP_REDRAW_NONE;
            return APP_REDRAW_PAGE;
        case V_NO_WIFI:
            if (b == 0) { app_transfer_open_wifi_setup(); ctx->request_app = &app_transfer; }
            return APP_REDRAW_NONE;
        case V_RESULT:
            if (b == 0) { s_view = s_back; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        default: return APP_REDRAW_NONE;
    }
}

const app_desc_t app_ajie_backup = {
    .title = "备份与恢复 Backup",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = bk_enter,
    .on_exit = bk_exit,
    .render = bk_render,
    .on_gesture = bk_gesture,
    .on_tick = bk_tick,
};
