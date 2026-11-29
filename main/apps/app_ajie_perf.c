/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 性能页（关于本机 → 性能）：最近 32 次上屏的渲染 / 刷屏耗时，先给总的平均与最大，再按页面分组。
 * 数据来自 ajie_perf（主循环 render 打点 + display.c 推屏打点），只读、不刷屏以外的硬件。
 *
 * AJie performance page (About → Performance): render / push times of the last 32 presents, overall
 * average and maximum first, then grouped by page. Data comes from ajie_perf (render timing in the main loop
 * plus push timing in display.c); read-only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_perf.h"
#include "ajie_ui.h"
#include "app.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define GROUPS_MAX 7
#define PERF_ROW_H 92

typedef struct {
    const char* page;
    const char* mode;      ///< 最近一次的刷新类型 / latest refresh kind
    int n, rn;             ///< 条数、带渲染的条数 / records, records with a render
    uint32_t r_sum, r_max, p_sum, p_max;
} group_t;

static EpdRect s_clear;

static void add(group_t* g, const aj_perf_rec_t* r) {
    if (g->n == 0) g->mode = r->mode;
    g->n++;
    if (r->render_us) {
        g->rn++;
        g->r_sum += r->render_us;
        if (r->render_us > g->r_max) g->r_max = r->render_us;
    }
    g->p_sum += r->push_us;
    if (r->push_us > g->p_max) g->p_max = r->push_us;
}

// 一行两层：上面页面名，下面“渲染 平均/最大 · 刷屏 平均/最大 · 类型 ×次数”。
// Two-line row: page name on top, "render avg/max · push avg/max · kind ×count" below.
static int draw_group(uint8_t* fb, int y, const char* name, const group_t* g, bool last) {
    char line[128];
    aj_text_fit_t(fb, AJ_MARGIN, y + 10, AJ_W - 2 * AJ_MARGIN, AJ_PX_BODY, name, true, AJ_T_INK, 15);
    const unsigned ra = g->rn ? (unsigned)(g->r_sum / g->rn / 1000) : 0, rm = (unsigned)(g->r_max / 1000);
    const unsigned pa = g->n ? (unsigned)(g->p_sum / g->n / 1000) : 0, pm = (unsigned)(g->p_max / 1000);
    snprintf(line, sizeof(line), "渲染 %u / %u  ·  刷屏 %u / %u ms  ·  %s ×%d", ra, rm, pa, pm, g->mode ? g->mode : "-", g->n);
    aj_text_fit_t(fb, AJ_MARGIN, y + 52, AJ_W - 2 * AJ_MARGIN, AJ_PX_TINY, line, false, AJ_T_SUB, 15);
    if (!last) aj_hline(fb, AJ_MARGIN, y + PERF_ROW_H - 1, AJ_W - 2 * AJ_MARGIN, AJ_LINE);
    return y + PERF_ROW_H;
}

static void perf_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "性能", true, NULL);

    const int n = ajie_perf_count();
    group_t all = { 0 }, groups[GROUPS_MAX];
    int gn = 0;
    memset(groups, 0, sizeof(groups));
    for (int i = 0; i < n; i++) {
        aj_perf_rec_t r;
        if (!ajie_perf_get(i, &r)) continue;
        add(&all, &r);
        int k = 0;
        while (k < gn && groups[k].page != r.page) k++;
        if (k == gn && gn < GROUPS_MAX) groups[gn++].page = r.page;
        if (k < gn) add(&groups[k], &r);
    }

    char t[64];
    int y = AJ_BODY_TOP;
    snprintf(t, sizeof(t), "最近 %d 次上屏 · 平均 / 最大", n);
    y = aj_section(fb, y, t);
    if (n == 0) {
        aj_text_t(fb, AJ_MARGIN, y + 20, AJ_PX_BODY, "暂无记录", false, AJ_T_INK, 15);
        y += 80;
    } else {
        y = draw_group(fb, y, "全部", &all, false);
        y = aj_section(fb, y, "按页面（最新在前）");
        for (int k = 0; k < gn; k++) y = draw_group(fb, y, groups[k].page, &groups[k], k == gn - 1);
    }
    y += 16;
    s_clear = (EpdRect){ AJ_MARGIN, y, 240, 72 };
    aj_button(fb, s_clear, "清空记录", false);
}

static void perf_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
}

static void perf_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t perf_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) ctx->request_return = true;
    else if (ui_rect_hit(s_clear, ev->x0, ev->y0)) {
        ajie_perf_clear();
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_perf = {
    .title = "性能 Perf",
    .detail = "AJie",
    .on_enter = perf_enter,
    .on_exit = perf_exit,
    .render = perf_render,
    .on_gesture = perf_gesture,
};
