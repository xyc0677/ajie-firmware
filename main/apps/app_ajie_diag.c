/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 诊断与恢复页（安全模式时开机直接进这里）和固件更新页。
 *   - 诊断：最近崩溃、NVS 余量、固件确认状态；按钮“恢复正常”（安全模式）、“导出日志”、“恢复默认设置”（点两次）。
 *   - 固件更新：发现新版本 → 版本号、发布日期、可上下翻页的更新说明 → “立即更新 / 暂不更新 / 跳过此版本”；立即更新会先
 *     出确认页（不要断电、失败自动保留旧固件），电量低于 30% 且没接电源时拒绝；下载时显示阶段与进度，下载程序阶段可取消。
 *
 * AJie diagnostics and recovery page (safe mode boots straight into it) and the firmware update page.
 *   - Diagnostics: latest crash, NVS headroom, firmware confirmation; buttons "Back to normal" (safe mode),
 *     "Export logs" and "Restore defaults" (tap twice).
 *   - Firmware update: a new version shows its number, date and pageable release notes with "Update now / Later /
 *     Skip this version"; Update now opens a confirm page (keep power on, the old firmware survives a failure), refuses
 *     below 30% battery without power, and shows phase and progress; the app download phase can be cancelled.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_i18n.h"
#include "ajie_common.h"
#include "ajie_reliability.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "ajie_update.h"
#include "app.h"
#include "app_registry.h"
#include "esp_app_desc.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define BTN_H 92
#define BTN_GAP 22

/* ================= 诊断与恢复 / Diagnostics ================= */

enum { B_NORMAL, B_EXPORT, B_RESET, B_HOME, B_COUNT };
static EpdRect s_btn[B_COUNT];
static char s_msg[64];
static bool s_reset_armed;

static void safe_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    const bool safe = ajie_rel_safe_mode();
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, safe ? "安全模式" : "诊断与恢复", true, NULL);
    memset(s_btn, 0, sizeof(s_btn));
    int y = AJ_BODY_TOP + 8;
    char v[64];
    if (safe) {
        const EpdRect card = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 250 };
        aj_card_dark(fb, card);
        snprintf(v, sizeof(v), "检测到连续 %d 次异常重启", ajie_rel_crash_count());
        aj_text_t(fb, card.x + 30, card.y + 28, AJ_PX_H2, v, true, 15, 0);
        aj_text_wrap_t(fb, card.x + 30, card.y + 94, card.width - 70, AJ_PX_SMALL, AJ_PX_SMALL + 12,
                       "这次开机没有自动联网，也没有打开上次的书，界面用内置字体。问题解决后点“恢复正常”重启。", 4,
                       false, 15, 0);
        y += card.height + 12;
    }
    y = aj_section(fb, y, "状态");
    if (!ajie_rel_last_crash(v, sizeof(v))) snprintf(v, sizeof(v), "无");
    y = aj_list_row(fb, y, AJ_ICON_INFO, "最近崩溃", v, false, false, NULL);
    const int nvs = ajie_rel_nvs_free_pct();
    if (nvs >= 0) snprintf(v, sizeof(v), nvs < 15 ? "剩余 %d%%（紧张）" : "剩余 %d%%", nvs);
    else snprintf(v, sizeof(v), "—");
    y = aj_list_row(fb, y, AJ_ICON_STORAGE, "设置存储空间", v, false, false, NULL);
    snprintf(v, sizeof(v), "%s · %s", esp_app_get_description()->version, ajie_rel_ota_pending() ? "试用中" : "已确认");
    y = aj_list_row(fb, y, AJ_ICON_CHECK, "固件", v, false, true, NULL);

    y += 24;
    const int w = AJ_W - 2 * AJ_MARGIN;
    if (safe) {
        s_btn[B_NORMAL] = (EpdRect){ AJ_MARGIN, y, w, BTN_H };
        aj_button(fb, s_btn[B_NORMAL], "恢复正常（重启）", true);
        y += BTN_H + BTN_GAP;
    }
    const int half = (w - BTN_GAP) / 2;
    s_btn[B_EXPORT] = (EpdRect){ AJ_MARGIN, y, half, BTN_H };
    s_btn[B_RESET] = (EpdRect){ AJ_MARGIN + half + BTN_GAP, y, half, BTN_H };
    aj_button(fb, s_btn[B_EXPORT], "导出日志", !safe);
    aj_button(fb, s_btn[B_RESET], s_reset_armed ? "再点一次确认" : "恢复默认设置", false);
    y += BTN_H + BTN_GAP;
    if (safe) {
        s_btn[B_HOME] = (EpdRect){ AJ_MARGIN, y, w, BTN_H };
        aj_button(fb, s_btn[B_HOME], "进入首页", false);
        y += BTN_H + BTN_GAP;
    }
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, y + 10, AJ_PX_SMALL, s_msg, false, AJ_T_INK, 15);
    aj_text_center_t(fb, AJ_W / 2, AJ_H - 64, AJ_PX_TINY, "崩溃报告和日志在 TF 卡 .ajie/crash，传书网页“设备”页可下载", false,
                     AJ_T_HINT, 15);
}

static void safe_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_msg[0] = 0;
    s_reset_armed = false;
}

static void safe_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t safe_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    int hit = -1;
    for (int i = 0; i < B_COUNT; i++) if (s_btn[i].width && ui_rect_hit(s_btn[i], ev->x0, ev->y0)) hit = i;
    if (hit != B_RESET) s_reset_armed = false;
    switch (hit) {
        case B_NORMAL: ajie_rel_exit_safe_mode(); return APP_REDRAW_NONE;  // 不返回 / Does not return
        case B_EXPORT: ajie_rel_export_logs(s_msg, sizeof(s_msg)); return APP_REDRAW_PAGE;
        case B_RESET:
            if (!s_reset_armed) { s_reset_armed = true; return APP_REDRAW_PAGE; }
            s_reset_armed = false;
            ajie_rel_restore_defaults();
            snprintf(s_msg, sizeof(s_msg), "已恢复默认设置（书、进度、账号不动）");
            return APP_REDRAW_FULL;
        case B_HOME: ctx->request_app = app_home_page(); return APP_REDRAW_NONE;
        default: return APP_REDRAW_NONE;
    }
}

const app_desc_t app_ajie_safe = {
    .title = "诊断与恢复 Diagnostics",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = safe_enter,
    .on_exit = safe_exit,
    .render = safe_render,
    .on_gesture = safe_gesture,
};

/* ================= 固件更新 / Firmware update ================= */

typedef enum { NEXT_NONE, NEXT_CHECK, NEXT_INSTALL } next_t;
enum { ACT_CHECK = 1, ACT_INSTALL, ACT_CONFIRM, ACT_BACK, ACT_LATER, ACT_SKIP, ACT_CANCEL, ACT_OK };
#define UB_MAX 3
static EpdRect s_ub[UB_MAX];
static int s_ub_act[UB_MAX];
static int s_nub;
static bool s_net_own, s_confirm;
static next_t s_next;
static aj_net_state_t s_net;
static aj_upd_status_t s_shown;
static char s_umsg[64];
static int s_note_page, s_note_pages = 1;
static char s_note_ver[24];

static void url_host(char* out, size_t n) {
    const char* u = ajie_update_url();
    const char* p = strstr(u, "://");
    p = p ? p + 3 : u;
    size_t i = 0;
    while (p[i] && p[i] != '/' && i + 1 < n) { out[i] = p[i]; i++; }
    out[i] = 0;
}

static void add_btn(uint8_t* fb, EpdRect r, const char* label, bool primary, int act) {
    aj_button(fb, r, label, primary);
    if (s_nub < UB_MAX) { s_ub[s_nub] = r; s_ub_act[s_nub] = act; s_nub++; }
}

/* ---- 更新说明分页 / Release notes paging ---- */
#define NOTE_PX AJ_PX_SMALL
#define NOTE_LH (AJ_PX_SMALL + 14)
#define NOTE_GAP 12
#define NOTE_MAX_ITEMS 64
#define NOTE_MAX_PAGES 16

typedef struct { const char* s; int len; int lines; } note_item_t;

// 估算一条要折几行：汉字算 1 个单位、ASCII 算 0.55，每行按宽度/字号留 5% 余量。/ Estimate wrapped lines: CJK 1 unit, ASCII 0.55, 5% slack per line.
static int est_lines(const char* s, int len, int width) {
    int units100 = 0;
    for (int i = 0; i < len;) {
        const unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        units100 += c < 0x80 ? 55 : 100;
        i += n;
    }
    const int per_line100 = (width * 95 / NOTE_PX);  // 每行能放的单位 ×1（再 ×100 比较）/ units per line
    if (per_line100 <= 0) return 1;
    const int lines = (units100 + per_line100 - 1) / per_line100;
    return lines < 1 ? 1 : lines;
}

static int note_items(const char* notes, note_item_t* it, int width) {
    int n = 0;
    const char* p = notes;
    while (*p && n < NOTE_MAX_ITEMS) {
        const char* e = strchr(p, '\n');
        int len = e ? (int)(e - p) : (int)strlen(p);
        while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == ' ')) len--;
        if (len > 0) {
            it[n].s = p;
            it[n].len = len > 250 ? 250 : len;
            it[n].lines = est_lines(p, it[n].len, width);
            n++;
        }
        if (!e) break;
        p = e + 1;
    }
    return n;
}

// 在 [top, bottom) 里画第 page 页说明；返回总页数。/ Draw page `page` of the notes in [top, bottom); returns the page count.
static int draw_notes(uint8_t* fb, int x, int top, int bottom, int width, int page) {
    note_item_t it[NOTE_MAX_ITEMS];
    const char* notes = ajie_update_notes();
    if (!notes[0]) {
        aj_text_wrap_t(fb, x, top, width, NOTE_PX, NOTE_LH, "这个版本没有写更新说明。", 2, false, AJ_T_INK, 15);
        return 1;
    }
    const int n = note_items(notes, it, width);
    int start[NOTE_MAX_PAGES + 1] = { 0 };
    int pages = 0, used = 0;
    for (int i = 0; i < n; i++) {
        int h = it[i].lines * NOTE_LH + NOTE_GAP;
        if (i > start[pages] && used + h > bottom - top) {
            if (pages + 1 >= NOTE_MAX_PAGES) break;
            start[++pages] = i;
            used = 0;
        }
        used += h;
    }
    pages++;
    start[pages] = n;
    if (page >= pages) page = pages - 1;
    if (page < 0) page = 0;
    int y = top;
    for (int i = start[page]; i < start[page + 1]; i++) {
        char buf[256];
        memcpy(buf, it[i].s, it[i].len);
        buf[it[i].len] = 0;
        y = aj_text_wrap_t(fb, x, y, width, NOTE_PX, NOTE_LH, buf, it[i].lines + 1, false, AJ_T_INK, 15);
        y += NOTE_GAP;
    }
    return pages;
}

static void upd_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    aj_upd_status_t st;
    ajie_update_status(&st);
    s_shown = st;
    s_nub = 0;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    const bool newer = st.state == AJ_UPD_AVAILABLE || st.state == AJ_UPD_INCOMPATIBLE;
    aj_header(fb, newer || st.state == AJ_UPD_INSTALLING ? "发现新版本" : "固件更新", true, NULL);
    if (strcmp(s_note_ver, st.version)) { snprintf(s_note_ver, sizeof(s_note_ver), "%s", st.version); s_note_page = 0; }
    const int w = AJ_W - 2 * AJ_MARGIN;
    int y = AJ_BODY_TOP + 8;
    const EpdRect card = { AJ_MARGIN, y, w, 150 };
    aj_card_dark(fb, card);
    char v[96], host[48];
    snprintf(v, sizeof(v), aj_tr("当前版本 %s"), esp_app_get_description()->version);
    aj_text_t(fb, card.x + 30, card.y + 22, AJ_PX_H2, v, true, 15, 0);
    url_host(host, sizeof(host));
    if (host[0]) snprintf(v, sizeof(v), aj_tr("更新源 %s"), host);
    else snprintf(v, sizeof(v), "还没有设置更新清单地址");
    aj_text_fit_t(fb, card.x + 30, card.y + 88, card.width - 70, AJ_PX_SMALL, v, false, 15, 0);
    y += card.height + 26;

    const int bh = BTN_H;
    const int row2 = AJ_H - 40 - bh;
    const int row1 = row2 - 20 - bh;
    const int half = (w - 20) / 2;
    const char* line = NULL;
    switch (st.state) {
        case AJ_UPD_CHECKING: line = "正在检查更新…"; break;
        case AJ_UPD_LATEST: line = "已是最新版本"; break;
        case AJ_UPD_FAILED: case AJ_UPD_INCOMPATIBLE: case AJ_UPD_DONE: case AJ_UPD_INSTALLING: line = st.msg; break;
        default:
            if (s_next != NEXT_NONE) line = s_net == AJ_NET_NO_WIFI ? "还没有连过 Wi-Fi，先在“传书”里连接" : "正在连接 Wi-Fi…";
            break;
    }
    if (s_umsg[0]) line = s_umsg;
    const bool boot_note = ajie_update_bootloader_changed() && (st.state == AJ_UPD_AVAILABLE || st.state == AJ_UPD_INCOMPATIBLE);
    if (boot_note && !(line && line[0])) line = "引导程序有更新，需用网页安装重刷";

    if (st.state == AJ_UPD_AVAILABLE && s_confirm) {
        // 确认页：把风险和注意事项摆清楚再开始。/ Confirm page: state the risks and cautions before starting.
        snprintf(v, sizeof(v), aj_tr("确认升级到 v%s"), st.version);
        y = aj_text_wrap_t(fb, AJ_MARGIN, y, w, AJ_PX_H2, AJ_PX_H2 + 12, v, 2, true, AJ_T_INK, 15) + 16;
        const char* tips[5] = {
            "· 约需 2 到 5 分钟，看网速。",
            "· 全程保持通电和 Wi-Fi，不要关机，也不要离开本页。",
            "· 校验通过才会切换；中途失败或新固件起不来，会自动回到现在的版本。",
            "· 你的书、阅读进度和设置不会被清掉。",
            st.need_assets ? "· 这次还会更新内置字体等资源，升级完自动重启。" : "· 升级完自动重启。",
        };
        for (int i = 0; i < 5; i++) y = aj_text_wrap_t(fb, AJ_MARGIN, y, w, AJ_PX_BODY, AJ_PX_BODY + 14, tips[i], 3, false, AJ_T_INK, 15) + 8;
        if (boot_note) y = aj_text_wrap_t(fb, AJ_MARGIN, y, w, AJ_PX_BODY, AJ_PX_BODY + 14, "· 另外这个版本的引导程序有更新：在线更新带不上它，想用上需另外用网页安装重刷一次。", 3, true, AJ_T_INK, 15) + 8;
        if (line && line[0]) aj_text_wrap_t(fb, AJ_MARGIN, y + 8, w, AJ_PX_BODY, AJ_PX_BODY + 12, line, 2, true, AJ_T_INK, 15);
        add_btn(fb, (EpdRect){ AJ_MARGIN, row1, w, bh }, "开始升级（会自动重启）", true, ACT_CONFIRM);
        add_btn(fb, (EpdRect){ AJ_MARGIN, row2, w, bh }, "返回", false, ACT_BACK);
        return;
    }
    if (newer) {
        snprintf(v, sizeof(v), "v%s%s", st.version, st.need_assets ? "  ·  含资源镜像" : "");
        aj_text_t(fb, AJ_MARGIN, y, AJ_PX_H1, v, true, AJ_T_INK, 15);
        y += AJ_PX_H1 + 10;
        const char* date = ajie_update_date();
        if (date[0]) { snprintf(v, sizeof(v), aj_tr("发布于 %s"), date); aj_text_t(fb, AJ_MARGIN, y, AJ_PX_SMALL, v, false, AJ_T_INK, 15); y += AJ_PX_SMALL + 16; }
        aj_hline(fb, AJ_MARGIN, y, w, AJ_INK);
        y += 16;
        aj_text_t(fb, AJ_MARGIN, y, AJ_PX_SMALL, "更新内容", true, AJ_T_INK, 15);
        y += AJ_PX_SMALL + 12;
        const int bottom = (st.state == AJ_UPD_AVAILABLE ? row1 : row2) - 70;
        s_note_pages = draw_notes(fb, AJ_MARGIN, y, bottom, w, s_note_page);
        if (s_note_page >= s_note_pages) s_note_page = s_note_pages - 1;
        if (s_note_pages > 1) {
            aj_dots(fb, AJ_W / 2, bottom + 14, s_note_pages, s_note_page);
            aj_text_center_t(fb, AJ_W / 2, bottom + 34, AJ_PX_TINY, "上下滑动看更多", false, AJ_T_INK, 15);
        }
        if (line && line[0]) aj_text_center_t(fb, AJ_W / 2, bottom + (s_note_pages > 1 ? 62 : 14), AJ_PX_SMALL, line, true, AJ_T_INK, 15);
        if (st.state == AJ_UPD_AVAILABLE) {
            add_btn(fb, (EpdRect){ AJ_MARGIN, row1, w, bh }, "立即更新", true, ACT_INSTALL);
            if (ajie_update_is_skipped()) {
                add_btn(fb, (EpdRect){ AJ_MARGIN, row2, w, bh }, "返回（此版本已跳过）", false, ACT_LATER);
            } else {
                add_btn(fb, (EpdRect){ AJ_MARGIN, row2, half, bh }, "暂不更新", false, ACT_LATER);
                add_btn(fb, (EpdRect){ AJ_MARGIN + half + 20, row2, half, bh }, "跳过此版本", false, ACT_SKIP);
            }
        } else {
            add_btn(fb, (EpdRect){ AJ_MARGIN, row2, w, bh }, "知道了", true, ACT_OK);
        }
        return;
    }
    if (line && line[0]) {
        y = aj_text_wrap_t(fb, AJ_MARGIN, y, w, AJ_PX_BODY, AJ_PX_BODY + 12, line, 3, st.state == AJ_UPD_FAILED, AJ_T_INK, 15);
        y += 12;
    }
    if (st.state == AJ_UPD_INSTALLING) {
        snprintf(v, sizeof(v), "第 %d/%d 步 · %s %d%%", st.phase == 2 ? 2 : 1, st.need_assets ? 2 : 1, st.phase == 2 ? "资源镜像" : "程序", st.pct);
        aj_text_t(fb, AJ_MARGIN, y, AJ_PX_BODY, v, true, AJ_T_INK, 15);
        aj_progress(fb, (EpdRect){ AJ_MARGIN, y + AJ_PX_BODY + 18, w, 22 }, st.pct, AJ_LINE);
        aj_text_wrap_t(fb, AJ_MARGIN, y + 110, w, AJ_PX_SMALL, AJ_PX_SMALL + 12,
                       "升级中请保持通电和 Wi-Fi，不要关机，也不要离开本页。校验通过后会自动重启。", 3, false, AJ_T_INK, 15);
        if (ajie_update_can_cancel()) add_btn(fb, (EpdRect){ AJ_MARGIN, row2, w, bh }, "取消下载（旧固件不动）", false, ACT_CANCEL);
        else aj_button(fb, (EpdRect){ AJ_MARGIN, row2, w, bh }, "请稍候…", false);
        return;
    }
    if (!ajie_update_url()[0]) {
        aj_text_wrap_t(fb, AJ_MARGIN, row2 - 40, w, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                       "更新清单地址是空的（已关闭检查）。在传书网页“设备 → 设置 → 固件更新”里填写后才会检查。", 4, false, AJ_T_INK, 15);
    } else if (st.state == AJ_UPD_DONE || st.state == AJ_UPD_CHECKING || s_next != NEXT_NONE) {
        aj_button(fb, (EpdRect){ AJ_MARGIN, row2, w, bh }, "请稍候…", false);
    } else {
        add_btn(fb, (EpdRect){ AJ_MARGIN, row2, w, bh }, st.state == AJ_UPD_FAILED ? "重试" : "检查更新", true, ACT_CHECK);
    }
}

static void start_net(next_t next) {
    s_next = next;
    s_umsg[0] = 0;
    if (s_net == AJ_NET_READY) return;
    s_net = ajie_session_begin();
    s_net_own = s_net == AJ_NET_CONNECTING || s_net == AJ_NET_READY;
    if (!s_net_own) s_next = NEXT_NONE;
    if (s_net == AJ_NET_NO_WIFI) snprintf(s_umsg, sizeof(s_umsg), "还没有连过 Wi-Fi，先在“传书”里连接");
    else if (s_net == AJ_NET_FAILED) snprintf(s_umsg, sizeof(s_umsg), "无法启动 Wi-Fi，请重试");
}

static void upd_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_confirm = false;
    s_next = NEXT_NONE;
    s_net = AJ_NET_OFF;
    s_net_own = false;
    s_umsg[0] = 0;
    s_note_page = 0;
    aj_upd_status_t st;
    ajie_update_status(&st);
    // 首页提示有新版本但这次开机还没取过说明：进来就自动检查一次。/ The banner knows a version but this boot has no
    // notes yet: check once on entry.
    if (ajie_update_url()[0] && ajie_update_available(NULL, 0) && st.state != AJ_UPD_AVAILABLE &&
        st.state != AJ_UPD_INCOMPATIBLE && !ajie_update_busy())
        start_net(NEXT_CHECK);
}

static void upd_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    // 安装中离开：网络断开，下载失败，旧固件不动。/ Leaving mid-install drops the network; the download fails safely.
    if (s_net_own) ajie_session_end();
    s_net_own = false;
    s_net = AJ_NET_OFF;
    s_next = NEXT_NONE;
}

static app_redraw_t upd_tick(app_ctx_t* ctx) {
    (void)ctx;
    if (s_net_own && (s_net == AJ_NET_CONNECTING || s_net == AJ_NET_READY)) {
        const aj_net_state_t n = ajie_session_poll();
        if (n != s_net) {
            s_net = n;
            if (n == AJ_NET_FAILED) { s_next = NEXT_NONE; snprintf(s_umsg, sizeof(s_umsg), "Wi-Fi 连接失败，请重试"); return APP_REDRAW_PAGE; }
        }
    }
    if (s_next != NEXT_NONE && s_net == AJ_NET_READY && !ajie_update_busy()) {
        const next_t n = s_next;
        s_next = NEXT_NONE;
        const bool ok = n == NEXT_CHECK ? ajie_update_check_async() : ajie_update_install_async();
        if (!ok) snprintf(s_umsg, sizeof(s_umsg), "现在无法开始，请稍后再试");
        return APP_REDRAW_PAGE;
    }
    aj_upd_status_t st;
    ajie_update_status(&st);
    if (st.state != s_shown.state || st.phase != s_shown.phase || st.pct / 5 != s_shown.pct / 5) return APP_REDRAW_PAGE;
    return APP_REDRAW_NONE;
}

// 电量低于 30% 且没接电源：不让升级。/ Refuse an update below 30% battery when not on power.
static bool battery_ok(void) {
    bool chg = false;
    const int pct = aj_battery_percent(&chg);
    if (!chg && pct >= 0 && pct < 30) {
        snprintf(s_umsg, sizeof(s_umsg), "电量 %d%%，低于 30%% 且没接电源，请先充电再升级", pct);
        return false;
    }
    return true;
}

static app_redraw_t upd_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    aj_upd_status_t st;
    ajie_update_status(&st);
    const bool busy = st.state == AJ_UPD_INSTALLING || st.state == AJ_UPD_DONE;
    if (ev->type == UI_GESTURE_SWIPE_R && !busy) {
        if (s_confirm) { s_confirm = false; return APP_REDRAW_PAGE; }
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    if ((ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D) && !busy && !s_confirm && s_note_pages > 1) {
        const int next = s_note_page + (ev->type == UI_GESTURE_SWIPE_U ? 1 : -1);
        if (next < 0 || next >= s_note_pages) return APP_REDRAW_NONE;
        s_note_page = next;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) {
        if (s_confirm) { s_confirm = false; return APP_REDRAW_PAGE; }
        if (!busy) ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    int act = 0;
    for (int i = 0; i < s_nub; i++) if (ui_rect_hit(s_ub[i], ev->x0, ev->y0)) act = s_ub_act[i];
    if (!act) return APP_REDRAW_NONE;
    if (act == ACT_CANCEL) { ajie_update_cancel(); return APP_REDRAW_NONE; }
    if (busy || s_next != NEXT_NONE || ajie_update_busy()) return APP_REDRAW_NONE;
    s_umsg[0] = 0;
    switch (act) {
        case ACT_CHECK: start_net(NEXT_CHECK); break;
        case ACT_INSTALL:
            if (!battery_ok()) break;
            s_confirm = true;
            break;
        case ACT_CONFIRM:
            if (!battery_ok()) { s_confirm = false; break; }
            s_confirm = false;
            start_net(NEXT_INSTALL);
            break;
        case ACT_BACK: s_confirm = false; break;
        case ACT_LATER: case ACT_OK: ctx->request_return = true; return APP_REDRAW_NONE;
        case ACT_SKIP: {
            char t[96];
            snprintf(t, sizeof(t), aj_tr("已跳过 v%s，有更新的版本才会再提示"), st.version);
            ajie_update_skip();
            ajie_toast_set(t);
            ctx->request_return = true;
            return APP_REDRAW_NONE;
        }
        default: break;
    }
    return APP_REDRAW_PAGE;
}

const app_desc_t app_ajie_update = {
    .title = "固件更新 Update",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = upd_enter,
    .on_exit = upd_exit,
    .render = upd_render,
    .on_gesture = upd_gesture,
    .on_tick = upd_tick,
};
