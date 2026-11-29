/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 系统功能页面：系统功能设置、面板磁贴编辑、通知中心、电源菜单、USB 传书、Calibre 无线连接，
 * 以及下拉面板的磁贴目录。逻辑在 ajie_sysx.c / ajie_usbmsc.c / ajie_calibre.c，这里只画和派发。
 *
 * AJie system pages: system features, panel tile editor, notifications, power menu, USB transfer, Calibre
 * wireless, plus the panel tile catalog. Logic lives in ajie_sysx.c / ajie_usbmsc.c / ajie_calibre.c;
 * this file only draws and dispatches.
 *
 * 冻结：USB 传书页离开（任何方式）都先结束 USB 传书、恢复调试串口、重新挂载 TF。
 * Frozen: leaving the USB transfer page (any way) ends USB transfer, restores the console and remounts TF.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_calibre.h"
#include "ajie_common.h"
#include "ajie_guard.h"
#include "ajie_library.h"
#include "ajie_reliability.h"
#include "ajie_session.h"
#include "ajie_stats.h"
#include "ajie_sysx.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "ajie_usbmsc.h"
#include "app.h"
#include "display.h"
#include "esp_system.h"
#include "read_pico_pmu.h"
#include "settings.h"
#include "sleep.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define HIT_MAX 24

typedef struct { EpdRect r; int id; } hit_t;
static hit_t s_hit[HIT_MAX];
static int s_hit_n;

static void hit_add(EpdRect r, int id) { if (s_hit_n < HIT_MAX) s_hit[s_hit_n++] = (hit_t){ r, id }; }
static int hit_find(const ui_gesture_event_t* ev) {
    for (int i = 0; i < s_hit_n; i++)
        if (ui_rect_hit(s_hit[i].r, ev->x0, ev->y0) && ui_rect_hit(s_hit[i].r, ev->x, ev->y)) return s_hit[i].id;
    return -1;
}

static void page_begin(uint8_t* fb, const char* title, const char* right) {
    s_hit_n = 0;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, title, true, right);
}

static void center_note(uint8_t* fb, int cy, aj_icon_t icon, const char* title, const char* sub) {
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_INK, AJ_WHITE);
    int y = aj_text_wrap_t(fb, AJ_MARGIN, cy + 96, AJ_W - 2 * AJ_MARGIN, AJ_PX_H2, AJ_PX_H2 + 12, title, 2, true, AJ_T_INK, 15);
    if (sub) aj_text_wrap_t(fb, AJ_MARGIN, y + 16, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 12, sub, 6, false, AJ_T_INK, 15);
}

static EpdRect button(uint8_t* fb, int y, const char* label, bool primary, int id) {
    EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 88 };
    aj_button(fb, r, label, primary);
    hit_add(r, id);
    return r;
}

// 通用的手势：右滑 / 返回图标回上一页。/ Common gestures: swipe right or the back icon returns.
static bool common_back(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R ||
        (ev->type == UI_GESTURE_TAP && ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0))) {
        ctx->request_return = true;
        return true;
    }
    return false;
}

static void enter_common(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(false); }
static void exit_common(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

/* ====================================================================================
 * 面板磁贴目录 / Panel tile catalog
 * ==================================================================================== */

static const struct { aj_icon_t icon; const char* label; } k_tiles[AJ_TILE_COUNT] = {
    [AJ_TILE_FULL] = { AJ_ICON_REFRESH, "整屏刷新" },  [AJ_TILE_LOCK] = { AJ_ICON_SLEEP, "锁屏" },
    [AJ_TILE_SHELF] = { AJ_ICON_LIBRARY, "书架" },      [AJ_TILE_WEREAD] = { AJ_ICON_WEREAD, "微信读书" },
    [AJ_TILE_TRANSFER] = { AJ_ICON_TRANSFER, "传书" }, [AJ_TILE_SETTINGS] = { AJ_ICON_SETTINGS, "设置" },
    [AJ_TILE_SHOT] = { AJ_ICON_PHOTO, "截屏" },         [AJ_TILE_AWAKE] = { AJ_ICON_DIAL, "屏幕常亮" },
    [AJ_TILE_USB] = { AJ_ICON_STORAGE, "USB 传书" },    [AJ_TILE_CALIBRE] = { AJ_ICON_WIFI, "Calibre" },
    [AJ_TILE_NOTIFY] = { AJ_ICON_INFO, "通知" },        [AJ_TILE_POWER] = { AJ_ICON_POWER, "电源" },
    [AJ_TILE_SYNC] = { AJ_ICON_PLAY, "立即同步" },
    [AJ_TILE_NIGHT] = { AJ_ICON_SLEEP, "夜间模式" },
};

static int tile_id(int slot) {
    uint8_t ids[AJ_TILE_MAX];
    const int n = ajie_sysx_tiles(ids);
    return slot >= 0 && slot < n ? ids[slot] : -1;
}

int ajie_panel_tile_count(void) {
    uint8_t ids[AJ_TILE_MAX];
    return ajie_sysx_tiles(ids);
}

static void tile_label(int id, char* out, size_t n) {
    switch (id) {
        case AJ_TILE_AWAKE: {
            const aj_awake_t m = ajie_sysx_awake_mode();
            snprintf(out, n, "%s", m == AJ_AWAKE_OFF ? "常亮 关" : m == AJ_AWAKE_ALWAYS ? "常亮 开" : "充电常亮");
            break;
        }
        case AJ_TILE_NOTIFY:
            if (ajie_notify_count() > 0) snprintf(out, n, "通知 %d", ajie_notify_count());
            else snprintf(out, n, "通知");
            break;
        case AJ_TILE_SYNC: snprintf(out, n, "%s", ajie_sysx_sync_running() ? "同步中…" : "立即同步"); break;
        case AJ_TILE_NIGHT: snprintf(out, n, "%s", ajie_prefs_night() ? "夜间 开" : "夜间 关"); break;
        default: snprintf(out, n, "%s", id >= 0 && id < AJ_TILE_COUNT ? k_tiles[id].label : ""); break;
    }
}

void ajie_panel_tile_info(int slot, int* icon, char* label, size_t n) {
    const int id = tile_id(slot);
    *icon = id >= 0 ? (int)k_tiles[id].icon : (int)AJ_ICON_APPS;
    tile_label(id, label, n);
}

static bool tile_kid_hidden(int id) {
    switch (id) {
        case AJ_TILE_WEREAD: return ajie_guard_kid_blocked(&app_ajie_weread);
        case AJ_TILE_TRANSFER: return ajie_guard_kid_blocked(&app_ajie_transfer);
        case AJ_TILE_SETTINGS: return ajie_guard_kid_blocked(&app_ajie_settings);
        case AJ_TILE_USB: case AJ_TILE_CALIBRE: case AJ_TILE_SYNC: case AJ_TILE_AWAKE: return ajie_guard_kid_on();
        default: return false;
    }
}

bool ajie_panel_tile_hidden(int slot) { return tile_kid_hidden(tile_id(slot)); }

bool ajie_panel_tile_activate(app_ctx_t* ctx, int slot) {
    switch (tile_id(slot)) {
        case AJ_TILE_FULL: ctx->request_return = true; ctx->request_full = true; break;
        case AJ_TILE_LOCK: ctx->request_return = true; ctx->request_lock = true; break;
        case AJ_TILE_SHELF: ctx->request_app = &app_ajie_shelf; break;
        case AJ_TILE_WEREAD: ctx->request_app = &app_ajie_weread; break;
        case AJ_TILE_TRANSFER: ctx->request_app = &app_ajie_transfer; break;
        case AJ_TILE_SETTINGS: ctx->request_app = &app_ajie_settings; break;
        case AJ_TILE_SHOT: ajie_sysx_request_shot(); ctx->request_return = true; break;
        case AJ_TILE_AWAKE: ajie_sysx_set_awake_mode((aj_awake_t)((ajie_sysx_awake_mode() + 1) % AJ_AWAKE_COUNT)); return true;
        case AJ_TILE_USB: ctx->request_app = &app_ajie_usbmsc; break;
        case AJ_TILE_CALIBRE: ctx->request_app = &app_ajie_calibre; break;
        case AJ_TILE_NOTIFY: ctx->request_app = &app_ajie_notify; break;
        case AJ_TILE_POWER: ctx->request_app = &app_ajie_power; break;
        case AJ_TILE_SYNC:
            if (!ajie_sysx_sync_running()) ajie_sysx_sync_now();
            return true;
        case AJ_TILE_NIGHT:
            ajie_prefs_set_night(!ajie_prefs_night());
            display_set_invert(ajie_prefs_night());
            ctx->request_return = true;
            ctx->request_full = true;
            break;
        default: break;
    }
    return false;
}

/* ====================================================================================
 * 系统功能 / System features
 * ==================================================================================== */

enum { SX_TILES, SX_NOTIFY, SX_POWER, SX_AWAKE, SX_PICKUP, SX_SHOT, SX_USB, SX_CAL, SX_NSYNC, SX_SYNCNOW, SX_PREV, SX_NEXT };
static int s_sx_page;

static int sx_row(uint8_t* fb, int y, aj_icon_t icon, const char* label, const char* value, bool chevron, int id) {
    EpdRect r;
    y = aj_list_row(fb, y, icon, label, value, chevron, false, &r);
    hit_add(r, id);
    return y;
}

static void sx_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    char v[224];
    page_begin(fb, "系统功能", s_sx_page ? "2 / 2" : "1 / 2");
    int y = AJ_BODY_TOP;
    if (s_sx_page == 0) {
        y = aj_section(fb, y, "快捷");
        snprintf(v, sizeof(v), "%d 个", ajie_panel_tile_count());
        y = sx_row(fb, y, AJ_ICON_APPS, "下拉面板磁贴", v, true, SX_TILES);
        snprintf(v, sizeof(v), "%d 条", ajie_notify_count());
        y = sx_row(fb, y, AJ_ICON_INFO, "通知中心", v, true, SX_NOTIFY);
        y = sx_row(fb, y, AJ_ICON_POWER, "电源菜单", "长按电源键", true, SX_POWER);
        y = aj_section(fb, y, "屏幕与唤醒");
        y = sx_row(fb, y, AJ_ICON_DIAL, "屏幕常亮", ajie_sysx_awake_name(ajie_sysx_awake_mode()), false, SX_AWAKE);
        snprintf(v, sizeof(v), "%s%s", ajie_sysx_pickup_name(ajie_sysx_pickup_level()), app_settings_pickup_wake() ? "" : "（未开拿起唤醒）");
        y = sx_row(fb, y, AJ_ICON_SHAKE, "拿起唤醒灵敏度", v, false, SX_PICKUP);
        EpdRect r;
        const int sy = y;
        y = aj_list_row(fb, y, AJ_ICON_PHOTO, "双指长按截屏", NULL, false, false, &r);
        aj_switch(fb, AJ_W - AJ_MARGIN, sy + AJ_ROW_H / 2, ajie_sysx_shot_gesture());
        hit_add(r, SX_SHOT);
        char t[200];
        snprintf(t, sizeof(t), "截屏存到 TF 卡 screenshots 文件夹，现有 %d 张；传书网页「设备」里可查看和下载", ajie_sysx_shot_count());
        aj_text_wrap_t(fb, AJ_MARGIN, y + 20, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, t, 3, false, AJ_T_INK, 15);
    } else {
        y = aj_section(fb, y, "连接电脑");
        y = sx_row(fb, y, AJ_ICON_STORAGE, "USB 传书", ajie_usbmsc_supported() ? "TF 卡当 U 盘" : "未启用", true, SX_USB);
        y = sx_row(fb, y, AJ_ICON_WIFI, "Calibre 无线连接", NULL, true, SX_CAL);
        y = aj_section(fb, y, "自动同步");
        y = sx_row(fb, y, AJ_ICON_CLOCK, "夜间充电同步", ajie_sysx_nsync_name(ajie_sysx_nsync_mode()), false, SX_NSYNC);
        y = sx_row(fb, y, AJ_ICON_PLAY, "立即同步", ajie_sysx_sync_running() ? "进行中…" : NULL, false, SX_SYNCNOW);
        ajie_sysx_sync_status(v, sizeof(v));
        y = aj_text_wrap_t(fb, AJ_MARGIN, y + 20, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, v, 3, true, AJ_T_INK, 15);
        aj_text_wrap_t(fb, AJ_MARGIN, y + 16, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                       "插着电、停在首页或待机页一分钟没操作时，每天一次：更新订阅、上传 KOReader 进度、备份到 WebDAV、"
                       "检查固件更新，结果记进通知。「夜间」指凌晨 1 点到 6 点；设备休眠时不会运行，可配合「充电时常亮」",
                       6, false, AJ_T_INK, 15);
    }
    const int fy = AJ_H - 130;
    if (s_sx_page > 0) { EpdRect r = { AJ_MARGIN, fy, 200, 80 }; aj_button(fb, r, "上一页", false); hit_add(r, SX_PREV); }
    else { EpdRect r = { AJ_W - AJ_MARGIN - 200, fy, 200, 80 }; aj_button(fb, r, "下一页", false); hit_add(r, SX_NEXT); }
}

static void sx_enter(app_ctx_t* ctx) { enter_common(ctx); }

static app_redraw_t sx_tick(app_ctx_t* ctx) {
    // 同步状态变化时重画第二页。/ Redraw page two when the sync state changes.
    static bool was;
    static int64_t last;
    if (ctx->now_ms - last < 1000) return APP_REDRAW_NONE;
    last = ctx->now_ms;
    const bool run = ajie_sysx_sync_running();
    if (run != was) { was = run; return s_sx_page ? APP_REDRAW_PAGE : APP_REDRAW_NONE; }
    return APP_REDRAW_NONE;
}

static app_redraw_t sx_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_U && s_sx_page == 0) { s_sx_page = 1; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_sx_page == 1) { s_sx_page = 0; return APP_REDRAW_PAGE; }
    if (common_back(ctx, ev) || ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    switch (hit_find(ev)) {
        case SX_TILES: ctx->request_app = &app_ajie_tiles; break;
        case SX_NOTIFY: ctx->request_app = &app_ajie_notify; break;
        case SX_POWER: ctx->request_app = &app_ajie_power; break;
        case SX_USB: ctx->request_app = &app_ajie_usbmsc; break;
        case SX_CAL: ctx->request_app = &app_ajie_calibre; break;
        case SX_AWAKE: ajie_sysx_set_awake_mode((aj_awake_t)((ajie_sysx_awake_mode() + 1) % AJ_AWAKE_COUNT)); return APP_REDRAW_PAGE;
        case SX_PICKUP: ajie_sysx_set_pickup_level((aj_pickup_t)((ajie_sysx_pickup_level() + 1) % AJ_PICKUP_COUNT)); return APP_REDRAW_PAGE;
        case SX_SHOT: ajie_sysx_set_shot_gesture(!ajie_sysx_shot_gesture()); return APP_REDRAW_PAGE;
        case SX_NSYNC: ajie_sysx_set_nsync_mode((aj_nsync_t)((ajie_sysx_nsync_mode() + 1) % AJ_NSYNC_COUNT)); return APP_REDRAW_PAGE;
        case SX_SYNCNOW: ajie_sysx_sync_now(); return APP_REDRAW_PAGE;
        case SX_PREV: s_sx_page = 0; return APP_REDRAW_PAGE;
        case SX_NEXT: s_sx_page = 1; return APP_REDRAW_PAGE;
        default: break;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_sysx = {
    .title = "系统功能 System",
    .detail = "AJie",
    .on_enter = sx_enter,
    .on_exit = exit_common,
    .render = sx_render,
    .on_gesture = sx_gesture,
    .on_tick = sx_tick,
};

/* ====================================================================================
 * 面板磁贴编辑 / Panel tile editor
 * ==================================================================================== */

enum { TL_RESET = 100 };

static EpdRect tl_cell(int i) {
    const int gap = 14, w = (AJ_W - 2 * AJ_MARGIN - gap) / 2, h = 104;
    return (EpdRect){ AJ_MARGIN + (i % 2) * (w + gap), AJ_BODY_TOP + 20 + (i / 2) * (h + gap), w, h };
}

static void tl_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    uint8_t ids[AJ_TILE_MAX];
    const int n = ajie_sysx_tiles(ids);
    char right[24];
    snprintf(right, sizeof(right), "已选 %d / %d", n, AJ_TILE_MAX);
    page_begin(fb, "面板磁贴", right);
    for (int id = 0; id < AJ_TILE_COUNT; id++) {
        int order = -1;
        for (int k = 0; k < n; k++) if (ids[k] == id) order = k;
        const EpdRect r = tl_cell(id);
        if (order >= 0) aj_card_dark(fb, r);
        else aj_card(fb, r);
        const bool dk = order >= 0;
        aj_icon(fb, r.x + 22, r.y + (r.height - 6 - 40) / 2, k_tiles[id].icon, 40, dk ? AJ_WHITE : AJ_INK, dk ? AJ_INK : AJ_WHITE);
        aj_text_t(fb, r.x + 78, r.y + (r.height - 6 - AJ_PX_BODY) / 2 - 4, AJ_PX_BODY, k_tiles[id].label, dk, dk ? 15 : AJ_T_INK, dk ? 0 : 15);
        if (dk) {
            char o[12];
            snprintf(o, sizeof(o), "%d", order + 1);
            aj_text_right_t(fb, r.x + r.width - 26, r.y + (r.height - 6 - AJ_PX_H2) / 2 - 4, AJ_PX_H2, o, true, 15, 0);
        }
        hit_add(r, id);
    }
    // 目录是单数个时，“恢复默认”放在最后一格。/ With an odd catalog the reset button takes the last cell.
    const EpdRect last = tl_cell(AJ_TILE_COUNT);
    EpdRect b = { last.x, last.y, last.width - 6, last.height - 6 };
    if (AJ_TILE_COUNT % 2 == 0) b = (EpdRect){ AJ_W - AJ_MARGIN - 220, last.y + last.height + 20, 220, 80 };
    aj_button(fb, b, "恢复默认", false);
    hit_add(b, TL_RESET);
    aj_text_wrap_t(fb, AJ_MARGIN, tl_cell(AJ_TILE_COUNT - 1).y + last.height + 24, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                   "点选加入或移出，数字是在面板上的顺序；最多 9 个，超过 6 个时面板排三行", 3, false, AJ_T_INK, 15);
}

static app_redraw_t tl_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (common_back(ctx, ev) || ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int id = hit_find(ev);
    if (id == TL_RESET) { ajie_sysx_tiles_reset(); return APP_REDRAW_PAGE; }
    if (id < 0 || id >= AJ_TILE_COUNT) return APP_REDRAW_NONE;
    uint8_t ids[AJ_TILE_MAX];
    int n = ajie_sysx_tiles(ids);
    int at = -1;
    for (int k = 0; k < n; k++) if (ids[k] == id) at = k;
    if (at >= 0) {
        if (n <= 1) return APP_REDRAW_NONE;  // 至少留一个 / Keep at least one
        memmove(&ids[at], &ids[at + 1], (size_t)(n - at - 1));
        n--;
    } else {
        if (n >= AJ_TILE_MAX) { ajie_toast_set("最多 9 个，先移出一个"); return APP_REDRAW_NONE; }
        ids[n++] = (uint8_t)id;
    }
    ajie_sysx_set_tiles(ids, n);
    return APP_REDRAW_PAGE;
}

const app_desc_t app_ajie_tiles = {
    .title = "面板磁贴 Tiles",
    .detail = "AJie",
    .on_enter = enter_common,
    .on_exit = exit_common,
    .render = tl_render,
    .on_gesture = tl_gesture,
};

/* ====================================================================================
 * 通知中心 / Notifications
 * ==================================================================================== */

#define NT_ROW_H 118
#define NT_PER_PAGE 7
enum { NT_CLEAR = 100, NT_PREV, NT_NEXT };
static int s_nt_page;

static void nt_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    const int n = ajie_notify_count();
    page_begin(fb, "通知", NULL);
    if (n == 0) {
        center_note(fb, AJ_H / 2 - 220, AJ_ICON_INFO, "没有通知", "提醒、低电量、充满、固件更新、同步结果、截屏和传书都会记在这里");
        return;
    }
    // 右上“全部清除”。/ "Clear all" at the top right.
    EpdRect clr = { AJ_W - AJ_MARGIN - 190, AJ_STATUS_H + 22, 190, 70 };
    aj_button(fb, clr, "全部清除", false);
    hit_add(clr, NT_CLEAR);
    const int pages = (n + NT_PER_PAGE - 1) / NT_PER_PAGE;
    if (s_nt_page >= pages) s_nt_page = pages - 1;
    for (int k = 0; k < NT_PER_PAGE; k++) {
        const int i = s_nt_page * NT_PER_PAGE + k;
        aj_note_t note;
        if (!ajie_notify_get(i, &note)) break;
        const int y = AJ_BODY_TOP + k * NT_ROW_H;
        char head[32];
        if (note.hour != 0xFF) snprintf(head, sizeof(head), "%s · %02d:%02d", ajie_notify_kind_name((aj_note_kind_t)note.kind), note.hour, note.min);
        else snprintf(head, sizeof(head), "%s", ajie_notify_kind_name((aj_note_kind_t)note.kind));
        aj_fill(fb, (EpdRect){ AJ_MARGIN, y + 22, 10, 10 }, AJ_INK);
        aj_text_t(fb, AJ_MARGIN + 22, y + 12, AJ_PX_TINY, head, false, AJ_T_INK, 15);
        aj_text_wrap_t(fb, AJ_MARGIN, y + 46, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 8, note.text, 2, false, AJ_T_INK, 15);
        aj_hline(fb, AJ_MARGIN, y + NT_ROW_H - 1, AJ_W - 2 * AJ_MARGIN, AJ_LINE);
        hit_add((EpdRect){ 0, y, AJ_W, NT_ROW_H }, i);
    }
    const int fy = AJ_BODY_TOP + NT_PER_PAGE * NT_ROW_H + 16;
    aj_text_t(fb, AJ_MARGIN, fy + 24, AJ_PX_TINY, "点一条即删除", false, AJ_T_INK, 15);
    if (pages > 1) {
        char t[24];
        snprintf(t, sizeof(t), "%d / %d", s_nt_page + 1, pages);
        aj_text_center_t(fb, AJ_W / 2, fy + 22, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
        if (s_nt_page > 0) { EpdRect r = { AJ_W - AJ_MARGIN - 380, fy, 170, 76 }; aj_button(fb, r, "上一页", false); hit_add(r, NT_PREV); }
        if (s_nt_page + 1 < pages) { EpdRect r = { AJ_W - AJ_MARGIN - 170, fy, 170, 76 }; aj_button(fb, r, "下一页", false); hit_add(r, NT_NEXT); }
    }
}

static void nt_enter(app_ctx_t* ctx) { enter_common(ctx); s_nt_page = 0; ajie_notify_mark_read(); }

static app_redraw_t nt_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_U) { s_nt_page++; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_nt_page > 0) { s_nt_page--; return APP_REDRAW_PAGE; }
    if (common_back(ctx, ev) || ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int id = hit_find(ev);
    if (id == NT_CLEAR) { ajie_notify_clear(); return APP_REDRAW_PAGE; }
    if (id == NT_PREV) { s_nt_page--; return APP_REDRAW_PAGE; }
    if (id == NT_NEXT) { s_nt_page++; return APP_REDRAW_PAGE; }
    if (id >= 0) { ajie_notify_remove(id); return APP_REDRAW_PAGE; }
    return APP_REDRAW_NONE;
}

static app_redraw_t nt_tick(app_ctx_t* ctx) {
    static int seen = -1;
    (void)ctx;
    const int n = ajie_notify_count();
    if (n != seen) { const bool redraw = seen >= 0; seen = n; ajie_notify_mark_read(); return redraw ? APP_REDRAW_PAGE : APP_REDRAW_NONE; }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_notify = {
    .title = "通知 Notifications",
    .detail = "AJie",
    .on_enter = nt_enter,
    .on_exit = exit_common,
    .render = nt_render,
    .on_gesture = nt_gesture,
    .on_tick = nt_tick,
};

/* ====================================================================================
 * 电源菜单 / Power menu
 * ==================================================================================== */

enum { PW_SLEEP, PW_SHOT, PW_REBOOT, PW_OFF, PW_CANCEL };
static int s_pw_pending = -1;  ///< 等画面上屏后再执行的动作 / Action run after the screen shows
static int64_t s_pw_at;
static char s_pw_msg[64];

static EpdRect pw_cell(int i) {
    const int gap = 22, w = (AJ_W - 2 * AJ_MARGIN - gap) / 2, h = 230;
    return (EpdRect){ AJ_MARGIN + (i % 2) * (w + gap), AJ_BODY_TOP + 40 + (i / 2) * (h + gap), w, h };
}

static void pw_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    page_begin(fb, "电源", NULL);
    if (s_pw_pending == PW_REBOOT || s_pw_pending == PW_OFF) {
        center_note(fb, AJ_H / 2 - 200, AJ_ICON_POWER, s_pw_pending == PW_REBOOT ? "正在重启…" : "正在关机…",
                    s_pw_pending == PW_OFF ? "长按电源键开机" : NULL);
        return;
    }
    static const struct { aj_icon_t icon; const char* label; } k[4] = {
        { AJ_ICON_SLEEP, "休眠" }, { AJ_ICON_PHOTO, "截屏" }, { AJ_ICON_REFRESH, "重启" }, { AJ_ICON_POWER, "关机" },
    };
    for (int i = 0; i < 4; i++) {
        const EpdRect r = pw_cell(i);
        aj_icon_tile(fb, r, k[i].icon, k[i].label, i == PW_OFF);
        hit_add(r, i);
    }
    const int y = pw_cell(3).y + pw_cell(3).height + 40;
    button(fb, y, "取消", false, PW_CANCEL);
    if (s_pw_msg[0])
        aj_text_wrap_t(fb, AJ_MARGIN, y + 120, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, s_pw_msg, 2, true, AJ_T_INK, 15);
    else
        aj_text_wrap_t(fb, AJ_MARGIN, y + 120, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                       "长按电源键或下拉面板「电源」磁贴打开本页；「休眠」按设置里的休眠方式进行", 3, false, AJ_T_INK, 15);
}

static void pw_enter(app_ctx_t* ctx) { enter_common(ctx); s_pw_pending = -1; s_pw_msg[0] = 0; }

static app_redraw_t pw_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_pw_pending >= 0) return APP_REDRAW_NONE;
    if (common_back(ctx, ev) || ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    switch (hit_find(ev)) {
        case PW_SLEEP: ctx->request_return = true; ctx->request_lock = true; break;
        case PW_SHOT: ajie_sysx_request_shot(); ctx->request_return = true; break;
        case PW_CANCEL: ctx->request_return = true; break;
        case PW_REBOOT:
        case PW_OFF:
            if (ajie_usbmsc_active()) ajie_usbmsc_stop();
            s_pw_pending = hit_find(ev);
            s_pw_at = ctx->now_ms + 300;
            return APP_REDRAW_FULL;
        default: break;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t pw_tick(app_ctx_t* ctx) {
    if (s_pw_pending < 0 || ctx->now_ms < s_pw_at) return APP_REDRAW_NONE;
    const int act = s_pw_pending;
    // 存统计、确认 OTA 健康，再重启或断电。/ Flush stats and confirm OTA health, then restart or power off.
    ajie_stats_flush();
    ajie_rel_before_power_down();
    if (act == PW_REBOOT) esp_restart();
    ajie_rel_draw_shutdown(ctx->fb);
    guard_draw_result(ctx->hl, update_display_full(ctx->hl));
    const esp_err_t err = app_enter_host_sleep(APP_SLEEP_OFF);
    // 走到这里说明没关掉。/ Reaching here means power-off failed.
    s_pw_pending = -1;
    snprintf(s_pw_msg, sizeof(s_pw_msg), "关机失败（%s），请长按电源键", esp_err_to_name(err));
    return APP_REDRAW_FULL;
}

const app_desc_t app_ajie_power = {
    .title = "电源 Power",
    .detail = "AJie",
    .on_enter = pw_enter,
    .on_exit = exit_common,
    .render = pw_render,
    .on_gesture = pw_gesture,
    .on_tick = pw_tick,
};

/* ====================================================================================
 * USB 传书 / USB transfer
 * ==================================================================================== */

enum { MS_START, MS_STOP };
typedef enum { MSV_INTRO, MSV_BUSY_START, MSV_BUSY_STOP, MSV_ACTIVE, MSV_DONE } msv_t;
static msv_t s_msv;
static aj_msc_status_t s_ms;
static int64_t s_ms_poll, s_ms_key_poll, s_ms_busy_at;

static void ms_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    page_begin(fb, "USB 传书", NULL);
    const int cy = AJ_BODY_TOP + 70;
    if (ajie_guard_kid_on()) { center_note(fb, cy, AJ_ICON_LOCK, "儿童模式下不可用", NULL); return; }
    if (!ajie_usbmsc_supported()) { center_note(fb, cy, AJ_ICON_STORAGE, "此固件未启用 USB 传书", NULL); return; }
    switch (s_msv) {
        case MSV_BUSY_START: center_note(fb, cy, AJ_ICON_STORAGE, "正在把 TF 卡交给电脑…", "请稍候"); return;
        case MSV_BUSY_STOP: center_note(fb, cy, AJ_ICON_STORAGE, "正在收回 TF 卡…", "重新挂载并刷新书库"); return;
        case MSV_ACTIVE: {
            char sub[200];
            snprintf(sub, sizeof(sub), "电脑上会出现一个约 %.1f GB 的 U 盘。把书拷到 books 文件夹，在电脑上「弹出」后点下面的按钮结束。"
                     "期间设备不能读写 TF 卡，调试串口暂停", (double)s_ms.capacity / 1e9);
            center_note(fb, cy, AJ_ICON_STORAGE, s_ms.state == AJ_MSC_CONNECTED ? "已连接电脑" : "等待电脑连接…", sub);
            button(fb, AJ_H - 260, "结束 USB 传书", true, MS_STOP);
            aj_text_center_t(fb, AJ_W / 2, AJ_H - 150, AJ_PX_TINY, "按电源键或离开本页也会安全结束", false, AJ_T_INK, 15);
            return;
        }
        case MSV_DONE:
            center_note(fb, cy, AJ_ICON_CHECK, "已结束 USB 传书", "TF 卡已重新挂载，书库会自动刷新；调试串口已恢复（电脑没认出来的话重插数据线或重启设备）");
            button(fb, AJ_H - 260, "再次开始", false, MS_START);
            return;
        case MSV_INTRO:
        default:
            if (s_ms.state == AJ_MSC_FAILED) center_note(fb, cy, AJ_ICON_INFO, s_ms.msg, "检查 TF 卡后重试");
            else center_note(fb, cy, AJ_ICON_STORAGE, "把 TF 卡当 U 盘用",
                             "用数据线连上电脑后点「开始」，不需要 Wi-Fi。开始后设备暂时不能读写 TF 卡，"
                             "调试串口和 USB 刷机暂停；结束后自动恢复");
            button(fb, AJ_H - 260, "开始 USB 传书", true, MS_START);
            return;
    }
}

static void ms_enter(app_ctx_t* ctx) {
    enter_common(ctx);
    s_msv = ajie_usbmsc_active() ? MSV_ACTIVE : MSV_INTRO;
    memset(&s_ms, 0, sizeof(s_ms));
    if (s_msv == MSV_ACTIVE) ajie_usbmsc_status(&s_ms);
}

static void ms_stop_now(void) {
    if (!ajie_usbmsc_active()) return;
    ajie_usbmsc_stop();
    ajie_notify_post(AJ_NOTE_TRANSFER, "USB 传书已结束，书库已刷新");
}

static void ms_exit(app_ctx_t* ctx) {
    ms_stop_now();
    exit_common(ctx);
}

static app_redraw_t ms_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_msv == MSV_BUSY_START || s_msv == MSV_BUSY_STOP) return APP_REDRAW_NONE;
    if (common_back(ctx, ev) || ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ajie_guard_kid_on() || !ajie_usbmsc_supported()) return APP_REDRAW_NONE;
    switch (hit_find(ev)) {
        case MS_START: s_msv = MSV_BUSY_START; s_ms_busy_at = ctx->now_ms + 200; return APP_REDRAW_PAGE;
        case MS_STOP: s_msv = MSV_BUSY_STOP; s_ms_busy_at = ctx->now_ms + 200; return APP_REDRAW_PAGE;
        default: return APP_REDRAW_NONE;
    }
}

static app_redraw_t ms_tick(app_ctx_t* ctx) {
    // 本页独占 PMU：电源键短按 = 安全结束。/ This page holds the PMU: a power-key press ends safely.
    if (ctx->now_ms - s_ms_key_poll >= 300) {
        s_ms_key_poll = ctx->now_ms;
        const bool key = read_pico_pmu_ready() && read_pico_pmu_take_key_short();
        (void)read_pico_pmu_take_key_long();  // 本页不开电源菜单，长按也别留到离开后 / No power menu here; drop long presses
        if (key && s_msv == MSV_ACTIVE) {
            s_msv = MSV_BUSY_STOP;
            s_ms_busy_at = ctx->now_ms + 200;
            return APP_REDRAW_PAGE;
        }
    }
    if ((s_msv == MSV_BUSY_START || s_msv == MSV_BUSY_STOP) && ctx->now_ms >= s_ms_busy_at) {
        if (s_msv == MSV_BUSY_START) {
            const esp_err_t err = ajie_usbmsc_start();
            ajie_usbmsc_status(&s_ms);
            s_msv = err == ESP_OK ? MSV_ACTIVE : MSV_INTRO;
        } else {
            ms_stop_now();
            s_msv = MSV_DONE;
        }
        return APP_REDRAW_FULL;
    }
    if (s_msv == MSV_ACTIVE && ctx->now_ms - s_ms_poll >= 500) {
        s_ms_poll = ctx->now_ms;
        aj_msc_status_t st;
        ajie_usbmsc_status(&st);
        if (st.state != s_ms.state) { s_ms = st; return APP_REDRAW_PAGE; }
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_usbmsc = {
    .title = "USB 传书 USB",
    .detail = "AJie",
    .holds_pmu = true,
    .blocks_idle_sleep = true,
    .on_enter = ms_enter,
    .on_exit = ms_exit,
    .render = ms_render,
    .on_gesture = ms_gesture,
    .on_tick = ms_tick,
};

/* ====================================================================================
 * Calibre 无线连接 / Calibre wireless
 * ==================================================================================== */

enum { CL_STOP, CL_RETRY, CL_WIFI };
static aj_net_state_t s_cl_net;
static aj_cal_status_t s_cl;
static int64_t s_cl_poll;
static int s_cl_total;

static void cl_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    page_begin(fb, "Calibre", NULL);
    const int cy = AJ_BODY_TOP + 40;
    if (ajie_guard_kid_on()) { center_note(fb, cy, AJ_ICON_LOCK, "儿童模式下不可用", NULL); return; }
    if (s_cl_net == AJ_NET_NO_WIFI) {
        center_note(fb, cy, AJ_ICON_WIFI, "还没有连过 Wi-Fi", "先在「传书」里选择网络并输入密码");
        button(fb, AJ_H - 260, "去连接 Wi-Fi", true, CL_WIFI);
        return;
    }
    if (s_cl_net == AJ_NET_FAILED) {
        center_note(fb, cy, AJ_ICON_WIFI, "联网失败", NULL);
        button(fb, AJ_H - 260, "重试", true, CL_RETRY);
        return;
    }
    if (s_cl_net != AJ_NET_READY) { center_note(fb, cy, AJ_ICON_WIFI, "正在连接 Wi-Fi…", NULL); return; }
    const char* title;
    switch (s_cl.state) {
        case AJ_CAL_CONNECTING: title = "正在连接 Calibre…"; break;
        case AJ_CAL_CONNECTED: title = "已连接 Calibre"; break;
        case AJ_CAL_RECEIVING: title = "正在接收书…"; break;
        case AJ_CAL_FAILED: title = "连接失败"; break;
        default: title = "正在寻找 Calibre…"; break;
    }
    aj_icon(fb, (AJ_W - 64) / 2, cy, AJ_ICON_WIFI, 64, AJ_INK, AJ_WHITE);
    int y = aj_text_wrap_t(fb, AJ_MARGIN, cy + 96, AJ_W - 2 * AJ_MARGIN, AJ_PX_H2, AJ_PX_H2 + 12, title, 1, true, AJ_T_INK, 15) + 16;
    char line[160];
    if (s_cl.server[0] && s_cl.state >= AJ_CAL_CONNECTED) {
        snprintf(line, sizeof(line), "%s%s%s", s_cl.server, s_cl.library[0] ? " · 书库 " : "", s_cl.library);
        aj_text_fit_t(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
        y += AJ_PX_SMALL + 18;
    }
    if (s_cl.state == AJ_CAL_RECEIVING || s_cl.book[0]) {
        EpdRect c = { AJ_MARGIN, y + 10, AJ_W - 2 * AJ_MARGIN, 190 };
        aj_card(fb, c);
        if (s_cl.total_books > 1) snprintf(line, sizeof(line), "第 %d / %d 本", s_cl.this_book, s_cl.total_books);
        else snprintf(line, sizeof(line), "%s", s_cl.state == AJ_CAL_RECEIVING ? "正在接收" : "最近收到");
        aj_text_t(fb, c.x + 24, c.y + 18, AJ_PX_TINY, line, false, AJ_T_INK, 15);
        aj_text_fit_t(fb, c.x + 24, c.y + 56, c.width - 54, AJ_PX_BODY, s_cl.book, true, AJ_T_INK, 15);
        aj_progress(fb, (EpdRect){ c.x + 24, c.y + 120, c.width - 54, 22 }, s_cl.pct, AJ_LINE);
        y = c.y + c.height + 20;
    }
    snprintf(line, sizeof(line), "本次已收到 %d 本，存到书库根目录", s_cl_total);
    aj_text_t(fb, AJ_MARGIN, y + 10, AJ_PX_SMALL, line, true, AJ_T_INK, 15);
    y += AJ_PX_SMALL + 30;
    if (s_cl.msg[0]) y = aj_text_wrap_t(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, s_cl.msg, 2, true, AJ_T_INK, 15) + 10;
    aj_text_wrap_t(fb, AJ_MARGIN, y + 10, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                   "电脑上的 Calibre：点「连接/共享 → 启动无线设备连接」，设备会自动找到它；选中书点「发送到设备」。"
                   "Calibre 设了密码就在传书网页「系统功能」里填写，找不到时也可以在那里填 Calibre 的地址", 6, false, AJ_T_INK, 15);
    button(fb, AJ_H - 140, "断开并返回", false, CL_STOP);
}

static void cl_begin(void) {
    s_cl_net = ajie_session_begin();
    memset(&s_cl, 0, sizeof(s_cl));
}

static void cl_enter(app_ctx_t* ctx) {
    enter_common(ctx);
    s_cl_total = 0;
    s_cl_net = AJ_NET_OFF;
    memset(&s_cl, 0, sizeof(s_cl));
    if (!ajie_guard_kid_on()) cl_begin();
}

static void cl_exit(app_ctx_t* ctx) {
    ajie_calibre_stop();
    if (s_cl_net != AJ_NET_OFF) ajie_session_end();
    s_cl_net = AJ_NET_OFF;
    char m[96];
    s_cl_total += ajie_calibre_take_new();
    if (s_cl_total > 0) {
        snprintf(m, sizeof(m), "Calibre 传来 %d 本书", s_cl_total);
        ajie_notify_post(AJ_NOTE_TRANSFER, m);
        ajie_library_invalidate();
    }
    exit_common(ctx);
}

static app_redraw_t cl_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (common_back(ctx, ev) || ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    switch (hit_find(ev)) {
        case CL_STOP: ctx->request_return = true; break;
        case CL_WIFI: ctx->request_app = &app_ajie_transfer; break;
        case CL_RETRY: ajie_session_end(); cl_begin(); return APP_REDRAW_PAGE;
        default: break;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t cl_tick(app_ctx_t* ctx) {
    if (ajie_guard_kid_on() || ctx->now_ms - s_cl_poll < 500) return APP_REDRAW_NONE;
    s_cl_poll = ctx->now_ms;
    bool changed = false;
    if (s_cl_net == AJ_NET_CONNECTING || s_cl_net == AJ_NET_READY) {
        const aj_net_state_t n = ajie_session_poll();
        if (n != s_cl_net) { s_cl_net = n; changed = true; }
        if (n == AJ_NET_READY && !ajie_calibre_running()) {
            aj_cal_status_t st;
            ajie_calibre_status(&st);
            // 密码错就停在失败页，不自动重连。/ Stay on failure after a wrong password.
            if (st.state != AJ_CAL_FAILED) ajie_calibre_start();
        }
    }
    const int nb = ajie_calibre_take_new();
    if (nb > 0) { s_cl_total += nb; ajie_library_invalidate(); changed = true; }
    const int del = ajie_calibre_take_deletes();
    if (del > 0) {
        char m[96];
        snprintf(m, sizeof(m), "Calibre 请求删除 %d 本书：设备上没有删除，需要时在书架长按删除", del);
        ajie_notify_post(AJ_NOTE_TRANSFER, m);
    }
    aj_cal_status_t st;
    ajie_calibre_status(&st);
    if (st.state != s_cl.state || st.pct / 5 != s_cl.pct / 5 || st.received != s_cl.received || strcmp(st.msg, s_cl.msg) ||
        strcmp(st.book, s_cl.book)) {
        s_cl = st;
        changed = true;
    }
    return changed ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
}

const app_desc_t app_ajie_calibre = {
    .title = "Calibre",
    .detail = "AJie",
    .blocks_idle_sleep = true,
    .on_enter = cl_enter,
    .on_exit = cl_exit,
    .render = cl_render,
    .on_gesture = cl_gesture,
    .on_tick = cl_tick,
};
