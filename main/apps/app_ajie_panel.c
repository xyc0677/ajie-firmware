/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 下拉面板：从顶边往下滑打开。上面是深色时间卡片（时间、日期、电量），下面六个图标快捷键：
 * 整屏刷新、锁屏、书架、微信读书、传书、设置。往上滑或点空白处回到原来的页面。
 *
 * AJie pull-down panel, opened by a swipe down from the top edge. A dark time card (time,
 * date, battery) above six icon shortcuts: full refresh, lock, shelf, WeRead, transfer and
 * settings. Swipe up or tap empty space to return.
 *
 * 冻结：面板不自己保存来源页，只用 request_return 回去。
 * Frozen: The panel keeps no origin of its own; it returns via request_return.
 */
#include <stdio.h>

#include "ajie_common.h"
#include "ajie_guard.h"
#include "ajie_stats.h"
#include "ajie_sysx.h"
#include "ajie_ui.h"
#include "app.h"
#include "read_pico_pmu.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

// AJie 系统功能：磁贴由用户在「系统功能 · 下拉面板磁贴」里选（默认即原来的六个），目录和动作在 app_ajie_sysx.c；
// 超过六个时排三行、磁贴变矮。/ AJie system extras: tiles are chosen in System features (default: the original six);
// catalog and actions live in app_ajie_sysx.c. More than six use three shorter rows.
#define HERO_Y (AJ_STATUS_H + 12)
#define HERO_H 330
#define GRID_Y (HERO_Y + HERO_H + 36)
#define TILE_H (ajie_panel_tile_count() > 6 ? 150 : 190)

// AJie 儿童模式：受限入口要藏。/ AJie kid mode: restricted entries hide.
static bool tile_hidden(int i) { return ajie_panel_tile_hidden(i); }
static EpdRect s_avatar;  ///< 今日卡片右上的用户头像 / User avatar at the top right of today's card

static EpdRect tile_rect(int i) {
    const int gap = 22;
    const int w = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3;
    return (EpdRect){ AJ_MARGIN + (i % 3) * (w + gap), GRID_Y + (i / 3) * (TILE_H + gap), w, TILE_H };
}

static void panel_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, false);
    EpdRect hero = { AJ_MARGIN, HERO_Y, AJ_W - 2 * AJ_MARGIN, HERO_H };
    aj_round_fill(fb, hero, AJ_RADIUS + 12, AJ_INK);
    char t[16] = "--:--", d[48] = "联网后自动对时", b[32] = "";
    int y, mo, dd, wd, h, mi;
    if (aj_local_time(&y, &mo, &dd, &wd, &h, &mi)) {
        snprintf(t, sizeof(t), "%02d:%02d", h, mi);
        snprintf(d, sizeof(d), "%d年%d月%d日  星期%s", y, mo, dd, aj_wday_names[wd]);
    }
    bool chg = false;
    int pct = aj_battery_percent(&chg);
    if (pct >= 0) snprintf(b, sizeof(b), "%s %d%%", chg ? "正在充电" : "电量", pct);
    aj_text_center_t(fb, AJ_W / 2, hero.y + 46, AJ_PX_HERO, t, true, 15, 0);
    aj_text_center_t(fb, AJ_W / 2, hero.y + 46 + AJ_PX_HERO + 24, AJ_PX_BODY, d, false, 12, 0);
    aj_text_center_t(fb, AJ_W / 2, hero.y + 46 + AJ_PX_HERO + 24 + AJ_PX_BODY + 18, AJ_PX_SMALL, b, false, 10, 0);
    // AJie 通知中心：有通知时卡片底部提示条数，点时间卡片进通知页。/ AJie notifications: count at the card bottom; tap the card.
    if (ajie_notify_count() > 0) {
        char n[48];
        snprintf(n, sizeof(n), ajie_notify_unread() > 0 ? "%d 条新通知" : "%d 条通知", ajie_notify_unread() > 0 ? ajie_notify_unread() : ajie_notify_count());
        aj_text_right_t(fb, hero.x + hero.width - 30, hero.y + hero.height - 24 - AJ_PX_TINY, AJ_PX_TINY, n, true, 15, 0);
    }
    const int tiles = ajie_panel_tile_count();
    for (int i = 0; i < tiles; i++) {
        if (tile_hidden(i)) continue;
        int icon;
        char label[24];
        ajie_panel_tile_info(i, &icon, label, sizeof(label));
        aj_icon_tile(fb, tile_rect(i), (aj_icon_t)icon, label, false);
    }
    // 今日阅读：十格方块进度，满格即达标。/ Today's reading as ten block cells; all filled means the goal is met.
    aj_stats_t st;
    ajie_stats_get(&st);
    const int goal = st.goal_min > 0 ? st.goal_min : 30;
    const int y0 = tile_rect(tiles - 1).y + TILE_H + (tiles > 6 ? 24 : 44);
    EpdRect c = { AJ_MARGIN, y0, AJ_W - 2 * AJ_MARGIN, 190 };
    aj_card(fb, c);
    char line[64];
    snprintf(line, sizeof(line), "今日阅读 %d / %d 分钟", st.today_min, goal);
    aj_text_t(fb, c.x + 24, c.y + 22, AJ_PX_BODY, line, true, AJ_T_INK, 15);
    // 当前用户头像（方块字母），点开用户页。/ Current user's block-letter avatar; tap for the users page.
    s_avatar = (EpdRect){ c.x + c.width - 6 - 24 - 64, c.y + 14, 64, 64 };
    aj_fill(fb, s_avatar, AJ_INK);
    char av[2] = { ajie_guard_user_avatar(), 0 };
    aj_text_center_t(fb, s_avatar.x + 32, s_avatar.y + 12, AJ_PX_BODY, av, true, 15, 0);
    const int cells = 10, gap = 8, cw = (c.width - 6 - 48 - (cells - 1) * gap) / cells;
    const int filled = st.today_min >= goal ? cells : st.today_min * cells / goal;
    for (int i = 0; i < cells; i++) {
        EpdRect b = { c.x + 24 + i * (cw + gap), c.y + 82, cw, 40 };
        if (i < filled) aj_fill(fb, b, AJ_INK);
        else aj_round_stroke(fb, b, 0, 2, AJ_INK);
    }
    snprintf(line, sizeof(line), "连续 %d 天 · 累计 %lu 小时", st.streak, (unsigned long)(st.total_min / 60));
    aj_text_t(fb, c.x + 24, c.y + 136, AJ_PX_TINY, line, false, AJ_T_INK, 15);
    aj_round_fill(fb, (EpdRect){ AJ_W / 2 - 50, AJ_H - 60, 100, 10 }, 5, AJ_LINE);  // 收起把手 / close grip
}

static void panel_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (read_pico_pmu_ready()) read_pico_pmu_refresh();
}

static void panel_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t panel_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_U) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (s_avatar.width && ui_rect_hit(s_avatar, ev->x0, ev->y0)) { ajie_guard_open_users(ctx); return APP_REDRAW_NONE; }
    const int tiles = ajie_panel_tile_count();
    for (int i = 0; i < tiles; i++) {
        EpdRect r = tile_rect(i);
        if (tile_hidden(i) || !ui_rect_hit(r, ev->x0, ev->y0) || !ui_rect_hit(r, ev->x, ev->y)) continue;
        return ajie_panel_tile_activate(ctx, i) ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    }
    // AJie：点时间卡片打开通知中心。/ AJie: tapping the time card opens notifications.
    if (ev->y0 >= HERO_Y && ev->y0 < HERO_Y + HERO_H && ev->y >= HERO_Y && ev->y < HERO_Y + HERO_H) {
        ctx->request_app = &app_ajie_notify;
        return APP_REDRAW_NONE;
    }
    // 点时间卡片以外的空白处收起。/ Tap empty space outside the time card to close.
    if (ev->y0 > HERO_Y + HERO_H) ctx->request_return = true;
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_panel = {
    .title = "面板 Panel",
    .detail = "AJie",
    .on_enter = panel_enter,
    .on_exit = panel_exit,
    .render = panel_render,
    .on_gesture = panel_gesture,
};
