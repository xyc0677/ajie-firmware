/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 家居：Home Assistant 方块卡片网格（传感器大数字、开关黑白块、天气、日程），点开关切换（可二次确认），
 * 上下滑翻页。“信息屏”模式常驻显示：每 N 分钟联网刷新一次（整屏 GC16），其余时间浅睡省电，按电源键（或拿起）
 * 退出。地址、令牌、实体在传书网页里填。网络在工作任务里做，主循环只画图和读状态（结构同同步页）。
 * 信息屏的“刷新—睡眠”循环参考 ESPHome e-paper 仪表盘的 update_interval + 睡眠做法，代码为自写。
 *
 * AJie Home: a Home Assistant block-card grid (big sensor numbers, black/white switch blocks, weather,
 * calendar); tap a switch to toggle it (optionally confirmed), swipe up/down to page. "Info screen" mode
 * stays on: it refreshes over Wi-Fi every N minutes (full GC16) and light-sleeps in between; the power key
 * (or pickup) leaves it. Address, token and entities are set on the transfer page. Networking runs in a
 * worker; the loop only paints and reads state (same structure as the sync page). The refresh-then-sleep
 * cycle follows ESPHome e-paper dashboards (update_interval plus sleep); the code is written here.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_ha.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "epdiy.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "read_pico_pmu.h"
#include "sleep.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define GAP 20
#define CARD_H 200
#define HALF_W ((AJ_W - 2 * AJ_MARGIN - GAP) / 2)
#define GRID_TOP (AJ_BODY_TOP + 8)
#define GRID_BOTTOM (AJ_H - 150)
#define INFO_BOTTOM (AJ_H - 70)
#define BTN_Y (AJ_H - 128)
#define IDLE_NET_MS 60000
#define INFO_NET_MS 60000

typedef enum { V_GRID, V_NO_CFG, V_NO_WIFI, V_CONFIRM } view_t;
typedef enum { CMD_NONE = 0, CMD_FETCH, CMD_TOGGLE } cmd_t;
typedef enum { IS_OFF = 0, IS_FETCH, IS_SHOW, IS_SLEEP } info_t;

static view_t s_view;
static info_t s_info;
static int s_page, s_sel;
static char s_msg[96];
static volatile bool s_busy, s_dirty, s_quit, s_done;
static volatile esp_err_t s_err;
static bool s_net, s_ready, s_offline;
static cmd_t s_wait;
static int64_t s_net_ms, s_info_ms;
static TaskHandle_t s_task;
static QueueHandle_t s_queue;

#define HIT_MAX 16
static EpdRect s_hit[HIT_MAX];
static int s_hit_ent[HIT_MAX];
static int s_hit_n;

/* ---- 工作任务 / Worker ---- */

static void worker(void* arg) {
    (void)arg;
    while (!s_quit) {
        uint32_t m;
        if (xQueueReceive(s_queue, &m, pdMS_TO_TICKS(500)) != pdTRUE) continue;
        const cmd_t cmd = (cmd_t)(m & 0xff);
        s_busy = true;
        s_dirty = true;
        int n = 0;
        esp_err_t err = cmd == CMD_TOGGLE ? ajie_ha_toggle((int)(m >> 8)) : ajie_ha_fetch_all(&n, &s_quit);
        s_err = err;
        s_busy = false;
        s_done = true;
        s_dirty = true;
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static const char* err_text(esp_err_t err) {
    switch (err) {
        case ESP_OK: return "";
        case ESP_ERR_INVALID_STATE: return "令牌无效，请在传书网页重新填写";
        case ESP_ERR_NOT_SUPPORTED: return "还没设置 Home Assistant";
        case ESP_ERR_NOT_FOUND: return "没有找到这个实体";
        case ESP_ERR_NO_MEM: return "内存不足";
        case ESP_ERR_INVALID_RESPONSE: return "Home Assistant 返回了错误";
        default: return "连不上 Home Assistant";
    }
}

static void send(cmd_t c, int arg) {
    uint32_t m = (uint32_t)c | ((uint32_t)arg << 8);
    xQueueSend(s_queue, &m, 0);
}

// 需要联网时先连，连上再发。/ Connect first when needed, then send.
static void run(cmd_t c, int arg) {
    s_net_ms = esp_timer_get_time() / 1000;
    if (s_ready && s_task) { send(c, arg); return; }
    s_wait = c;
    s_sel = c == CMD_TOGGLE ? arg : s_sel;
    if (!s_net) {
        aj_net_state_t st = ajie_session_begin();
        if (st == AJ_NET_NO_WIFI) { s_wait = CMD_NONE; if (!s_info) s_view = V_NO_WIFI; s_offline = true; return; }
        if (st == AJ_NET_FAILED) { s_wait = CMD_NONE; ajie_session_end(); snprintf(s_msg, sizeof(s_msg), "无法启动 Wi-Fi"); s_offline = true; return; }
        s_net = true;
    }
    s_busy = true;
}

static void net_end(void) {
    if (s_net) ajie_session_end();
    s_net = s_ready = false;
}

/* ---- 卡片布局 / Card layout ---- */

static bool wide(const aj_ha_entity_t* e) { return e->kind == AJ_HA_WEATHER || e->kind == AJ_HA_CALENDAR; }

// 按顺序排卡：半宽两两一行，天气和日程独占一行；返回第 page 页能放下的项，写进 rects / ids。
// Lay out cards in order: half width in pairs, weather and calendar take a row; fills page `page`.
static int layout(int page, int bottom, EpdRect* rects, int* ids, int cap, int* pages_out) {
    const int n = ajie_ha_count();
    int pg = 0, y = GRID_TOP, col = 0, got = 0;
    aj_ha_entity_t e;
    for (int i = 0; i < n; i++) {
        if (!ajie_ha_entity(i, &e)) break;
        const bool w = wide(&e);
        if (w && col) { y += CARD_H + GAP; col = 0; }
        if (y + CARD_H > bottom) { pg++; y = GRID_TOP; col = 0; }
        EpdRect r = w ? (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, CARD_H }
                      : (EpdRect){ AJ_MARGIN + col * (HALF_W + GAP), y, HALF_W, CARD_H };
        if (pg == page && got < cap) { rects[got] = r; ids[got] = i; got++; }
        if (w || col) { y += CARD_H + GAP; col = 0; }
        else col = 1;
    }
    if (pages_out) *pages_out = pg + 1;
    return got;
}

static void big_value(uint8_t* fb, int x, int y, int w, const char* v, const char* unit) {
    int px = 96;
    while (px > 48 && aj_text_w(px, v, true) + (unit[0] ? aj_text_w(AJ_PX_BODY, unit, false) + 10 : 0) > w) px -= 8;
    aj_text_t(fb, x, y, px, v, true, AJ_T_INK, 15);
    if (unit[0]) aj_text_t(fb, x + aj_text_w(px, v, true) + 10, y + px - AJ_PX_BODY - 8, AJ_PX_BODY, unit, false, AJ_T_INK, 15);
}

static bool unavailable(const aj_ha_state_t* st) {
    return !strcmp(st->state, "unavailable") || !strcmp(st->state, "unknown");
}

static void draw_card(uint8_t* fb, EpdRect r, int i) {
    aj_ha_entity_t e;
    aj_ha_state_t st;
    if (!ajie_ha_entity(i, &e)) return;
    const bool ok = ajie_ha_state(i, &st);
    aj_card(fb, r);
    const int x = r.x + 22, w = r.width - 44;
    const char* name = e.name[0] ? e.name : ok && st.extra[0] && e.kind != AJ_HA_CALENDAR ? st.extra : e.id;
    aj_text_fit_t(fb, x, r.y + 18, w, AJ_PX_SMALL, name, true, AJ_T_INK, 15);
    if (!ok || unavailable(&st)) {
        aj_text_t(fb, x, r.y + 92, AJ_PX_H2, ok ? "不可用" : "—", true, AJ_T_INK, 15);
        return;
    }
    switch (e.kind) {
        case AJ_HA_SWITCH: {
            const bool on = ajie_ha_is_on(st.state);
            // 开 = 实心黑块白字，关 = 粗黑框。/ On = solid black block, off = thick black frame.
            EpdRect b = { x, r.y + 76, w, 96 };
            aj_fill(fb, b, AJ_INK);
            if (!on) aj_fill(fb, (EpdRect){ b.x + 6, b.y + 6, b.width - 12, b.height - 12 }, AJ_WHITE);
            aj_text_center_t(fb, b.x + b.width / 2, b.y + (b.height - AJ_PX_H2) / 2 - 4, AJ_PX_H2, on ? "开" : "关", true,
                             on ? 15 : AJ_T_INK, on ? 0 : 15);
            break;
        }
        case AJ_HA_WEATHER: {
            char t[24];
            snprintf(t, sizeof(t), "%s°", st.temp[0] ? st.temp : "—");
            aj_text_t(fb, x, r.y + 62, 96, t, true, AJ_T_INK, 15);
            const int cx = x + aj_text_w(96, t, true) + 18;
            aj_text_t(fb, cx, r.y + 70, AJ_PX_H2, ajie_ha_cond_text(st.state), true, AJ_T_INK, 15);
            if (st.hum[0]) {
                char h[24];
                snprintf(h, sizeof(h), "湿度 %s%%", st.hum);
                aj_text_t(fb, cx, r.y + 124, AJ_PX_SMALL, h, false, AJ_T_INK, 15);
            }
            // 右侧三天预报，竖线分隔。/ Three-day forecast on the right, split by rules.
            const int fw = 92, fx0 = r.x + r.width - 22 - st.fc_n * fw;
            for (int k = 0; k < st.fc_n; k++) {
                const int fx = fx0 + k * fw;
                aj_fill(fb, (EpdRect){ fx, r.y + 64, 3, 116 }, AJ_INK);
                char d[16], tt[24];
                snprintf(d, sizeof(d), "周%s", aj_wday_names[st.fc[k].wday % 7]);
                snprintf(tt, sizeof(tt), "%d/%d°", st.fc[k].hi, st.fc[k].lo);
                aj_text_center_t(fb, fx + fw / 2 + 2, r.y + 66, AJ_PX_TINY, d, true, AJ_T_INK, 15);
                aj_text_center_t(fb, fx + fw / 2 + 2, r.y + 102, AJ_PX_TINY, ajie_ha_cond_text(st.fc[k].cond), false, AJ_T_INK, 15);
                aj_text_center_t(fb, fx + fw / 2 + 2, r.y + 140, AJ_PX_TINY, tt, false, AJ_T_INK, 15);
            }
            break;
        }
        case AJ_HA_CALENDAR:
            aj_text_fit_t(fb, x, r.y + 70, w, AJ_PX_H2, st.state[0] ? st.state : "近期没有日程", true, AJ_T_INK, 15);
            if (st.extra[0]) {
                aj_fill(fb, (EpdRect){ x, r.y + 134, 8, 40 }, AJ_INK);
                aj_text_t(fb, x + 22, r.y + 136, AJ_PX_BODY, st.extra, false, AJ_T_INK, 15);
            }
            break;
        default:
            big_value(fb, x, r.y + 72, w, st.state, st.unit);
            break;
    }
}

static void center_note(uint8_t* fb, aj_icon_t icon, const char* title, const char* sub) {
    const int cy = AJ_H / 2 - 220;
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_INK, AJ_WHITE);
    aj_text_wrap_t(fb, AJ_MARGIN, cy + 96, AJ_W - 2 * AJ_MARGIN, AJ_PX_H2, AJ_PX_H2 + 12, title, 3, true, AJ_T_INK, 15);
    if (sub) aj_text_wrap_t(fb, AJ_MARGIN, cy + 220, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, sub, 4, false, AJ_T_INK, 15);
}

static EpdRect btn(int i) {
    const int w = (AJ_W - 2 * AJ_MARGIN - GAP) / 2;
    return (EpdRect){ AJ_MARGIN + i * (w + GAP), BTN_Y, w, 88 };
}

static EpdRect dlg_rect(void) { return (EpdRect){ AJ_MARGIN, AJ_H / 2 - 210, AJ_W - 2 * AJ_MARGIN, 400 }; }
static EpdRect dlg_btn(int i) {
    const EpdRect d = dlg_rect();
    const int w = (d.width - 3 * 32) / 2;
    return (EpdRect){ d.x + 32 + i * (w + 32), d.y + d.height - 32 - 88, w, 88 };
}

static void render_grid(uint8_t* fb, bool info) {
    EpdRect rects[HIT_MAX];
    int ids[HIT_MAX], pages = 1;
    const int n = layout(info ? 0 : s_page, info ? INFO_BOTTOM : GRID_BOTTOM, rects, ids, HIT_MAX, &pages);
    if (!info && s_page >= pages) { s_page = pages - 1; render_grid(fb, info); return; }
    for (int k = 0; k < n; k++) {
        draw_card(fb, rects[k], ids[k]);
        if (s_hit_n < HIT_MAX) { s_hit[s_hit_n] = rects[k]; s_hit_ent[s_hit_n] = ids[k]; s_hit_n++; }
    }
    char t[8], line[96];
    ajie_ha_updated(t, sizeof(t));
    if (info) {
        snprintf(line, sizeof(line), "%s更新 %s · 每 %d 分钟刷新 · 按电源键退出", s_offline ? "离线 · " : "", t[0] ? t : "--:--",
                 ajie_ha_interval_min());
        aj_text_center_t(fb, AJ_W / 2, AJ_H - 52, AJ_PX_TINY, line, false, AJ_T_INK, 15);
        return;
    }
    if (pages > 1) aj_dots(fb, AJ_W / 2, BTN_Y - 26, pages, s_page);
    aj_button(fb, btn(0), s_busy ? "刷新中…" : "刷新", false);
    aj_button(fb, btn(1), "信息屏", true);
}

static void ha_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    s_hit_n = 0;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char right[100] = "";
    if (s_info == IS_OFF) {
        char t[8];
        ajie_ha_updated(t, sizeof(t));
        if (s_busy) snprintf(right, sizeof(right), "正在刷新…");
        else if (s_msg[0]) snprintf(right, sizeof(right), "%s", s_msg);
        else if (t[0]) snprintf(right, sizeof(right), "更新 %s", t);
    }
    aj_header(fb, "家居", s_info == IS_OFF, right[0] ? right : NULL);
    if (s_info != IS_OFF) { render_grid(fb, true); return; }
    switch (s_view) {
        case V_NO_CFG:
            center_note(fb, AJ_ICON_HOME, "还没连接 Home Assistant",
                        "打开「传书」，在网页「设备」里填写 Home Assistant 地址、长期访问令牌，并添加要显示的实体");
            aj_button(fb, btn(1), "去传书", true);
            s_hit[0] = btn(1); s_hit_ent[0] = -2; s_hit_n = 1;
            return;
        case V_NO_WIFI:
            center_note(fb, AJ_ICON_WIFI, "还没有连过 Wi-Fi", "先在「传书」里选择网络并输入密码");
            aj_button(fb, btn(1), "去连接 Wi-Fi", true);
            s_hit[0] = btn(1); s_hit_ent[0] = -3; s_hit_n = 1;
            return;
        default: break;
    }
    render_grid(fb, false);
    if (s_view == V_CONFIRM) {
        aj_ha_entity_t e;
        aj_ha_state_t st;
        if (!ajie_ha_entity(s_sel, &e)) { s_view = V_GRID; return; }
        const bool ok = ajie_ha_state(s_sel, &st);
        EpdRect d = dlg_rect();
        aj_fill(fb, (EpdRect){ d.x - 12, d.y - 12, d.width + 24, d.height + 24 }, AJ_WHITE);
        aj_card(fb, d);
        char t[96];
        snprintf(t, sizeof(t), "切换「%s」？", e.name[0] ? e.name : e.id);
        aj_text_wrap_t(fb, d.x + 32, d.y + 40, d.width - 64, AJ_PX_H2, AJ_PX_H2 + 10, t, 2, true, AJ_T_INK, 15);
        snprintf(t, sizeof(t), "现在是%s", ok ? (ajie_ha_is_on(st.state) ? "开" : "关") : "未知");
        aj_text_t(fb, d.x + 32, d.y + 170, AJ_PX_BODY, t, false, AJ_T_INK, 15);
        aj_button(fb, dlg_btn(0), "取消", false);
        aj_button(fb, dlg_btn(1), "切换", true);
    }
}

/* ---- 生命周期 / Lifecycle ---- */

static void pick_view(void) {
    s_view = ajie_ha_configured() && ajie_ha_count() > 0 ? V_GRID : V_NO_CFG;
}

static void ha_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_queue) s_queue = xQueueCreate(4, sizeof(uint32_t));
    s_quit = s_busy = s_done = false;
    s_net = s_ready = s_offline = false;
    s_wait = CMD_NONE;
    s_info = IS_OFF;
    s_msg[0] = 0;
    s_page = 0;
    pick_view();
    if (s_view == V_GRID) run(CMD_FETCH, 0);  // 进页先刷新一次 / Refresh once on entry
}

static void ha_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    s_quit = true;
    for (int i = 0; i < 200 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_queue) xQueueReset(s_queue);
    net_end();
    s_info = IS_OFF;
}

// 浅睡到下次刷新；按键或拿起醒来就退出信息屏。/ Light-sleep until the next refresh; a key or pickup leaves info mode.
static app_redraw_t info_sleep(app_ctx_t* ctx) {
    net_end();
    epd_poweroff();
    app_light_sleep_set_timer((int64_t)ajie_ha_interval_min() * 60 * 1000);
    app_wake_source_t wake = app_light_sleep_wait(ctx->acc);
    read_pico_pmu_drain_events();
    app_lock_ignore_for(APP_LOCK_IGNORE_BOOT_MS);
    ctx->now_ms = esp_timer_get_time() / 1000;
    ctx->consumed = true;
    if (wake == APP_WAKE_TIMER) {
        s_info = IS_FETCH;
        s_info_ms = ctx->now_ms;
        s_done = false;
        s_offline = false;
        run(CMD_FETCH, 0);
        return APP_REDRAW_NONE;
    }
    s_info = IS_OFF;
    s_msg[0] = 0;
    return APP_REDRAW_CLEAN;
}

static app_redraw_t ha_tick(app_ctx_t* ctx) {
    if (s_net && !s_ready) {
        aj_net_state_t st = ajie_session_poll();
        if (st == AJ_NET_READY) {
            s_ready = true;
            if (!s_task && xTaskCreatePinnedToCore(worker, "ajie_ha", 8192, NULL, 4, &s_task, 1) != pdPASS) {
                s_task = NULL;
                s_busy = false;
                snprintf(s_msg, sizeof(s_msg), "内存不足");
                return APP_REDRAW_PAGE;
            }
            if (s_wait != CMD_NONE) { send(s_wait, s_sel); s_wait = CMD_NONE; }
        } else if (st == AJ_NET_FAILED) {
            net_end();
            s_wait = CMD_NONE;
            s_busy = false;
            s_offline = true;
            snprintf(s_msg, sizeof(s_msg), "连不上 Wi-Fi");
            if (s_info == IS_FETCH) s_done = true;
            else return APP_REDRAW_PAGE;
        }
    } else if (s_net) ajie_session_poll();
    if (s_info != IS_OFF) {
        switch (s_info) {
            case IS_FETCH:
                // 拿到结果、没有 Wi-Fi 或超时都先上屏再睡。/ Show whatever we have, then sleep.
                if (s_done || !s_net || ctx->now_ms - s_info_ms > INFO_NET_MS) {
                    if (s_done && s_err != ESP_OK) s_offline = true;
                    if (!s_done) s_offline = true;
                    net_end();
                    s_info = IS_SHOW;
                }
                return APP_REDRAW_NONE;
            case IS_SHOW:
                s_info = IS_SLEEP;
                return APP_REDRAW_CLEAN;
            case IS_SLEEP:
                if (s_task && s_busy) return APP_REDRAW_NONE;
                return info_sleep(ctx);
            default: return APP_REDRAW_NONE;
        }
    }
    if (s_done) {
        s_done = false;
        snprintf(s_msg, sizeof(s_msg), "%s", err_text(s_err));
        s_offline = s_err != ESP_OK;
    }
    // 闲了一分钟就断网省电，下次点按再连。/ Drop Wi-Fi after a minute idle; reconnect on the next tap.
    if (s_net && !s_busy && ctx->now_ms - s_net_ms > IDLE_NET_MS) net_end();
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

static void start_info(app_ctx_t* ctx) {
    s_info = IS_FETCH;
    s_info_ms = ctx->now_ms;
    s_done = false;
    s_offline = false;
    s_msg[0] = 0;
    if (s_busy) return;  // 正在刷新，等它完成 / A refresh is running; wait for it
    run(CMD_FETCH, 0);
    if (!s_net) s_done = true;  // 没有 Wi-Fi：显示缓存 / No Wi-Fi: show the cache
}

static app_redraw_t ha_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_info != IS_OFF) return APP_REDRAW_NONE;  // 信息屏只认电源键 / Info mode only listens to the power key
    if (s_view == V_GRID && (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D)) {
        int pages = 1;
        EpdRect rr[1];
        int ii[1];
        layout(0, GRID_BOTTOM, rr, ii, 0, &pages);
        const int next = s_page + (ev->type == UI_GESTURE_SWIPE_U ? 1 : -1);
        if (next < 0 || next >= pages) return APP_REDRAW_NONE;
        s_page = next;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    if (s_view == V_CONFIRM) {
        if (ui_rect_hit(dlg_btn(1), x, y)) { s_view = V_GRID; run(CMD_TOGGLE, s_sel); return APP_REDRAW_PAGE; }
        if (ui_rect_hit(dlg_btn(0), x, y) || !ui_rect_hit(dlg_rect(), x, y)) { s_view = V_GRID; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ui_rect_hit(aj_header_back_rect(), x, y)) {
        if (s_view == V_NO_WIFI) { pick_view(); return APP_REDRAW_PAGE; }
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    const int h = hit_at(x, y);
    if (h >= 0 && s_hit_ent[h] == -2) { ctx->request_app = &app_ajie_transfer; return APP_REDRAW_NONE; }
    if (h >= 0 && s_hit_ent[h] == -3) { app_transfer_open_wifi_setup(); ctx->request_app = &app_transfer; return APP_REDRAW_NONE; }
    if (s_view != V_GRID) return APP_REDRAW_NONE;
    if (ui_rect_hit(btn(0), x, y)) {
        if (s_busy) return APP_REDRAW_NONE;
        s_msg[0] = 0;
        run(CMD_FETCH, 0);
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(btn(1), x, y)) { start_info(ctx); return APP_REDRAW_NONE; }
    if (h < 0 || s_busy) return APP_REDRAW_NONE;
    aj_ha_entity_t e;
    if (!ajie_ha_entity(s_hit_ent[h], &e) || e.kind != AJ_HA_SWITCH) return APP_REDRAW_NONE;
    s_sel = s_hit_ent[h];
    if (ajie_ha_confirm()) { s_view = V_CONFIRM; return APP_REDRAW_PAGE; }
    run(CMD_TOGGLE, s_sel);
    return APP_REDRAW_PAGE;
}

const app_desc_t app_ajie_ha = {
    .title = "家居 Home",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = ha_enter,
    .on_exit = ha_exit,
    .render = ha_render,
    .on_gesture = ha_gesture,
    .on_tick = ha_tick,
};
